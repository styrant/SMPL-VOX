#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include "SmplLvlDSP.h"

namespace ids
{
    inline constexpr auto inGain = "inGain", outGain = "outGain", level = "level", gate = "gate", gateMode = "gateMode",
                          lowCut = "lowCut", shape = "shape", tone = "tone",
                          target = "target", shapeSpeed = "shapeSpeed", shapeBoost = "shapeBoost", shapeCut = "shapeCut", shapeDynamic = "shapeDynamic", shapeLo = "shapeLo", shapeHi = "shapeHi",
                          comp = "comp", compAuto = "compAuto", compChar = "compChar", deess = "deess", deessThresh = "deessThresh", deessMode = "deessMode", bypass = "bypass", matchBypass = "matchBypass",
                          eqLow = "eqLow", eqMid = "eqMid", eqHigh = "eqHigh", eqLoHz = "eqLoHz", eqMidHz = "eqMidHz", eqHiHz = "eqHiHz", eqChar = "eqChar", eqAir = "eqAir", airMode = "airMode",
                          sat = "sat", satMode = "satMode", satLo = "satLo", satHi = "satHi", satTrim = "satTrim", satMix = "satMix", satQ = "satQ", delta = "delta", stereo = "stereo", stereoOn = "onStereo", stereoMode = "stereoMode", haasMs = "haasMs", dimOn = "onDim", dimType = "dimType", dimMode = "dimMode", dimRate = "dimRate", dimDepth = "dimDepth", dimFb = "dimFb", dimMix = "dimMix", dlyOn = "onDly", dlySync = "dlySync", dlyNote = "dlyNote", dlyMs = "dlyMs", dlyPing = "dlyPing", dlyFb = "dlyFb", dlyMix = "dlyMix", dlyPreLo = "dlyPreLo", dlyPreHi = "dlyPreHi", dlyPostLo = "dlyPostLo", dlyPostHi = "dlyPostHi", revOn = "onRev", revSize = "revSize", revDecay = "revDecay", revPre = "revPre", revDamp = "revDamp", revMix = "revMix", revPreLo = "revPreLo", revPreHi = "revPreHi", revPostLo = "revPostLo", revPostHi = "revPostHi", revSync = "revSync", revDecayNote = "revDecayNote", revPreNote = "revPreNote", eqCut = "eqCut", tuneSpeed = "tuneSpeed", tuneKey = "tuneKey", tuneScale = "tuneScale", tuneHum = "tuneHum";
    // per-module power (indexed by smpl::Module id)
    inline const char* moduleOn (int id)
    {
        static constexpr const char* n[] = { "onLowCut", "onGate", "onLevel", "onShape", "onComp", "onDeEss", "onEq", "onSat", "onComp2", "onDeEss2", "onEq2", "onSat2", "onTune" };
        return n[id];
    }
}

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
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    juce::AudioProcessorParameter* getBypassParameter() const override { return apvts.getParameter (ids::bypass); }

    juce::AudioProcessorValueTreeState apvts;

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
    std::atomic<float>* stereoAmt = nullptr; std::atomic<float>* stereoOn = nullptr;   // FX
    std::array<std::atomic<float>*, smpl::kNumModules> modOn {};
    struct Inst
    {
        std::atomic<float>* comp; std::atomic<float>* compAuto; std::atomic<float>* compChar; std::atomic<float>* deess; std::atomic<float>* deessThresh; std::atomic<float>* deessMode;
        std::atomic<float>* eqCut; std::atomic<float>* eqLow; std::atomic<float>* eqMid; std::atomic<float>* eqHigh; std::atomic<float>* eqLoHz; std::atomic<float>* eqMidHz; std::atomic<float>* eqHiHz;
        std::atomic<float>* eqChar; std::atomic<float>* eqAir; std::atomic<float>* airMode;
        std::atomic<float>* sat; std::atomic<float>* satMode; std::atomic<float>* satLo; std::atomic<float>* satHi; std::atomic<float>* satTrim; std::atomic<float>* satMix; std::atomic<float>* satQ;
    } inst[2] {};
    std::atomic<float>* tSpeed = nullptr; std::atomic<float>* tKey = nullptr; std::atomic<float>* tScale = nullptr; std::atomic<float>* tHum = nullptr;
    static float cutHz (const Inst& r) { const float v = r.eqCut->load(); return v < 20 ? 0.0f : v; }
    // order: 4 bits per id (12 slots) + count in the top bits
    std::atomic<uint64_t> orderPacked { pack (smpl::kDefaultOrder) };
    static uint64_t pack (const smpl::Order& o) { uint64_t v = (uint64_t) o.n << 56; for (int k = 0; k < o.n; ++k) v |= (uint64_t) o[(size_t) k] << (4 * k); return v; }
    static smpl::Order unpack (uint64_t v) { smpl::Order o; const int n = (int) (v >> 56); for (int k = 0; k < n && k < smpl::kNumModules; ++k) o.push ((int) ((v >> (4 * k)) & 15)); return o; }
    void loadOrderFromState();

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SmplLvlProcessor)
};
