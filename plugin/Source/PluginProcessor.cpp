#include "PluginProcessor.h"
#include "PluginEditor.h"

using namespace juce;

AudioProcessorValueTreeState::ParameterLayout SmplLvlProcessor::createLayout()
{
    using P = AudioParameterFloat;
    using A = AudioParameterFloatAttributes;
    auto db = [] (float v, int) { return (v > 0 ? "+" : "") + String (v, 1) + " dB"; };
    auto pct = [] (float v, int) { return v < 0.5f ? String ("OFF") : String (roundToInt (v)) + "%"; };

    std::vector<std::unique_ptr<RangedAudioParameter>> p;
    p.push_back (std::make_unique<P> (ParameterID { ids::inGain, 1 }, "Input Gain", NormalisableRange<float> (-24, 24, 0.1f), 0.0f, A().withStringFromValueFunction (db)));
    p.push_back (std::make_unique<P> (ParameterID { ids::outGain, 1 }, "Output Gain", NormalisableRange<float> (-24, 24, 0.1f), 0.0f, A().withStringFromValueFunction (db)));
    p.push_back (std::make_unique<P> (ParameterID { ids::level, 1 }, "Level", NormalisableRange<float> (0, 100, 0.1f), 0.0f,
                                      A().withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v)) + "%"; })));
    p.push_back (std::make_unique<P> (ParameterID { ids::gate, 1 }, "Gate", NormalisableRange<float> (-80, -20, 0.1f), -80.0f,
                                      A().withStringFromValueFunction ([] (float v, int) { return v <= -79.5f ? String ("OFF") : String (roundToInt (v)) + " dB"; })));
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ids::gateMode, 1 }, "Gate Mode", StringArray { "Smooth", "Hard" }, 0));
    p.push_back (std::make_unique<P> (ParameterID { ids::lowCut, 1 }, "Low Cut", NormalisableRange<float> (0, 1), 0.0f,
                                      A().withStringFromValueFunction ([] (float v, int) { const auto hz = lowCutHzFromNorm (v); return hz <= 0 ? String ("OFF") : String (roundToInt (hz)) + " Hz"; })));
    p.push_back (std::make_unique<P> (ParameterID { ids::shape, 1 }, "Shape", NormalisableRange<float> (0, 100, 0.1f), 0.0f, A().withStringFromValueFunction (pct)));
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ids::tone, 1 }, "Shape Target", StringArray { "Brown", "Pink", "White", "Vocal" }, 1));
    p.push_back (std::make_unique<P> (ParameterID { ids::target, 1 }, "Target", NormalisableRange<float> (-30, -6, 0.5f), -18.0f, A().withStringFromValueFunction (db)));
    p.push_back (std::make_unique<P> (ParameterID { ids::shapeSpeed, 1 }, "Shape Speed", NormalisableRange<float> (100, 2000, 10), 400.0f,
                                      A().withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v)) + " ms"; })));
    p.push_back (std::make_unique<P> (ParameterID { ids::shapeBoost, 1 }, "Shape Boost Range", NormalisableRange<float> (0, 12, 0.5f), 6.0f,
                                      A().withStringFromValueFunction ([] (float v, int) { return "+" + String (v, 1) + " dB"; })));
    p.push_back (std::make_unique<P> (ParameterID { ids::shapeCut, 1 }, "Shape Cut Range", NormalisableRange<float> (0, 12, 0.5f), 6.0f,
                                      A().withStringFromValueFunction ([] (float v, int) { return String::charToString (0x2212) + String (v, 1) + " dB"; })));
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ids::shapeDynamic, 1 }, "Shape Dynamic", false));
    auto hzText = [] (float v, int) { return v >= 1000 ? String (v / 1000, 1) + " kHz" : String (roundToInt (v)) + " Hz"; };
    NormalisableRange<float> loR (20, 2000), hiR (1000, 20000);
    loR.setSkewForCentre (200); hiR.setSkewForCentre (5000);
    p.push_back (std::make_unique<P> (ParameterID { ids::shapeLo, 1 }, "Shape Low Limit", loR, 20.0f, A().withStringFromValueFunction (hzText)));
    p.push_back (std::make_unique<P> (ParameterID { ids::shapeHi, 1 }, "Shape High Limit", hiR, 20000.0f, A().withStringFromValueFunction (hzText)));
    // COMP / DE-ESS / EQ / SAT come twice: the second instance's ids end in "2"
    for (int inst = 0; inst < 2; ++inst)
    {
        const auto I = [inst] (const char* id) { return inst ? String (id) + "2" : String (id); };
        const String N = inst ? " 2" : "";
        p.push_back (std::make_unique<P> (ParameterID { I (ids::comp), 1 }, String ("Comp") + N, NormalisableRange<float> (0, 40, 0.1f), 0.0f,
                                          A().withStringFromValueFunction ([] (float v, int) { return v < 0.05f ? String ("OFF") : String (v, 1); })));
        p.push_back (std::make_unique<AudioParameterBool> (ParameterID { I (ids::compAuto), 1 }, String ("Comp Auto Gain") + N, true));
        p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { I (ids::compChar), 1 }, String ("Comp Character") + N, StringArray { "Classic", "76", "1B", "2B", "XV" }, 0));
        p.push_back (std::make_unique<P> (ParameterID { I (ids::deess), 1 }, String ("De-Ess") + N, NormalisableRange<float> (0, 100, 0.1f), 0.0f, A().withStringFromValueFunction (pct)));
        p.push_back (std::make_unique<P> (ParameterID { I (ids::deessThresh), 1 }, String ("De-Ess Threshold") + N, NormalisableRange<float> (-60, 0, 0.1f), -35.0f,
                                          A().withStringFromValueFunction ([] (float v, int) { return String (v, 1) + " dB"; })));
        p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { I (ids::deessMode), 1 }, String ("De-Ess Mode") + N, StringArray { "Smart", "Smart 2", "Manual" }, 0));
        NormalisableRange<float> cutR (0, 300); cutR.setSkewForCentre (80);
        p.push_back (std::make_unique<P> (ParameterID { I (ids::eqCut), 1 }, String ("EQ Cut") + N, cutR, 0.0f,
                                          A().withStringFromValueFunction ([] (float v, int) { return v < 20 ? String ("OFF") : String (roundToInt (v)) + " Hz"; })));
        auto eqDb = [] (float v, int) { return (v > 0 ? "+" : "") + String (v, 1) + " dB"; };
        auto hz = [] (float v, int) { return v >= 1000 ? String (v / 1000, 1) + " kHz" : String (roundToInt (v)) + " Hz"; };
        for (auto [id, name] : { std::pair<const char*, const char*> { ids::eqLow, "EQ Low" }, { ids::eqMid, "EQ Mid" }, { ids::eqHigh, "EQ High" } })
            p.push_back (std::make_unique<P> (ParameterID { I (id), 1 }, String (name) + N, NormalisableRange<float> (-12, 12, 0.1f), 0.0f, A().withStringFromValueFunction (eqDb)));
        { NormalisableRange<float> r (40, 400); r.setSkewForCentre (120);
          p.push_back (std::make_unique<P> (ParameterID { I (ids::eqLoHz), 1 }, String ("EQ Low Freq") + N, r, 120.0f, A().withStringFromValueFunction (hz))); }
        { NormalisableRange<float> r (300, 6000); r.setSkewForCentre (1500);
          p.push_back (std::make_unique<P> (ParameterID { I (ids::eqMidHz), 1 }, String ("EQ Mid Freq") + N, r, 1500.0f, A().withStringFromValueFunction (hz))); }
        { NormalisableRange<float> r (3000, 18000); r.setSkewForCentre (10000);
          p.push_back (std::make_unique<P> (ParameterID { I (ids::eqHiHz), 1 }, String ("EQ High Freq") + N, r, 5500.0f, A().withStringFromValueFunction (hz))); }
        p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { I (ids::eqChar), 1 }, String ("EQ Character") + N, StringArray { "Clean", "Smooth", "Vintage" }, 0));
        p.push_back (std::make_unique<P> (ParameterID { I (ids::eqAir), 1 }, String ("EQ Air") + N, NormalisableRange<float> (0, 100, 0.5f), 0.0f,
                                          A().withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v)) + "%"; })));
        p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { I (ids::airMode), 1 }, String ("Air Style") + N, StringArray { "Air 1", "Air 2", "Modern", "Vintage" }, 0));
        p.push_back (std::make_unique<P> (ParameterID { I (ids::sat), 1 }, String ("Saturation") + N, NormalisableRange<float> (0, 100, 0.1f), 0.0f, A().withStringFromValueFunction (pct)));
        p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { I (ids::satMode), 1 }, String ("Saturation Mode") + N, StringArray { "Clean", "Even", "Odd", "Crush", "Tube", "Class A", "Model B" }, 0));
        p.push_back (std::make_unique<P> (ParameterID { I (ids::satTrim), 1 }, String ("Saturation Trim") + N, NormalisableRange<float> (-12, 12, 0.1f), 0.0f, A().withStringFromValueFunction (eqDb)));
        p.push_back (std::make_unique<P> (ParameterID { I (ids::satMix), 1 }, String ("Saturation Mix") + N, NormalisableRange<float> (0, 100, 0.1f), 100.0f, A().withStringFromValueFunction (pct)));
        p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { I (ids::satQ), 1 }, String ("Saturation Quality") + N, StringArray { "2x", "4x", "8x" }, 1));
        {
            NormalisableRange<float> fr (20, 20000); fr.setSkewForCentre (630);   // log-like: 630 Hz is the geometric centre of 20 Hz..20 kHz
            auto hz = [] (float v, int) { return v >= 1000 ? String (v / 1000, 1) + " kHz" : String (roundToInt (v)) + " Hz"; };
            p.push_back (std::make_unique<P> (ParameterID { I (ids::satLo), 1 }, String ("Saturation Low Limit") + N, fr, 60.0f, A().withStringFromValueFunction (hz)));
            p.push_back (std::make_unique<P> (ParameterID { I (ids::satHi), 1 }, String ("Saturation High Limit") + N, fr, 20000.0f, A().withStringFromValueFunction (hz)));
        }
    }
    // Delta listen: index 0 off, 1 whole plugin, 2 + smpl::Module id (order matches the enum)
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ids::delta, 1 }, "Delta",
                 StringArray { "Off", "All", "Low Cut", "Gate", "Level", "Shape", "Comp", "De-Ess", "EQ", "Sat", "Comp 2", "De-Ess 2", "EQ 2", "Sat 2", "Tune" }, 0));
    {
        static const char* names[] = { "Low Cut On", "Gate On", "Level On", "Shape On", "Comp On", "De-Ess On", "EQ On", "Sat On", "Comp 2 On", "De-Ess 2 On", "EQ 2 On", "Sat 2 On", "Tune On" };
        for (int id = 0; id < smpl::kNumModules; ++id)
            p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ids::moduleOn (id), 1 }, names[id], true));
    }
    // TUNE
    p.push_back (std::make_unique<P> (ParameterID { ids::tuneSpeed, 1 }, "Tune Speed", NormalisableRange<float> (0, 100, 0.1f), 75.0f, A().withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v)); })));
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ids::tuneKey, 1 }, "Tune Key", StringArray { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" }, 0));
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ids::tuneScale, 1 }, "Tune Scale", StringArray { "Chromatic", "Major", "Minor" }, 1));
    p.push_back (std::make_unique<P> (ParameterID { ids::tuneHum, 1 }, "Tune Humanize", NormalisableRange<float> (0, 100, 0.1f), 20.0f, A().withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v)); })));
    // FX page
    p.push_back (std::make_unique<P> (ParameterID { ids::stereo, 1 }, "Stereo Width", NormalisableRange<float> (0, 100, 0.1f), 50.0f, A().withStringFromValueFunction (pct)));
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ids::stereoOn, 1 }, "Stereo On", false));
    {
        auto lin = [&] (const char* id, const char* nm, float lo, float hi, float def, String unit, float skewMid = -1)
        {
            NormalisableRange<float> r (lo, hi, 0.01f); if (skewMid > 0) r.setSkewForCentre (skewMid);
            p.push_back (std::make_unique<P> (ParameterID { id, 1 }, nm, r, def, A().withStringFromValueFunction ([unit] (float v, int) { return String (v, v < 10 ? 1 : 0) + unit; })));
        };
        auto ch = [&] (const char* id, const char* nm, StringArray o, int def) { p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { id, 1 }, nm, o, def)); };
        auto on = [&] (const char* id, const char* nm, bool def) { p.push_back (std::make_unique<AudioParameterBool> (ParameterID { id, 1 }, nm, def)); };
        ch (ids::stereoMode, "Stereo Mode", { "Width", "Haas" }, 0);
        lin (ids::haasMs, "Haas Time", 1, 40, 12, " ms");
        on (ids::dimOn, "Dimension On", false);
        ch (ids::dimType, "Dimension Type", { "Chorus", "Flanger", "Phaser" }, 0);
        ch (ids::dimMode, "Dimension Mode", { "Blend", "Vintage" }, 0);
        lin (ids::dimRate, "Dimension Rate", 0.05f, 10, 0.6f, " Hz", 1);
        lin (ids::dimDepth, "Dimension Depth", 0, 100, 40, "");
        lin (ids::dimFb, "Dimension Feedback", 0, 90, 0, "");
        lin (ids::dimMix, "Dimension Mix", 0, 100, 50, "");
        on (ids::dlyOn, "Delay On", false);
        on (ids::dlySync, "Delay Sync", true);
        StringArray notes; for (int i = 0; i < smpl::fx::kNumNotes; ++i) notes.add (smpl::fx::noteName (i));
        ch (ids::dlyNote, "Delay Note", notes, 5);
        lin (ids::dlyMs, "Delay Time", 1, 2000, 250, " ms", 250);
        on (ids::dlyPing, "Delay Ping-Pong", false);
        lin (ids::dlyFb, "Delay Feedback", 0, 95, 30, "");
        lin (ids::dlyMix, "Delay Mix", 0, 100, 20, "");
        lin (ids::dlyPreLo, "Delay Pre Low Cut", 20, 2000, 200, " Hz", 200);
        lin (ids::dlyPreHi, "Delay Pre High Cut", 1000, 20000, 8000, " Hz", 6000);
        lin (ids::dlyPostLo, "Delay Post Low Cut", 20, 2000, 20, " Hz", 200);
        lin (ids::dlyPostHi, "Delay Post High Cut", 1000, 20000, 20000, " Hz", 6000);
        on (ids::revOn, "Reverb On", false);
        lin (ids::revSize, "Reverb Size", 0, 100, 50, "");
        lin (ids::revDecay, "Reverb Decay", 0.2f, 10, 1.8f, " s", 2);
        lin (ids::revPre, "Reverb Pre-Delay", 0, 200, 20, " ms", 40);
        lin (ids::revDamp, "Reverb Damp", 0, 100, 50, "");
        lin (ids::revMix, "Reverb Mix", 0, 100, 20, "");
        lin (ids::revPreLo, "Reverb Pre Low Cut", 20, 2000, 600, " Hz", 200);
        lin (ids::revPreHi, "Reverb Pre High Cut", 1000, 20000, 10000, " Hz", 6000);
        lin (ids::revPostLo, "Reverb Post Low Cut", 20, 2000, 20, " Hz", 200);
        lin (ids::revPostHi, "Reverb Post High Cut", 1000, 20000, 20000, " Hz", 6000);
        on (ids::revSync, "Reverb Sync", false);
        StringArray dn, pn; for (int i = 0; i < smpl::fx::kNumDecayNotes; ++i) dn.add (smpl::fx::decayNoteName (i)); for (int i = 0; i < smpl::fx::kNumPreNotes; ++i) pn.add (smpl::fx::preNoteName (i));
        ch (ids::revDecayNote, "Reverb Decay Note", dn, 3);
        ch (ids::revPreNote, "Reverb Pre-Delay Note", pn, 1);
    }
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ids::bypass, 1 }, "Bypass", false));
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ids::matchBypass, 1 }, "Matched Bypass", false));
    return { p.begin(), p.end() };
}

SmplLvlProcessor::SmplLvlProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", AudioChannelSet::stereo(), true)
                          .withOutput ("Output", AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "SMPL_LVL", createLayout())
{
    raw = { apvts.getRawParameterValue (ids::inGain), apvts.getRawParameterValue (ids::outGain),
            apvts.getRawParameterValue (ids::level), apvts.getRawParameterValue (ids::gate), apvts.getRawParameterValue (ids::gateMode),
            apvts.getRawParameterValue (ids::lowCut),
            apvts.getRawParameterValue (ids::shape), apvts.getRawParameterValue (ids::tone),
            apvts.getRawParameterValue (ids::target), apvts.getRawParameterValue (ids::shapeSpeed),
            apvts.getRawParameterValue (ids::shapeBoost), apvts.getRawParameterValue (ids::shapeCut), apvts.getRawParameterValue (ids::shapeDynamic), apvts.getRawParameterValue (ids::shapeLo), apvts.getRawParameterValue (ids::shapeHi),
            apvts.getRawParameterValue (ids::comp), apvts.getRawParameterValue (ids::compAuto), apvts.getRawParameterValue (ids::compChar),
            apvts.getRawParameterValue (ids::deess), apvts.getRawParameterValue (ids::deessThresh), apvts.getRawParameterValue (ids::deessMode),
            apvts.getRawParameterValue (ids::bypass), apvts.getRawParameterValue (ids::matchBypass),
            apvts.getRawParameterValue (ids::eqLow), apvts.getRawParameterValue (ids::eqMid), apvts.getRawParameterValue (ids::eqHigh),
            apvts.getRawParameterValue (ids::eqLoHz), apvts.getRawParameterValue (ids::eqMidHz), apvts.getRawParameterValue (ids::eqHiHz), apvts.getRawParameterValue (ids::eqChar),
            apvts.getRawParameterValue (ids::sat), apvts.getRawParameterValue (ids::satMode), apvts.getRawParameterValue (ids::delta),
            apvts.getRawParameterValue (ids::satLo), apvts.getRawParameterValue (ids::satHi), apvts.getRawParameterValue (ids::satTrim), apvts.getRawParameterValue (ids::satMix),
            apvts.getRawParameterValue (ids::eqAir), apvts.getRawParameterValue (ids::airMode), apvts.getRawParameterValue (ids::satQ) };
    for (int id = 0; id < smpl::kNumModules; ++id) modOn[(size_t) id] = apvts.getRawParameterValue (ids::moduleOn (id));
    for (int i = 0; i < 2; ++i)
    {
        auto g = [&] (const char* id) { return apvts.getRawParameterValue (i ? String (id) + "2" : String (id)); };
        inst[i] = { g (ids::comp), g (ids::compAuto), g (ids::compChar), g (ids::deess), g (ids::deessThresh), g (ids::deessMode),
                    g (ids::eqCut), g (ids::eqLow), g (ids::eqMid), g (ids::eqHigh), g (ids::eqLoHz), g (ids::eqMidHz), g (ids::eqHiHz), g (ids::eqChar), g (ids::eqAir), g (ids::airMode),
                    g (ids::sat), g (ids::satMode), g (ids::satLo), g (ids::satHi), g (ids::satTrim), g (ids::satMix), g (ids::satQ) };
    }
    tSpeed = apvts.getRawParameterValue (ids::tuneSpeed); tKey = apvts.getRawParameterValue (ids::tuneKey); tScale = apvts.getRawParameterValue (ids::tuneScale); tHum = apvts.getRawParameterValue (ids::tuneHum);
    stereoAmt = apvts.getRawParameterValue (ids::stereo); stereoOn = apvts.getRawParameterValue (ids::stereoOn);
}

void SmplLvlProcessor::prepareToPlay (double sampleRate, int)
{
    engine.prepare (sampleRate);
    setLatencySamples (engine.latencyFor (getOrder()));
}

bool SmplLvlProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    if (out != AudioChannelSet::mono() && out != AudioChannelSet::stereo())
        return false;
    return layouts.getMainInputChannelSet() == out;
}

void SmplLvlProcessor::processBlock (AudioBuffer<float>& buffer, MidiBuffer&) { run (buffer, false); }
void SmplLvlProcessor::processBlockBypassed (AudioBuffer<float>& buffer, MidiBuffer&) { run (buffer, true); }

void SmplLvlProcessor::run (AudioBuffer<float>& buffer, bool forceBypass)
{
    ScopedNoDenormals noDenormals;
    for (auto i = getTotalNumInputChannels(); i < getTotalNumOutputChannels(); ++i)
        buffer.clear (i, 0, buffer.getNumSamples());

    smpl::Params p;
    p.inGainDb = raw.inGain->load();
    p.outGainDb = raw.outGain->load();
    p.amount = raw.level->load() / 100.0f;
    p.gateDb = raw.gate->load(); p.gateMode = (int) raw.gateMode->load();
    p.lowCutHz = lowCutHzFromNorm (raw.lowCut->load());
    p.order = unpack (orderPacked.load());
    p.shape = raw.shape->load() / 100.0f;
    p.tone = (int) raw.tone->load();
    p.targetDb = raw.target->load();
    p.shapeSpeedS = raw.shapeSpeed->load() / 1000.0f;
    p.shapeBoostDb = raw.shapeBoost->load(); p.shapeCutDb = raw.shapeCut->load();
    p.shapeDynamic = raw.shapeDynamic->load() > 0.5f;
    p.shapeLoHz = raw.shapeLo->load();
    p.shapeHiHz = raw.shapeHi->load();
    p.compDb = raw.comp->load();
    p.compAutoGain = raw.compAuto->load() > 0.5f;
    p.compChar = (int) raw.compChar->load();
    p.bypass = forceBypass || raw.bypass->load() > 0.5f;
    p.deessAmount = raw.deess->load() / 100.0f;
    p.deessThreshDb = raw.deessThresh->load();
    p.deessMode = (int) raw.deessMode->load();
    p.eqLowDb = raw.eqLow->load(); p.eqMidDb = raw.eqMid->load(); p.eqHighDb = raw.eqHigh->load();
    p.eqLoHz = raw.eqLoHz->load(); p.eqMidHz = raw.eqMidHz->load(); p.eqHiHz = raw.eqHiHz->load(); p.eqMode = (int) raw.eqChar->load();
    p.eqAir = raw.eqAir->load() / 100.0f; p.airMode = (int) raw.airMode->load();
    p.satAmount = raw.sat->load() / 100.0f;
    p.satMode = (int) raw.satMode->load();
    p.satTrimDb = raw.satTrim->load(); p.satMix = raw.satMix->load() / 100.0f; p.satOS = 2 << (int) raw.satQ->load();
    p.satLoHz = raw.satLo->load(); p.satHiHz = raw.satHi->load();
    p.delta = (int) raw.delta->load();
    p.matchedBypass = raw.matchBypass->load() > 0.5f;
    {
        auto v = [this] (const char* id) { return apvts.getRawParameterValue (id)->load(); };
        auto& f = p.fx;
        const bool haas = v (ids::stereoMode) > 0.5f;
        p.stereoWidth = stereoOn->load() > 0.5f && ! haas ? stereoAmt->load() / 100.0f : 0.0f;
        f.stereoMode = haas ? 1 : 0; f.haas = stereoOn->load() > 0.5f && haas ? stereoAmt->load() / 100.0f : 0.0f; f.haasMs = v (ids::haasMs);
        f.dimOn = v (ids::dimOn) > 0.5f; f.dimType = (int) v (ids::dimType); f.dimMode = (int) v (ids::dimMode);
        f.dimRate = v (ids::dimRate); f.dimDepth = v (ids::dimDepth) / 100; f.dimFb = v (ids::dimFb) / 100; f.dimMix = v (ids::dimMix) / 100;
        f.dlyOn = v (ids::dlyOn) > 0.5f; f.dlySync = v (ids::dlySync) > 0.5f; f.dlyNote = (int) v (ids::dlyNote); f.dlyMs = v (ids::dlyMs);
        f.dlyPing = v (ids::dlyPing) > 0.5f; f.dlyFb = v (ids::dlyFb) / 100; f.dlyMix = v (ids::dlyMix) / 100;
        f.dlyPreLo = v (ids::dlyPreLo); f.dlyPreHi = v (ids::dlyPreHi); f.dlyPostLo = v (ids::dlyPostLo); f.dlyPostHi = v (ids::dlyPostHi);
        f.revOn = v (ids::revOn) > 0.5f; f.revSize = v (ids::revSize) / 100; f.revDecay = v (ids::revDecay); f.revPreMs = v (ids::revPre);
        f.revDamp = v (ids::revDamp) / 100; f.revMix = v (ids::revMix) / 100;
        f.revPreLo = v (ids::revPreLo); f.revPreHi = v (ids::revPreHi); f.revPostLo = v (ids::revPostLo); f.revPostHi = v (ids::revPostHi);
        f.revSync = v (ids::revSync) > 0.5f; f.revDecayNote = (int) v (ids::revDecayNote); f.revPreNote = (int) v (ids::revPreNote);
        if (auto* ph = getPlayHead()) if (auto pos = ph->getPosition()) if (auto b = pos->getBpm()) f.bpm = *b;
    }
    // a switched-off module gets its neutral setting (bit-transparent, latency kept)
    const auto off = [this] (int id) { return modOn[(size_t) id]->load() < 0.5f; };
    if (off (smpl::kLowCut)) p.lowCutHz = 0;
    if (off (smpl::kGate))   p.gateDb = -80;
    if (off (smpl::kLevel))  p.amount = 0;
    if (off (smpl::kShape))  p.shape = 0;
    if (off (smpl::kComp))   p.compDb = 0;
    if (off (smpl::kDeEss))  p.deessAmount = 0;
    if (off (smpl::kEq))     { p.eqLowDb = p.eqMidDb = p.eqHighDb = 0; p.eqMode = 0; p.eqAir = 0; }
    if (off (smpl::kSat))    p.satAmount = 0;
    p.eqCutHz = cutHz (inst[0]); if (off (smpl::kEq)) p.eqCutHz = 0;
    p.tuneSpeed = tSpeed->load() / 100.0f; p.tuneKey = (int) tKey->load(); p.tuneScale = (int) tScale->load(); p.tuneHum = tHum->load() / 100.0f; p.tuneOn = ! off (smpl::kTune);
    smpl::Params p2 = p;   // second instances: same fields, their own values
    {
        const auto& r = inst[1];
        p2.compDb = r.comp->load(); p2.compAutoGain = r.compAuto->load() > 0.5f; p2.compChar = (int) r.compChar->load();
        p2.deessAmount = r.deess->load() / 100.0f; p2.deessThreshDb = r.deessThresh->load(); p2.deessMode = (int) r.deessMode->load();
        p2.eqCutHz = cutHz (r);
        p2.eqLowDb = r.eqLow->load(); p2.eqMidDb = r.eqMid->load(); p2.eqHighDb = r.eqHigh->load();
        p2.eqLoHz = r.eqLoHz->load(); p2.eqMidHz = r.eqMidHz->load(); p2.eqHiHz = r.eqHiHz->load(); p2.eqMode = (int) r.eqChar->load();
        p2.eqAir = r.eqAir->load() / 100.0f; p2.airMode = (int) r.airMode->load();
        p2.satAmount = r.sat->load() / 100.0f; p2.satMode = (int) r.satMode->load();
        p2.satTrimDb = r.satTrim->load(); p2.satMix = r.satMix->load() / 100.0f; p2.satOS = 2 << (int) r.satQ->load(); p2.satLoHz = r.satLo->load(); p2.satHiHz = r.satHi->load();
        if (off (smpl::kComp2))  p2.compDb = 0;
        if (off (smpl::kDeEss2)) p2.deessAmount = 0;
        if (off (smpl::kEq2))    { p2.eqLowDb = p2.eqMidDb = p2.eqHighDb = 0; p2.eqMode = 0; p2.eqAir = 0; p2.eqCutHz = 0; }
        if (off (smpl::kSat2))   p2.satAmount = 0;
    }

    const int n = buffer.getNumSamples(), nch = jmax (1, getTotalNumOutputChannels());
    const bool feed = analyzerWanted.load();
    int s1 = 0, n1 = 0, s2 = 0, n2 = 0;
    if (feed)
    {
        specFifo.prepareToWrite (n, s1, n1, s2, n2);
        auto mono = [&] (std::vector<float>& dst)
        {
            for (int i = 0; i < n1 + n2; ++i)
            {
                float m = 0;
                for (int c = 0; c < nch; ++c) m += buffer.getSample (c, i);
                dst[(size_t) (i < n1 ? s1 + i : s2 + i - n1)] = m / (float) nch;
            }
        };
        mono (specIn);
        engine.process (buffer.getArrayOfWritePointers(), getTotalNumOutputChannels(), n, p, &p2);
        mono (specOut);
        specFifo.finishedWrite (n1 + n2);
    }
    else engine.process (buffer.getArrayOfWritePointers(), getTotalNumOutputChannels(), n, p, &p2);
}

void SmplLvlProcessor::getStateInformation (MemoryBlock& destData)
{
    if (auto xml = apvts.copyState().createXml())
        copyXmlToBinary (*xml, destData);
}

void SmplLvlProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
        {
            apvts.replaceState (ValueTree::fromXml (*xml));
            loadOrderFromState();
        }
}

smpl::Order SmplLvlProcessor::getOrder() const { return unpack (orderPacked.load()); }

void SmplLvlProcessor::setOrder (const smpl::Order& o)
{
    if (! smpl::Engine::validOrder (o)) return;
    orderPacked = pack (o);
    String s;
    for (int id : o) s << id << ",";
    apvts.state.setProperty ("order", s.dropLastCharacters (1), nullptr);
    apvts.state.setProperty ("orderV", 2, nullptr);
    setLatencySamples (engine.latencyFor (o));   // changes only when TUNE joins or leaves the chain
}

// parameter ids that belong to a module (base ids; the second instance adds "2")
StringArray SmplLvlProcessor::moduleParams (int id)
{
    StringArray a;
    switch (smpl::baseModule (id))
    {
        case smpl::kLowCut: a = { ids::lowCut }; break;
        case smpl::kGate:   a = { ids::gate, ids::gateMode }; break;
        case smpl::kLevel:  a = { ids::level, ids::target }; break;
        case smpl::kShape:  a = { ids::shape, ids::tone, ids::shapeSpeed, ids::shapeBoost, ids::shapeCut, ids::shapeDynamic, ids::shapeLo, ids::shapeHi }; break;
        case smpl::kComp:   a = { ids::comp, ids::compAuto, ids::compChar }; break;
        case smpl::kDeEss:  a = { ids::deess, ids::deessThresh, ids::deessMode }; break;
        case smpl::kEq:     a = { ids::eqCut, ids::eqLow, ids::eqMid, ids::eqHigh, ids::eqLoHz, ids::eqMidHz, ids::eqHiHz, ids::eqChar, ids::eqAir, ids::airMode }; break;
        case smpl::kTune:   a = { ids::tuneSpeed, ids::tuneKey, ids::tuneScale, ids::tuneHum }; break;
        case smpl::kSat:    a = { ids::sat, ids::satMode, ids::satLo, ids::satHi, ids::satTrim, ids::satMix, ids::satQ }; break;
        default: break;
    }
    if (smpl::instanceOf (id)) for (auto& s : a) s << "2";
    a.add (ids::moduleOn (id));
    return a;
}

// add a module at slot index pos (-1 = end); a type already in the chain gets its second instance. Starts from defaults.
int SmplLvlProcessor::addModule (int base, int pos)
{
    auto o = getOrder();
    int id = base;
    if (o.has (base)) { id = smpl::secondOf (base); if (id < 0 || o.has (id)) return -1; }
    if (o.n >= smpl::kNumModules) return -1;
    for (auto& pid : moduleParams (id))
        if (auto* q = apvts.getParameter (pid)) { q->beginChangeGesture(); q->setValueNotifyingHost (q->getDefaultValue()); q->endChangeGesture(); }
    smpl::Order n;
    pos = pos < 0 || pos > o.n ? o.n : pos;
    for (int k = 0; k <= o.n; ++k) { if (k == pos) n.push (id); if (k < o.n) n.push (o[(size_t) k]); }
    setOrder (n);
    return id;
}

// remove a module; removing the first of a pair promotes the second (its settings move to the first's parameters)
void SmplLvlProcessor::removeModule (int id)
{
    auto o = getOrder();
    if (! o.has (id)) return;
    const int second = smpl::secondOf (id);
    auto* delta = apvts.getParameter (ids::delta);
    const int dsel = (int) raw.delta->load();
    auto setDelta = [delta] (int v) { delta->beginChangeGesture(); delta->setValueNotifyingHost (delta->convertTo0to1 ((float) v)); delta->endChangeGesture(); };
    smpl::Order n;
    if (second >= 0 && o.has (second))
    {
        const auto from = moduleParams (second), to = moduleParams (id);
        for (int k = 0; k < to.size(); ++k)
            if (auto* a = apvts.getParameter (to[k])) if (auto* b = apvts.getParameter (from[k])) { a->beginChangeGesture(); a->setValueNotifyingHost (b->getValue()); a->endChangeGesture(); }
        for (int m : o) if (m != id) n.push (m == second ? id : m);
        if (dsel == 2 + second) setDelta (2 + id);
        else if (dsel == 2 + id) setDelta (0);
    }
    else
    {
        for (int m : o) if (m != id) n.push (m);
        if (dsel == 2 + id) setDelta (0);
    }
    setOrder (n);
}

void SmplLvlProcessor::loadOrderFromState()
{
    const auto prop = apvts.state.getProperty ("order", "<none>").toString();
    if (prop == "<none>") { orderPacked = pack (smpl::kDefaultOrder); return; }
    auto t = StringArray::fromTokens (prop, ",", "");
    t.removeEmptyStrings();
    if (apvts.state.getProperty ("orderV", 0).operator int() < 2)   // sessions from before the modular chain (fixed lists)
    {
        if (t.size() == 5) t.insert (jmax (0, t.indexOf ("4")), "5");   // before the de-esser: put it before COMP
        if (t.size() == 6) { t.add ("6"); t.add ("7"); }                    // before EQ and SAT: add them at the end
    }
    smpl::Order o;
    for (auto& v : t) o.push (v.getIntValue());
    if (smpl::Engine::validOrder (o)) orderPacked = pack (o);
    setLatencySamples (engine.latencyFor (getOrder()));
}

AudioProcessorEditor* SmplLvlProcessor::createEditor() { return new SmplLvlEditor (*this); }

AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new SmplLvlProcessor(); }
