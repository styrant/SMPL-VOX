#pragma once
// SMPL Capture
// Plays test signals through a VST3 plug-in while stepping through chosen parameters, renders offline,
// and writes sample-aligned FLAC plus metadata and measurements for modelling / training.
//
//   smpl-capture                        guided setup (pick a plug-in, a capture type, map its parameters)
//   smpl-capture <plugin.vst3> [out]    guided setup for that plug-in
//   smpl-capture --job job.json         re-run a saved setup without questions
//   smpl-capture --list <plugin.vst3>   print the plug-in's parameters
//
// Output folder:
//   manifest.json        plug-in, host settings, parameter roles, test-signal layout, checks
//   job.json             the setup (re-run with --job)
//   input.flac           the test signal (mono); every take's output is aligned to it sample for sample
//   takes/take_NNNN.flac output for one parameter setting
//   takes/sweep_*.flac   output while one parameter moves slowly (with *_param.npy: its value per sample)
//   takes.jsonl          one row per take: parameter values, split, take-level measurements
//   segments.jsonl       one row per take x test segment: what was played and what was measured
//   env/*_gain.npy       gain over time at 1 ms resolution (output level minus input level, dB)
//   report.html          plots and checks, to look at before training on the capture

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_dsp/juce_dsp.h>
#include <juce_cryptography/juce_cryptography.h>
#include <numeric>
#include <set>
#include <map>
#include <iostream>
#include <string>
#include <thread>
#include <mutex>
#include <optional>
#include <atomic>

using namespace juce;

namespace cap
{
static constexpr const char* kToolVersion = "0.17.0";
static constexpr double kPi = 3.14159265358979323846;

// ======================================================================= console / GUI hooks
static std::function<void (const String&)> gLog;          // set by the GUI (called from the render thread)
static std::function<void (double)> gProgress;            // 0..1
static std::atomic<bool> gCancel { false };
static void say (const String& s = {}) { if (gLog) gLog (s); else std::cout << s << std::endl; }
static bool gAuto = false;   // --yes: accept every default
static bool gNpy = false, gRealtime = false;
static String ask (const String& prompt)
{
    std::cout << prompt << std::flush;
    if (gAuto) { std::cout << std::endl; return {}; }
    std::string s;
    if (! std::getline (std::cin, s)) return {};
    return String (s).trim();
}
static bool yes (const String& prompt, bool dflt)
{
    const auto a = ask (prompt + (dflt ? " [Y/n] " : " [y/N] ")).toLowerCase();
    return a.isEmpty() ? dflt : a.startsWith ("y");
}
static String unquote (String s) { s = s.trim(); if (s.startsWith ("\"") || s.startsWith ("'")) s = s.substring (1); if (s.endsWith ("\"") || s.endsWith ("'")) s = s.dropLastCharacters (1); return s; }
static double db (double lin) { return 20.0 * std::log10 (std::max (lin, 1e-12)); }
static double pdb (double pow) { return 10.0 * std::log10 (std::max (pow, 1e-24)); }
static var num (double v, int places = 3) { if (! std::isfinite (v)) return {}; const double m = std::pow (10.0, places); return std::round (v * m) / m; }

// ======================================================================= capture types and parameter roles
enum Type { compression = 1, saturation = 2, other = 3, target = 4, deesser = 5, stereo = 6, pitch = 7 };
static String typeName (int t) { return t == compression ? "compression" : t == saturation ? "saturation" : t == target ? "target" : t == deesser ? "deesser" : t == stereo ? "stereo" : t == pitch ? "pitch" : "other"; }
static int typeFromName (const String& n) { return n == "compression" ? compression : n == "saturation" ? saturation : n == "target" ? target : n == "deesser" ? deesser : n == "stereo" ? stereo : n == "pitch" ? pitch : other; }

enum class Policy { grid, allChoices, fixed };
struct RoleDef { String key, label, hint; Policy policy; int n; bool sweep; };

static std::vector<RoleDef> rolesFor (int type)
{
    if (type == compression)
        return {
            { "threshold",   "THRESHOLD",                     "the level where compression starts",                         Policy::grid, 5, true },
            { "amount",      "AMOUNT / PEAK REDUCTION / INPUT","the main knob of one-knob compressors, used instead of threshold", Policy::grid, 5, true },
            { "ratio",       "RATIO",                         "",                                                            Policy::grid, 4, false },
            { "attack",      "ATTACK",                        "",                                                            Policy::grid, 4, false },
            { "release",     "RELEASE",                       "",                                                            Policy::grid, 4, false },
            { "knee",        "KNEE",                          "",                                                            Policy::grid, 3, false },
            { "mode",        "MODE / CHARACTER",              "e.g. OPTO / FET / VCA / Fixed / Vintage",                     Policy::allChoices, 0, false },
            { "autoRelease", "AUTO RELEASE / PROGRAM-DEPENDENT","",                                                          Policy::allChoices, 0, false },
            { "scHpf",       "SIDECHAIN HIGH-PASS",           "",                                                            Policy::grid, 3, false },
            { "makeup",      "MAKEUP / OUTPUT GAIN",          "held fixed so levels stay comparable",                        Policy::fixed, 0, false },
            { "autoGain",    "AUTO GAIN / AUTO MAKEUP",       "",                                                            Policy::fixed, 0, false },
            { "mix",         "MIX / PARALLEL",                "held fixed, usually at 100%",                                   Policy::fixed, 0, false },
        };
    if (type == saturation)
        return {
            { "drive",    "DRIVE / INTENSITY / INPUT",  "how hard it is pushed",                        Policy::grid, 6, true },
            { "type",     "TYPE / MODE / CHARACTER",    "e.g. Tube / Tape / Even / Odd / Crush",        Policy::allChoices, 0, false },
            { "tone",     "TONE / TILT / COLOUR",       "",                                             Policy::grid, 3, true },
            { "bias",     "BIAS / ASYMMETRY",           "",                                             Policy::grid, 3, false },
            { "quality",  "QUALITY / OVERSAMPLING",     "held at the highest setting",                  Policy::fixed, 0, false },
            { "mix",      "MIX",                        "held fixed, usually at 100%",                    Policy::fixed, 0, false },
            { "output",   "OUTPUT / TRIM",              "held fixed",                                   Policy::fixed, 0, false },
            { "autoGain", "AUTO GAIN",                  "",                                             Policy::fixed, 0, false },
        };
    if (type == target)
        return {
            { "amount",  "AMOUNT / INTENSITY / STRENGTH", "how hard it pushes toward its target",       Policy::grid, 3, false },
            { "profile", "PROFILE / MODE / TARGET",       "e.g. vocal / balanced / bright",              Policy::allChoices, 0, false },
            { "speed",   "SPEED / RESPONSE",              "held fixed",                                  Policy::fixed, 0, false },
            { "control2","CONTROL 2",                     "",                                            Policy::grid, 3, false },
        };
    if (type == deesser)
        return {
            { "threshold", "THRESHOLD / SENSITIVITY", "where it starts working",                      Policy::grid, 5, false },
            { "amount",    "AMOUNT / RANGE / REDUCTION", "how much it can cut",                       Policy::grid, 4, false },
            { "frequency", "FREQUENCY / FOCUS",       "the sibilance band",                           Policy::grid, 3, false },
            { "mode",      "MODE (split / wide)",     "split-band or whole-signal",                   Policy::allChoices, 0, false },
            { "smart",     "AUTO / SMART",            "",                                             Policy::allChoices, 0, false },
            { "listen",    "LISTEN / AUDITION",       "held off",                                     Policy::fixed, 0, false },
        };
    if (type == stereo)
        return {
            { "amount",   "AMOUNT / WIDTH / MIX / SEND", "how much of the effect",                    Policy::grid, 5, true },
            { "time",     "TIME / SIZE / DECAY / DELAY", "",                                          Policy::grid, 3, false },
            { "rate",     "RATE / SPEED",               "chorus, flanger, phaser",                    Policy::grid, 3, false },
            { "depth",    "DEPTH / INTENSITY",          "",                                           Policy::grid, 3, false },
            { "feedback", "FEEDBACK / REGEN",           "",                                           Policy::grid, 3, false },
            { "mode",     "MODE / TYPE / STYLE",        "e.g. Chorus / Flanger, Room / Plate / Hall",  Policy::allChoices, 0, false },
            { "dryWet",   "DRY/WET (if separate)",      "held fixed",                                 Policy::fixed, 0, false },
        };
    if (type == pitch)
        return {
            { "speed",    "RETUNE SPEED / TIME",        "",                                           Policy::grid, 4, false },
            { "scale",    "SCALE / KEY MODE",           "e.g. Chromatic, Major",                      Policy::allChoices, 0, false },
            { "humanize", "HUMANIZE / FLEX",            "",                                           Policy::grid, 3, false },
            { "key",      "KEY / ROOT",                 "held at C",                                  Policy::fixed, 0, false },
            { "formant",  "FORMANT",                    "held off",                                   Policy::fixed, 0, false },
            { "mix",      "MIX",                        "held at 100%",                               Policy::fixed, 0, false },
        };
    return {
        { "main",     "MAIN CONTROL", "the control that matters most", Policy::grid, 5, true },
        { "control2", "CONTROL 2",    "",                              Policy::grid, 4, false },
        { "control3", "CONTROL 3",    "",                              Policy::grid, 3, false },
        { "mode",     "MODE / TYPE",  "",                              Policy::allChoices, 0, false },
        { "control4", "CONTROL 4",    "",                              Policy::grid, 3, false },
    };
}

// ======================================================================= job (the saved setup)
struct RoleSel
{
    String key, label;
    int param = -1;
    String paramName;
    std::vector<float> values;   // normalised 0..1
    bool sweep = false;
};

struct Job
{
    String plugin, pluginName, pluginId, pluginState, stimulusFrom;   // stimulusFrom: replay another capture's test signal   // pluginState: the plug-in's full state (base64) set in its own window   // pluginId: identifier from the plug-in scan (preferred)   // pluginName: which plug-in inside a shell file (Waves); empty otherwise
    int type = other;
    std::vector<RoleSel> roles;
    String strategy = "grid";   // grid | random | oneAtATime
    int randomN = 0, seed = 1, block = 512;
    std::vector<double> rates { 48000.0 };
    String stems, out;
    bool sweeps = true, realtime = false, npy = false;
    int threads = 0;   // copies of the plug-in rendering at once (0 = half the cores)
    bool adaptive = false, longTails = false, withSat = true;
    int audioMode = 0;   // 0 compact (residual audio around changes + all vocals), 1 full lossless, 2 none   // withSat: compression captures also measure distortion / tone   // probe thresholds first / 12 s release tails (opto, slow levellers)
    String context;   // free text from the user: what the plug-in is, how it's set, what to look for
    double settleSec = 2.0;

    var toVar() const
    {
        auto* o = new DynamicObject();
        o->setProperty ("tool", String ("smpl-capture ") + kToolVersion);
        o->setProperty ("plugin", plugin);
        if (pluginName.isNotEmpty()) o->setProperty ("pluginName", pluginName);
        if (pluginId.isNotEmpty()) o->setProperty ("pluginId", pluginId);
        if (pluginState.isNotEmpty()) o->setProperty ("pluginState", pluginState);
        if (stimulusFrom.isNotEmpty()) o->setProperty ("stimulusFrom", stimulusFrom);
        o->setProperty ("type", typeName (type));
        Array<var> rs;
        for (auto& r : roles)
        {
            auto* ro = new DynamicObject();
            ro->setProperty ("role", r.key); ro->setProperty ("label", r.label);
            ro->setProperty ("param", r.param); ro->setProperty ("paramName", r.paramName);
            Array<var> vs; for (auto v : r.values) vs.add (num (v, 6));
            ro->setProperty ("values", vs); ro->setProperty ("sweep", r.sweep);
            rs.add (var (ro));
        }
        o->setProperty ("roles", rs);
        o->setProperty ("strategy", strategy); o->setProperty ("randomN", randomN); o->setProperty ("seed", seed);
        Array<var> sr; for (auto r : rates) sr.add (r);
        o->setProperty ("sampleRates", sr); o->setProperty ("blockSize", block);
        o->setProperty ("stems", stems); o->setProperty ("out", out);
        o->setProperty ("sweeps", sweeps); o->setProperty ("realtime", realtime); o->setProperty ("npy", npy); o->setProperty ("threads", threads);
        o->setProperty ("settleSec", settleSec);
        if (context.isNotEmpty()) o->setProperty ("context", context);
        o->setProperty ("adaptive", adaptive); o->setProperty ("longTails", longTails); o->setProperty ("withSat", withSat); o->setProperty ("audio", audioMode == 1 ? "full" : audioMode == 2 ? "none" : "compact");
        return var (o);
    }

    static Job fromVar (const var& v)
    {
        Job j;
        j.plugin = v["plugin"].toString();
        j.pluginName = v["pluginName"].toString();
        j.pluginId = v["pluginId"].toString();
        j.pluginState = v["pluginState"].toString();
        j.stimulusFrom = v["stimulusFrom"].toString();
        const auto t = v["type"].toString();
        j.type = typeFromName (t);
        if (auto* rs = v["roles"].getArray())
            for (auto& r : *rs)
            {
                RoleSel s; s.key = r["role"].toString(); s.label = r["label"].toString();
                s.param = (int) r["param"]; s.paramName = r["paramName"].toString(); s.sweep = (bool) r["sweep"];
                if (auto* vs = r["values"].getArray()) for (auto& x : *vs) s.values.push_back ((float) (double) x);
                j.roles.push_back (s);
            }
        if (v.hasProperty ("strategy")) j.strategy = v["strategy"].toString();
        j.randomN = (int) v["randomN"]; if (v.hasProperty ("seed")) j.seed = (int) v["seed"];
        if (v.hasProperty ("blockSize")) j.block = (int) v["blockSize"];
        if (auto* sr = v["sampleRates"].getArray()) { j.rates.clear(); for (auto& x : *sr) j.rates.push_back ((double) x); }
        j.stems = v["stems"].toString(); j.out = v["out"].toString();
        if (v.hasProperty ("sweeps")) j.sweeps = (bool) v["sweeps"];
        j.realtime = (bool) v["realtime"]; j.npy = (bool) v["npy"]; if (v.hasProperty ("threads")) j.threads = (int) v["threads"];
        if (v.hasProperty ("settleSec")) j.settleSec = (double) v["settleSec"];
        j.context = v["context"].toString();
        j.adaptive = (bool) v["adaptive"]; j.longTails = (bool) v["longTails"]; if (v.hasProperty ("withSat")) j.withSat = (bool) v["withSat"];
        { const auto am = v["audio"].toString(); j.audioMode = am == "full" ? 1 : am == "none" ? 2 : 0; }
        return j;
    }
};

// ======================================================================= plug-in hosting
struct Host
{
    AudioPluginFormatManager fm;
    std::unique_ptr<AudioPluginInstance> inst;
    PluginDescription desc;
    int numIn = 0, numOut = 0;

    Host() { addDefaultFormatsToManager (fm); }

    ~Host() { release(); }
    void release()
    {
        if (inst == nullptr) return;
        if (MessageManager::getInstance()->isThisTheMessageThread()) inst.reset();
        else MessageManager::callSync ([this] { inst.reset(); });
    }

    String sub;   // plug-in name inside a shell file (Waves WaveShell); empty for a normal .vst3
    bool load (const String& path, double sr, int block, bool realtime, String& err, const String& subName = {})
    {
        sub = subName;
        if (! MessageManager::getInstance()->isThisTheMessageThread())   // plug-ins expect to be created on the message thread
        {
            bool ok = false;
            MessageManager::callSync ([&] { ok = loadHere (path, sr, block, realtime, err); });
            return ok;
        }
        return loadHere (path, sr, block, realtime, err);
    }

    // every plug-in a file holds: one for a normal .vst3, many for a shell such as Waves' WaveShell (cached: scanning a shell is slow)
    std::vector<PluginDescription> typesIn (const String& path)
    {
        static std::map<String, std::vector<PluginDescription>> cache;
        if (auto it = cache.find (path); it != cache.end()) return it->second;
        std::vector<PluginDescription> v;
        auto scan = [&]
        {
            OwnedArray<PluginDescription> found;
            for (int i = 0; i < fm.getNumFormats(); ++i) fm.getFormat (i)->findAllTypesForFile (found, path);
            for (auto* d : found) v.push_back (*d);
            std::sort (v.begin(), v.end(), [] (auto& a, auto& b) { return a.name.compareNatural (b.name) < 0; });
        };
        if (MessageManager::getInstance()->isThisTheMessageThread()) scan(); else MessageManager::callSync (scan);
        if (! v.empty()) cache[path] = v;
        return v;
    }

    bool loadHere (const String& path, double sr, int block, bool realtime, String& err)
    {
        const auto types = typesIn (path);
        if (types.empty()) { err = "no plug-in found in " + path; return false; }
        if (sub.isNotEmpty())
        {
            auto it = std::find_if (types.begin(), types.end(), [&] (auto& d) { return d.name.equalsIgnoreCase (sub) || d.createIdentifierString() == sub; });
            if (it == types.end()) { err = "'" + sub + "' is not in " + File (path).getFileName(); return false; }
            desc = *it;
        }
        else if (types.size() > 1) { err = "this file is a shell with " + String ((int) types.size()) + " plug-ins: choose one"; return false; }
        else desc = types[0];
        return instantiate (sr, block, realtime, err);
    }

    // load a plug-in found by the scan (works for plug-ins inside shells such as Waves' WaveShell)
    bool loadDesc (const PluginDescription& d, double sr, int block, bool realtime, String& err)
    {
        desc = d;
        if (! MessageManager::getInstance()->isThisTheMessageThread())
        {
            bool ok = false;
            MessageManager::callSync ([&] { ok = instantiate (sr, block, realtime, err); });
            return ok;
        }
        return instantiate (sr, block, realtime, err);
    }

    bool instantiate (double sr, int block, bool realtime, String& err)
    {
        inst = fm.createPluginInstance (desc, sr, block, err);
        if (inst == nullptr) return false;

        // prefer stereo in/out, then mono
        for (auto set : { AudioChannelSet::stereo(), AudioChannelSet::mono() })
        {
            AudioProcessor::BusesLayout l;
            l.inputBuses.add (set); l.outputBuses.add (set);
            if (inst->checkBusesLayoutSupported (l) && inst->setBusesLayout (l)) break;
        }
        inst->setNonRealtime (! realtime);
        inst->setRateAndBufferSizeDetails (sr, block);
        inst->prepareToPlay (sr, block);
        numIn = inst->getTotalNumInputChannels();
        numOut = inst->getTotalNumOutputChannels();
        if (numOut == 0) { err = "the plug-in has no audio outputs"; return false; }
        return true;
    }

    const Array<AudioProcessorParameter*>& params() const { return inst->getParameters(); }
};

// ======================================================================= plug-in scan (DAW style)
// Every plug-in file is scanned once, in a child process (a crashing plug-in can't take the app down), and every plug-in
// inside it is stored on its own, so plug-ins inside shells (Waves) appear by name. Only new or changed files are rescanned.
struct PluginCache
{
    KnownPluginList list;
    std::map<String, int64> scanned;               // file -> modification time when scanned
    std::map<String, std::pair<int64, String>> failed;   // file -> (modification time, reason)
    CriticalSection lock;

    static File dir() { return File::getSpecialLocation (File::userApplicationDataDirectory).getChildFile ("SMPL Capture"); }
    static File file() { return dir().getChildFile ("plugins.xml"); }
    static bool exists() { return file().existsAsFile(); }

    static int64 modTime (const String& path)
    {
        const File f (path);
        int64 t = f.getLastModificationTime().toMilliseconds();
        if (f.isDirectory())   // a .vst3 bundle: the binary inside changes on update, the folder may not
            for (auto& e : RangedDirectoryIterator (f, true, "*", File::findFiles))
                t = std::max (t, e.getModificationTime().toMilliseconds());
        return t;
    }

    static StringArray installedFiles()
    {
        VST3PluginFormat f;
        auto files = f.searchPathsForPlugins (f.getDefaultLocationsToSearch(), true, false);
        files.sort (true);
        return files;
    }

    void load()
    {
        ScopedLock sl (lock);
        list.clear(); scanned.clear(); failed.clear();
        if (auto x = parseXML (file()))
        {
            if (auto* k = x->getChildByName ("KNOWNPLUGINS")) list.recreateFromXml (*k);
            if (auto* fs = x->getChildByName ("FILES"))
                for (auto* e : fs->getChildIterator()) scanned[e->getStringAttribute ("path")] = e->getStringAttribute ("mod").getLargeIntValue();
            if (auto* fs = x->getChildByName ("FAILED"))
                for (auto* e : fs->getChildIterator()) failed[e->getStringAttribute ("path")] = { e->getStringAttribute ("mod").getLargeIntValue(), e->getStringAttribute ("reason") };
        }
    }
    void save()
    {
        ScopedLock sl (lock);
        XmlElement x ("SMPL_CAPTURE_PLUGINS");
        if (auto k = list.createXml()) x.addChildElement (k.release());
        auto* fs = x.createNewChildElement ("FILES");
        for (auto& [p, t] : scanned) { auto* e = fs->createNewChildElement ("F"); e->setAttribute ("path", p); e->setAttribute ("mod", String (t)); }
        auto* fl = x.createNewChildElement ("FAILED");
        for (auto& [p, v] : failed) { auto* e = fl->createNewChildElement ("F"); e->setAttribute ("path", p); e->setAttribute ("mod", String (v.first)); e->setAttribute ("reason", v.second); }
        dir().createDirectory();
        x.writeTo (file());
    }
    bool needsScan (const String& path)
    {
        ScopedLock sl (lock);
        const auto t = modTime (path);
        if (auto it = scanned.find (path); it != scanned.end() && it->second == t) return false;
        if (auto it = failed.find (path); it != failed.end() && it->second.first == t) return false;   // retried on a full rescan, or when the file changes
        return true;
    }
    void forget (const String& path)
    {
        for (auto& d : list.getTypes()) if (d.fileOrIdentifier == path) list.removeType (d);
        scanned.erase (path); failed.erase (path);
    }
    void setResult (const String& path, const Array<PluginDescription>& types)
    {
        ScopedLock sl (lock);
        forget (path);
        for (auto& d : types) list.addType (d);
        scanned[path] = modTime (path);
    }
    void setFailed (const String& path, const String& reason)
    {
        ScopedLock sl (lock);
        forget (path);
        failed[path] = { modTime (path), reason };
    }
    // drop files that were uninstalled
    void prune (const StringArray& installed)
    {
        ScopedLock sl (lock);
        StringArray gone;
        for (auto& [p, t] : scanned) if (! installed.contains (p) && ! File (p).exists()) gone.add (p);
        for (auto& [p, v] : failed) if (! installed.contains (p) && ! File (p).exists()) gone.add (p);
        for (auto& p : gone) forget (p);
    }
    // effects only, sorted by name
    Array<PluginDescription> effects() const
    {
        auto t = list.getTypes();
        Array<PluginDescription> out;
        for (auto& d : t) if (! d.isInstrument) out.add (d);
        std::sort (out.begin(), out.end(), [] (auto& a, auto& b) { return a.name.compareNatural (b.name) < 0; });
        return out;
    }
};

// child-process side: smpl-capture --scan-one <file> <out.xml>
static int scanOneFile (const String& path, const File& out)
{
    AudioPluginFormatManager fm; addDefaultFormatsToManager (fm);
    OwnedArray<PluginDescription> found;
    for (int i = 0; i < fm.getNumFormats(); ++i)
        if (fm.getFormat (i)->fileMightContainThisPluginType (path)) fm.getFormat (i)->findAllTypesForFile (found, path);
    XmlElement x ("TYPES");
    for (auto* d : found) if (auto e = d->createXml()) x.addChildElement (e.release());
    return x.writeTo (out) ? 0 : 1;
}

// parent side: scans files one by one in child processes
class Scanner final : public Thread
{
public:
    Scanner (PluginCache& c, StringArray only = {}, bool full = false) : Thread ("plug-in scan"), cache (c), explicitFiles (std::move (only)), fullRescan (full) {}
    ~Scanner() override { stopThread (15000); }
    std::function<void (int done, int total, const String& current)> onProgress;   // called on the scan thread
    std::function<void()> onFinished;
    int failedCount = 0, scannedCount = 0;
    static constexpr int kTimeoutMs = 10 * 60 * 1000;   // Waves shells can take minutes

    void run() override
    {
        StringArray files = explicitFiles;
        if (files.isEmpty())
        {
            files = PluginCache::installedFiles();
            cache.prune (files);
            if (fullRescan) { ScopedLock sl (cache.lock); cache.list.clear(); cache.scanned.clear(); cache.failed.clear(); }
        }
        StringArray todo;
        for (auto& f : files) if (! explicitFiles.isEmpty() || fullRescan || cache.needsScan (f)) todo.add (f);
        const auto exe = File::getSpecialLocation (File::currentExecutableFile);
        const auto tmp = File::getSpecialLocation (File::tempDirectory).getChildFile ("smpl-capture-scan-" + String (Random::getSystemRandom().nextInt64()) + ".xml");
        for (int i = 0; i < todo.size() && ! threadShouldExit(); ++i)
        {
            if (onProgress) onProgress (i, todo.size(), File (todo[i]).getFileNameWithoutExtension());
            tmp.deleteFile();
            ChildProcess cp;
            String reason;
            if (! cp.start (StringArray { exe.getFullPathName(), "--scan-one", todo[i], tmp.getFullPathName() }, 0)) reason = "couldn't start the scanner";
            else
            {
                const uint32 t0 = Time::getMillisecondCounter();
                while (cp.isRunning() && ! threadShouldExit() && Time::getMillisecondCounter() - t0 < (uint32) kTimeoutMs) Thread::sleep (100);
                if (cp.isRunning()) { cp.kill(); reason = threadShouldExit() ? "scan stopped" : "timed out"; }
                else if (cp.getExitCode() != 0) reason = "crashed while scanning (exit code " + String ((int) cp.getExitCode()) + ")";
            }
            if (threadShouldExit()) break;
            Array<PluginDescription> types;
            if (reason.isEmpty())
            {
                if (auto x = parseXML (tmp))
                    for (auto* e : x->getChildIterator()) { PluginDescription d; if (d.loadFromXml (*e)) types.add (d); }
                else reason = "the scanner returned nothing";
            }
            if (reason.isEmpty() && types.isEmpty()) reason = "no plug-in found in it";
            if (reason.isEmpty()) { cache.setResult (todo[i], types); ++scannedCount; }
            else { cache.setFailed (todo[i], reason); ++failedCount; }
            cache.save();
        }
        tmp.deleteFile();
        if (onProgress) onProgress (todo.size(), todo.size(), {});
        if (onFinished) onFinished();
    }
private:
    PluginCache& cache;
    StringArray explicitFiles;
    bool fullRescan;
};

static std::vector<File> findInstalledVst3()
{
    std::vector<File> out;
    VST3PluginFormat f;
    const auto locs = f.getDefaultLocationsToSearch();
    for (int i = 0; i < locs.getNumPaths(); ++i)
        for (auto& e : RangedDirectoryIterator (locs[i], true, "*.vst3", File::findFilesAndDirectories))
        {
            const auto file = e.getFile();
            bool nested = false;   // skip files inside another .vst3 bundle
            for (auto p = file.getParentDirectory(); p != locs[i] && p.getParentDirectory() != p; p = p.getParentDirectory())
                if (p.hasFileExtension ("vst3")) { nested = true; break; }
            if (! nested) out.push_back (file);
        }
    std::sort (out.begin(), out.end(), [] (const File& a, const File& b) { return a.getFileName().compareIgnoreCase (b.getFileName()) < 0; });
    return out;
}

static int choiceCount (AudioProcessorParameter* p);
static StringArray choiceNames (AudioProcessorParameter* p)
{
    auto c = p->getAllValueStrings();
    if (c.isEmpty())
        if (const int n = choiceCount (p); n > 0)
            for (int i = 0; i < n; ++i) c.add (p->getText ((float) i / (float) (n - 1), 32));
    return c;
}

static String paramLine (AudioProcessorParameter* p, int idx)
{
    String s = String (idx).paddedLeft (' ', 3) + "  " + p->getName (40).paddedRight (' ', 28)
             + " now " + (p->getCurrentValueAsText() + " " + p->getLabel()).trim();
    if (p->isDiscrete() && p->getNumSteps() <= 16)
    {
        const auto choices = choiceNames (p);
        if (! choices.isEmpty()) s << "   [" << choices.joinIntoString (" / ") << "]";
        else s << "   [" << p->getNumSteps() << " steps]";
    }
    if (! p->isAutomatable()) s << "   (not automatable)";
    return s;
}

static void listParams (Host& h)
{
    const auto& ps = h.params();
    for (int i = 0; i < ps.size(); ++i) say (paramLine (ps[i], i));
}

static String valueText (AudioProcessorParameter* p, float v) { return (p->getText (v, 32) + " " + p->getLabel()).trim(); }

static int choiceCount (AudioProcessorParameter* p)
{
    const int n = p->getNumSteps();
    return (p->isDiscrete() || p->isBoolean()) && n >= 2 && n <= 64 ? n : 0;
}

static std::vector<float> evenSteps (int n) { std::vector<float> v; for (int i = 0; i < n; ++i) v.push_back (n == 1 ? 0.5f : (float) i / (float) (n - 1)); return v; }

static std::vector<float> defaultValues (const RoleDef& d, AudioProcessorParameter* p)
{
    if (const int n = choiceCount (p); n > 0 && d.policy != Policy::fixed)
        return evenSteps (n);
    if (d.policy == Policy::grid) return evenSteps (d.n);
    if (d.key == "quality") return { 1.0f };
    if (d.policy == Policy::allChoices) return evenSteps (std::max (2, choiceCount (p)));
    return { p->getValue() };
}

// parse the answer to "which values?" (empty = default)
// Text -> normalised value. Some plug-ins answer getValueForText with the raw number (e.g. "3.0" -> 3.0, which
// clamps to the top of the range), so check the answer by turning it back into text, and if the number doesn't
// match, search the range for the position whose display text is closest to what was typed.
static float valueForText (AudioProcessorParameter* p, const String& t)
{
    const float v = jlimit (0.0f, 1.0f, p->getValueForText (t));
    const auto num = [] (const String& s) { return s.retainCharacters ("0123456789.-+").getDoubleValue(); };
    const bool numeric = t.containsAnyOf ("0123456789");
    if (! numeric) return v;
    const double want = num (t);
    auto err = [&] (float x) { return std::abs (num (p->getText (x, 64)) - want); };
    const double tol = std::max (1e-3, std::abs (want) * 0.005);
    if (err (v) <= tol) return v;
    float best = v; double be = err (v);
    for (int i = 0; i <= 2000; ++i) { const float x = (float) i / 2000.0f; const double e = err (x); if (e < be) { be = e; best = x; } }
    for (float step = 1.0f / 4000.0f; step > 1e-6f; step *= 0.5f)   // refine around the best grid point
        for (float x : { best - step, best + step }) if (x >= 0 && x <= 1) { const double e = err (x); if (e < be) { be = e; best = x; } }
    return best;
}

static bool parseValues (const String& ans, AudioProcessorParameter* p, std::vector<float>& out)
{
    auto a = ans.trim();
    if (a.isEmpty()) return true;
    out.clear();
    const auto lower = a.toLowerCase();
    if (lower.startsWith ("n=") || lower.endsWith ("steps"))
    {
        const int n = jlimit (1, 64, lower.retainCharacters ("0123456789").getIntValue());
        out = evenSteps (n); return true;
    }
    if (lower.startsWith ("fixed"))
    {
        const auto rest = a.substring (5).trim();
        const auto ch = choiceNames (p);
        const int ci = ch.indexOf (rest, true);
        out = { rest.isEmpty() ? p->getValue() : ci >= 0 ? (float) ci / (float) std::max (1, ch.size() - 1) : valueForText (p, rest) };
        return true;
    }
    if (lower.startsWith ("all") && choiceCount (p) > 0) { out = evenSteps (choiceCount (p)); return true; }
    const bool norm = lower.startsWith ("norm");
    if (norm) a = a.fromFirstOccurrenceOf (":", false, false).trim();
    const auto choices = choiceNames (p);
    StringArray toks; toks.addTokens (a, ",;", "\"");
    for (auto t : toks)
    {
        t = t.trim();
        if (t.isEmpty()) continue;
        float v;
        if (norm) v = (float) t.getDoubleValue();
        else if (const int ci = choices.indexOf (t, true); ci >= 0) v = choices.size() > 1 ? (float) ci / (float) (choices.size() - 1) : 0.0f;
        else v = valueForText (p, t);
        out.push_back (jlimit (0.0f, 1.0f, v));
    }
    return ! out.empty();
}

// ======================================================================= test signals
struct Seg
{
    String id, kind;
    int64 start = 0, len = 0;          // in the stimulus
    int64 aStart = 0, aLen = 0;        // analysis window (absolute)
    double freq = 0, freq2 = 0, level = 0, high = 0;
    int64 tUp = 0, tDown = 0;          // step-response edges (absolute)
    String stimSplit = "train", file, variant;
};

struct Stim
{
    double sr = 48000;
    std::vector<float> x;
    std::vector<Seg> segs;
    Random rng;
    double phase = 0;

    explicit Stim (double rate, int seed) : sr (rate), rng (seed) {}
    int64 now() const { return (int64) x.size(); }
    int64 smp (double sec) const { return (int64) std::llround (sec * sr); }

    Seg& addSeg (const String& kind, int64 start, int64 len)
    {
        Seg s; s.kind = kind; s.start = start; s.len = len; s.aStart = start; s.aLen = len;
        s.id = kind + "_" + String (segs.size()).paddedLeft ('0', 3);
        segs.push_back (s);
        return segs.back();
    }
    // voice-like tone: harmonics with a rough vowel shape, pitch from cents (t) = MIDI note x 100 + cents.
    // The phase carries over between calls, so notes written back to back are legato.
    double vPhase = 0;
    void voice (double sec, double L, const std::function<double (double)>& cents, double fadeIn = 0.01, double fadeOut = 0.01, double breathDb = -200)
    {
        const double B = breathDb < -150 ? 0.0 : std::pow (10.0, breathDb / 20);   // breath noise re the voice (rms)
        const int64 n = smp (sec), fi = smp (fadeIn), fo = smp (fadeOut);
        auto amp = [] (double hz) { return 1 + 2.5 * std::exp (-std::pow ((hz - 700) / 350, 2)) + 1.5 * std::exp (-std::pow ((hz - 1150) / 450, 2)) + 0.6 * std::exp (-std::pow ((hz - 2600) / 600, 2)); };
        const double A = std::pow (10.0, L / 20);
        for (int64 i = 0; i < n; ++i)
        {
            const double t = (double) i / sr, f = 440 * std::pow (2.0, (cents (t) - 6900) / 1200);
            vPhase += 2 * kPi * f / sr; if (vPhase > 2 * kPi * 64) vPhase -= 2 * kPi * 64;
            double v = 0, norm = 0; const int K = std::min (40, (int) (0.45 * sr / f));
            for (int k = 1; k <= K; ++k) { const double a = amp (k * f) / k; v += a * std::sin (k * vPhase); norm += a; }
            const double w = i < fi ? 0.5 * (1 - std::cos (kPi * (double) i / (double) fi)) : i > n - fo ? 0.5 * (1 - std::cos (kPi * (double) (n - i) / (double) fo)) : 1.0;
            double nz = 0;
            if (B > 0)
            {
                const double g = (rng.nextFloat() + rng.nextFloat() + rng.nextFloat() - 1.5) * 2.0;   // ~unit rms
                bHp = 0.96 * (bHp + g - bX); bX = g; bLp += 0.55 * (bHp - bLp);                       // ~300 Hz .. 6 kHz
                nz = B * 0.45 * bLp * 2.2 * (0.6 + 0.4 * std::cos (vPhase));
            }
            x.push_back ((float) (A * w * (v / norm * 1.6 + nz)));
        }
    }
    double bHp = 0, bX = 0, bLp = 0;
    // consonant-like noise: band-limited hiss (fricative) or a click plus a short burst (plosive), at level L (rms dBFS)
    void consonant (bool plosive, double sec, double L)
    {
        const int64 n = smp (sec); const double A = std::pow (10.0, L / 20) * 1.41;
        double h = 0, hx = 0, l = 0;
        for (int64 i = 0; i < n; ++i)
        {
            const double t = (double) i / sr, g = (rng.nextFloat() + rng.nextFloat() + rng.nextFloat() - 1.5) * 2.0;
            const double fc = plosive ? 0.5 : 0.2;   // high-pass pole: plosive broader, fricative brighter
            h = (1 - fc) * (h + g - hx); hx = g; l += 0.8 * (h - l);
            const double env = plosive ? (t < 0.004 ? 4.0 * (1 - t / 0.004) + std::exp (-t / 0.012) : std::exp (-t / 0.012))
                                       : std::min ({ 1.0, t / 0.02, (sec - t) / 0.02 });
            x.push_back ((float) (A * l * env));
        }
    }
    // one held note (MIDI), detuned by det cents; kind pitch_*; freq = the in-tune note, high = the detune
    Seg& note (int midi, double det, double sec, double L, const String& kind, double fadeIn = 0.01, double fadeOut = 0.01)
    {
        const auto s = now(); voice (sec, L, [midi, det] (double) { return midi * 100.0 + det; }, fadeIn, fadeOut);
        auto& g = addSeg (kind, s, now() - s); g.freq = 440 * std::pow (2.0, (midi - 69) / 12.0); g.level = L; g.high = det;
        g.variant = String (det > 0 ? "+" : "") + String (det, 0) + " c"; return g;
    }
    void silence (double sec, const String& kind = {})
    {
        const auto s = now(); x.resize ((size_t) (s + smp (sec)), 0.0f);
        if (kind.isNotEmpty()) { auto& g = addSeg (kind, s, smp (sec)); g.level = -200; }
        phase = 0;
    }
    // sine at a peak level with continuous phase; short ramps from the previous level
    void sineRun (double f, double fromDb, double toDb, int64 n, double rampSec = 0.002)
    {
        const double a0 = fromDb < -150 ? 0 : std::pow (10.0, fromDb / 20), a1 = std::pow (10.0, toDb / 20);
        const int64 nr = std::min<int64> (n, smp (rampSec));
        for (int64 i = 0; i < n; ++i)
        {
            const double a = i < nr ? a0 + (a1 - a0) * 0.5 * (1 - std::cos (kPi * (double) i / (double) nr)) : a1;
            x.push_back ((float) (a * std::sin (phase)));
            phase += 2 * kPi * f / sr; if (phase > 2 * kPi) phase -= 2 * kPi;
        }
    }
    // level staircase: one segment per step, analysed over the last 60 % of the step
    void staircase (double f, double fromDb, double toDb, double stepDb, double stepSec, const String& kind)
    {
        double prev = -200;
        const int n = (int) std::floor (std::abs (toDb - fromDb) / stepDb + 1e-9) + 1;
        for (int i = 0; i < n; ++i)
        {
            const double L = fromDb + (toDb > fromDb ? 1 : -1) * stepDb * i;
            const auto s = now(), len = smp (stepSec);
            sineRun (f, prev, L, len, prev < -150 ? 0.005 : 0.002);
            auto& g = addSeg (kind, s, len); g.freq = f; g.level = L;
            g.aStart = s + (int64) (len * 0.4); g.aLen = len - (int64) (len * 0.4);
            prev = L;
        }
    }
    // isolated tone with fades, analysed over its steady middle
    void tone (double f, double L, double sec, const String& kind = "tone")
    {
        const auto s = now(), len = smp (sec), fade = smp (0.005);
        for (int64 i = 0; i < len; ++i)
        {
            const double w = i < fade ? 0.5 * (1 - std::cos (kPi * (double) i / (double) fade))
                           : i > len - fade ? 0.5 * (1 - std::cos (kPi * (double) (len - i) / (double) fade)) : 1.0;
            x.push_back ((float) (w * std::pow (10.0, L / 20) * std::sin (2 * kPi * f * (double) i / sr)));
        }
        auto& g = addSeg (kind, s, len); g.freq = f; g.level = L;
        const int64 settle = std::max<int64> (smp (0.1), len - smp (0.3));
        g.aStart = s + settle; g.aLen = std::max<int64> (1, len - settle - fade);
        phase = 0;
    }
    // level step: low -> high -> low, measures attack (up) and release (down)
    void stepResponse (double f, double low, double high, double lowSec, double highSec, double tailSec)
    {
        const auto s = now();
        sineRun (f, -200, low, smp (lowSec), 0.005);
        const auto up = now();
        sineRun (f, low, high, smp (highSec), 0.0005);
        const auto down = now();
        sineRun (f, high, low, smp (tailSec), 0.0005);
        x.push_back (0); phase = 0;
        auto& g = addSeg ("step_response", s, now() - s);
        g.freq = f; g.level = low; g.high = high; g.tUp = up; g.tDown = down;
    }
    void sweep (double f0, double f1, double L, double sec)
    {
        // precondition: pink noise at the sweep's RMS level, so slow detectors / auto-gain have settled when the sweep starts
        {
            const auto p0 = now(), pl = smp (1.5), pf = smp (0.01);
            auto v = pink (pl);
            for (int64 i = 0; i < pl; ++i)
            {
                const double w = i < pf ? (double) i / (double) pf : i > pl - pf ? (double) (pl - i) / (double) pf : 1.0;
                x.push_back ((float) (w * v[(size_t) i] * std::pow (10.0, (L - 3.01) / 20)));
            }
            auto& g = addSeg ("precondition", p0, pl); g.level = L - 3.01;
        }
        const auto s = now(), len = smp (sec), fade = smp (0.01);
        const double k = std::log (f1 / f0), T = sec;
        for (int64 i = 0; i < len; ++i)
        {
            const double t = (double) i / sr;
            const double w = i < fade ? 0.5 * (1 - std::cos (kPi * (double) i / (double) fade))
                           : i > len - fade ? 0.5 * (1 - std::cos (kPi * (double) (len - i) / (double) fade)) : 1.0;
            x.push_back ((float) (w * std::pow (10.0, L / 20) * std::sin (2 * kPi * f0 * T / k * (std::exp (t * k / T) - 1))));
        }
        auto& g = addSeg ("sweep", s, len); g.freq = f0; g.freq2 = f1; g.level = L;
    }
    // exponential sine sweep (no preconditioning): harmonics separate by deconvolution with the inverse sweep
    // (f0, f1, level and length are in the segment; sweep phase = 2 pi f0 T/ln(f1/f0) (e^(t ln(f1/f0)/T) - 1)), then silence for the tails
    void ess (double f0, double f1, double L, double sec, double tailSec)
    {
        const auto s = now(), len = smp (sec), fade = smp (0.005);
        const double k = std::log (f1 / f0), T = sec;
        for (int64 i = 0; i < len; ++i)
        {
            const double t = (double) i / sr;
            const double w = i < fade ? 0.5 * (1 - std::cos (kPi * (double) i / (double) fade))
                           : i > len - fade ? 0.5 * (1 - std::cos (kPi * (double) (len - i) / (double) fade)) : 1.0;
            x.push_back ((float) (w * std::pow (10.0, L / 20) * std::sin (2 * kPi * f0 * T / k * (std::exp (t * k / T) - 1))));
        }
        auto& g = addSeg ("ess", s, len); g.freq = f0; g.freq2 = f1; g.level = L;
        silence (tailSec); phase = 0;
    }
    // continuous sine, level ramped lo -> hi -> lo at a constant dB/s (harmonics and gain at every level, rising and falling)
    void satRamp (double f, double lo, double hi, double dbPerSec)
    {
        const auto s = now(); const double secs = (hi - lo) / dbPerSec; const int64 half = smp (secs);
        sineRun (f, -200, lo, smp (0.3), 0.005);   // settle at the bottom first
        const auto r0 = now();
        for (int64 i = 0; i < 2 * half; ++i)
        {
            const double t = (double) (i < half ? i : 2 * half - i) / (double) half, L = lo + (hi - lo) * t;
            x.push_back ((float) (std::pow (10.0, L / 20) * std::sin (phase)));
            phase += 2 * kPi * f / sr; if (phase > 2 * kPi) phase -= 2 * kPi;
        }
        sineRun (f, lo, -200, smp (0.005), 0.005); phase = 0;
        auto& g = addSeg ("sat_ramp", s, now() - s);
        g.freq = f; g.level = lo; g.high = hi; g.tUp = r0; g.tDown = r0 + half;
    }
    // tone held quiet, then loud, then quiet again: how the harmonics settle after a level change (bias drift, slow stages)
    void harmStep (double f, double low, double high, double lowSec, double highSec, double tailSec)
    {
        const auto s = now();
        sineRun (f, -200, low, smp (lowSec), 0.005);
        const auto up = now();
        sineRun (f, low, high, smp (highSec), 0.0005);
        const auto down = now();
        sineRun (f, high, low, smp (tailSec), 0.0005);
        sineRun (f, low, -200, smp (0.005), 0.005);
        phase = 0;
        auto& g = addSeg ("harm_step", s, now() - s);
        g.freq = f; g.level = low; g.high = high; g.tUp = up; g.tDown = down;
    }
    void twoTone (double f1, double f2, double ratioDb, double L, double sec, const String& kind)
    {
        // peak level of the sum = L
        const double r = std::pow (10.0, -ratioDb / 20), a = std::pow (10.0, L / 20) / (1 + r);
        const auto s = now(), len = smp (sec), fade = smp (0.01);
        for (int64 i = 0; i < len; ++i)
        {
            const double w = i < fade ? 0.5 * (1 - std::cos (kPi * (double) i / (double) fade))
                           : i > len - fade ? 0.5 * (1 - std::cos (kPi * (double) (len - i) / (double) fade)) : 1.0;
            const double t = (double) i / sr;
            x.push_back ((float) (w * a * (std::sin (2 * kPi * f1 * t) + r * std::sin (2 * kPi * f2 * t))));
        }
        auto& g = addSeg (kind, s, len); g.freq = f1; g.freq2 = f2; g.level = L;
        g.aStart = s + smp (0.2); g.aLen = len - smp (0.3);
    }
    // pink noise (Paul Kellet filter) at an RMS level
    std::vector<float> pink (int64 n)
    {
        std::vector<float> v ((size_t) n);
        double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0, e = 0;
        for (auto& y : v)
        {
            const double w = rng.nextDouble() * 2 - 1;
            b0 = 0.99886 * b0 + w * 0.0555179; b1 = 0.99332 * b1 + w * 0.0750759; b2 = 0.96900 * b2 + w * 0.1538520;
            b3 = 0.86650 * b3 + w * 0.3104856; b4 = 0.55000 * b4 + w * 0.5329522; b5 = -0.7616 * b5 - w * 0.0168980;
            y = (float) (b0 + b1 + b2 + b3 + b4 + b5 + b6 + w * 0.5362); b6 = w * 0.115926;
            e += (double) y * y;
        }
        const double g = 1.0 / std::sqrt (e / (double) n + 1e-20);
        for (auto& y : v) y = (float) (y * g);
        return v;
    }
    // 0 brown, 1 pink, 2 white
    std::vector<float> coloured (int colour, int64 n)
    {
        if (colour == 1) return pink (n);
        std::vector<float> v ((size_t) n);
        double b = 0, e = 0, hp = 0, prev = 0;
        for (auto& y : v)
        {
            const double w = rng.nextDouble() * 2 - 1;
            if (colour == 2) y = (float) w;
            else { b = 0.998 * b + w * 0.05; hp = 0.9995 * (hp + b - prev); prev = b; y = (float) hp; }   // brown, DC removed
            e += (double) y * y;
        }
        const double g = 1.0 / std::sqrt (e / (double) n + 1e-20);
        for (auto& y : v) y = (float) (y * g);
        return v;
    }
    // long noise; the analysis window is the settled second half (adaptive plug-ins need time)
    void noiseLevel (int colour, double L, double sec, const String& kind, const String& variant)
    {
        const auto s0 = now(), len = smp (sec), fade = smp (0.02);
        auto v = coloured (colour, len);
        for (int64 i = 0; i < len; ++i)
        {
            const double w = i < fade ? (double) i / fade : i > len - fade ? (double) (len - i) / fade : 1.0;
            x.push_back ((float) (w * v[(size_t) i] * std::pow (10.0, L / 20)));
        }
        auto& g = addSeg (kind, s0, len); g.level = L; g.variant = variant;
        g.aStart = s0 + len / 2; g.aLen = len / 2 - fade;
    }
    // band-limited noise (sibilance-like) around fc: steady (offSec = 0) or bursts
    void bandNoise (double fc, double L, double onSec, double offSec, double sec, const String& kind)
    {
        const auto s0 = now(), len = smp (sec);
        auto v = coloured (2, len);
        const double w0 = 2 * kPi * fc / sr, q = 1.4, al = std::sin (w0) / (2 * q), a0 = 1 + al;
        const double b0 = al / a0, b2 = -al / a0, a1 = -2 * std::cos (w0) / a0, a2 = (1 - al) / a0;
        for (int pass = 0; pass < 2; ++pass)
        {
            double z1 = 0, z2 = 0;
            for (auto& y : v) { const double in = y, out = b0 * in + z1; z1 = -a1 * out + z2; z2 = b2 * in - a2 * out; y = (float) out; }
        }
        double e = 0; for (auto y : v) e += (double) y * y;
        const double g = std::pow (10.0, L / 20) / std::sqrt (e / (double) len + 1e-20);
        const int64 on = smp (onSec), per = offSec > 0 ? smp (onSec + offSec) : len, fade = smp (0.003);
        for (int64 i = 0; i < len; ++i)
        {
            const int64 p = i % per;
            const double w = offSec > 0 && p >= on ? 0.0 : p < fade ? (double) p / fade : (offSec > 0 && p > on - fade) ? (double) (on - p) / fade : 1.0;
            x.push_back ((float) (w * v[(size_t) i] * g));
        }
        auto& sg = addSeg (kind, s0, len); sg.freq = fc; sg.level = L;
        if (offSec > 0) sg.variant = "on " + String (roundToInt (onSec * 1000)) + " ms, off " + String (roundToInt (offSec * 1000)) + " ms";
    }
    // a slow level ramp (for probing): 1 kHz from -> to dB over sec
    void levelRamp (double from, double to, double sec, const String& kind)
    {
        const auto s0 = now(), len = smp (sec);
        for (int64 i = 0; i < len; ++i)
        {
            const double L = from + (to - from) * (double) i / (double) len;
            x.push_back ((float) (std::pow (10.0, L / 20) * std::sin (phase)));
            phase += 2 * kPi * 1000 / sr; if (phase > 2 * kPi) phase -= 2 * kPi;
        }
        auto& g = addSeg (kind, s0, len); g.freq = from; g.freq2 = to; g.level = from;
    }
    void pinkLevel (double L, double sec)
    {
        const auto s = now(), len = smp (sec), fade = smp (0.01);
        auto v = pink (len);
        for (int64 i = 0; i < len; ++i)
        {
            const double w = i < fade ? (double) i / (double) fade : i > len - fade ? (double) (len - i) / (double) fade : 1.0;
            x.push_back ((float) (w * v[(size_t) i] * std::pow (10.0, L / 20)));
        }
        auto& g = addSeg ("pink", s, len); g.level = L;
        g.aStart = s + smp (0.5); g.aLen = len - smp (0.6);
    }
    void bursts (double L, double onSec, double offSec, double sec)
    {
        const auto s = now(), len = smp (sec), on = smp (onSec), per = smp (onSec + offSec), fade = smp (0.002);
        auto v = pink (len);
        for (int64 i = 0; i < len; ++i)
        {
            const int64 p = i % per;
            const double w = p >= on ? 0 : p < fade ? (double) p / (double) fade : p > on - fade ? (double) (on - p) / (double) fade : 1.0;
            x.push_back ((float) (w * v[(size_t) i] * std::pow (10.0, L / 20)));
        }
        auto& g = addSeg ("bursts", s, len); g.level = L; g.freq = 1.0 / (onSec + offSec);
        g.variant = "on " + String (roundToInt (onSec * 1000)) + " ms, off " + String (roundToInt (offSec * 1000)) + " ms";
    }
    // kick-like hits: decaying 55 Hz sine plus a short click, peak level L
    void transients (double L, double everySec, double sec)
    {
        const auto s = now(), len = smp (sec), per = smp (everySec);
        std::vector<double> v ((size_t) len, 0.0);
        double pk = 0;
        for (int64 i = 0; i < len; ++i)
        {
            const double t = (double) (i % per) / sr;
            const double y = std::exp (-t / 0.12) * std::sin (2 * kPi * 55 * t * (1 + 1.5 * std::exp (-t / 0.02)))
                           + 0.6 * std::exp (-t / 0.002) * (rng.nextDouble() * 2 - 1);
            v[(size_t) i] = y; pk = std::max (pk, std::abs (y));
        }
        for (auto y : v) x.push_back ((float) (y / pk * std::pow (10.0, L / 20)));
        auto& g = addSeg ("transients", s, len); g.level = L; g.freq = 1.0 / everySec;
    }
    // single-sample clicks with long gaps: impulse response per channel (delay taps, reverb tails)
    void impulses (double L, int count, double gapSec)
    {
        for (int k = 0; k < count; ++k)
        {
            const auto s = now(), len = smp (gapSec);
            x.resize ((size_t) (s + len), 0.0f);
            x[(size_t) s + (size_t) smp (0.01)] = (float) std::pow (10.0, L / 20);
            auto& g = addSeg ("impulse", s, len); g.level = L;
        }
    }
    // single-sample clicks on top of a held sine (the tone keeps the unit at a working level)
    void clicksOverTone (double f, double toneDb, double clickDb, int count, double gapSec)
    {
        sineRun (f, -200, toneDb, smp (0.3), 0.005);
        for (int k = 0; k < count; ++k)
        {
            const auto s = now(); sineRun (f, toneDb, toneDb, smp (gapSec), 0.0);
            x[(size_t) s + (size_t) smp (0.01)] += (float) std::pow (10.0, clickDb / 20);
            auto& g = addSeg ("impulse_tone", s, smp (gapSec)); g.level = clickDb; g.freq = f; g.high = toneDb;
        }
        sineRun (f, toneDb, -200, smp (0.005), 0.005); phase = 0;
    }
    // same RMS, different peakiness: separates peak, true-peak and RMS detection
    void crestSet (double Lrms, double sec)
    {
        const int64 len = smp (sec), fade = smp (0.01);
        auto make = [&] (int kind)
        {
            std::vector<double> v ((size_t) len);
            if (kind == 0) for (int64 i = 0; i < len; ++i) v[(size_t) i] = std::sin (2 * kPi * 1000 * (double) i / sr);
            else if (kind == 1)   // band-limited square, 200 Hz
                for (int64 i = 0; i < len; ++i) { double y = 0; for (int h = 1; h * 200 < std::min (12000.0, sr * 0.45); h += 2) y += std::sin (2 * kPi * 200 * h * (double) i / sr) / h; v[(size_t) i] = y; }
            else
            {
                auto p = pink (len);
                for (int64 i = 0; i < len; ++i) v[(size_t) i] = kind == 3 ? std::clamp ((double) p[(size_t) i], -1.4, 1.4) : (double) p[(size_t) i];   // 3: clipped noise
            }
            double e = 0; for (auto y : v) e += y * y;
            const double g = std::pow (10.0, Lrms / 20) / std::sqrt (e / (double) len);
            for (auto& y : v) y *= g;
            return v;
        };
        static const char* names[] = { "sine", "square", "pink", "clipped_pink" };
        for (int k = 0; k < 4; ++k)
        {
            const auto v = make (k);
            const auto s0 = now();
            for (int64 i = 0; i < len; ++i) { const double w = i < fade ? (double) i / fade : i > len - fade ? (double) (len - i) / fade : 1.0; x.push_back ((float) (v[(size_t) i] * w)); }
            auto& g = addSeg ("crest", s0, len); g.level = Lrms; g.variant = names[k];
            g.aStart = s0 + smp (0.7); g.aLen = len - smp (0.8);
        }
        phase = 0;
    }
    void stem (const std::vector<float>& v, const String& name, const String& split)
    {
        const auto s = now();
        x.insert (x.end(), v.begin(), v.end());
        auto& g = addSeg ("stem", s, (int64) v.size()); g.file = name; g.stimSplit = split;
        g.level = db (std::sqrt (std::inner_product (v.begin(), v.end(), v.begin(), 0.0) / std::max<size_t> (1, v.size())));
    }
};

static std::vector<std::pair<String, std::vector<float>>> loadStems (const String& dir, double sr, double maxSec)
{
    std::vector<std::pair<String, std::vector<float>>> out;
    if (dir.isEmpty()) return out;
    AudioFormatManager afm; afm.registerBasicFormats();
    Array<File> files = File (dir).findChildFiles (File::findFiles, false, "*.wav;*.flac;*.aif;*.aiff");
    files.sort();
    for (auto& f : files)
    {
        std::unique_ptr<AudioFormatReader> r (afm.createReaderFor (f));
        if (r == nullptr) continue;
        const int64 n = std::min<int64> (r->lengthInSamples, (int64) (maxSec * r->sampleRate));
        AudioBuffer<float> b ((int) r->numChannels, (int) n);
        r->read (&b, 0, (int) n, 0, true, true);
        std::vector<float> mono ((size_t) n, 0.0f);
        for (int c = 0; c < b.getNumChannels(); ++c)
            for (int64 i = 0; i < n; ++i) mono[(size_t) i] += b.getSample (c, (int) i) / (float) b.getNumChannels();
        if (std::abs (r->sampleRate - sr) > 0.5)
        {
            const double ratio = r->sampleRate / sr;
            std::vector<float> rs ((size_t) ((double) n / ratio));
            LagrangeInterpolator li;
            li.process (ratio, mono.data(), rs.data(), (int) rs.size());
            mono = rs;
        }
        out.push_back ({ f.getFileName(), mono });
    }
    return out;
}

struct BatteryOpts
{
    bool longTails = false, withSat = false;
    std::vector<double> knees;   // from the adaptive probe: fine steps are added around these levels
};

static Stim makeBattery (int type, double sr, int seed, const std::vector<std::pair<String, std::vector<float>>>& stems, const BatteryOpts& opt = {})
{
    Stim s (sr, seed);
    const double tail = opt.longTails ? 12.0 : 4.0;
    s.silence (1.0, "silence");
    if (type == compression)
    {
        s.staircase (1000, -60, 0, 2, 0.5, "static_step");
        s.staircase (1000, 0, -60, 6, 0.5, "static_step_down");
        s.silence (1.0);
        for (double hi : { -24.0, -12.0, 0.0 }) { s.stepResponse (1000, -40, hi, 1.5, 1.5, tail); s.silence (0.5); }
        s.staircase (100, -48, 0, 4, 0.4, "static_step");
        s.silence (0.5);
        s.staircase (5000, -48, 0, 4, 0.4, "static_step");
        s.silence (0.5);
        s.bursts (-12, 0.05, 0.15, 3.0);
        s.silence (0.5);
        s.transients (-6, 0.5, 3.0);
        s.silence (0.5);
        for (double L : { -36.0, -24.0, -12.0 }) s.pinkLevel (L, 2.0);
        // release vs. how long the compression was held (program-dependent release): -40 -> -6 dBFS for 50 ms ... 5 s
        for (double hold : { 0.05, 0.2, 1.5, 5.0 }) { s.silence (0.5); s.stepResponse (1000, -40, -6, 1.5, hold, tail); }
        // release vs. size of the drop: -6 dBFS held 1.5 s, then down by 3 / 6 / 12 / 24 dB
        for (double drop : { 3.0, 6.0, 12.0, 24.0 }) { s.silence (0.5); s.stepResponse (1000, -6 - drop, -6, 1.0, 1.5, tail); }
        if (opt.longTails)   // slow ramps: opto compressors and levellers move over seconds
        { s.silence (0.5); s.levelRamp (-40, -6, 8.0, "level_ramp"); s.levelRamp (-6, -40, 8.0, "level_ramp_down"); }
        // detector type: same RMS, different crest factor
        s.silence (0.5); s.crestSet (-18, 2.0);
        // burst timing grid: on 10 / 50 / 200 ms x off 20 / 150 / 500 ms
        for (double on : { 0.01, 0.05, 0.2 }) for (double off : { 0.02, 0.15, 0.5 }) { s.silence (0.3); s.bursts (-12, on, off, 2.0); }
        if (opt.withSat)   // the plug-in's colour in the same run: harmonics by frequency and level, response by level, IMD
        {
            s.silence (0.5);
            for (double f : { 100.0, 300.0, 3000.0 }) for (double L : { -24.0, -12.0, -6.0, 0.0 }) s.tone (f, L, 0.4);
            for (double f : { 7000.0, 11000.0 }) if (f * 1.05 < sr / 2) s.tone (f, -6.0, 0.4, "tone_high");
            s.silence (0.3);
            for (double L : { -24.0, -6.0 }) { s.sweep (20, std::min (20000.0, sr * 0.45), L, 4.0); s.silence (0.3); }
            for (double L : { -12.0, -3.0 }) s.twoTone (60, 7000, 12, L, 1.0, "imd_smpte");
        }
    }
    else if (type == saturation)
    {
        // off-grid frequencies (not whole divisions of 44.1/48/96 kHz), so aliased harmonics land between the real ones and can be told apart
        for (double f : { 99.7, 301.3, 998.6, 2993.7, 6007.3, 10013.7 })   // 6 / 10 kHz: where the treble meets the curve (tone before vs after it)
            for (double L : { -36.0, -24.0, -18.0, -12.0, -6.0, -3.0, 0.0 }) if (f * 1.05 < sr / 2)
            {   // 1 s, measured over the last 0.5 s, so slow stages have settled
                s.tone (f, L, 1.0);
                auto& g = s.segs.back(); g.aStart = g.start + s.smp (0.495); g.aLen = s.smp (0.5);
            }
        for (double f : { 11027.1, 15031.7 }) if (f * 1.05 < sr / 2) s.tone (f, 0.0, 0.4, "tone_high");   // aliasing check (6 kHz tones cover 7 kHz)
        s.silence (0.3);
        // IMD grid: low tone x high tone x level (SMPTE-style 4:1)
        for (double lo : { 40.0, 60.0, 120.0 })
            for (double hi : { 3000.0, 7000.0, 12000.0 })
                for (double L : { -18.0, -9.0, -3.0 }) if (hi * 1.1 < sr / 2) s.twoTone (lo, hi, 12, L, 0.5, "imd_grid");
        s.silence (0.3);
        // harmonic-separating sweeps at six levels
        for (double L : { -36.0, -24.0, -18.0, -12.0, -6.0, 0.0 }) s.ess (20, std::min (20000.0, sr * 0.45), L, 5.0, 0.5);
        for (double L : { -30.0, -18.0, -6.0 }) s.pinkLevel (L, 2.0);
        s.transients (-6, 0.5, 2.0);
        s.silence (0.5);
        s.stepResponse (1000, -30, -6, 1.0, 1.5, 2.5);
        s.silence (0.3);
        for (double f : { 100.0, 1000.0 }) { s.harmStep (f, -30, -6, 1.0, 2.0, 2.0); s.silence (0.3); }
        // settled 1 kHz tones (2 s each, measured over the last second: catches stages slower than the 1 s tones) and slow level ramps (-60 -> 0 -> -60 dBFS at 4 dB/s)
        for (double L : { -24.0, -12.0, 0.0 })
        {
            s.tone (998.6, L, 2.0, "tone_long");
            auto& g = s.segs.back(); g.aStart = g.start + s.smp (0.995); g.aLen = s.smp (1.0);
        }
        s.silence (0.3);
        for (double f : { 100.0, 1000.0, 5000.0 }) { s.satRamp (f, -60, 0, 4); s.silence (0.3); }
        // transfer curve: slow sines at three levels; output vs input over the last 0.5 s, rising and falling halves apart (bias movement shows as a loop)
        for (double L : { -12.0, -6.0, 0.0 })
        {
            s.tone (40, L, 1.0, "transfer");
            auto& g = s.segs.back(); g.aStart = g.start + s.smp (0.5); g.aLen = s.smp (0.5);
        }
        s.silence (0.3);
        for (double L : { -24.0, -12.0, -6.0, 0.0 }) s.impulses (L, 2, 0.5);   // single-sample clicks: what impulse-based analyzers feed a nonlinear unit (0.14.0)
        for (double T : { -24.0, -12.0 }) s.clicksOverTone (100, T, -6, 3, 0.25);   // clicks riding a held tone: transient response at a working level (0.15.0)
        for (double f : { 100.0, 1000.0 }) s.harmStep (f, -24, -6, 0.3, 0.05, 0.3);  // short level bursts over a held tone
    }
    else if (type == target)
    {
        // smart / matching EQs: long noise in three colours (where they converge is the target), then a level check
        static const char* names[] = { "brown", "pink", "white" };
        for (int c = 0; c < 3; ++c) { s.noiseLevel (c, -18, 16.0, "target_noise", names[c]); s.silence (1.0); }
        for (double L : { -30.0, -6.0 }) { s.noiseLevel (1, L, 10.0, "target_noise", L < -18 ? "pink -30" : "pink -6"); s.silence (1.0); }
    }
    else if (type == deesser)
    {
        // must leave non-sibilant material alone
        for (double f : { 1000.0, 3000.0 }) for (double L : { -24.0, -12.0 }) s.tone (f, L, 0.8);
        s.sweep (20, std::min (20000.0, sr * 0.45), -18, 4.0); s.silence (0.3);
        // sibilance-like bands: steady, then bursts at three levels
        for (double fc : { 3000.0, 4500.0, 6000.0, 8000.0, 10000.0 })
        {
            if (fc * 1.3 > sr / 2) continue;
            s.bandNoise (fc, -18, 1.5, 0, 1.5, "sib_steady"); s.silence (0.3);
            for (double L : { -30.0, -18.0, -6.0 }) { s.bandNoise (fc, L, 0.12, 0.24, 2.0, "sib_burst"); s.silence (0.3); }
        }
        for (double L : { -24.0, -12.0 }) s.pinkLevel (L, 2.0);
        s.transients (-6, 0.5, 2.0);
    }
    else if (type == pitch)
    {
        // pitch correction (0.16.0; breathy notes and consonants 0.17.0). Capture it twice: scale Chromatic, then Major with the key at C.
        // Held notes include C#, F#, A#, D# (outside C major): in Major they show which way the tuner sends them.
        const double L = -18;
        for (int m : { 45, 48, 49, 52, 54, 58, 63, 69 })
            for (double d : { -40.0, -25.0, -10.0, 10.0, 25.0, 40.0 }) { s.note (m, d, 0.7, L, "pitch_hold"); s.silence (0.12); }
        s.silence (0.3);
        // legato: a C major run up and down, then jumps; every note detuned, no gaps
        {
            const int run[] = { 48, 50, 52, 53, 55, 57, 59, 60, 59, 57, 55, 53, 52, 50, 48, 53, 48, 55, 48, 60, 55, 48 };
            int i = 0;
            for (int m : run) { const double d = (i % 2 ? -20.0 : 20.0); s.note (m, d, 0.4, L, "pitch_step", i == 0 ? 0.01 : 0.0, i == 21 ? 0.01 : 0.0); ++i; }
            s.silence (0.3);
        }
        // glides through the note boundaries
        for (auto [from, to, sec] : { std::tuple<double, double, double> { 5700 - 100, 5700 + 100, 2.0 }, { 5700 + 100, 5700 - 100, 2.0 }, { 5700, 6000, 3.0 }, { 6000, 5700, 3.0 } })
        {
            const auto st = s.now(); s.voice (sec, L, [=] (double t) { return from + (to - from) * t / sec; });
            auto& g = s.addSeg ("pitch_glide", st, s.now() - st); g.freq = 440 * std::pow (2.0, (from / 100 - 69) / 12); g.freq2 = 440 * std::pow (2.0, (to / 100 - 69) / 12); g.level = L;
            g.variant = String (from / 100, 0) + " to " + String (to / 100, 2) + ", " + String (sec, 0) + " s";
            s.silence (0.15);
        }
        // vibrato on a slightly sharp A3
        for (double rate : { 4.5, 5.5, 6.5 }) for (double depth : { 15.0, 40.0, 80.0 })
        {
            const auto st = s.now(); s.voice (1.5, L, [=] (double t) { return 5710 + depth * std::sin (2 * kPi * rate * t); });
            auto& g = s.addSeg ("pitch_vibrato", st, s.now() - st); g.freq = 220; g.freq2 = rate; g.level = L; g.high = depth;
            g.variant = String (rate, 1) + " Hz +-" + String (depth, 0) + " c"; s.silence (0.12);
        }
        // scoops into a note: from -150 c, on pitch after 80 ms, then held slightly sharp
        for (int m : { 48, 52, 55, 60 })
        {
            const auto st = s.now(); s.voice (0.7, L, [m] (double t) { const double u = std::min (1.0, t / 0.08); return m * 100.0 + 10 - 160 * (1 - u * u * (3 - 2 * u)); });
            auto& g = s.addSeg ("pitch_scoop", st, s.now() - st); g.freq = 440 * std::pow (2.0, (m - 69) / 12.0); g.level = L; g.high = 10; g.variant = "-150 c to +10 c in 80 ms";
            s.silence (0.12);
        }
        // slow drift around a note
        {
            const auto st = s.now(); s.voice (4.0, L, [] (double t) { return 5700 + 30 * std::sin (2 * kPi * 0.5 * t); });
            auto& g = s.addSeg ("pitch_drift", st, s.now() - st); g.freq = 220; g.freq2 = 0.5; g.level = L; g.high = 30; g.variant = "+-30 c at 0.5 Hz";
        }
        s.silence (0.3);
        // 0.17.0 quality material. Breathy notes: voice plus breath noise, detuned +30 c (freq2 = breath dB re voice)
        for (auto [m, bdb] : { std::pair<int, double> { 57, -24.0 }, { 57, -14.0 }, { 52, -18.0 }, { 60, -18.0 } })
        {
            const auto st = s.now(); s.voice (1.0, L, [m] (double) { return m * 100.0 + 30; }, 0.03, 0.03, bdb);
            auto& g = s.addSeg ("pitch_breathy", st, s.now() - st); g.freq = 440 * std::pow (2.0, (m - 69) / 12.0); g.freq2 = bdb; g.level = L; g.high = 30;
            g.variant = "breath " + String (bdb, 0) + " dB"; s.silence (0.15);
        }
        // consonants: fricative or plosive straight into a note detuned +25 c, and a fricative between two legato notes
        // (freq2 = where the voiced part starts in the segment, s)
        for (auto [m, plo] : { std::pair<int, bool> { 55, false }, { 60, false }, { 55, true }, { 60, true } })
        {
            const auto st = s.now(); const double cs = plo ? 0.05 : 0.14;
            s.consonant (plo, cs, L - 4); s.voice (0.6, L, [m] (double) { return m * 100.0 + 25; }, 0.015, 0.03);
            auto& g = s.addSeg ("pitch_consonant", st, s.now() - st); g.freq = 440 * std::pow (2.0, (m - 69) / 12.0); g.freq2 = cs; g.level = L; g.high = 25;
            g.variant = String (plo ? "plosive" : "fricative") + " + note"; s.silence (0.15);
        }
        for (int m : { 52, 57 })
        {
            const auto st = s.now();
            s.voice (0.5, L, [m] (double) { return m * 100.0 - 20; }, 0.02, 0.02); s.consonant (false, 0.1, L - 4);
            s.voice (0.5, L, [m] (double) { return (m + 2) * 100.0 + 20; }, 0.02, 0.03);
            auto& g = s.addSeg ("pitch_consonant", st, s.now() - st); g.freq = 440 * std::pow (2.0, (m - 69) / 12.0); g.freq2 = 0.5; g.level = L; g.high = -20;
            g.variant = "note + fricative + note"; s.silence (0.15);
        }
        s.silence (0.5);
    }
    else if (type == stereo)
    {
        // stereo / modulation / space (width, chorus, flanger, delay, reverb): mono in, stereo out, full audio kept
        s.staircase (1000, -48, 0, 6, 0.4, "static_step");
        s.silence (0.5);
        s.impulses (-6, 3, 3.0);                                               // delay taps and reverb tails, per channel
        for (double L : { -24.0, -12.0 }) { s.sweep (20, std::min (20000.0, sr * 0.45), L, 4.0); s.silence (3.0); }
        for (double f : { 200.0, 1000.0, 5000.0 }) s.tone (f, -18, 6.0);       // long tones: modulation rate and depth
        s.silence (0.5);
        for (double L : { -24.0, -12.0 }) s.pinkLevel (L, 3.0);
        s.transients (-6, 0.5, 2.0);
        s.silence (2.0);
    }
    else
    {
        s.staircase (1000, -60, 0, 3, 0.4, "static_step");
        s.silence (0.5);
        for (double L : { -18.0, -6.0 }) s.tone (1000, L, 0.5);
        for (double L : { -24.0, -6.0 }) { s.sweep (20, std::min (20000.0, sr * 0.45), L, 4.0); s.silence (0.3); }
        for (double L : { -24.0, -12.0 }) s.pinkLevel (L, 2.0);
        s.stepResponse (1000, -40, -12, 1.5, 1.5, 3.0);
        s.silence (0.5);
        s.twoTone (60, 7000, 12, -12, 1.0, "imd_smpte");
        s.transients (-6, 0.5, 2.0);
    }
    // adaptive probe: fine steps (0.5 dB) up and down around each threshold it found, and a step across it
    for (double K : opt.knees)
    {
        s.silence (0.5);
        s.staircase (1000, std::max (-70.0, K - 4), std::min (0.0, K + 4), 0.5, 0.4, "static_step_fine");
        s.staircase (1000, std::min (0.0, K + 4), std::max (-70.0, K - 4), 0.5, 0.4, "static_step_fine_down");
        s.silence (0.5);
        s.stepResponse (1000, std::max (-70.0, K - 6), std::min (0.0, K + 3), 1.5, 1.5, tail);
    }
    // real material, split by file so the same audio never lands in two sets
    Random r (seed + 7);
    for (auto& [name, v] : stems)
    {
        const double u = r.nextDouble();
        s.silence (0.5);
        s.stem (v, name, u < 0.7 ? "train" : u < 0.85 ? "val" : "test");
    }
    s.silence (1.5, "tail");
    return s;
}

// replay another capture's test signal: its input audio and segment layout (so captures from any tool version compare)
static std::vector<float> loadMono (const File& f)
{
    AudioFormatManager afm; afm.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> rd (afm.createReaderFor (f));
    if (rd == nullptr) return {};
    AudioBuffer<float> b (1, (int) rd->lengthInSamples);
    rd->read (&b, 0, (int) rd->lengthInSamples, 0, true, false);
    return std::vector<float> (b.getReadPointer (0), b.getReadPointer (0) + b.getNumSamples());
}

static bool loadStimFrom (const File& dir, Stim& st, String& err)
{
    st.x = loadMono (dir.getChildFile ("input.flac"));
    if (st.x.empty()) { err = "no input.flac in " + dir.getFullPathName(); return false; }
    // undo the clip-safe FLAC scaling if it was applied (inputs are normally <= 0 dBFS, so this is rare)
    {
        StringArray tl; tl.addLines (dir.getChildFile ("takes.jsonl").loadFileAsString());
        for (auto& l : tl)
        {
            const auto t = JSON::parse (l);
            if (! t.isObject() || t["input"].toString() != "input.flac") continue;
            const float xu = (float) std::pow (10.0, -(double) t["input_gain_db"] / 20);   // void -> 0 dB
            if (xu != 1.0f) for (auto& v : st.x) v *= xu;
            break;
        }
    }
    StringArray lines; lines.addLines (dir.getChildFile ("segments.jsonl").loadFileAsString());
    String firstTake;
    for (auto& l : lines)
    {
        const auto v = JSON::parse (l);
        if (! v.isObject()) continue;
        if (firstTake.isEmpty()) firstTake = v["take"].toString();
        if (v["take"].toString() != firstTake) break;
        Seg g;
        g.id = v["segment"].toString(); g.kind = v["kind"].toString();
        g.start = (int64) v["start"]; g.len = (int64) v["length"];
        g.aStart = (int64) v["analysis_start"]; g.aLen = (int64) v["analysis_length"];
        g.freq = (double) v["freq_hz"]; g.freq2 = (double) v["freq2_hz"]; g.level = (double) v["level_db"];
        g.file = v["stem"].toString(); g.variant = v["variant"].toString();
        if (g.kind.startsWith ("pitch_")) g.high = (double) v["m"]["detune_cents"];
        g.stimSplit = v["stimulus_split"].toString().isEmpty() ? String ("train") : v["stimulus_split"].toString();
        if (g.kind == "sat_ramp") { g.high = (double) v["m"]["high_db"]; g.tUp = g.start + (int64) std::llround (st.sr * 0.3); g.tDown = g.tUp + (int64) std::llround (st.sr * (g.high - g.level) / 4); }
        else if (g.kind == "step_response" || g.kind == "harm_step")   // edges: found in the signal (first sample above / below the mid level)
        {
            g.high = (double) v["m"]["high_db"];
            const double thr = std::pow (10.0, (g.level + g.high) / 40);
            int64 i = g.start;
            while (i < g.start + g.len && std::abs (st.x[(size_t) i]) < thr) ++i;
            g.tUp = i;
            const int64 per = (int64) (st.sr / std::max (20.0, g.freq)) + 2;   // a quiet stretch longer than one cycle = the drop
            int64 quiet = 0;
            for (; i < g.start + g.len; ++i) { if (std::abs (st.x[(size_t) i]) < thr) { if (++quiet > per) break; } else quiet = 0; }
            g.tDown = i - quiet;
        }
        st.segs.push_back (g);
    }
    if (st.segs.empty()) { err = "no segments in " + dir.getFullPathName(); return false; }
    return true;
}

// programme-like signal for parameter sweeps: pink noise at changing levels (or the stems)
static Stim makeSweepStim (double sr, int seed, double sec, const std::vector<std::pair<String, std::vector<float>>>& stems)
{
    Stim s (sr, seed + 3);
    if (! stems.empty())
    {
        while ((double) s.now() < sec * sr)
            for (auto& [n, v] : stems) { s.x.insert (s.x.end(), v.begin(), v.end()); if ((double) s.now() >= sec * sr) break; }
        s.x.resize ((size_t) s.smp (sec));
    }
    else
    {
        auto v = s.pink (s.smp (sec));
        double L = -18, t = 0;
        const int64 fade = s.smp (0.02);
        double gPrev = std::pow (10.0, L / 20);
        int64 i = 0;
        while (i < (int64) v.size())
        {
            const double dur = 0.4 + s.rng.nextDouble() * 1.6;
            L = -36 + s.rng.nextDouble() * 30;
            const double g = std::pow (10.0, L / 20);
            const int64 n = std::min<int64> (s.smp (dur), (int64) v.size() - i);
            for (int64 k = 0; k < n; ++k)
            {
                const double gg = k < fade ? gPrev + (g - gPrev) * (double) k / (double) fade : g;
                v[(size_t) (i + k)] = (float) (v[(size_t) (i + k)] * gg);
            }
            i += n; gPrev = g; t += dur;
        }
        s.x = v;
    }
    s.addSeg ("program", 0, s.now());
    return s;
}

// ======================================================================= measurements
struct Spectrum
{
    std::vector<float> pow;   // power per bin
    double df = 1;
};

static Spectrum spectrumOf (const float* x, int64 n, double sr, bool window)
{
    int order = 1; while ((int64) 1 << order < n) ++order;
    order = std::min (order, 20);
    const int N = 1 << order;
    std::vector<float> buf ((size_t) N * 2, 0.0f);
    const int64 m = std::min<int64> (n, N);
    double wsum = 0;
    for (int64 i = 0; i < m; ++i)
    {
        double w = 1;
        if (window)   // 4-term Blackman-Harris
        {
            const double t = 2 * kPi * (double) i / (double) (m - 1);
            w = 0.35875 - 0.48829 * std::cos (t) + 0.14128 * std::cos (2 * t) - 0.01168 * std::cos (3 * t);
        }
        buf[(size_t) i] = (float) (x[i] * w); wsum += w;
    }
    dsp::FFT fft (order);
    fft.performFrequencyOnlyForwardTransform (buf.data());
    Spectrum s; s.df = sr / N; s.pow.resize ((size_t) N / 2 + 1);
    const double norm = 2.0 / wsum;
    for (int k = 0; k <= N / 2; ++k) { const double a = buf[(size_t) k] * norm; s.pow[(size_t) k] = (float) (a * a * 0.5); }
    return s;
}

static double bandPow (const Spectrum& s, double f, int halfBins)
{
    const int c = (int) std::llround (f / s.df);
    double p = 0;
    for (int k = std::max (0, c - halfBins); k <= std::min ((int) s.pow.size() - 1, c + halfBins); ++k) p += s.pow[(size_t) k];
    return p;
}

static const std::vector<double>& thirdOctaves()
{
    static std::vector<double> f = [] { std::vector<double> v; for (int i = -17; i <= 13; ++i) v.push_back (1000 * std::pow (2.0, i / 3.0)); return v; }();
    return f;
}

// output/input power ratio in 1/3-octave bands (dB); null where the input has no energy
static Array<var> bandRatio (const Spectrum& in, const Spectrum& out, double lo, double hi)
{
    Array<var> r;
    for (double fc : thirdOctaves())
    {
        if (fc < lo || fc > hi) { r.add (var()); continue; }
        const double f0 = fc * std::pow (2.0, -1.0 / 6), f1 = fc * std::pow (2.0, 1.0 / 6);
        double pi = 0, po = 0;
        for (int k = (int) std::ceil (f0 / in.df); k <= (int) std::floor (f1 / in.df) && k < (int) in.pow.size(); ++k) { pi += in.pow[(size_t) k]; po += out.pow[(size_t) k]; }
        r.add (pi > 1e-14 ? num (pdb (po / pi), 2) : var());
    }
    return r;
}

static Array<var> cycleSnapshot (const float* v, int64 n, int64 startIndex, double f, double sr, int bins = 64)
{
    std::vector<double> acc ((size_t) bins, 0.0); std::vector<int> cnt ((size_t) bins, 0);
    for (int64 i = 0; i < n; ++i)
    {
        double ph = std::fmod ((double) (startIndex + i) * f / sr, 1.0);
        const int b = std::min (bins - 1, (int) (ph * bins));
        acc[(size_t) b] += v[i]; ++cnt[(size_t) b];
    }
    Array<var> a; for (int b = 0; b < bins; ++b) a.add (cnt[(size_t) b] ? num (acc[(size_t) b] / cnt[(size_t) b], 6) : var());
    return a;
}

static Array<var> bandLevels (const Spectrum& s, double sr)
{
    std::vector<double> lv;
    for (double fc : thirdOctaves())
    {
        const double f0 = fc * std::pow (2.0, -1.0 / 6), f1 = fc * std::pow (2.0, 1.0 / 6);
        double p = 0;
        for (int k = (int) std::ceil (f0 / s.df); k <= (int) std::floor (f1 / s.df) && k < (int) s.pow.size(); ++k) p += s.pow[(size_t) k];
        lv.push_back (fc < sr * 0.45 && p > 0 ? pdb (p) : NAN);
    }
    double m = 0; int c = 0;
    for (size_t i = 0; i < lv.size(); ++i) if (thirdOctaves()[i] >= 100 && thirdOctaves()[i] <= 10000 && std::isfinite (lv[i])) { m += lv[i]; ++c; }
    m = c ? m / c : 0;
    Array<var> a; for (auto v : lv) a.add (std::isfinite (v) ? num (v - m, 2) : var());
    return a;
}

static void harmonics (DynamicObject& o, const float* y, int64 n, double f, double sr)
{
    const auto s = spectrumOf (y, std::min<int64> (n, 16384), sr, true);
    const double p1 = bandPow (s, f, 4);
    if (p1 < 1e-16) return;
    Array<var> h;
    double pe = 0, po = 0, ph = p1;
    for (int k = 2; k <= 10; ++k)
    {
        if (k * f > sr / 2 - 4 * s.df) { h.add (var()); continue; }
        const double pk = bandPow (s, k * f, 4);
        h.add (num (pdb (pk / p1), 1));
        (k % 2 == 0 ? pe : po) += pk; ph += pk;
    }
    double total = 0;
    for (size_t k = (size_t) std::ceil (15 / s.df); k < s.pow.size(); ++k) total += s.pow[k];
    o.setProperty ("h2_h10_db", h);
    o.setProperty ("thd_pct", num (100 * std::sqrt ((pe + po) / p1), 4));
    o.setProperty ("even_odd_db", pe > 0 && po > 0 ? num (pdb (pe / po), 1) : var());
    o.setProperty ("nonharmonic_db", num (pdb (std::max (0.0, total - ph) / p1), 1));   // aliasing + noise, relative to the fundamental
    // every harmonic up to Nyquist (h2 first), and the strongest non-harmonic peaks (aliasing, hum, modulation)
    Array<var> all; std::vector<char> mask (s.pow.size(), 0);
    for (int k = 1; k * f < sr / 2 - 4 * s.df && k <= 200; ++k)
    {
        const int c = (int) std::llround (k * f / s.df);
        for (int j = std::max (0, c - 12); j <= std::min ((int) s.pow.size() - 1, c + 12); ++j) mask[(size_t) j] = 1;
        if (k >= 2) all.add (num (pdb (bandPow (s, k * f, 4) / p1), 1));
    }
    o.setProperty ("harmonics_db", all);
    std::vector<std::pair<double, int>> pk;
    for (size_t j = (size_t) std::ceil (15 / s.df) + 1; j + 1 < s.pow.size(); ++j)
        if (! mask[j] && s.pow[j] > s.pow[j - 1] && s.pow[j] >= s.pow[j + 1]) pk.push_back ({ (double) s.pow[j - 1] + s.pow[j] + s.pow[j + 1], (int) j });
    std::sort (pk.begin(), pk.end(), [] (auto& a, auto& b) { return a.first > b.first; });
    Array<var> sp;
    for (size_t i = 0; i < std::min<size_t> (8, pk.size()); ++i) { Array<var> e; e.add (num (pk[i].second * s.df, 1)); e.add (num (pdb (pk[i].first / p1), 1)); sp.add (e); }
    o.setProperty ("spurs_hz_db", sp);
    if (! pk.empty()) o.setProperty ("worst_spur_db", num (pdb (pk[0].first / p1), 1));
    std::vector<float> fl; for (size_t j = (size_t) std::ceil (15 / s.df); j < s.pow.size(); ++j) if (! mask[j]) fl.push_back (s.pow[j]);
    if (! fl.empty()) { std::nth_element (fl.begin(), fl.begin() + (long) fl.size() / 2, fl.end()); o.setProperty ("floor_db", num (pdb (fl[fl.size() / 2] / p1), 1)); }   // median bin between harmonics
}

// 1 ms gain envelope: output minus input level over 2 ms windows (NaN where the input is silent)
static std::vector<float> gainEnvelope (const std::vector<float>& in, const std::vector<float>& out, double sr)
{
    const int hop = std::max (1, (int) std::llround (sr * 0.001)), win = 2 * hop;
    std::vector<float> g;
    for (size_t i = 0; i + (size_t) win <= in.size(); i += (size_t) hop)
    {
        double ei = 0, eo = 0;
        for (int k = 0; k < win; ++k) { ei += (double) in[i + (size_t) k] * in[i + (size_t) k]; eo += (double) out[i + (size_t) k] * out[i + (size_t) k]; }
        g.push_back (ei / win < 1e-9 ? std::numeric_limits<float>::quiet_NaN() : (float) pdb (eo / std::max (ei, 1e-30)));
    }
    return g;
}

static double meanOver (const std::vector<float>& g, int64 a, int64 b)
{
    double s = 0; int n = 0;
    for (int64 i = std::max<int64> (0, a); i < std::min<int64> ((int64) g.size(), b); ++i) if (std::isfinite (g[(size_t) i])) { s += g[(size_t) i]; ++n; }
    return n ? s / n : std::numeric_limits<double>::quiet_NaN();
}

// time for the gain to move 10 % and 90 % of the way from 'from' to 'to', starting at index t0 (1 ms steps)
static void edgeTimes (DynamicObject& o, const String& name, const std::vector<float>& g, int64 t0, int64 t1, double from, double to)
{
    const double d = to - from;
    if (! std::isfinite (d) || std::abs (d) < 0.5) { o.setProperty (name + "_ms", var()); o.setProperty (name + "_note", "gain changed by less than 0.5 dB"); return; }
    int64 i10 = -1, i90 = -1;
    double over = 0;
    for (int64 i = t0; i < std::min<int64> (t1, (int64) g.size()); ++i)
    {
        if (! std::isfinite (g[(size_t) i])) continue;
        const double fr = (g[(size_t) i] - from) / d;
        if (i10 < 0 && fr >= 0.1) i10 = i;
        if (i90 < 0 && fr >= 0.9) i90 = i;
        over = std::max (over, (fr - 1) * std::abs (d));
    }
    o.setProperty (name + "_ms", i90 >= 0 ? num ((double) (i90 - t0), 0) : var());
    if (i90 >= 0 && i90 - t0 <= 1) o.setProperty (name + "_note", "at or below the 1 ms envelope resolution");
    o.setProperty (name + "_10_90_ms", i10 >= 0 && i90 >= 0 ? num ((double) (i90 - i10), 0) : var());
    o.setProperty (name + "_overshoot_db", num (over, 2));
}

struct KWeight   // ITU-R BS.1770 K-weighting
{
    double b[2][3] {}, a[2][3] {}, z[2][2] {};
    explicit KWeight (double fs)
    {
        double K = std::tan (kPi * 1681.974450955533 / fs), Q = 0.7071752369554196;
        const double Vh = std::pow (10.0, 3.999843853973347 / 20), Vb = std::pow (Vh, 0.4996667741545416), a0 = 1 + K / Q + K * K;
        b[0][0] = (Vh + Vb * K / Q + K * K) / a0; b[0][1] = 2 * (K * K - Vh) / a0; b[0][2] = (Vh - Vb * K / Q + K * K) / a0;
        a[0][1] = 2 * (K * K - 1) / a0; a[0][2] = (1 - K / Q + K * K) / a0;
        K = std::tan (kPi * 38.13547087602444 / fs); Q = 0.5003270373238773;
        const double d = 1 + K / Q + K * K;
        b[1][0] = 1; b[1][1] = -2; b[1][2] = 1; a[1][1] = 2 * (K * K - 1) / d; a[1][2] = (1 - K / Q + K * K) / d;
    }
    double operator() (double x)
    {
        for (int s = 0; s < 2; ++s)
        {
            const double y = b[s][0] * x + z[s][0];
            z[s][0] = b[s][1] * x - a[s][1] * y + z[s][1];
            z[s][1] = b[s][2] * x - a[s][2] * y;
            x = y;
        }
        return x;
    }
};

// integrated loudness with the absolute -70 LUFS gate (400 ms blocks, 75 % overlap)
static double lufs (const std::vector<float>& x, double sr)
{
    KWeight k (sr);
    std::vector<double> y (x.size());
    for (size_t i = 0; i < x.size(); ++i) y[i] = k (x[i]);
    const size_t blk = (size_t) (0.4 * sr), hop = blk / 4;
    double s = 0; int n = 0;
    for (size_t i = 0; i + blk <= y.size(); i += hop)
    {
        double e = 0; for (size_t j = i; j < i + blk; ++j) e += y[j] * y[j];
        e /= (double) blk;
        if (-0.691 + pdb (e) > -70) { s += e; ++n; }
    }
    return n ? -0.691 + pdb (s / n) : std::numeric_limits<double>::quiet_NaN();
}

// stereo numbers for a segment (mono in, stereo out). M = (L+R)/2, S = (L-R)/2.
//   mid_db / side_db: level against the input; lr_corr: L-R correlation (1 = mono, 0 = fully wide, <0 = out of phase)
//   side_delay_ms / side_match: lag (0..60 ms) where S best matches the input, and how well (1 = a clean delayed copy)
//   impulse: per channel peak time, first echo after the direct sound, decay (T20 x 3, ms)
//   tone: per channel delay modulation (depth ms, rate Hz) and amplitude modulation (dB) - chorus / flanger
static var measureStereo (const Seg& sg, const std::vector<float>& in, const std::vector<float>& L, const std::vector<float>& R, double sr)
{
    auto* o = new DynamicObject();
    const int64 a = sg.aStart, n = std::min<int64> (sg.aLen, (int64) L.size() - a);
    if (n <= 16) return var (o);
    double ex = 0, em = 0, es = 0, ell = 0, err = 0, elr = 0;
    for (int64 i = a; i < a + n; ++i)
    {
        const double m = 0.5 * (L[(size_t) i] + R[(size_t) i]), s = 0.5 * (L[(size_t) i] - R[(size_t) i]);
        ex += (double) in[(size_t) i] * in[(size_t) i]; em += m * m; es += s * s;
        ell += (double) L[(size_t) i] * L[(size_t) i]; err += (double) R[(size_t) i] * R[(size_t) i]; elr += (double) L[(size_t) i] * R[(size_t) i];
    }
    o->setProperty ("mid_db", num (pdb (em / std::max (ex, 1e-30)), 2));
    o->setProperty ("side_db", num (pdb (es / std::max (ex, 1e-30)), 2));
    o->setProperty ("lr_corr", num (elr / std::sqrt (std::max (ell * err, 1e-30)), 3));
    const auto& k = sg.kind;
    if (k == "pink" || k == "stem" || k == "transients")   // S against the delayed input
    {
        const int64 maxLag = (int64) (0.06 * sr), m = std::min<int64> (n, (int64) sr);
        double best = 0, exx = 0; int64 bl = 0;
        for (int64 i = a; i < a + m; ++i) exx += (double) in[(size_t) i] * in[(size_t) i];
        for (int64 lag = 0; lag <= maxLag; ++lag)
        {
            double c = 0, e2 = 0;
            for (int64 i = a + lag; i < a + m; ++i) { const double s = 0.5 * (L[(size_t) i] - R[(size_t) i]); c += s * in[(size_t) (i - lag)]; e2 += s * s; }
            const double r = c / std::sqrt (std::max (exx * e2, 1e-30));
            if (std::abs (r) > std::abs (best)) { best = r; bl = lag; }
        }
        o->setProperty ("side_delay_ms", num (1000.0 * (double) bl / sr, 3));
        o->setProperty ("side_match", num (best, 3));
    }
    if (k == "impulse_tone") o->setProperty ("tone_db", sg.high);
    if (k == "impulse")
    {
        for (int c = 0; c < 2; ++c)
        {
            const auto& y = c == 0 ? L : R;
            const int64 b = sg.start, len = std::min<int64> (sg.len, (int64) y.size() - b);
            int64 pk = 0; double pv = 0;
            for (int64 i = 0; i < len; ++i) if (std::abs (y[(size_t) (b + i)]) > pv) { pv = std::abs (y[(size_t) (b + i)]); pk = i; }
            const int64 click = (int64) std::llround (0.01 * sr), gap = (int64) (0.001 * sr);
            int64 echo = -1;   // first sample >= -20 dB of the peak, more than 1 ms away from the strongest one
            for (int64 i = click; i < len; ++i) if (std::abs (y[(size_t) (b + i)]) > 0.1 * pv && std::abs (i - pk) > gap && i > click + gap) { echo = i; break; }
            std::vector<double> sch ((size_t) len + 1, 0.0);   // Schroeder backward integral
            for (int64 i = len - 1; i >= 0; --i) sch[(size_t) i] = sch[(size_t) i + 1] + (double) y[(size_t) (b + i)] * y[(size_t) (b + i)];
            int64 t5 = -1, t25 = -1;
            for (int64 i = click; i < len; ++i)
            {
                const double d = pdb (sch[(size_t) i] / std::max (sch[(size_t) click], 1e-30));
                if (t5 < 0 && d <= -5) t5 = i;
                if (t25 < 0 && d <= -25) { t25 = i; break; }
            }
            const String ch = c == 0 ? "L_" : "R_";
            o->setProperty (ch + "peak_ms", num (1000.0 * (double) (pk - click) / sr, 3));
            if (echo >= 0) o->setProperty (ch + "first_echo_ms", num (1000.0 * (double) (echo - click) / sr, 3));
            if (t5 >= 0 && t25 > t5) o->setProperty (ch + "decay_ms", num (3000.0 * (double) (t25 - t5) / sr, 1));
        }
    }
    if ((k == "tone" || k == "tone_high") && sg.freq > 0)   // block demodulation: phase -> delay over time
    {
        const int64 blk = std::max<int64> (8, (int64) std::llround (sr * 0.005)), nb = n / blk;
        const double w = 2 * kPi * sg.freq / sr;
        for (int c = 0; c < 2 && nb > 8; ++c)
        {
            const auto& y = c == 0 ? L : R;
            std::vector<double> dl ((size_t) nb), am ((size_t) nb);
            double prev = 0, unw = 0;
            for (int64 j = 0; j < nb; ++j)
            {
                double re = 0, im = 0, rx = 0, ix = 0;
                for (int64 i = a + j * blk; i < a + (j + 1) * blk; ++i)
                {
                    const double ph = w * (double) i;
                    re += y[(size_t) i] * std::cos (ph); im -= y[(size_t) i] * std::sin (ph);
                    rx += in[(size_t) i] * std::cos (ph); ix -= in[(size_t) i] * std::sin (ph);
                }
                const double p = std::atan2 (im, re) - std::atan2 (ix, rx);
                if (j > 0) { double d = p - prev; while (d > kPi) d -= 2 * kPi; while (d < -kPi) d += 2 * kPi; unw += d; } else unw = p;
                prev = p;
                dl[(size_t) j] = -unw / w / sr * 1000.0;   // ms
                am[(size_t) j] = db (std::hypot (re, im) / std::max (std::hypot (rx, ix), 1e-30));
            }
            double mean = 0; for (auto v : dl) mean += v; mean /= (double) nb;
            double mx = -1e9, mn = 1e9, amx = -1e9, amn = 1e9; int zc = 0;
            for (int64 j = 0; j < nb; ++j)
            {
                mx = std::max (mx, dl[(size_t) j]); mn = std::min (mn, dl[(size_t) j]); amx = std::max (amx, am[(size_t) j]); amn = std::min (amn, am[(size_t) j]);
                if (j > 0 && (dl[(size_t) j - 1] - mean) * (dl[(size_t) j] - mean) < 0) ++zc;
            }
            const String ch = c == 0 ? "L_" : "R_";
            o->setProperty (ch + "mod_depth_ms", num (0.5 * (mx - mn), 4));
            o->setProperty (ch + "mod_rate_hz", num (0.5 * zc / ((double) n / sr), 3));
            o->setProperty (ch + "amp_mod_db", num (amx - amn, 2));
        }
    }
    return var (o);
}

// pitch at sample c (YIN on a 4x decimated copy, then refined at the full rate); 0 = no clear pitch
static double pitchAt (const std::vector<float>& v, int64 c, double sr, double fLo, double fHi)
{
    const int D = 4, W = (int) (sr * 0.03 / D), tMin = std::max (2, (int) (sr / D / fHi)), tMax = (int) std::ceil (sr / D / fLo) + 1;
    const int64 a = c - (int64) (W + tMax) * D / 2;
    if (a < 0 || a + (int64) (W + tMax + 2) * D >= (int64) v.size()) return 0;
    std::vector<double> d ((size_t) W + tMax + 2);
    for (int i = 0; i < W + tMax + 2; ++i) { double s = 0; for (int k = 0; k < D; ++k) s += v[(size_t) (a + i * D + k)]; d[(size_t) i] = s / D; }
    std::vector<double> e ((size_t) tMax + 2, 0.0); double cum = 0; int best = -1;
    for (int tau = 1; tau <= tMax + 1; ++tau)
    {
        double s = 0; for (int j = 0; j < W; ++j) { const double q = d[(size_t) j] - d[(size_t) (j + tau)]; s += q * q; }
        cum += s; e[(size_t) tau] = s * tau / std::max (cum, 1e-20);
    }
    for (int tau = tMin; tau < tMax; ++tau) if (e[(size_t) tau] < 0.2 && e[(size_t) tau] <= e[(size_t) tau - 1] && e[(size_t) tau] <= e[(size_t) tau + 1]) { best = tau; break; }
    if (best < 0) return 0;
    // refine at the full rate: squared difference around D x best, parabola through the minimum
    const int Wf = W * D, t0 = best * D;
    auto sq = [&] (int tau) { double s = 0; for (int j = 0; j < Wf; ++j) { const double q = v[(size_t) (a + j)] - v[(size_t) (a + j + tau)]; s += q * q; } return s; };
    int bt = t0; double bv = 1e300;
    for (int tau = t0 - D; tau <= t0 + D; ++tau) if (tau > 1 && a + Wf + tau < (int64) v.size()) { const double s = sq (tau); if (s < bv) { bv = s; bt = tau; } }
    const double l = sq (bt - 1), r = sq (bt + 1), den = l - 2 * bv + r;
    const double tau = bt + (den > 0 ? 0.5 * (l - r) / den : 0.0);
    return sr / tau;
}

static var measureSeg (const Seg& sg, const std::vector<float>& in, const std::vector<float>& out, const std::vector<float>& genv, double sr)
{
    auto* o = new DynamicObject();
    const float* xi = in.data() + sg.aStart;
    const float* yo = out.data() + sg.aStart;
    const int64 n = sg.aLen;
    double ei = 0, eo = 0, pi = 0, po = 0, dc = 0;
    for (int64 i = 0; i < n; ++i)
    {
        ei += (double) xi[i] * xi[i]; eo += (double) yo[i] * yo[i];
        pi = std::max (pi, (double) std::abs (xi[i])); po = std::max (po, (double) std::abs (yo[i])); dc += yo[i];
    }
    const double ri = std::sqrt (ei / std::max<int64> (1, n)), ro = std::sqrt (eo / std::max<int64> (1, n));
    o->setProperty ("in_rms_db", num (db (ri), 2));
    o->setProperty ("out_rms_db", num (db (ro), 2));
    o->setProperty ("out_peak_db", num (db (po), 2));
    if (ri > 1e-7)
    {
        o->setProperty ("gain_db", num (db (ro / ri), 2));
        o->setProperty ("in_crest_db", num (db (pi / ri), 2));
        o->setProperty ("out_crest_db", num (db (po / std::max (ro, 1e-12)), 2));
    }
    o->setProperty ("out_dc", num (dc / std::max<int64> (1, n), 6));

    const auto& k = sg.kind;
    if (k.startsWith ("pitch_"))
    {
        // pitch every 10 ms, input and output, in cents re A4 = 440 Hz (null: no clear pitch); output is searched
        // around the input's note so octave errors don't count
        const double f0 = sg.freq2 > 0 && k == "pitch_glide" ? std::sqrt (sg.freq * sg.freq2) : sg.freq;
        Array<var> ic, oc; const int64 hop = (int64) std::llround (0.01 * sr);
        double sum = 0; int cnt = 0;
        for (int64 c = sg.start; c < sg.start + sg.len; c += hop)
        {
            const double fi = pitchAt (in, c, sr, f0 * 0.6, f0 * 1.7), fo = pitchAt (out, c, sr, f0 * 0.6, f0 * 1.7);
            const double ci = fi > 0 ? 1200 * std::log2 (fi / 440) : NAN, co = fo > 0 ? 1200 * std::log2 (fo / 440) : NAN;
            ic.add (num (ci, 1)); oc.add (num (co, 1));
            if (c > sg.start + sg.len * 6 / 10 && std::isfinite (co)) { sum += co; ++cnt; }   // settled: last 40 %
        }
        o->setProperty ("pitch_hop_ms", 10); o->setProperty ("in_cents", ic); o->setProperty ("out_cents", oc);
        o->setProperty ("detune_cents", num (sg.high, 1));
        if (cnt > 0)
        {
            const double nominal = 1200 * std::log2 (sg.freq / 440);
            o->setProperty ("out_settled_cents", num (sum / cnt - nominal, 1));   // re the in-tune note (holds, steps, scoops)
        }
    }
    if (k == "transfer" && n > 8)
    {   // 64 input bins over +-peak; mean output per bin while the input rises and while it falls.
        // The input is re-phased to the output's fundamental first, so linear filtering (phase shift at the test
        // frequency) doesn't draw a loop: what is left between the rising and falling halves is bias or memory.
        double re = 0, im = 0, rx = 0, ix = 0;
        for (int64 i = 0; i < n; ++i) { const double a = 2 * kPi * sg.freq * (double) (sg.aStart + i) / sr; re += yo[i] * std::cos (a); im += yo[i] * std::sin (a); rx += xi[i] * std::cos (a); ix += xi[i] * std::sin (a); }
        const double dph = std::atan2 (im, re) - std::atan2 (ix, rx), ax = std::hypot (rx, ix) * 2 / (double) n;
        std::vector<float> xr ((size_t) n);
        for (int64 i = 0; i < n; ++i) { const double a = 2 * kPi * sg.freq * (double) (sg.aStart + i) / sr; xr[(size_t) i] = (float) (ax * (std::cos (dph) * (rx * std::cos (a) + ix * std::sin (a)) - std::sin (dph) * (ix * std::cos (a) - rx * std::sin (a))) / std::max (1e-30, std::hypot (rx, ix))); }
        o->setProperty ("transfer_phase_deg", num (std::remainder (dph, 2 * kPi) * 180 / kPi, 2));
        xi = xr.data();
        double pk = 1e-12; for (int64 i = 0; i < n; ++i) pk = std::max (pk, (double) std::abs (xi[i]));
        constexpr int B = 64; std::array<double, B> su {}, sd {}; std::array<int, B> nu {}, nd {};
        for (int64 i = 1; i < n; ++i)
        {
            const int b = std::clamp ((int) ((xi[i] / pk * 0.5 + 0.5) * B), 0, B - 1);
            if (xi[i] >= xi[i - 1]) { su[(size_t) b] += yo[i]; ++nu[(size_t) b]; } else { sd[(size_t) b] += yo[i]; ++nd[(size_t) b]; }
        }
        Array<var> ai, au, ad;
        for (int b = 0; b < B; ++b)
        {
            ai.add (num (pk * ((b + 0.5) / B * 2 - 1), 5));
            au.add (nu[(size_t) b] ? num (su[(size_t) b] / nu[(size_t) b], 5) : var());
            ad.add (nd[(size_t) b] ? num (sd[(size_t) b] / nd[(size_t) b], 5) : var());
        }
        o->setProperty ("transfer_in", ai); o->setProperty ("transfer_up", au); o->setProperty ("transfer_down", ad);
        xi = in.data() + sg.aStart;   // back to the real input (xr ends with this block)
    }
    if (k.startsWith ("static_step") || k.startsWith ("tone"))
    {
        o->setProperty ("out_level_db", num (sg.level + db (ro / std::max (ri, 1e-12)), 2));   // output level of an input at 'level' dBFS peak
        harmonics (*o, yo, n, sg.freq, sr);
        if (sg.freq > 0 && 3 * sg.freq < sr / 2)   // phase of H2 / H3 relative to the fundamental (deg; k * phase(H1) removed)
        {
            auto ph = [&] (double f) { double re = 0, im = 0; for (int64 i = 0; i < n; ++i) { const double w = 0.5 - 0.5 * std::cos (2 * kPi * (double) i / (double) n), a = 2 * kPi * f * (double) (sg.aStart + i) / sr; re += w * yo[i] * std::cos (a); im -= w * yo[i] * std::sin (a); } return std::atan2 (im, re); };
            const double p1 = ph (sg.freq);
            auto rel = [&] (int k) { double d = ph (k * sg.freq) - k * p1; while (d > kPi) d -= 2 * kPi; while (d < -kPi) d += 2 * kPi; return num (d * 180 / kPi, 1); };
            Array<var> pp; pp.add (rel (2)); pp.add (rel (3)); o->setProperty ("h2_h3_phase_deg", pp);
            Array<var> hp; for (int k = 2; k <= 5; ++k) hp.add (k * sg.freq < sr / 2 ? rel (k) : var()); o->setProperty ("harmonic_phase_deg", hp);   // H2..H5
        }
        // waveshape snapshot: hundreds of cycles averaged into one (64 points, same phase reference for in and out)
        if (sg.freq > 0 && sg.freq < sr / 4)
        {
            o->setProperty ("cycle_in", cycleSnapshot (xi, n, sg.aStart, sg.freq, sr));
            o->setProperty ("cycle_out", cycleSnapshot (yo, n, sg.aStart, sg.freq, sr));
        }
    }
    else if (k == "sat_ramp")
    {   // 50 ms blocks over the ramp (up then down): input level, gain, H2 / H3 level and phase re the fundamental
        const int64 blk = (int64) std::llround (sr * 0.05), r0 = sg.tUp - sg.aStart, nb = (2 * (sg.tDown - sg.tUp)) / blk;
        Array<var> lv, gn, h2, h3, p2, p3;
        auto dft = [&] (const float* v, int64 a, double f, double& re, double& im) { re = im = 0; for (int64 i = a; i < a + blk; ++i) { const double w = 0.5 - 0.5 * std::cos (2 * kPi * (double) (i - a) / (double) blk), ph = 2 * kPi * f * (double) (sg.aStart + i) / sr; re += w * v[i] * std::cos (ph); im -= w * v[i] * std::sin (ph); } };
        for (int64 j = 0; j < nb; ++j)
        {
            const int64 a = r0 + j * blk; if (a + blk > n) break;
            double xr, xi2, r1, i1, r2, i2, r3, i3;
            dft (xi, a, sg.freq, xr, xi2); dft (yo, a, sg.freq, r1, i1);
            const double m0 = std::hypot (xr, xi2), m1 = std::hypot (r1, i1);
            lv.add (num (db (m0 * 4 / (double) blk), 2)); gn.add (num (db (m1 / std::max (m0, 1e-30)), 2));
            const double p1 = std::atan2 (i1, r1);
            auto rel = [&] (double re, double im, int kk) { double d = std::atan2 (im, re) - kk * p1; while (d > kPi) d -= 2 * kPi; while (d < -kPi) d += 2 * kPi; return num (d * 180 / kPi, 1); };
            if (2 * sg.freq < sr / 2) { dft (yo, a, 2 * sg.freq, r2, i2); h2.add (num (db (std::hypot (r2, i2) / std::max (m1, 1e-30)), 1)); p2.add (rel (r2, i2, 2)); }
            if (3 * sg.freq < sr / 2) { dft (yo, a, 3 * sg.freq, r3, i3); h3.add (num (db (std::hypot (r3, i3) / std::max (m1, 1e-30)), 1)); p3.add (rel (r3, i3, 3)); }
        }
        o->setProperty ("block_ms", 50); o->setProperty ("level_track_db", lv); o->setProperty ("gain_track_db", gn);
        o->setProperty ("h2_track_db", h2); o->setProperty ("h3_track_db", h3); o->setProperty ("h2_phase_deg", p2); o->setProperty ("h3_phase_deg", p3);
        o->setProperty ("high_db", sg.high); o->setProperty ("rate_db_per_s", 4);
    }
    else if (k == "harm_step")
    {   // fundamental gain and H2 / H3 (dB re fundamental) in 20 ms blocks over the whole segment; edges in ms from the start
        const int64 blk = (int64) std::llround (sr * 0.02), nb = n / blk;
        Array<var> g1, h2, h3;
        auto bin = [&] (const float* v, int64 a, double f) { double re = 0, im = 0; for (int64 i = a; i < a + blk; ++i) { const double ph = 2 * kPi * f * (double) i / sr; re += v[i] * std::cos (ph); im -= v[i] * std::sin (ph); } return std::hypot (re, im); };
        for (int64 j = 0; j < nb; ++j)
        {
            const double f1 = bin (yo, j * blk, sg.freq), fi = bin (xi, j * blk, sg.freq);
            g1.add (num (db (f1 / std::max (fi, 1e-30)), 2));
            h2.add (2 * sg.freq < sr / 2 ? num (db (bin (yo, j * blk, 2 * sg.freq) / std::max (f1, 1e-30)), 1) : var());
            h3.add (3 * sg.freq < sr / 2 ? num (db (bin (yo, j * blk, 3 * sg.freq) / std::max (f1, 1e-30)), 1) : var());
        }
        o->setProperty ("block_ms", 20); o->setProperty ("gain_track_db", g1); o->setProperty ("h2_track_db", h2); o->setProperty ("h3_track_db", h3);
        o->setProperty ("up_ms", num ((double) (sg.tUp - sg.start) * 1000.0 / sr, 1)); o->setProperty ("down_ms", num ((double) (sg.tDown - sg.start) * 1000.0 / sr, 1));
        o->setProperty ("high_db", sg.high);
    }
    else if (k == "step_response")
    {
        const double ms = sr / 1000;
        const int64 up = (int64) ((double) sg.tUp / ms), dn = (int64) ((double) sg.tDown / ms), end = (int64) ((double) (sg.start + sg.len) / ms);
        const double gLow = meanOver (genv, up - 300, up - 20), gHigh = meanOver (genv, dn - 300, dn - 20);
        const double gEnd = meanOver (genv, end - 300, end - 20), gPrev = meanOver (genv, end - 600, end - 300);
        o->setProperty ("gain_low_db", num (gLow, 2));
        o->setProperty ("gain_high_db", num (gHigh, 2));
        o->setProperty ("gain_after_db", num (gEnd, 2));
        edgeTimes (*o, "attack", genv, up, dn, gLow, gHigh);
        edgeTimes (*o, "release", genv, dn, end, gHigh, gEnd);
        o->setProperty ("release_incomplete", std::isfinite (gEnd) && std::isfinite (gPrev) && std::abs (gEnd - gPrev) > 0.3);
        o->setProperty ("high_db", sg.high);
        o->setProperty ("hold_ms", num ((double) (sg.tDown - sg.tUp) * 1000.0 / sr, 0));
    }
    else if (k == "sweep" || k == "ess" || k == "pink" || k == "stem" || k == "program" || k == "target_noise" || k.startsWith ("sib_"))
    {
        const auto si = spectrumOf (xi, n, sr, false), so = spectrumOf (yo, n, sr, false);
        o->setProperty ("third_octave_hz", [] { Array<var> a; for (double f : thirdOctaves()) a.add (num (f, 1)); return a; }());
        const bool sw = k == "sweep" || k == "ess";
        o->setProperty (sw ? "response_db" : "tone_db", bandRatio (si, so, sw ? sg.freq * 1.2 : 20, sw ? sg.freq2 / 1.2 : sr * 0.45));
        if (! sw)   // absolute spectra, normalised to their 100 Hz - 10 kHz average (the tonal shape, independent of loudness)
        {
            o->setProperty ("in_spectrum_db", bandLevels (si, sr));
            o->setProperty ("out_spectrum_db", bandLevels (so, sr));
        }
    }
    else if (k == "imd_smpte" || k == "imd_grid")
    {
        const auto s = spectrumOf (yo, std::min<int64> (n, 32768), sr, true);
        const double p2 = bandPow (s, sg.freq2, 3);
        double side = 0;
        for (int m = 1; m <= 4; ++m) side += bandPow (s, sg.freq2 - m * sg.freq, 3) + bandPow (s, sg.freq2 + m * sg.freq, 3);
        o->setProperty ("imd_pct", p2 > 0 ? num (100 * std::sqrt (side / p2), 4) : var());
    }
    else if (k == "imd_ccif")
    {
        const auto s = spectrumOf (yo, std::min<int64> (n, 32768), sr, true);
        const double pt = bandPow (s, sg.freq, 3) + bandPow (s, sg.freq2, 3);
        const double d2 = bandPow (s, sg.freq2 - sg.freq, 3);
        const double d3 = bandPow (s, 2 * sg.freq - sg.freq2, 3) + (2 * sg.freq2 - sg.freq < sr / 2 ? bandPow (s, 2 * sg.freq2 - sg.freq, 3) : 0);
        o->setProperty ("d2_db", pt > 0 ? num (pdb (d2 / pt), 1) : var());
        o->setProperty ("d3_db", pt > 0 ? num (pdb (d3 / pt), 1) : var());
    }
    else if (k == "transients")
    {
        const int64 per = (int64) (sr / sg.freq);
        double gp = 0, gs = 0; int c = 0;
        for (int64 s = sg.start; s + per <= sg.start + sg.len; s += per)
        {
            double a = 0, b = 0, e1 = 0, e2 = 0;
            for (int64 i = s; i < s + per; ++i) { a = std::max (a, (double) std::abs (in[(size_t) i])); b = std::max (b, (double) std::abs (out[(size_t) i])); }
            for (int64 i = s + (int64) (0.08 * sr); i < s + (int64) (0.2 * sr); ++i) { e1 += (double) in[(size_t) i] * in[(size_t) i]; e2 += (double) out[(size_t) i] * out[(size_t) i]; }
            gp += db (b / std::max (a, 1e-12)); gs += pdb (e2 / std::max (e1, 1e-24)); ++c;
        }
        if (c) { o->setProperty ("peak_gain_db", num (gp / c, 2)); o->setProperty ("body_gain_db", num (gs / c, 2)); }
    }
    return var (o);
}

// ======================================================================= writers
static bool writeFlac (const File& f, const std::vector<const float*>& ch, int64 n, double sr, double& gainDb)
{
    double pk = 0;
    for (auto* c : ch) for (int64 i = 0; i < n; ++i) pk = std::max (pk, (double) std::abs (c[i]));
    const double g = pk > 0.999 ? 0.999 / pk : 1.0;   // never clip: scale and record it
    gainDb = db (g);
    f.deleteFile();
    std::unique_ptr<OutputStream> os = std::make_unique<FileOutputStream> (f);
    FlacAudioFormat flac;
    auto w = flac.createWriterFor (os, AudioFormatWriterOptions{}.withSampleRate (sr).withNumChannels ((int) ch.size()).withBitsPerSample (24));
    if (w == nullptr) return false;
    AudioBuffer<float> b ((int) ch.size(), 65536);
    for (int64 p = 0; p < n; p += 65536)
    {
        const int m = (int) std::min<int64> (65536, n - p);
        for (int c = 0; c < (int) ch.size(); ++c)
            for (int i = 0; i < m; ++i) b.setSample (c, i, (float) (ch[(size_t) c][p + i] * g));
        w->writeFromAudioSampleBuffer (b, 0, m);
    }
    return true;
}

static void writeNpy (const File& f, const float* x, int64 n, int cols = 1)
{
    String hdr = "{'descr': '<f4', 'fortran_order': False, 'shape': (" + String (n / cols) + (cols > 1 ? ", " + String (cols) + ")" : ",)") + ", }";
    while ((10 + hdr.length() + 1) % 64 != 0) hdr << " ";
    hdr << "\n";
    f.deleteFile();
    FileOutputStream os (f);
    const char magic[] = { (char) 0x93, 'N', 'U', 'M', 'P', 'Y', 1, 0 };
    os.write (magic, 8);
    os.writeShort ((short) hdr.length());
    os.write (hdr.toRawUTF8(), (size_t) hdr.length());
    os.write (x, (size_t) n * sizeof (float));
}

static String json1 (const var& v) { return JSON::toString (v, true, 6); }

// ======================================================================= compact audio
// Output = input x gain envelope + residual. The residual (distortion, envelope detail) is stored, only where it carries
// information: all real material, and a short window around every change in the test signals. Everything else is
// silence, which FLAC stores almost for free. Rebuilt to about -120 dB from input.flac + env/*_gain.npy.
static std::vector<double> gainCurve (const std::vector<float>& genv, int64 n, double sr)
{
    const double hop = std::max (1.0, std::round (sr * 0.001));
    std::vector<double> gl (genv.size(), 1.0);
    double last = 1.0;
    for (size_t j = 0; j < genv.size(); ++j) { if (std::isfinite (genv[j])) last = std::pow (10.0, genv[j] / 20); gl[j] = last; }
    std::vector<double> g ((size_t) n, 1.0);
    if (gl.empty()) return g;
    for (int64 i = 0; i < n; ++i)
    {
        const double pos = (double) i / hop - 1.0;   // frame j covers samples j*hop .. j*hop + 2*hop, centre j*hop + hop
        const int64 j0 = (int64) std::floor (pos);
        const double fr = pos - (double) j0;
        auto at = [&] (int64 j) { return gl[(size_t) jlimit<int64> (0, (int64) gl.size() - 1, j)]; };
        g[(size_t) i] = at (j0) + (at (j0 + 1) - at (j0)) * fr;
    }
    return g;
}

static std::vector<char> keepMask (const std::vector<Seg>& segs, int64 n, double sr, bool keepAll)
{
    std::vector<char> k ((size_t) n, keepAll ? 1 : 0);
    if (keepAll) return k;
    auto keep = [&] (int64 a, int64 len) { for (int64 i = std::max<int64> (0, a); i < std::min (n, a + len); ++i) k[(size_t) i] = 1; };
    auto ms = [&] (double v) { return (int64) (v * sr / 1000.0); };
    for (auto& g : segs)
    {
        const auto& kd = g.kind;
        if (kd == "stem" || kd == "program" || kd.startsWith ("level_ramp")) keep (g.start, g.len);
        else if (kd == "step_response") { keep (g.tUp - ms (250), ms (750)); keep (g.tDown - ms (250), ms (1000)); }
        else if (kd == "bursts" || kd.startsWith ("sib_")) { keep (g.start, ms (600)); }
        else if (kd == "transients") keep (g.start, ms (1000));
        else if (kd == "crest" || kd == "pink" || kd == "target_noise") { keep (g.start, ms (300)); keep (g.aStart, ms (300)); }
        else if (kd.startsWith ("static_step")) keep (g.start, ms (30));   // the step itself; the steady part is the snapshot
        else if (kd.startsWith ("tone") || kd == "transfer" || kd.startsWith ("imd_") || kd == "harm_step" || kd == "sat_ramp") keep (g.start, g.len);   // harmonics over time
        else if (kd == "ess") keep (g.start, g.len + ms (500));   // with its tail
        else if (kd.startsWith ("impulse")) keep (g.start, g.len);   // clicks, and clicks over a held tone
        else if (kd.startsWith ("pitch_")) keep (g.start, g.len);   // pitch correction: all of it
    }
    return k;
}

static bool writeCompact (const File& f, const std::vector<std::vector<float>>& out, const std::vector<float>& x, const std::vector<float>& genv,
                          const std::vector<char>& keep, double sr, double& gainDb, Array<var>& regions)
{
    const int64 n = (int64) x.size();
    const auto g = gainCurve (genv, n, sr);
    std::vector<std::vector<float>> res (out.size(), std::vector<float> ((size_t) n, 0.0f));
    for (size_t c = 0; c < out.size(); ++c)
        for (int64 i = 0; i < n; ++i) if (keep[(size_t) i]) res[c][(size_t) i] = (float) (out[c][(size_t) i] - x[(size_t) i] * g[(size_t) i]);
    for (int64 i = 0; i < n;)   // kept regions, for readers
    {
        if (! keep[(size_t) i]) { ++i; continue; }
        int64 j = i; while (j < n && keep[(size_t) j]) ++j;
        regions.add (var (Array<var> { (int) i, (int) (j - i) })); i = j;
    }
    std::vector<const float*> ch; for (auto& v : res) ch.push_back (v.data());
    return writeFlac (f, ch, n, sr, gainDb);
}

static std::vector<float> readMonoAll (const File& f, std::vector<std::vector<float>>* all = nullptr)
{
    AudioFormatManager afm; afm.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> rd (afm.createReaderFor (f));
    if (rd == nullptr) return {};
    AudioBuffer<float> b ((int) rd->numChannels, (int) rd->lengthInSamples);
    rd->read (&b, 0, (int) rd->lengthInSamples, 0, true, true);
    if (all) { all->clear(); for (int c = 0; c < b.getNumChannels(); ++c) all->emplace_back (b.getReadPointer (c), b.getReadPointer (c) + b.getNumSamples()); }
    return std::vector<float> (b.getReadPointer (0), b.getReadPointer (0) + b.getNumSamples());
}

static std::vector<float> readNpyF (const File& f)
{
    MemoryBlock mb; f.loadFileAsData (mb);
    if (mb.getSize() < 12) return {};
    const auto* b = static_cast<const uint8*> (mb.getData());
    const size_t off = 10 + (size_t) (b[8] | (b[9] << 8)), cnt = (mb.getSize() - off) / 4;
    std::vector<float> v (cnt); std::memcpy (v.data(), b + off, cnt * 4);
    return v;
}

// a take's output audio (all channels), whatever way it was stored; compact takes are rebuilt (silence outside kept regions)
static std::vector<std::vector<float>> readTakeOutput (const File& dir, const var& take)
{
    std::vector<std::vector<float>> out;
    const auto mode = take["audio"].toString();
    if (mode == "none") return out;
    const File af = dir.getChildFile (take["file"].toString());
    readMonoAll (af, &out);
    const double gdb = (double) take["flac_gain_db"];
    const float undo = (float) std::pow (10.0, -gdb / 20);
    for (auto& c : out) for (auto& v : c) v *= undo;
    if (mode == "compact")
    {
        auto x = loadMono (dir.getChildFile (take["input"].toString()));
        const float xu = (float) std::pow (10.0, -(double) take["input_gain_db"] / 20);   // void -> 0 dB
        for (auto& v : x) v *= xu;
        const auto genv = readNpyF (dir.getChildFile (take["gain_env"].toString()));
        const double sr = take["sample_rate"].isVoid() ? 48000.0 : (double) take["sample_rate"];
        const auto g = gainCurve (genv, (int64) x.size(), sr);
        std::vector<char> keep (x.size(), 0);
        if (auto* rg = take["audio_regions"].getArray()) for (auto& q : *rg) for (int64 i = (int64) q[0]; i < (int64) q[0] + (int64) q[1] && i < (int64) x.size(); ++i) keep[(size_t) i] = 1;
        for (auto& c : out) for (size_t i = 0; i < c.size() && i < x.size(); ++i) c[i] = keep[i] ? (float) (c[i] + x[i] * g[i]) : 0.0f;
    }
    return out;
}

// ======================================================================= rendering
struct Render
{
    std::vector<std::vector<float>> out;   // per output channel, latency-aligned, same length as the stimulus
    int latency = 0;
    bool finite = true;
};

static Render renderTake (Host& h, const std::vector<float>& x, const std::vector<std::pair<AudioProcessorParameter*, float>>& set,
                          AudioProcessorParameter* moving, const std::vector<float>* moveCurve, int block, double sr, double settleSec)
{
    auto& p = *h.inst;
    p.reset();
    for (auto& [prm, v] : set) prm->setValue (v);
    const int nch = std::max (h.numIn, h.numOut);
    AudioBuffer<float> buf (nch, block);
    MidiBuffer midi;
    // settle: silence while parameter smoothing and detectors come to rest
    for (int64 i = 0; i < (int64) (settleSec * sr); i += block) { buf.clear(); p.processBlock (buf, midi); midi.clear(); }
    Render r;
    r.latency = p.getLatencySamples();
    const int64 n = (int64) x.size(), total = n + r.latency;
    r.out.assign ((size_t) h.numOut, std::vector<float> ((size_t) n, 0.0f));
    const int mb = moving != nullptr ? std::min (block, 32) : block;   // finer blocks while a parameter moves
    for (int64 pos = 0; pos < total; pos += mb)
    {
        const int m = (int) std::min<int64> (mb, total - pos);
        if (moving != nullptr && pos < n) moving->setValue ((*moveCurve)[(size_t) pos]);
        AudioBuffer<float> b (buf.getArrayOfWritePointers(), nch, m);
        b.clear();
        for (int c = 0; c < h.numIn; ++c)
            for (int i = 0; i < m; ++i) b.setSample (c, i, pos + i < n ? x[(size_t) (pos + i)] : 0.0f);
        p.processBlock (b, midi); midi.clear();
        for (int c = 0; c < h.numOut; ++c)
            for (int i = 0; i < m; ++i)
            {
                const int64 t = pos + i - r.latency;
                if (t >= 0 && t < n) { const float v = b.getSample (c, i); if (! std::isfinite (v)) r.finite = false; r.out[(size_t) c][(size_t) t] = v; }
            }
    }
    return r;
}

// ======================================================================= report
static String svgPlot (const String& title, const String& xl, const String& yl, double x0, double x1, double y0, double y1,
                       const std::vector<std::pair<String, std::vector<std::pair<double, double>>>>& series, bool logX, bool diag)
{
    const int W = 560, H = 320, L = 52, R = 12, T = 28, B = 40;
    auto X = [&] (double v) { return L + (W - L - R) * (logX ? std::log (v / x0) / std::log (x1 / x0) : (v - x0) / (x1 - x0)); };
    auto Y = [&] (double v) { return T + (H - T - B) * (1 - (v - y0) / (y1 - y0)); };
    String s;
    s << "<svg viewBox='0 0 " << W << " " << H << "' class='plot'><text x='" << L << "' y='18' class='t'>" << title << "</text>";
    const int ny = (y1 - y0) <= 10 ? (int) std::round (y1 - y0) : 6;
    for (int i = 0; i <= ny; ++i)
    {
        const double v = y0 + (y1 - y0) * i / ny;
        s << "<line x1='" << L << "' x2='" << W - R << "' y1='" << Y (v) << "' y2='" << Y (v) << "' class='g'/><text x='" << L - 6 << "' y='" << Y (v) + 4 << "' class='a' text-anchor='end'>" << (std::abs (v - std::round (v)) < 1e-6 ? String (roundToInt (v)) : String (v, 1)) << "</text>";
    }
    std::vector<double> ticks;
    if (logX) { for (double f : { 20.0, 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0, 20000.0 }) if (f >= x0 && f <= x1) ticks.push_back (f); }
    else for (int i = 0; i <= 6; ++i) ticks.push_back (x0 + (x1 - x0) * i / 6);
    for (double v : ticks)
        s << "<line y1='" << T << "' y2='" << H - B << "' x1='" << X (v) << "' x2='" << X (v) << "' class='g'/><text x='" << X (v) << "' y='" << H - B + 14 << "' class='a' text-anchor='middle'>"
          << (logX && v >= 1000 ? String (v / 1000, 0) + "k" : String (v, 0)) << "</text>";
    s << "<text x='" << (L + W - R) / 2 << "' y='" << H - 6 << "' class='a' text-anchor='middle'>" << xl << "</text>";
    s << "<text x='12' y='" << (T + H - B) / 2 << "' class='a' transform='rotate(-90 12 " << (T + H - B) / 2 << ")' text-anchor='middle'>" << yl << "</text>";
    if (diag) s << "<line x1='" << X (std::max (x0, y0)) << "' y1='" << Y (std::max (x0, y0)) << "' x2='" << X (std::min (x1, y1)) << "' y2='" << Y (std::min (x1, y1)) << "' class='d'/>";
    for (size_t k = 0; k < series.size(); ++k)
    {
        String pts;
        for (auto& [a, b] : series[k].second) if (std::isfinite (b)) pts << String (X (a), 1) << "," << String (Y (jlimit (y0, y1, b)), 1) << " ";
        const int hue = (int) (k * 360 / std::max<size_t> (1, series.size()) + 340) % 360;
        s << "<polyline fill='none' stroke='hsl(" << hue << ",75%,62%)' stroke-width='1.6' points='" << pts << "'><title>" << series[k].first << "</title></polyline>";
    }
    return s + "</svg>";
}

// ======================================================================= the run
static int runJob (Job job)
{
    for (double sr : job.rates)
    {
        File outDir (job.out);
        if (job.rates.size() > 1) outDir = outDir.getChildFile ("sr" + String ((int) sr));
        outDir.createDirectory();
        outDir.getChildFile ("takes").createDirectory();
        outDir.getChildFile ("env").createDirectory();

        Host h;
        String err;
        auto loadInto = [&] (Host& hh, String& e) -> bool
        {
            bool ok = false;
            if (job.pluginId.isNotEmpty())   // found by the scan
            {
                PluginCache pc; pc.load();
                auto d = pc.list.getTypeForIdentifierString (job.pluginId);
                if (d == nullptr && job.pluginName.isNotEmpty())   // the file moved (e.g. a Waves update renames its shell): match by name
                    for (auto& t : pc.list.getTypes()) if (t.name == job.pluginName) { d = std::make_unique<PluginDescription> (t); break; }
                if (d != nullptr) ok = hh.loadDesc (*d, sr, job.block, job.realtime, e);
            }
            if (! ok && ! hh.load (job.plugin, sr, job.block, job.realtime, e, job.pluginName)) return false;
            if (job.pluginState.isNotEmpty())   // the starting point the user set up in the plug-in's own window
            {
                MemoryBlock mb;
                if (mb.fromBase64Encoding (job.pluginState))
                {
                    auto apply = [&] { hh.inst->setStateInformation (mb.getData(), (int) mb.getSize()); };
                    if (MessageManager::getInstance()->isThisTheMessageThread()) apply(); else MessageManager::callSync (apply);
                }
            }
            return true;
        };
        if (! loadInto (h, err)) { say ("Could not load the plug-in: " + err); return 1; }
        if (job.pluginState.isNotEmpty()) say ("Restored the plug-in's saved starting state.");
        const auto& ps = h.params();
        for (auto& r : job.roles)
        {
            if (r.param < 0 || r.param >= ps.size() || ps[r.param]->getName (100) != r.paramName)
            {
                int found = -1;   // parameter order changed: find it by name
                for (int i = 0; i < ps.size(); ++i) if (ps[i]->getName (100) == r.paramName) found = i;
                if (found < 0) { say ("Parameter '" + r.paramName + "' not found in this plug-in."); return 1; }
                r.param = found;
            }
        }

        // ---- adaptive probe: find thresholds (gates, knees) and how long release takes, then refine the test signal
        BatteryOpts bopt; bopt.longTails = job.longTails; bopt.withSat = job.withSat && job.type == compression;
        var probeInfo;
        if (job.adaptive && job.stimulusFrom.isEmpty() && (job.type == compression || job.type == other || job.type == deesser))
        {
            std::vector<std::pair<AudioProcessorParameter*, float>> mid;
            for (auto& rl : job.roles) mid.push_back ({ ps[rl.param], rl.values[rl.values.size() / 2] });
            Stim pr (sr, job.seed);
            pr.silence (0.5);
            pr.levelRamp (-70, 0, 14.0, "probe_up");
            pr.sineRun (1000, 0, 0, pr.smp (1.0));
            pr.levelRamp (0, -70, 14.0, "probe_down");
            pr.sineRun (1000, -70, -6, pr.smp (2.0));
            const int64 relAt = pr.now();
            pr.sineRun (1000, -6, -40, pr.smp (15.0));
            pr.x.push_back (0);
            say ("Probing the plug-in (about 50 s of audio) ...");
            const auto rr = renderTake (h, pr.x, mid, nullptr, nullptr, job.block, sr, job.settleSec);
            const auto ge = gainEnvelope (pr.x, rr.out[0], sr);
            const double fpms = sr / 1000.0;
            std::vector<double> knees;
            for (auto& sg : pr.segs)
            {
                if (! sg.kind.startsWith ("probe_")) continue;
                const bool up = sg.kind == "probe_up";
                std::vector<double> g;   // gain at each 0.5 dB of input level
                for (double L = -66; L <= -2; L += 0.5)
                {
                    const double frac = up ? (L + 70) / 70 : -L / 70;
                    const int64 j = (int64) ((double) (sg.start + (int64) (frac * (double) sg.len)) / fpms);
                    g.push_back (j >= 0 && j < (int64) ge.size() ? (double) ge[(size_t) j] : NAN);
                }
                for (size_t i = 2; i + 2 < g.size(); ++i)
                {
                    const double jump = std::abs (g[i + 2] - g[i - 2]), curv = std::abs ((g[i + 2] - g[i]) - (g[i] - g[i - 2]));
                    if (! std::isfinite (jump) || ! std::isfinite (curv) || (jump < 3.0 && curv < 1.0)) continue;
                    const double L = -66 + 0.5 * (double) i;
                    if (std::none_of (knees.begin(), knees.end(), [&] (double k) { return std::abs (k - L) < 3; })) knees.push_back (L);
                }
            }
            if (knees.size() > 3) knees.resize (3);
            const int64 j0 = (int64) ((double) relAt / fpms), j1 = (int64) ge.size() - 50;
            const double gf = meanOver (ge, j1 - 1000, j1);
            double settleS = 0;
            for (int64 j = j1; j > j0; --j) if (std::isfinite (ge[(size_t) j]) && std::isfinite (gf) && std::abs (ge[(size_t) j] - gf) > 1.0) { settleS = (double) (j - j0) / 1000.0; break; }
            bopt.knees = knees;
            if (settleS > 3.0) bopt.longTails = true;
            auto* po = new DynamicObject();
            Array<var> kv; for (auto k : knees) kv.add (k);
            po->setProperty ("thresholds_db", kv); po->setProperty ("release_settle_s", num (settleS, 2)); po->setProperty ("long_tails", bopt.longTails);
            probeInfo = var (po);
            StringArray kt; for (auto k : knees) kt.add (String (k, 1) + " dB");
            say ("Probe: " + (knees.empty() ? String ("no sharp thresholds") : "thresholds near " + kt.joinIntoString (", ")) + "; release settles in "
                 + String (settleS, 1) + " s" + (bopt.longTails ? " (using 12 s release tests)" : String()));
        }

        const auto stems = job.stimulusFrom.isEmpty() ? loadStems (job.stems, sr, 60) : std::vector<std::pair<String, std::vector<float>>> {};
        Stim stim (sr, job.seed);
        if (job.stimulusFrom.isNotEmpty())
        {
            String serr;
            if (! loadStimFrom (File (job.stimulusFrom), stim, serr)) { say ("Could not reuse the test signal: " + serr); return 1; }
            say ("Replaying the test signal of " + File (job.stimulusFrom).getFileName());
        }
        else stim = makeBattery (job.type, sr, job.seed, stems, bopt);
        const int64 N = (int64) stim.x.size();

        // ---- parameter combinations
        std::vector<int> varying;
        for (int i = 0; i < (int) job.roles.size(); ++i) if (job.roles[(size_t) i].values.size() > 1) varying.push_back (i);
        std::vector<std::vector<float>> combos;
        std::vector<float> base;
        for (auto& r : job.roles) base.push_back (r.values[r.values.size() / 2]);
        if (job.strategy == "oneAtATime")
        {
            combos.push_back (base);
            for (int i : varying)
                for (auto v : job.roles[(size_t) i].values) { auto c = base; c[(size_t) i] = v; if (std::find (combos.begin(), combos.end(), c) == combos.end()) combos.push_back (c); }
        }
        else
        {
            std::vector<std::vector<float>> all { {} };
            for (auto& r : job.roles)
            {
                std::vector<std::vector<float>> next;
                for (auto& c : all) for (auto v : r.values) { auto d = c; d.push_back (v); next.push_back (d); }
                all = std::move (next);
            }
            if (job.strategy == "random" && job.randomN > 0 && job.randomN < (int) all.size())
            {
                Random rr (job.seed + 11);
                for (int i = (int) all.size() - 1; i > 0; --i) std::swap (all[(size_t) i], all[(size_t) rr.nextInt (i + 1)]);
                all.resize ((size_t) job.randomN);
            }
            combos = all;
        }

        // splits by parameter setting: 80 / 10 / 10 (all train when there are fewer than 10 takes)
        std::vector<String> split (combos.size(), "train");
        if (combos.size() >= 10)
        {
            std::vector<size_t> idx (combos.size()); std::iota (idx.begin(), idx.end(), 0);
            Random rr (job.seed + 5);
            for (size_t i = idx.size() - 1; i > 0; --i) std::swap (idx[i], idx[(size_t) rr.nextInt ((int) i + 1)]);
            const size_t nv = std::max<size_t> (1, combos.size() / 10);
            for (size_t i = 0; i < nv; ++i) { split[idx[i]] = "val"; split[idx[nv + i]] = "test"; }
        }

        say();
        say ("Rendering " + String ((int) combos.size()) + " take(s) of " + String ((double) N / sr, 1) + " s at " + String ((int) sr) + " Hz -> " + outDir.getFullPathName());

        // ---- input
        double inGain = 0, curInGain = 0;
        { std::vector<const float*> ch { stim.x.data() }; writeFlac (outDir.getChildFile ("input.flac"), ch, N, sr, inGain); }
        curInGain = inGain;
        if (job.npy) writeNpy (outDir.getChildFile ("input.npy"), stim.x.data(), N);

        auto setFor = [&] (const std::vector<float>& c, const Array<AudioProcessorParameter*>* on = nullptr)
        {
            const auto& pp = on != nullptr ? *on : ps;
            std::vector<std::pair<AudioProcessorParameter*, float>> s;
            for (size_t i = 0; i < job.roles.size(); ++i) s.push_back ({ pp[job.roles[i].param], c[i] });
            return s;
        };
        auto paramsVar = [&] (const std::vector<float>& c)
        {
            auto* o = new DynamicObject();
            for (size_t i = 0; i < job.roles.size(); ++i)
            {
                auto* p = new DynamicObject();
                p->setProperty ("norm", num (c[i], 6));
                p->setProperty ("text", valueText (ps[job.roles[i].param], c[i]));
                o->setProperty (job.roles[i].key, var (p));
            }
            return var (o);
        };

        // ---- determinism check: the first setting twice
        bool deterministic = true; double detDiff = 0;
        {
            const auto a = renderTake (h, stim.x, setFor (combos[0]), nullptr, nullptr, job.block, sr, job.settleSec);
            const auto b = renderTake (h, stim.x, setFor (combos[0]), nullptr, nullptr, job.block, sr, job.settleSec);
            for (size_t c = 0; c < a.out.size(); ++c)
                for (size_t i = 0; i < a.out[c].size(); ++i) detDiff = std::max (detDiff, (double) std::abs (a.out[c][i] - b.out[c][i]));
            deterministic = detDiff < 1e-6;
        }

        FileOutputStream takesOut (outDir.getChildFile ("takes.jsonl").getFullPathName()), segOut (outDir.getChildFile ("segments.jsonl").getFullPathName());
        takesOut.setPosition (0); takesOut.truncate(); segOut.setPosition (0); segOut.truncate();

        struct Summary { String name; var params; std::vector<var> segs; String split; };
        std::vector<Summary> summ;
        StringArray warnings;
        if (! deterministic) warnings.add ("The plug-in is not deterministic: two renders of the same setting differ by up to " + String (db (detDiff), 1) + " dBFS (random modulation, noise or analog modelling). Consider several takes per setting.");
        int latency0 = -1;
        const uint32 t0 = Time::getMillisecondCounter();

        // One take: render on the given plug-in copy, analyse, write its files. Safe to run on several threads at once
        // (each with its own Host); the jsonl lines come back in TakeOut and are written in take order by commit().
        std::mutex mtx;
        struct TakeOut { String takeLine, segLines; Summary s; };
        auto doTake = [&] (Host& hh, const String& name, const std::vector<float>& c, const String& kind, const String& sp,
                           const Stim& st, AudioProcessorParameter* mov, const std::vector<float>* curve, const String& movRole) -> TakeOut
        {
            const auto r = renderTake (hh, st.x, setFor (c, &hh.params()), mov, curve, job.block, sr, job.settleSec);
            const int64 n = (int64) st.x.size();
            {
                const std::lock_guard<std::mutex> lk (mtx);
                if (latency0 < 0) latency0 = r.latency;
                if (r.latency != latency0) warnings.addIfNotAlreadyThere ("Latency changes with the settings (" + String (latency0) + " vs " + String (r.latency) + " samples). Each take is aligned with its own latency.");
                if (! r.finite) warnings.add (name + ": the output contains NaN or infinite values.");
            }

            std::vector<const float*> ch; for (auto& v : r.out) ch.push_back (v.data());
            const auto& y = r.out[0];
            const auto genv = gainEnvelope (st.x, y, sr);
            writeNpy (outDir.getChildFile ("env/" + name + "_gain.npy"), genv.data(), (int64) genv.size());
            double flacGain = 0;
            String audioFile;
            Array<var> regions;
            if (job.audioMode == 1) { audioFile = "takes/" + name + ".flac"; writeFlac (outDir.getChildFile (audioFile), ch, n, sr, flacGain); }
            else if (job.audioMode == 0)
            {
                audioFile = "takes/" + name + ".res.flac";
                // stereo output (width, chorus, reverb...) can't be rebuilt from the mono gain model: keep everything
                bool stereoOut = job.type == stereo;
                if (! stereoOut && r.out.size() > 1)
                {
                    double dd = 0, ee = 0;
                    for (int64 i = 0; i < n; ++i) { const double d = r.out[0][(size_t) i] - r.out[1][(size_t) i]; dd += d * d; ee += (double) r.out[0][(size_t) i] * r.out[0][(size_t) i]; }
                    stereoOut = dd > ee * 1e-6;   // channels differ by more than -60 dB
                }
                writeCompact (outDir.getChildFile (audioFile), r.out, st.x, genv, keepMask (st.segs, n, sr, kind == "sweep" || stereoOut), sr, flacGain, regions);
            }
            if (job.npy) { std::vector<float> il; for (int64 i = 0; i < n; ++i) for (auto* p : ch) il.push_back (p[i]); writeNpy (outDir.getChildFile ("takes/" + name + ".npy"), il.data(), (int64) il.size(), (int) ch.size()); }

            // take-level numbers
            double xy = 0, xx = 0, yy = 0, peak = 0, stereo = 0;
            for (int64 i = 0; i < n; ++i) { xy += (double) st.x[(size_t) i] * y[(size_t) i]; xx += (double) st.x[(size_t) i] * st.x[(size_t) i]; yy += (double) y[(size_t) i] * y[(size_t) i]; peak = std::max (peak, (double) std::abs (y[(size_t) i])); }
            if (r.out.size() > 1) for (int64 i = 0; i < n; ++i) { const double d = r.out[0][(size_t) i] - r.out[1][(size_t) i]; stereo += d * d; }
            const double a = xx > 0 ? xy / xx : 0, resid = std::max (0.0, yy - 2 * a * xy + a * a * xx);
            auto* t = new DynamicObject();
            t->setProperty ("take", name); t->setProperty ("kind", kind); t->setProperty ("file", audioFile);
            t->setProperty ("audio", job.audioMode == 1 ? "full" : job.audioMode == 2 ? "none" : "compact");
            t->setProperty ("sample_rate", sr);
            if (job.audioMode == 0) t->setProperty ("audio_regions", regions);
            t->setProperty ("input", kind == "sweep" ? "takes/" + name + "_input.flac" : String ("input.flac"));
            t->setProperty ("input_gain_db", num (curInGain, 4));   // the input file was scaled by this to stay clip-safe
            { double ip = 0, ir = 0; for (int64 i = 0; i < n; ++i) { const double v = st.x[(size_t) i]; ip = std::max (ip, std::abs (v)); ir += v * v; }
              t->setProperty ("input_peak_dbfs", num (db (ip), 2)); t->setProperty ("input_rms_dbfs", num (db (std::sqrt (ir / std::max<int64> (n, 1))), 2)); }   // absolute level fed to the unit (0.15.0)
            t->setProperty ("split", sp);
            var pv; { const std::lock_guard<std::mutex> lk (mtx); pv = paramsVar (c); }
            t->setProperty ("params", pv);
            if (mov != nullptr) { t->setProperty ("moving", movRole); t->setProperty ("moving_curve", "takes/" + name + "_param.npy"); }
            t->setProperty ("flac_gain_db", num (flacGain, 3));
            t->setProperty ("latency", r.latency);
            t->setProperty ("peak_db", num (db (peak), 2));
            t->setProperty ("lufs_in", num (lufs (st.x, sr), 2));
            t->setProperty ("lufs_out", num (lufs (y, sr), 2));
            t->setProperty ("best_gain_db", num (db (std::abs (a)), 2));
            t->setProperty ("null_residual_db", num (pdb (resid / std::max (a * a * xx, 1e-30)), 2));
            if (r.out.size() > 1) t->setProperty ("stereo_diff_db", num (pdb (stereo / std::max (yy, 1e-30)), 1));
            t->setProperty ("gain_env", "env/" + name + "_gain.npy");

            TakeOut out;
            Summary s { name, pv, {}, sp };
            for (auto& sg : st.segs)
            {
                auto* row = new DynamicObject();
                row->setProperty ("take", name); row->setProperty ("segment", sg.id); row->setProperty ("kind", sg.kind);
                row->setProperty ("start", sg.start); row->setProperty ("length", sg.len);
                row->setProperty ("analysis_start", sg.aStart); row->setProperty ("analysis_length", sg.aLen);
                if (sg.freq > 0) row->setProperty ("freq_hz", sg.freq);
                if (sg.freq2 > 0) row->setProperty ("freq2_hz", sg.freq2);
                row->setProperty ("level_db", num (sg.level, 2));
                if (sg.file.isNotEmpty()) row->setProperty ("stem", sg.file);
                if (sg.variant.isNotEmpty()) row->setProperty ("variant", sg.variant);
                row->setProperty ("take_split", sp);
                row->setProperty ("stimulus_split", sg.stimSplit);
                const auto m = measureSeg (sg, st.x, y, genv, sr);
                row->setProperty ("m", m);
                if (r.out.size() > 1) row->setProperty ("stereo", measureStereo (sg, st.x, r.out[0], r.out[1], sr));
                const var rowVar (row);   // owns the row from here on
                out.segLines << json1 (rowVar) << "\n";
                s.segs.push_back (rowVar);
            }
            // a common axis for lining up different plug-ins: average gain on real material (stems), else on pink noise
            {
                double sum = 0; int cnt = 0; String basis = "stems";
                for (auto& rv : s.segs) if (rv["kind"].toString() == "stem" && ! rv["m"]["gain_db"].isVoid()) { sum += (double) rv["m"]["gain_db"]; ++cnt; }
                if (cnt == 0) { basis = "pink"; for (auto& rv : s.segs) if ((rv["kind"].toString() == "pink" || rv["kind"].toString() == "target_noise") && ! rv["m"]["gain_db"].isVoid()) { sum += (double) rv["m"]["gain_db"]; ++cnt; } }
                if (cnt > 0) { t->setProperty ("program_gain_db", num (sum / cnt, 2)); t->setProperty ("program_gain_basis", basis); }
            }
            out.takeLine = json1 (var (t)) + "\n";
            out.s = std::move (s);
            return out;
        };
        auto commit = [&] (TakeOut&& o) { takesOut << o.takeLine; segOut << o.segLines; summ.push_back (std::move (o.s)); };

        // ---- fixed takes, spread over several copies of the plug-in (each copy renders on its own core).
        // Only for deterministic offline renders: a plug-in with randomness or real-time behaviour keeps one copy.
        int workers = 1;
        if (deterministic && ! job.realtime && combos.size() > 1)
        {
            const int cores = (int) std::thread::hardware_concurrency();
            const double gbPerTake = (double) N * (double) std::max (h.numIn, h.numOut) * 4.0 * 3.0 / 1e9;   // output + analysis buffers
            const int byMem = std::max (1, (int) (12.0 / std::max (gbPerTake, 0.05)));                    // stay under ~12 GB
            workers = std::min ({ job.threads > 0 ? job.threads : std::max (1, cores / 2), (int) combos.size(), byMem, 16 });
        }
        std::vector<std::unique_ptr<Host>> extra;
        for (int w = 1; w < workers; ++w)
        {
            auto hh = std::make_unique<Host>(); String e;
            if (! loadInto (*hh, e)) { say ("Could only open " + String (w) + " copies of the plug-in (" + e + ")."); break; }
            extra.push_back (std::move (hh));
        }
        workers = 1 + (int) extra.size();
        if (workers > 1) say ("Rendering on " + String (workers) + " cores (one copy of the plug-in each).");
        {
            std::vector<std::optional<TakeOut>> done (combos.size());
            std::atomic<size_t> next { 0 }; std::atomic<int> finished { 0 };
            size_t committed = 0;
            auto work = [&] (Host& hh)
            {
                for (size_t i; ! gCancel.load() && (i = next++) < combos.size();)
                {
                    auto o = doTake (hh, "take_" + String ((int) i + 1).paddedLeft ('0', 4), combos[i], "fixed", split[i], stim, nullptr, nullptr, {});
                    const std::lock_guard<std::mutex> lk (mtx);
                    done[i] = std::move (o);
                    while (committed < done.size() && done[committed].has_value()) { commit (std::move (*done[committed])); done[committed].reset(); ++committed; }
                    const int f = ++finished;
                    if (gProgress) gProgress ((double) f / (double) (combos.size() + 1));
                    else std::cout << "\r  take " << f << " / " << combos.size() << "   " << std::flush;
                }
            };
            std::vector<std::thread> th;
            for (auto& hp : extra) th.emplace_back ([&work, p = hp.get()] { work (*p); });
            work (h);   // runJob is never on the message thread (the CLI runs it on a worker too), so plug-ins can still post to it
            for (auto& t : th) t.join();
            if (! gProgress) std::cout << std::endl;
            if (gCancel.load()) { say ("Cancelled after " + String ((int) committed) + " takes."); return 2; }
        }
        for (auto& hp : extra) hp.reset();

        // ---- parameter sweeps over programme material
        int sweepsDone = 0;
        if (job.sweeps)
        {
            for (size_t i = 0; i < job.roles.size(); ++i)
            {
                auto& r = job.roles[i];
                if (! r.sweep || choiceCount (ps[r.param]) > 0) continue;
                Stim ps2 (sr, job.seed);
                if (job.stimulusFrom.isNotEmpty())   // the reference's own sweep input for this role
                {
                    ps2.x = loadMono (File (job.stimulusFrom).getChildFile ("takes/sweep_" + r.key + "_input.flac"));
                    if (ps2.x.empty()) continue;
                    ps2.addSeg ("program", 0, ps2.now());
                }
                else ps2 = makeSweepStim (sr, job.seed, 30.0, stems);
                const int64 n = (int64) ps2.x.size();
                const float lo = r.values.front(), hi = r.values.back();   // first -> last value, so paired captures sweep in step
                std::vector<float> curve ((size_t) n);
                for (int64 k = 0; k < n; ++k) { const double u = (double) k / (double) n; curve[(size_t) k] = (float) (lo + (hi - lo) * (u < 0.5 ? 2 * u : 2 - 2 * u)); }
                const String name = "sweep_" + r.key;
                double g = 0; std::vector<const float*> ch { ps2.x.data() };
                writeFlac (outDir.getChildFile ("takes/" + name + "_input.flac"), ch, n, sr, g);
                writeNpy (outDir.getChildFile ("takes/" + name + "_param.npy"), curve.data(), n);
                curInGain = g;
                commit (doTake (h, name, base, "sweep", "train", ps2, ps[r.param], &curve, r.key));
                curInGain = inGain;
                ++sweepsDone;
                if (gCancel.load()) { say ("Cancelled during the sweeps."); return 2; }
            }
        }
        const double secs = (Time::getMillisecondCounter() - t0) / 1000.0;

        // ---- manifest
        auto* m = new DynamicObject();
        m->setProperty ("tool", String ("smpl-capture ") + kToolVersion);
        m->setProperty ("created", Time::getCurrentTime().toISO8601 (true));
        auto* pl = new DynamicObject();
        pl->setProperty ("name", h.desc.name); pl->setProperty ("manufacturer", h.desc.manufacturerName);
        pl->setProperty ("version", h.desc.version); pl->setProperty ("format", h.desc.pluginFormatName);
        pl->setProperty ("file", job.plugin); pl->setProperty ("uid", h.desc.createIdentifierString());
        {
            File pf (job.plugin);
            if (pf.isDirectory())
            {
                auto bins = pf.findChildFiles (File::findFiles, true, "*.vst3;*.so;*.dll");
                if (bins.isEmpty()) bins = pf.findChildFiles (File::findFiles, true, "*");
                if (! bins.isEmpty()) pl->setProperty ("sha256", SHA256 (bins[0]).toHexString());
            }
            else pl->setProperty ("sha256", SHA256 (pf).toHexString());
        }
        m->setProperty ("plugin", var (pl));
        auto* hs = new DynamicObject();
        hs->setProperty ("sample_rate", sr); hs->setProperty ("block_size", job.block);
        hs->setProperty ("render_mode", job.realtime ? "realtime" : "offline");
        hs->setProperty ("in_channels", h.numIn); hs->setProperty ("out_channels", h.numOut);
        hs->setProperty ("latency_samples", latency0); hs->setProperty ("settle_sec", job.settleSec);
        hs->setProperty ("seed", job.seed);
        hs->setProperty ("level_reference", "sine levels are dBFS peak; noise levels are dBFS RMS");
        hs->setProperty ("flac_note", "24-bit FLAC; a take whose peak would clip is scaled down by flac_gain_db (divide it back out for the true level)");
        hs->setProperty ("gain_envelope", "env/*_gain.npy: output minus input level in dB, 2 ms RMS windows every 1 ms (index = ms from the start); NaN where the input is silent. Attack/release times under ~1 ms are at its resolution limit");
        hs->setProperty ("deterministic", deterministic);
        hs->setProperty ("determinism_max_diff_db", num (db (detDiff), 1));
        m->setProperty ("host", var (hs));
        m->setProperty ("capture_type", typeName (job.type));
        if (probeInfo.isObject()) m->setProperty ("probe", probeInfo);
        m->setProperty ("strategy", job.strategy);
        if (job.context.isNotEmpty()) m->setProperty ("context", job.context);
        m->setProperty ("job", job.toVar());
        Array<var> allp;
        for (int i = 0; i < ps.size(); ++i)
        {
            auto* o = new DynamicObject();
            o->setProperty ("index", i); o->setProperty ("name", ps[i]->getName (100)); o->setProperty ("label", ps[i]->getLabel());
            o->setProperty ("default_norm", num (ps[i]->getDefaultValue(), 6));
            o->setProperty ("held_norm", num (ps[i]->getValue(), 6));
            o->setProperty ("steps", ps[i]->getNumSteps());
            if (choiceCount (ps[i]) > 0) { Array<var> cs; for (auto& c : choiceNames (ps[i])) cs.add (c); o->setProperty ("choices", cs); }
            allp.add (var (o));
        }
        m->setProperty ("all_parameters", allp);
        Array<var> segs;
        for (auto& sg : stim.segs)
        {
            auto* o = new DynamicObject();
            o->setProperty ("segment", sg.id); o->setProperty ("kind", sg.kind); o->setProperty ("start", sg.start); o->setProperty ("length", sg.len);
            if (sg.freq > 0) o->setProperty ("freq_hz", sg.freq);
            o->setProperty ("level_db", num (sg.level, 2));
            segs.add (var (o));
        }
        m->setProperty ("segments", segs);
        Array<var> w; for (auto& s : warnings) w.add (s);
        m->setProperty ("warnings", w);
        m->setProperty ("render_seconds", num (secs, 1));
        outDir.getChildFile ("manifest.json").replaceWithText (JSON::toString (var (m)));
        outDir.getChildFile ("job.json").replaceWithText (JSON::toString (job.toVar()));

        // ---- report
        String html;
        html << "<!doctype html><meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'><title>Capture report</title><style>"
                ":root{--bg:#16171b;--ink:#e8e8ec;--dim:#8b8d96;--edge:#2b2d34;--acc:#ff4f6d}body{background:var(--bg);color:var(--ink);font:14px system-ui;margin:24px auto;max-width:1180px;padding:0 16px}"
                "h1{font-size:20px}h2{font-size:15px;margin-top:28px}.plot{width:100%;max-width:560px;background:#0e0f12;border:1px solid var(--edge);border-radius:8px;margin:6px 6px 0 0}"
                ".plot .g{stroke:#2a2c33}.plot .d{stroke:#555;stroke-dasharray:4 4}.plot .a{fill:var(--dim);font-size:10px}.plot .t{fill:var(--ink);font-size:12px;font-weight:600}"
                "table{border-collapse:collapse;font-size:12px;margin-top:6px}td,th{border-bottom:1px solid var(--edge);padding:4px 8px;text-align:left}th{color:var(--dim);font-weight:500}"
                ".w{color:#ffcf5a}.lg{display:flex;flex-wrap:wrap;gap:4px 14px;font-size:11px;color:var(--dim);margin:8px 0}.lg i{display:inline-block;width:12px;height:3px;border-radius:2px;margin-right:6px;vertical-align:middle}.k{color:var(--dim)}.wrap{display:flex;flex-wrap:wrap}</style>";
        html << "<h1>" << h.desc.name << " &middot; " << typeName (job.type) << " capture</h1><p class='k'>"
             << (int) combos.size() << " takes + " << sweepsDone << " sweeps, " << String ((double) N / sr, 1) << " s each at " << (int) sr << " Hz, latency " << latency0
             << " samples, rendered in " << String (secs, 1) << " s. Deterministic: " << (deterministic ? "yes" : "no") << ".</p>";
        if (! warnings.isEmpty()) { html << "<h2>Checks</h2><ul>"; for (auto& s : warnings) html << "<li class='w'>" << s << "</li>"; html << "</ul>"; }
        else html << "<p>Checks: no clipping, latency stable, no NaN values.</p>";

        auto label = [&] (const Summary& s)
        {
            String t = s.name + ": ";
            for (auto& r : job.roles) if (r.values.size() > 1) t << r.key << " " << s.params[Identifier (r.key)]["text"].toString() << "  ";
            return t.trim();
        };
        const size_t maxSeries = 40;
        std::vector<std::pair<String, std::vector<std::pair<double, double>>>> s1, s2, s3;
        html << "<div class='wrap'>";
        for (size_t k = 0; k < summ.size() && k < maxSeries; ++k)
        {
            if (summ[k].name.startsWith ("sweep")) continue;
            std::vector<std::pair<double, double>> a, b, c;
            for (auto& row : summ[k].segs)
            {
                const auto kind = row["kind"].toString();
                const auto& mm = row["m"];
                if (kind == "static_step" && (double) row["freq_hz"] == 1000) a.push_back ({ (double) row["level_db"], mm["out_level_db"].isVoid() ? NAN : (double) mm["out_level_db"] });
                if ((kind == "tone" || kind == "static_step") && std::abs ((double) row["freq_hz"] - 1000) < 5 && ! mm["thd_pct"].isVoid()) b.push_back ({ (double) row["level_db"], std::log10 (std::max (1e-4, (double) mm["thd_pct"])) });
                if ((kind == "sweep" || (kind == "ess" && (double) row["level_db"] <= -24)) && (double) row["level_db"] < -20 && mm["response_db"].isArray())
                    for (int i = 0; i < mm["response_db"].size(); ++i) if (! mm["response_db"][i].isVoid()) c.push_back ({ thirdOctaves()[(size_t) i], (double) mm["response_db"][i] });
            }
            s1.push_back ({ label (summ[k]), a }); s2.push_back ({ label (summ[k]), b }); s3.push_back ({ label (summ[k]), c });
        }
        if (job.type != saturation) html << svgPlot ("Static curve, 1 kHz", "input level (dBFS)", "output level (dB)", -60, 0, -60, 12, s1, false, true);
        html << svgPlot ("THD at 1 kHz (log10 %: -2 = 0.01 %, 0 = 1 %, 2 = 100 %)", "input level (dBFS)", "log10 THD %", -60, 0, -3, 2, s2, false, false);
        if (job.type != compression) html << svgPlot ("Frequency response (quiet sweep)", "Hz", "dB", 20, 20000, -18, 18, s3, true, false);
        html << "</div>";
        html << "<div class='lg'>";
        for (size_t k = 0; k < s1.size(); ++k)
            html << "<span><i style='background:hsl(" << (int) (k * 360 / std::max<size_t> (1, s1.size()) + 340) % 360 << ",75%,62%)'></i>" << s1[k].first << "</span>";
        html << "</div>";
        if (summ.size() > maxSeries) html << "<p class='k'>Plots show the first " << (int) maxSeries << " takes.</p>";

        html << "<h2>Takes</h2><table><tr><th>take</th><th>split</th>";
        for (auto& r : job.roles) html << "<th>" << (r.key.startsWith ("hold_") ? r.paramName + " (held)" : r.key) << "</th>";
        html << (job.type == compression ? "<th>attack ms (-24/-12/0)</th><th>release ms</th>" : "<th>THD 1k -6 dB</th><th>H2 / H3 dB</th>") << "</tr>";
        for (auto& s : summ)
        {
            html << "<tr><td>" << s.name << "</td><td>" << s.split << "</td>";
            for (auto& r : job.roles) html << "<td>" << s.params[Identifier (r.key)]["text"].toString() << "</td>";
            String c1, c2;
            for (auto& row : s.segs)
            {
                const auto& mm = row["m"];
                if (job.type == compression && row["kind"].toString() == "step_response")
                {
                    c1 << (mm["attack_ms"].isVoid() ? String ("-") : String (roundToInt ((double) mm["attack_ms"]))) << " ";
                    c2 << (mm["release_ms"].isVoid() ? String ("-") : String (roundToInt ((double) mm["release_ms"]))) << ((bool) mm["release_incomplete"] ? "+" : "") << " ";
                }
                if (job.type != compression && row["kind"].toString() == "tone" && std::abs ((double) row["freq_hz"] - 1000) < 5 && (double) row["level_db"] == -6)
                {
                    c1 = mm["thd_pct"].isVoid() ? String ("-") : String ((double) mm["thd_pct"], 2) + " %";
                    if (mm["h2_h10_db"].isArray()) c2 = String ((double) mm["h2_h10_db"][0], 1) + " / " + String ((double) mm["h2_h10_db"][1], 1);
                }
            }
            html << "<td>" << c1 << "</td><td>" << c2 << "</td></tr>";
        }
        html << "</table><p class='k'>" << (job.type == compression ? "Attack and release are the time to 90 % of the gain change, at 1 ms resolution (0 = under 1 ms). '+' after a release time: the gain was still moving at the end of the 4 s window. " : "")
             << "Full measurements per segment are in segments.jsonl.</p>";
        outDir.getChildFile ("report.html").replaceWithText (html);

        say ("Done in " + String (secs, 1) + " s. Latency " + String (latency0) + " samples. Deterministic: " + (deterministic ? "yes" : "no") + ".");
        for (auto& wv : warnings) say ("  ! " + wv);
        say ("Open " + outDir.getChildFile ("report.html").getFullPathName() + " to check the capture.");
    }
    return 0;
}


// ======================================================================= analysis pack
// A small zip for sending a capture off for analysis: everything except the per-take audio (optional).
static File writeAnalysisPack (const File& dir, bool withAudio, String& err)
{
    if (! dir.getChildFile ("manifest.json").existsAsFile()) { err = "not a capture folder: " + dir.getFullPathName(); return {}; }
    ZipFile::Builder zb;
    const String root = dir.getFileName() + "/";
    auto add = [&] (const File& f) { if (f.existsAsFile()) zb.addFile (f, 9, root + f.getRelativePathFrom (dir).replaceCharacter ('\\', '/')); };
    for (auto name : { "manifest.json", "job.json", "report.html", "input.flac", "context.txt" }) add (dir.getChildFile (name));
    for (auto& f : dir.getChildFile ("env").findChildFiles (File::findFiles, false, "*.npy")) add (f);
    for (auto& f : dir.getChildFile ("takes").findChildFiles (File::findFiles, false, "sweep_*_input.flac;sweep_*_param.npy;*.res.flac")) add (f);
    for (auto& f : dir.getChildFile ("compare").findChildFiles (File::findFiles, false, "*")) add (f);

    // older captures stored full audio: convert each take to compact audio and add waveshape snapshots, in the pack only
    const File tmp = File::getSpecialLocation (File::tempDirectory).getChildFile ("smpl-pack-" + String (Random::getSystemRandom().nextInt64()));
    tmp.createDirectory();
    StringArray takeLines, segLines;
    takeLines.addLines (dir.getChildFile ("takes.jsonl").loadFileAsString());
    segLines.addLines (dir.getChildFile ("segments.jsonl").loadFileAsString());
    bool converted = false;
    Stim stim (48000, 1); String serr;
    const bool haveStim = loadStimFrom (dir, stim, serr);
    String outTakes, outSegs;
    std::map<String, std::vector<std::vector<float>>> fullOut;   // per take, only while converting
    for (auto& l : takeLines)
    {
        if (l.trim().isEmpty()) continue;
        auto t = JSON::parse (l);
        const String tn = t["take"].toString(), file = t["file"].toString();
        const File full = dir.getChildFile (file);
        const bool isFull = t["audio"].toString() != "compact" && t["audio"].toString() != "none" && file.endsWith (".flac") && ! file.endsWith (".res.flac") && full.existsAsFile();
        if (isFull && withAudio) add (full);
        if (isFull && ! withAudio && haveStim)
        {
            std::vector<std::vector<float>> out; readMonoAll (full, &out);
            const float undo = (float) std::pow (10.0, -(double) t["flac_gain_db"] / 20);
            for (auto& c : out) for (auto& v : c) v *= undo;
            const bool sweep = t["kind"].toString() == "sweep";
            const auto x = sweep ? loadMono (dir.getChildFile (t["input"].toString())) : stim.x;
            const auto genv = readNpyF (dir.getChildFile (t["gain_env"].toString()));
            if (! out.empty() && out[0].size() == x.size())
            {
                std::vector<Seg> segs = sweep ? std::vector<Seg> { Seg { "p", "program", 0, (int64) x.size() } } : stim.segs;
                double gdb = 0; Array<var> regions;
                const File rf = tmp.getChildFile (tn + ".res.flac");
                const double sr = (double) JSON::parse (dir.getChildFile ("manifest.json"))["host"]["sample_rate"];
                if (writeCompact (rf, out, x, genv, keepMask (segs, (int64) x.size(), sr, sweep), sr, gdb, regions))
                {
                    zb.addFile (rf, 9, root + "takes/" + tn + ".res.flac");
                    if (auto* o = t.getDynamicObject())
                    {
                        o->setProperty ("file", "takes/" + tn + ".res.flac"); o->setProperty ("audio", "compact");
                        o->setProperty ("flac_gain_db", num (gdb, 3)); o->setProperty ("audio_regions", regions); o->setProperty ("sample_rate", sr);
                        // the x used above relative to the stored input file
                        const auto xf = loadMono (dir.getChildFile (t["input"].toString()));
                        float pa = 0, pb = 0; for (auto v : x) pa = std::max (pa, std::abs (v)); for (auto v : xf) pb = std::max (pb, std::abs (v));
                        o->setProperty ("input_gain_db", num (pa > 0 && pb > 0 ? 20 * std::log10 ((double) pb / pa) : 0.0, 4));
                    }
                    converted = true;
                    if (! sweep) fullOut[tn] = { out[0] };
                }
            }
        }
        outTakes << JSON::toString (t, true, 6) << "\n";
    }
    // waveshape snapshots for steady tones that don't have them yet
    for (auto& l : segLines)
    {
        if (l.trim().isEmpty()) continue;
        auto sg = JSON::parse (l);
        const String kind = sg["kind"].toString(), tn = sg["take"].toString();
        if ((kind.startsWith ("static_step") || kind.startsWith ("tone")) && sg["m"]["cycle_out"].isVoid() && fullOut.count (tn) && (double) sg["freq_hz"] > 0)
            if (auto* m = sg["m"].getDynamicObject())
            {
                const auto& y = fullOut[tn][0];
                const int64 a0 = (int64) sg["analysis_start"], n0 = (int64) sg["analysis_length"];
                if (a0 >= 0 && a0 + n0 <= (int64) y.size())
                {
                    m->setProperty ("cycle_in", cycleSnapshot (stim.x.data() + a0, n0, a0, (double) sg["freq_hz"], 48000.0));
                    m->setProperty ("cycle_out", cycleSnapshot (y.data() + a0, n0, a0, (double) sg["freq_hz"], 48000.0));
                }
            }
        outSegs << JSON::toString (sg, true, 6) << "\n";
    }
    const File tt = tmp.getChildFile ("takes.jsonl"), ts = tmp.getChildFile ("segments.jsonl");
    tt.replaceWithText (converted ? outTakes : dir.getChildFile ("takes.jsonl").loadFileAsString());
    ts.replaceWithText (converted ? outSegs : dir.getChildFile ("segments.jsonl").loadFileAsString());
    zb.addFile (tt, 9, root + "takes.jsonl");
    zb.addFile (ts, 9, root + "segments.jsonl");

    const File out = dir.getSiblingFile (dir.getFileName() + (withAudio ? " (full pack).zip" : " (analysis pack).zip"));
    out.deleteFile();
    bool ok = false;
    {
        FileOutputStream os (out);
        if (! os.openedOk()) err = "can't write " + out.getFullPathName();
        else { double prog = 0; ok = zb.writeToStream (os, &prog); if (! ok) err = "zip failed"; }
    }
    tmp.deleteRecursively();
    return ok ? out : File();
}

// re-measure a capture with this version's analysis, from its stored audio: smpl-capture --reanalyse <folder>
// Takes that played input.flac are re-measured; a segment whose analysis window is not fully in the stored (compact) audio
// keeps its old measurements. The old segments.jsonl is kept as segments.jsonl.orig (first run only).
static int reanalyseCapture (const File& dir)
{
    StringArray tl; tl.addLines (dir.getChildFile ("takes.jsonl").loadFileAsString());
    double sr = 48000;
    for (auto& l : tl) { const auto t = JSON::parse (l); if (t.isObject()) { if (! t["sample_rate"].isVoid()) sr = (double) t["sample_rate"]; break; } }
    Stim st (sr, 1); String err;
    if (! loadStimFrom (dir, st, err)) { say (err); return 1; }
    std::map<String, const Seg*> byId; for (auto& g : st.segs) byId[g.id] = &g;
    StringArray sl; sl.addLines (dir.getChildFile ("segments.jsonl").loadFileAsString());
    std::vector<var> rows; for (auto& l : sl) { const auto v = JSON::parse (l); if (v.isObject()) rows.push_back (v); }
    int nTakes = 0, nNew = 0, nKept = 0;
    for (auto& l : tl)
    {
        const auto t = JSON::parse (l);
        if (! t.isObject() || t["input"].toString() != "input.flac") continue;
        const auto out = readTakeOutput (dir, t);
        if (out.empty()) continue;
        const auto genv = readNpyF (dir.getChildFile (t["gain_env"].toString()));
        std::vector<std::pair<int64, int64>> reg;
        if (t["audio"].toString() == "compact") { if (auto* rg = t["audio_regions"].getArray()) for (auto& q : *rg) reg.push_back ({ (int64) q[0], (int64) q[0] + (int64) q[1] }); }
        else reg.push_back ({ 0, (int64) out[0].size() });
        auto stored = [&] (int64 a, int64 b) { for (auto& r : reg) if (r.first <= a && b <= r.second) return true; return false; };
        const auto name = t["take"].toString();
        for (auto& row : rows)
        {
            if (row["take"].toString() != name) continue;
            const auto it = byId.find (row["segment"].toString());
            if (it == byId.end() || ! stored (it->second->aStart, it->second->aStart + it->second->aLen)) { ++nKept; continue; }
            row.getDynamicObject()->setProperty ("m", measureSeg (*it->second, st.x, out[0], genv, sr)); ++nNew;
        }
        ++nTakes;
    }
    const File sf = dir.getChildFile ("segments.jsonl"), so = dir.getChildFile ("segments.jsonl.orig");
    if (! so.existsAsFile()) sf.copyFileTo (so);
    String txt; for (auto& r : rows) txt << json1 (r) << "\n";
    sf.replaceWithText (txt);
    const File mf = dir.getChildFile ("manifest.json"); auto man = JSON::parse (mf);
    if (auto* mo = man.getDynamicObject()) { mo->setProperty ("reanalysed_with", String ("smpl-capture ") + kToolVersion); mf.replaceWithText (JSON::toString (man)); }
    say ("Reanalysed " + String (nTakes) + " take(s): " + String (nNew) + " segment(s) re-measured, " + String (nKept) + " kept (not in the stored audio).");
    return 0;
}

// rebuild listenable FLACs from compact audio (silence outside the kept regions): smpl-capture --expand <folder>
static int expandCapture (const File& dir)
{
    StringArray lines; lines.addLines (dir.getChildFile ("takes.jsonl").loadFileAsString());
    int n = 0;
    for (auto& l : lines)
    {
        if (l.trim().isEmpty()) continue;
        const auto t = JSON::parse (l);
        if (t["audio"].toString() != "compact") continue;
        const auto out = readTakeOutput (dir, t);
        if (out.empty()) continue;
        std::vector<const float*> ch; for (auto& c : out) ch.push_back (c.data());
        double g = 0;
        writeFlac (dir.getChildFile ("takes/" + t["take"].toString() + ".expanded.flac"), ch, (int64) out[0].size(), t["sample_rate"].isVoid() ? 48000.0 : (double) t["sample_rate"], g);
        ++n;
    }
    say ("Expanded " + String (n) + " take(s) to takes/*.expanded.flac (silence outside the kept regions).");
    return 0;
}
} // namespace cap
