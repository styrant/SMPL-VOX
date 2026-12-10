#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include "SmplLvlDSP.h"

namespace ids
{
    inline constexpr auto inGain = "inGain", outGain = "outGain", level = "level", gate = "gate", gateMode = "gateMode",
                          lowCut = "lowCut", lcSlope = "lcSlope", hiCut = "hiCut", hcSlope = "hcSlope", shape = "shape", tone = "tone",
                          target = "target", shapeSpeed = "shapeSpeed", shapeBoost = "shapeBoost", shapeCut = "shapeCut", shapeDynamic = "shapeDynamic", shapeLo = "shapeLo", shapeHi = "shapeHi",
                          comp = "comp", compAuto = "compAuto", compChar = "compChar", deess = "deess", deessThresh = "deessThresh", deessMode = "deessMode", deessRange = "deessRange", deessLo = "deessLo", deessHi = "deessHi", deessBandS = "deessBandS", deessBand2 = "deessBand2", deessBandM = "deessBandM", bypass = "bypass", matchBypass = "matchBypass",
                          eqLow = "eqLow", eqMid = "eqMid", eqHigh = "eqHigh", eqLoHz = "eqLoHz", eqMidHz = "eqMidHz", eqHiHz = "eqHiHz", eqChar = "eqChar", eqAir = "eqAir", airMode = "airMode",
                          sat = "sat", satMode = "satMode", satLo = "satLo", satHi = "satHi", satTrim = "satTrim", satMix = "satMix", satQ = "satQ", delta = "delta", stereo = "stereo", stereoOn = "onStereo", stereoMode = "stereoMode", haasMs = "haasMs", dimOn = "onDim", dimType = "dimType", dimMode = "dimMode", dimRate = "dimRate", dimDepth = "dimDepth", dimFb = "dimFb", dimMix = "dimMix", dlyOn = "onDly", dlySync = "dlySync", dlyNote = "dlyNote", dlyMs = "dlyMs", dlyPing = "dlyPing", dlyFb = "dlyFb", dlyMix = "dlyMix", dlyPreLo = "dlyPreLo", dlyPreHi = "dlyPreHi", dlyPostLo = "dlyPostLo", dlyPostHi = "dlyPostHi", revOn = "onRev", revSize = "revSize", revDecay = "revDecay", revPre = "revPre", revDamp = "revDamp", revMix = "revMix", revPreLo = "revPreLo", revPreHi = "revPreHi", revPostLo = "revPostLo", revPostHi = "revPostHi", revSync = "revSync", revDecayNote = "revDecayNote", revPreNote = "revPreNote", eqCut = "eqCut", eqHcut = "eqHcut", tuneTime = "tuneTime", tuneMix = "tuneMix", tuneKey = "tuneKey", tuneScale = "tuneScale", tuneHum = "tuneHum", tuneFormant = "tuneFormant";
    // TUNE per-note: tuneNote0..11 on/off (pitch class from C), tuneBias0..11 None / Up / Down
    inline juce::String tuneNote (int pc) { return "tuneNote" + juce::String (pc); }
    inline juce::String tuneBias (int pc) { return "tuneBias" + juce::String (pc); }
    // RES per band (0, 1): res1Freq .. res2Rel
    inline constexpr const char* resKeys[6] = { "Freq", "Q", "Thr", "Range", "Atk", "Rel" };
    inline juce::String res (int band, int k) { return "res" + juce::String (band + 1) + resKeys[k]; }
    // LIMIT
    inline constexpr auto limStyle = "limStyle", limSpeed = "limSpeed", limAuto = "limAuto", limThr = "limThr", limCeil = "limCeil", limDrive = "limDrive", limClip = "limClip", limHard = "limHard";
    // per-module power (indexed by smpl::Module id)
    inline const char* moduleOn (int id)
    {
        static constexpr const char* n[] = { "onLowCut", "onGate", "onLevel", "onShape", "onComp", "onDeEss", "onEq", "onSat", "onComp2", "onDeEss2", "onEq2", "onSat2", "onTune", "onRes", "onLimit",
                                             "onStereo", "onDim", "onDly", "onRev", "onDim2" };   // effects: their existing on params
        static_assert (std::size (n) == smpl::kNumModules);
        return n[id];
    }
    // per-module delta on/off (automation-stable: a new module never shifts them): dltLowCut .. dltRes, plus dltAll
    inline constexpr auto deltaAll = "dltAll", deltaChain = "dltChain";
    inline juce::String deltaOn (int id) { return "dlt" + juce::String (moduleOn (id) + 2); }
}

inline constexpr float kHiCutOff = 19500.0f;   // FILTER LP at the top of its range = off
inline constexpr float kHcutOff = 19900.0f;   // EQ HCUT at the top of its range (20 kHz) = off

class SmplLvlProcessor final : public juce::AudioProcessor
{
public:
    SmplLvlProcessor();
    ~SmplLvlProcessor() override = default;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;

    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;   // keeps latency-aligned pass-through
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override;   // delay / reverb ring-out at the current settings
    std::atomic<double> lastBpm { 120.0 };

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    juce::AudioProcessorParameter* getBypassParameter() const override { return apvts.getParameter (ids::bypass); }

    juce::AudioProcessorValueTreeState apvts;
    std::atomic<float>* rawLcSlope = apvts.getRawParameterValue (ids::lcSlope);
    std::atomic<float>* rawHiCut = apvts.getRawParameterValue (ids::hiCut);
    std::atomic<float>* rawHcSlope = apvts.getRawParameterValue (ids::hcSlope);

    // Analyzer feed: mono input (before processing) and output, pushed by the audio thread, read by the editor.
    static constexpr int kSpecFifo = 1 << 15;
    juce::AbstractFifo specFifo { kSpecFifo };
    std::vector<float> specIn = std::vector<float> ((size_t) kSpecFifo), specOut = std::vector<float> ((size_t) kSpecFifo);
    std::atomic<bool> analyzerWanted { false };   // only fed while the editor is open
    double getSampleRateForUi() const { return getSampleRate() > 0 ? getSampleRate() : 48000.0; }

    // Signal-chain order (module ids from smpl::Module). Saved with the session; read lock-free by the audio thread.
    smpl::Order getOrder() const;
    void setOrder (const smpl::Order& o);   // message thread
    int addModule (int base, int pos = -1);  // returns the id added, -1 if it can't be
    void removeModule (int id);
    static juce::StringArray moduleParams (int id);
    // delta in effect: Delta All, else the first module whose delta is on, else the old Delta list (older sessions).
    // 0 off, 1 all, 2 + module id. setDelta (message thread) turns exactly one on and clears the list.
    int effectiveDelta() const;
    void setDelta (int v);
    smpl::Engine engine;

    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();

    // low-cut parameter mapping: 0..1 -> OFF / 20..400 Hz (log)
    static float lowCutHzFromNorm (float v) { return v < 0.01f ? 0.0f : 20.0f * std::pow (20.0f, v); }
    static float lowCutNormFromHz (float hz) { return hz < 20.0f ? 0.0f : std::log (hz / 20.0f) / std::log (20.0f); }

private:
    void run (juce::AudioBuffer<float>&, bool forceBypass);
    struct Raw
    {
        std::atomic<float>* inGain; std::atomic<float>* outGain; std::atomic<float>* level; std::atomic<float>* gate; std::atomic<float>* gateMode;
        std::atomic<float>* lowCut; std::atomic<float>* shape; std::atomic<float>* tone;
        std::atomic<float>* target; std::atomic<float>* shapeSpeed; std::atomic<float>* shapeBoost; std::atomic<float>* shapeCut; std::atomic<float>* shapeDynamic; std::atomic<float>* shapeLo; std::atomic<float>* shapeHi;
        std::atomic<float>* comp; std::atomic<float>* compAuto; std::atomic<float>* compChar;
        std::atomic<float>* deess; std::atomic<float>* deessThresh; std::atomic<float>* deessMode; std::atomic<float>* bypass; std::atomic<float>* matchBypass;
        std::atomic<float>* eqLow; std::atomic<float>* eqMid; std::atomic<float>* eqHigh; std::atomic<float>* eqLoHz; std::atomic<float>* eqMidHz; std::atomic<float>* eqHiHz; std::atomic<float>* eqChar;
        std::atomic<float>* sat; std::atomic<float>* satMode; std::atomic<float>* delta; std::atomic<float>* satLo; std::atomic<float>* satHi; std::atomic<float>* satTrim; std::atomic<float>* satMix; std::atomic<float>* eqAir; std::atomic<float>* airMode; std::atomic<float>* satQ;
    } raw {};
    std::atomic<float>* deX[2][6] {};   // range, lo, hi, band S / 2 / M
    std::atomic<float>* stereoAmt = nullptr; std::atomic<float>* stereoOn = nullptr;   // FX
    std::array<std::atomic<float>*, smpl::kNumModules> modOn {};
    struct Inst
    {
        std::atomic<float>* comp; std::atomic<float>* compAuto; std::atomic<float>* compChar; std::atomic<float>* deess; std::atomic<float>* deessThresh; std::atomic<float>* deessMode;
        std::atomic<float>* eqCut; std::atomic<float>* eqLow; std::atomic<float>* eqMid; std::atomic<float>* eqHigh; std::atomic<float>* eqLoHz; std::atomic<float>* eqMidHz; std::atomic<float>* eqHiHz;
        std::atomic<float>* eqChar; std::atomic<float>* eqAir; std::atomic<float>* airMode;
        std::atomic<float>* sat; std::atomic<float>* satMode; std::atomic<float>* satLo; std::atomic<float>* satHi; std::atomic<float>* satTrim; std::atomic<float>* satMix; std::atomic<float>* satQ;
        std::atomic<float>* eqHcut;
    } inst[2] {};
    std::atomic<float>* tTime = nullptr; std::atomic<float>* tMix = nullptr; std::atomic<float>* tKey = nullptr; std::atomic<float>* tScale = nullptr; std::atomic<float>* tHum = nullptr; std::atomic<float>* tFmt = nullptr;
    std::array<std::atomic<float>*, 12> tNote {}, tBias {};
    std::array<std::array<std::atomic<float>*, 6>, 2> resRaw {};
    std::array<std::atomic<float>*, 8> limRaw {};
    std::atomic<float>* dltAllRaw = nullptr; std::atomic<float>* dltChainRaw = nullptr; std::array<std::atomic<float>*, smpl::kNumModules> dltRaw {};
    static float cutHz (const Inst& r) { const float v = r.eqCut->load(); return v < 20 ? 0.0f : v; }
    static float hcutHz (const Inst& r) { const float v = r.eqHcut->load(); return v >= kHcutOff ? 0.0f : v; }
    // order for the audio thread: 5 bits per id in two words (12 + 8 slots), count in b's top bits; a sequence lock
    // keeps the two words consistent (one writer: the message thread)
    struct PackedOrder { uint64_t a = 0, b = 0; };
    std::atomic<uint64_t> ordA { pack (smpl::kDefaultOrder).a }, ordB { pack (smpl::kDefaultOrder).b };
    std::atomic<uint32_t> ordSeq { 0 };
    static PackedOrder pack (const smpl::Order& o)
    {
        PackedOrder v; v.b = (uint64_t) o.n << 56;
        for (int k = 0; k < o.n; ++k) { const uint64_t id = (uint64_t) o[(size_t) k] & 31; if (k < 12) v.a |= id << (5 * k); else v.b |= id << (5 * (k - 12)); }
        return v;
    }
    static smpl::Order unpack (PackedOrder v)
    {
        smpl::Order o; const int n = (int) ((v.b >> 56) & 31);
        for (int k = 0; k < n && k < smpl::kNumModules; ++k) o.push ((int) ((k < 12 ? v.a >> (5 * k) : v.b >> (5 * (k - 12))) & 31));
        return o;
    }
    void storeOrder (const smpl::Order& o)
    {
        const auto v = pack (o);
        ordSeq.fetch_add (1, std::memory_order_acq_rel);
        ordA.store (v.a, std::memory_order_release); ordB.store (v.b, std::memory_order_release);
        ordSeq.fetch_add (1, std::memory_order_acq_rel);
    }
    bool tryLoadPacked (PackedOrder& v) const
    {
        for (int i = 0; i < 64; ++i)
        {
            const uint32_t s0 = ordSeq.load (std::memory_order_acquire);
            if (s0 & 1) continue;
            v = { ordA.load (std::memory_order_acquire), ordB.load (std::memory_order_acquire) };
            if (ordSeq.load (std::memory_order_acquire) == s0) return true;
        }
        return false;
    }
    PackedOrder loadPacked() const { PackedOrder v; while (! tryLoadPacked (v)) {} return v; }
    smpl::Order audioOrder = smpl::kDefaultOrder;   // audio thread only: kept when a read meets a write in progress
    void loadOrderFromState();

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SmplLvlProcessor)
};
