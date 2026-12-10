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
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ids::lcSlope, 1 }, "Low Cut Slope", StringArray { "6 dB", "12 dB", "18 dB", "24 dB", "36 dB", "48 dB" }, 3));
    p.push_back (std::make_unique<P> (ParameterID { ids::hiCut, 1 }, "High Cut",
                                      NormalisableRange<float> (1000.0f, 20000.0f,
                                                                [] (float a, float b, float n) { return a * std::pow (b / a, n); },
                                                                [] (float a, float b, float v) { return jlimit (0.0f, 1.0f, std::log (jmax (a, v) / a) / std::log (b / a)); }),
                                      20000.0f,
                                      A().withStringFromValueFunction ([] (float v, int) { return v >= kHiCutOff ? String ("OFF") : String (v / 1000, 1) + " kHz"; })
                                         .withValueFromStringFunction ([] (const String& t) { const float v = t.getFloatValue(); return t.containsIgnoreCase ("off") ? 20000.0f : t.containsIgnoreCase ("k") || v < 100 ? v * 1000 : v; })));
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ids::hcSlope, 1 }, "High Cut Slope", StringArray { "6 dB", "12 dB", "18 dB", "24 dB", "36 dB", "48 dB" }, 3));
    p.push_back (std::make_unique<P> (ParameterID { ids::shape, 1 }, "Shape", NormalisableRange<float> (0, 100, 0.1f), 0.0f, A().withStringFromValueFunction (pct)));
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ids::tone, 1 }, "Shape Target", StringArray { "Brown", "Pink", "White", "Uni-Vox", "All Hits", "Country", "Electronic", "Latin", "Hip-Hop", "Pop", "Low", "Mid", "High" }, 1));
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
        p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { I (ids::compChar), 1 }, String ("Comp Character") + N, StringArray { "Classic", "76", "1B", "2B", "XV", "Pro" }, 0));
        p.push_back (std::make_unique<P> (ParameterID { I (ids::deess), 1 }, String ("De-Ess") + N, NormalisableRange<float> (0, 100, 0.1f), 0.0f, A().withStringFromValueFunction (pct)));
        p.push_back (std::make_unique<P> (ParameterID { I (ids::deessThresh), 1 }, String ("De-Ess Threshold") + N, NormalisableRange<float> (-60, 0, 0.1f), -35.0f,
                                          A().withStringFromValueFunction ([] (float v, int) { return String (v, 1) + " dB"; })));
        p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { I (ids::deessMode), 1 }, String ("De-Ess Mode") + N, StringArray { "Smart", "Smart 2", "Manual" }, 0));
        p.push_back (std::make_unique<P> (ParameterID { I (ids::deessRange), 1 }, String ("De-Ess Range") + N, NormalisableRange<float> (0, 24, 0.5f), 24.0f,
                                          A().withStringFromValueFunction ([] (float v, int) { return String (v, 1) + " dB"; })));
        { NormalisableRange<float> dl (2000, 10000), dh (6000, 16000); dl.setSkewForCentre (4500); dh.setSkewForCentre (10000);
          p.push_back (std::make_unique<P> (ParameterID { I (ids::deessLo), 1 }, String ("De-Ess Freq Lo") + N, dl, 4000.0f, A().withStringFromValueFunction (hzText)));
          p.push_back (std::make_unique<P> (ParameterID { I (ids::deessHi), 1 }, String ("De-Ess Freq Hi") + N, dh, 14000.0f, A().withStringFromValueFunction (hzText))); }
        p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { I (ids::deessBandS), 1 }, String ("De-Ess Smart Band") + N, StringArray { "Wide", "Split" }, 1));
        p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { I (ids::deessBand2), 1 }, String ("De-Ess Smart 2 Band") + N, StringArray { "Wide", "Split" }, 0));
        p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { I (ids::deessBandM), 1 }, String ("De-Ess Manual Band") + N, StringArray { "Wide", "Split" }, 0));
        NormalisableRange<float> cutR (0, 300); cutR.setSkewForCentre (80);
        p.push_back (std::make_unique<P> (ParameterID { I (ids::eqCut), 1 }, String ("EQ Cut") + N, cutR, 0.0f,
                                          A().withStringFromValueFunction ([] (float v, int) { return v < 20 ? String ("OFF") : String (roundToInt (v)) + " Hz"; })));
        {   // EQ HCUT: 12 dB/oct low-pass; fader up = lower cutoff (0 = 20 kHz = off, 1 = 2 kHz)
            NormalisableRange<float> r (2000.0f, 20000.0f,
                                        [] (float, float, float n) { return 20000.0f * std::pow (0.1f, n); },
                                        [] (float, float, float v) { return jlimit (0.0f, 1.0f, std::log10 (20000.0f / jmax (1.0f, v))); },
                                        [] (float, float, float v) { return jlimit (2000.0f, 20000.0f, v); });
            p.push_back (std::make_unique<P> (ParameterID { I (ids::eqHcut), 1 }, String ("EQ High Cut") + N, r, 20000.0f,
                                              A().withStringFromValueFunction ([] (float v, int) { return v >= kHcutOff ? String ("OFF") : String (v / 1000, 1) + " kHz"; })
                                                 .withValueFromStringFunction ([] (const String& t) { const float v = t.getFloatValue(); return t.containsIgnoreCase ("off") ? 20000.0f : t.containsIgnoreCase ("k") || v < 100 ? v * 1000 : v; })));
        }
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
                 StringArray { "Off", "All", "Low Cut", "Gate", "Level", "Shape", "Comp", "De-Ess", "EQ", "Sat", "Comp 2", "De-Ess 2", "EQ 2", "Sat 2", "Tune", "Res" }, 0));   // frozen: old sessions
    {   // per-module delta on/off: what the delta buttons write, and what to automate
        static const char* dn[] = { "Low Cut", "Gate", "Level", "Shape", "Comp", "De-Ess", "EQ", "Sat", "Comp 2", "De-Ess 2", "EQ 2", "Sat 2", "Tune", "Res", "Limit",
                                    "Stereo", "Dimension", "Delay", "Reverb", "Dimension 2" };
        static_assert (std::size (dn) == smpl::kNumModules);
        p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ids::deltaAll, 1 }, "Delta All", false));
        for (int id = 0; id < smpl::kNumModules; ++id)
            p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ids::deltaOn (id), 1 }, String ("Delta ") + dn[id], false));
    }
    {
        static const char* names[] = { "Low Cut On", "Gate On", "Level On", "Shape On", "Comp On", "De-Ess On", "EQ On", "Sat On", "Comp 2 On", "De-Ess 2 On", "EQ 2 On", "Sat 2 On", "Tune On", "Res On", "Limit On",
                                       "", "", "", "", "Dimension 2 On" };   // STEREO .. REVERB: created with the effects' params
        static_assert (std::size (names) == smpl::kNumModules);
        for (int id = 0; id < smpl::kNumModules; ++id)
            if (! smpl::isFx (id) || id == smpl::kDim2)
            p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ids::moduleOn (id), 1 }, names[id], true));
    }
    // TUNE
    p.push_back (std::make_unique<P> (ParameterID { ids::tuneTime, 1 }, "Tune Time", NormalisableRange<float> (0, 400, 0.1f, 0.4f), 25.0f, A().withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v)) + " ms"; })));   // glide of the correction
    p.push_back (std::make_unique<P> (ParameterID { ids::tuneMix, 1 }, "Tune Mix", NormalisableRange<float> (0, 100, 0.1f), 100.0f, A().withLabel ("%").withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v)); })));   // how much of the correction is applied
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ids::tuneKey, 1 }, "Tune Key", StringArray { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" }, 0));
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ids::tuneScale, 1 }, "Tune Scale", StringArray { "Chromatic", "Major", "Minor" }, 1));
    p.push_back (std::make_unique<P> (ParameterID { ids::tuneHum, 1 }, "Tune Humanize", NormalisableRange<float> (0, 100, 0.1f), 0.0f, A().withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v)); })));
    // RES: two dynamic cut bands
    for (int b = 0; b < 2; ++b)
    {
        const String N = "Res " + String (b + 1) + " ";
        NormalisableRange<float> fr (80.0f, 12000.0f,
                                     [] (float, float, float n) { return 80.0f * std::pow (150.0f, n); },
                                     [] (float, float, float v) { return jlimit (0.0f, 1.0f, std::log (jmax (80.0f, v) / 80.0f) / std::log (150.0f)); },
                                     [] (float, float, float v) { return jlimit (80.0f, 12000.0f, v); });
        auto hzT = [] (float v, int) { return v >= 1000 ? String (v / 1000, 2) + " kHz" : String (roundToInt (v)) + " Hz"; };
        auto dbT = [] (float v, int) { return String (v, 1) + " dB"; };
        auto msT = [] (float v, int) { return String (v, v < 10 ? 1 : 0) + " ms"; };
        NormalisableRange<float> qr (1, 16, 0.01f), ar (0.5f, 50, 0.01f), rr (10, 500, 0.1f);
        qr.setSkewForCentre (4); ar.setSkewForCentre (5); rr.setSkewForCentre (70);
        p.push_back (std::make_unique<P> (ParameterID { ids::res (b, 0), 1 }, N + "Freq", fr, b ? 3150.0f : 450.0f, A().withStringFromValueFunction (hzT)));
        p.push_back (std::make_unique<P> (ParameterID { ids::res (b, 1), 1 }, N + "Q", qr, 6.0f, A().withStringFromValueFunction ([] (float v, int) { return String (v, 1); })));
        p.push_back (std::make_unique<P> (ParameterID { ids::res (b, 2), 1 }, N + "Threshold", NormalisableRange<float> (0, 12, 0.1f), 3.0f, A().withStringFromValueFunction (dbT)));
        p.push_back (std::make_unique<P> (ParameterID { ids::res (b, 3), 1 }, N + "Range", NormalisableRange<float> (0, 9, 0.1f), 0.0f, A().withStringFromValueFunction (dbT)));
        p.push_back (std::make_unique<P> (ParameterID { ids::res (b, 4), 1 }, N + "Attack", ar, 3.3f, A().withStringFromValueFunction (msT)));
        p.push_back (std::make_unique<P> (ParameterID { ids::res (b, 5), 1 }, N + "Release", rr, 80.0f, A().withStringFromValueFunction (msT)));
    }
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
        // DIMENSION 2 (its on param is created with the module powers)
        ch ("dimType2", "Dimension 2 Type", { "Chorus", "Flanger", "Phaser" }, 0);
        ch ("dimMode2", "Dimension 2 Mode", { "Blend", "Vintage" }, 0);
        lin ("dimRate2", "Dimension 2 Rate", 0.05f, 10, 0.6f, " Hz", 1);
        lin ("dimDepth2", "Dimension 2 Depth", 0, 100, 40, "");
        lin ("dimFb2", "Dimension 2 Feedback", 0, 90, 0, "");
        lin ("dimMix2", "Dimension 2 Mix", 0, 100, 50, "");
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
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ids::tuneFormant, 1 }, "Tune Formant", true));   // last: keeps earlier parameter indices
    {
        static const char* nn[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        for (int i = 0; i < 12; ++i) p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ids::tuneNote (i), 1 }, String ("Tune Note ") + nn[i], true));
        for (int i = 0; i < 12; ++i) p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ids::tuneBias (i), 1 }, String ("Tune Bias ") + nn[i], StringArray { "None", "Up", "Down" }, 0));
    }
    {   // LIMIT
        auto dbT = [] (float v, int) { return String (v, 1) + " dB"; };
        p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ids::limStyle, 1 }, "Limit Style", StringArray { "Vocal", "Clip", "Hybrid" }, 0));
        p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ids::limSpeed, 1 }, "Limit Speed", StringArray { "Fast", "Medium", "Slow", "Ultra" }, 1));
        p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ids::limAuto, 1 }, "Limit Auto Gain", true));
        p.push_back (std::make_unique<P> (ParameterID { ids::limThr, 1 }, "Limit Threshold", NormalisableRange<float> (-48, 0, 0.1f), -12.0f, A().withStringFromValueFunction (dbT)));
        p.push_back (std::make_unique<P> (ParameterID { ids::limCeil, 1 }, "Limit Ceiling", NormalisableRange<float> (-48, 0, 0.1f), -1.0f, A().withStringFromValueFunction (dbT)));
        p.push_back (std::make_unique<P> (ParameterID { ids::limDrive, 1 }, "Limit Drive", NormalisableRange<float> (0, 24, 0.1f), 6.0f, A().withStringFromValueFunction (dbT)));
        p.push_back (std::make_unique<P> (ParameterID { ids::limClip, 1 }, "Limit Clip", NormalisableRange<float> (0, 12, 0.1f), 3.0f, A().withStringFromValueFunction (dbT)));
        p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ids::deltaChain, 1 }, "Delta Through Chain", false));
        p.push_back (std::make_unique<P> (ParameterID { ids::limHard, 1 }, "Limit Hard", NormalisableRange<float> (0, 100, 0.1f), 30.0f, A().withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v)) + "%"; })));
    }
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
    for (int i = 0; i < 2; ++i)
    {
        const char* d[6] = { ids::deessRange, ids::deessLo, ids::deessHi, ids::deessBandS, ids::deessBand2, ids::deessBandM };
        for (int k = 0; k < 6; ++k) deX[i][k] = apvts.getRawParameterValue (i ? String (d[k]) + "2" : String (d[k]));
    }
    for (int id = 0; id < smpl::kNumModules; ++id) modOn[(size_t) id] = apvts.getRawParameterValue (ids::moduleOn (id));
    for (int i = 0; i < 2; ++i)
    {
        auto g = [&] (const char* id) { return apvts.getRawParameterValue (i ? String (id) + "2" : String (id)); };
        inst[i] = { g (ids::comp), g (ids::compAuto), g (ids::compChar), g (ids::deess), g (ids::deessThresh), g (ids::deessMode),
                    g (ids::eqCut), g (ids::eqLow), g (ids::eqMid), g (ids::eqHigh), g (ids::eqLoHz), g (ids::eqMidHz), g (ids::eqHiHz), g (ids::eqChar), g (ids::eqAir), g (ids::airMode),
                    g (ids::sat), g (ids::satMode), g (ids::satLo), g (ids::satHi), g (ids::satTrim), g (ids::satMix), g (ids::satQ), g (ids::eqHcut) };
    }
    tTime = apvts.getRawParameterValue (ids::tuneTime); tMix = apvts.getRawParameterValue (ids::tuneMix); tKey = apvts.getRawParameterValue (ids::tuneKey); tScale = apvts.getRawParameterValue (ids::tuneScale); tHum = apvts.getRawParameterValue (ids::tuneHum); tFmt = apvts.getRawParameterValue (ids::tuneFormant);
    for (int i = 0; i < 12; ++i) { tNote[(size_t) i] = apvts.getRawParameterValue (ids::tuneNote (i)); tBias[(size_t) i] = apvts.getRawParameterValue (ids::tuneBias (i)); }
    stereoAmt = apvts.getRawParameterValue (ids::stereo); stereoOn = apvts.getRawParameterValue (ids::stereoOn);
    for (int b = 0; b < 2; ++b) for (int k = 0; k < 6; ++k) resRaw[(size_t) b][(size_t) k] = apvts.getRawParameterValue (ids::res (b, k));
    { int k = 0; for (auto id : { ids::limStyle, ids::limSpeed, ids::limAuto, ids::limThr, ids::limCeil, ids::limDrive, ids::limClip, ids::limHard }) limRaw[(size_t) k++] = apvts.getRawParameterValue (id); }
    dltAllRaw = apvts.getRawParameterValue (ids::deltaAll); dltChainRaw = apvts.getRawParameterValue (ids::deltaChain);
    for (int id = 0; id < smpl::kNumModules; ++id) dltRaw[(size_t) id] = apvts.getRawParameterValue (ids::deltaOn (id));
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
    p.lowCutSlope = (int) rawLcSlope->load();
    { const float h = rawHiCut->load(); p.hiCutHz = h >= kHiCutOff ? 0.0f : h; }
    p.hiCutSlope = (int) rawHcSlope->load();
    { PackedOrder v; if (tryLoadPacked (v)) audioOrder = unpack (v); p.order = audioOrder; }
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
    p.deessRange = deX[0][0]->load(); p.deessLo = deX[0][1]->load(); p.deessHi = deX[0][2]->load();
    for (int k = 0; k < 3; ++k) p.deessSplit[k] = deX[0][3 + k]->load() > 0.5f;
    p.eqLowDb = raw.eqLow->load(); p.eqMidDb = raw.eqMid->load(); p.eqHighDb = raw.eqHigh->load();
    p.eqLoHz = raw.eqLoHz->load(); p.eqMidHz = raw.eqMidHz->load(); p.eqHiHz = raw.eqHiHz->load(); p.eqMode = (int) raw.eqChar->load();
    p.eqAir = raw.eqAir->load() / 100.0f; p.airMode = (int) raw.airMode->load();
    p.satAmount = raw.sat->load() / 100.0f;
    p.satMode = (int) raw.satMode->load();
    p.satTrimDb = raw.satTrim->load(); p.satMix = raw.satMix->load() / 100.0f; p.satOS = 2 << (int) raw.satQ->load();
    p.satLoHz = raw.satLo->load(); p.satHiHz = raw.satHi->load();
    p.delta = effectiveDelta(); p.deltaChain = dltChainRaw->load() > 0.5f;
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
        if (auto* ph = getPlayHead()) if (auto pos = ph->getPosition()) if (auto b = pos->getBpm()) { f.bpm = *b; lastBpm = *b; }
    }
    // a switched-off module gets its neutral setting (bit-transparent, latency kept)
    const auto off = [this] (int id) { return modOn[(size_t) id]->load() < 0.5f; };
    if (off (smpl::kLowCut)) p.lowCutHz = p.hiCutHz = 0;
    if (off (smpl::kGate))   p.gateDb = -80;
    if (off (smpl::kLevel))  p.amount = 0;
    if (off (smpl::kShape))  p.shape = 0;
    if (off (smpl::kComp))   p.compDb = 0;
    if (off (smpl::kDeEss))  p.deessAmount = 0;
    if (off (smpl::kEq))     { p.eqLowDb = p.eqMidDb = p.eqHighDb = 0; p.eqMode = 0; p.eqAir = 0; }
    if (off (smpl::kSat))    p.satAmount = 0;
    p.eqCutHz = cutHz (inst[0]); p.eqHcutHz = hcutHz (inst[0]); if (off (smpl::kEq)) p.eqCutHz = p.eqHcutHz = 0;
    p.tuneTimeMs = tTime->load(); p.tuneMix = tMix->load() / 100.0f; p.tuneKey = (int) tKey->load(); p.tuneScale = (int) tScale->load(); p.tuneHum = tHum->load() / 100.0f; p.tuneFormant = tFmt->load() > 0.5f;
    p.tuneNoteMask = 0; for (int i = 0; i < 12; ++i) { if (tNote[(size_t) i]->load() > 0.5f) p.tuneNoteMask |= (1 << i); p.tuneBias[(size_t) i] = (int) tBias[(size_t) i]->load(); } p.tuneOn = ! off (smpl::kTune);
    for (int b = 0; b < 2; ++b)
    {
        auto& r = resRaw[(size_t) b]; auto& q = p.res[(size_t) b];
        q.hz = r[0]->load(); q.q = r[1]->load(); q.thrDb = r[2]->load(); q.rangeDb = off (smpl::kRes) ? 0.0 : (double) r[3]->load(); q.atkMs = r[4]->load(); q.relMs = r[5]->load();
    }
    {
        auto& L = p.limit; const auto& r = limRaw;
        L.on = ! off (smpl::kLimit); L.style = (int) r[0]->load(); L.speed = (int) r[1]->load(); L.autoGain = r[2]->load() > 0.5f;
        L.thrDb = r[3]->load(); L.ceilDb = r[4]->load(); L.driveDb = r[5]->load(); L.clipDb = r[6]->load(); L.hard = r[7]->load() / 100.0f;
    }
    smpl::Params p2 = p;   // second instances: same fields, their own values
    {
        auto v = [this] (const char* id) { return apvts.getRawParameterValue (String (id) + "2")->load(); };
        auto& f = p2.fx;
        f.dimOn = modOn[(size_t) smpl::kDim2]->load() > 0.5f; f.dimType = (int) v (ids::dimType); f.dimMode = (int) v (ids::dimMode);
        f.dimRate = v (ids::dimRate); f.dimDepth = v (ids::dimDepth) / 100; f.dimFb = v (ids::dimFb) / 100; f.dimMix = v (ids::dimMix) / 100;
    }
    {
        const auto& r = inst[1];
        p2.compDb = r.comp->load(); p2.compAutoGain = r.compAuto->load() > 0.5f; p2.compChar = (int) r.compChar->load();
        p2.deessAmount = r.deess->load() / 100.0f; p2.deessThreshDb = r.deessThresh->load(); p2.deessMode = (int) r.deessMode->load();
        p2.deessRange = deX[1][0]->load(); p2.deessLo = deX[1][1]->load(); p2.deessHi = deX[1][2]->load();
        for (int k = 0; k < 3; ++k) p2.deessSplit[k] = deX[1][3 + k]->load() > 0.5f;
        p2.eqCutHz = cutHz (r); p2.eqHcutHz = hcutHz (r);
        p2.eqLowDb = r.eqLow->load(); p2.eqMidDb = r.eqMid->load(); p2.eqHighDb = r.eqHigh->load();
        p2.eqLoHz = r.eqLoHz->load(); p2.eqMidHz = r.eqMidHz->load(); p2.eqHiHz = r.eqHiHz->load(); p2.eqMode = (int) r.eqChar->load();
        p2.eqAir = r.eqAir->load() / 100.0f; p2.airMode = (int) r.airMode->load();
        p2.satAmount = r.sat->load() / 100.0f; p2.satMode = (int) r.satMode->load();
        p2.satTrimDb = r.satTrim->load(); p2.satMix = r.satMix->load() / 100.0f; p2.satOS = 2 << (int) r.satQ->load(); p2.satLoHz = r.satLo->load(); p2.satHiHz = r.satHi->load();
        if (off (smpl::kComp2))  p2.compDb = 0;
        if (off (smpl::kDeEss2)) p2.deessAmount = 0;
        if (off (smpl::kEq2))    { p2.eqLowDb = p2.eqMidDb = p2.eqHighDb = 0; p2.eqMode = 0; p2.eqAir = 0; p2.eqCutHz = p2.eqHcutHz = 0; }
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
            // 1.1.6: TUNE speed (0..100) became a glide time in ms; older sessions are converted
            XmlElement* oldSpeed = nullptr; bool hasTime = false;
            for (auto* e : xml->getChildIterator())
            {
                if (e->getStringAttribute ("id") == "tuneSpeed") oldSpeed = e;
                if (e->getStringAttribute ("id") == ids::tuneTime) hasTime = true;
            }
            if (oldSpeed != nullptr && ! hasTime)
            {
                const double s = jlimit (0.0, 1.0, oldSpeed->getDoubleAttribute ("value") / 100);
                auto* t = xml->createNewChildElement ("PARAM"); t->setAttribute ("id", ids::tuneTime); t->setAttribute ("value", 400 * (1 - s) * (1 - s));
            }
            apvts.replaceState (ValueTree::fromXml (*xml));
            loadOrderFromState();
        }
}

// Tail: the delay's repeats down to -60 dB and the reverb's T60 plus pre-delay, so hosts don't cut them off
double SmplLvlProcessor::getTailLengthSeconds() const
{
    auto v = [this] (const char* id) { auto* p = apvts.getRawParameterValue (id); return p != nullptr ? (double) p->load() : 0.0; };
    const double qs = 60.0 / jlimit (20.0, 400.0, lastBpm.load());
    double t = 0;
    const auto o = getOrder();
    if (v (ids::dlyOn) > 0.5 && o.has (smpl::kDelay))
    {
        const double d = v (ids::dlySync) > 0.5 ? smpl::fx::noteQuarters ((int) v (ids::dlyNote)) * qs : v (ids::dlyMs) * 1e-3;
        const double fb = jlimit (0.0, 0.95, v (ids::dlyFb) / 100);
        const double repeats = fb > 1e-3 ? std::log (1e-3) / std::log (fb) : 0.0;
        t = jmax (t, d * (repeats + 1));
    }
    if (v (ids::revOn) > 0.5 && o.has (smpl::kReverb))
    {
        const bool sync = v (ids::revSync) > 0.5;
        const double t60 = sync ? smpl::fx::decayNoteQuarters ((int) v (ids::revDecayNote)) * qs : v (ids::revDecay);
        const double pre = sync ? smpl::fx::preNoteQuarters ((int) v (ids::revPreNote)) * qs : v (ids::revPre) * 1e-3;
        t = jmax (t, jlimit (0.1, 30.0, t60) + pre);
    }
    return t > 0 ? jmin (60.0, t + 0.1) : 0.0;
}

smpl::Order SmplLvlProcessor::getOrder() const { return unpack (loadPacked()); }

void SmplLvlProcessor::setOrder (const smpl::Order& o)
{
    if (! smpl::Engine::validOrder (o)) return;
    storeOrder (o);
    String s;
    for (int id : o) s << id << ",";
    apvts.state.setProperty ("order", s.dropLastCharacters (1), nullptr);
    apvts.state.setProperty ("orderV", 3, nullptr);   // 3: effects are chain modules (1.1.29)
    setLatencySamples (engine.latencyFor (o));   // changes only when TUNE joins or leaves the chain
}

// parameter ids that belong to a module (base ids; the second instance adds "2")
StringArray SmplLvlProcessor::moduleParams (int id)
{
    StringArray a;
    switch (smpl::baseModule (id))
    {
        case smpl::kLowCut: a = { ids::lowCut, ids::lcSlope, ids::hiCut, ids::hcSlope }; break;
        case smpl::kGate:   a = { ids::gate, ids::gateMode }; break;
        case smpl::kLevel:  a = { ids::level, ids::target }; break;
        case smpl::kShape:  a = { ids::shape, ids::tone, ids::shapeSpeed, ids::shapeBoost, ids::shapeCut, ids::shapeDynamic, ids::shapeLo, ids::shapeHi }; break;
        case smpl::kComp:   a = { ids::comp, ids::compAuto, ids::compChar }; break;
        case smpl::kDeEss:  a = { ids::deess, ids::deessThresh, ids::deessMode, ids::deessRange, ids::deessLo, ids::deessHi, ids::deessBandS, ids::deessBand2, ids::deessBandM }; break;
        case smpl::kEq:     a = { ids::eqCut, ids::eqHcut, ids::eqLow, ids::eqMid, ids::eqHigh, ids::eqLoHz, ids::eqMidHz, ids::eqHiHz, ids::eqChar, ids::eqAir, ids::airMode }; break;
        case smpl::kTune:   a = { ids::tuneTime, ids::tuneMix, ids::tuneKey, ids::tuneScale, ids::tuneHum, ids::tuneFormant }; for (int i = 0; i < 12; ++i) { a.add (ids::tuneNote (i)); a.add (ids::tuneBias (i)); } break;
        case smpl::kSat:    a = { ids::sat, ids::satMode, ids::satLo, ids::satHi, ids::satTrim, ids::satMix, ids::satQ }; break;
        case smpl::kRes:    for (int b = 0; b < 2; ++b) for (int k = 0; k < 6; ++k) a.add (ids::res (b, k)); break;
        case smpl::kLimit:  a = { ids::limStyle, ids::limSpeed, ids::limAuto, ids::limThr, ids::limCeil, ids::limDrive, ids::limClip, ids::limHard }; break;
        case smpl::kStereo: a = { ids::stereo, ids::stereoMode, ids::haasMs }; break;
        case smpl::kDim:    a = { ids::dimType, ids::dimMode, ids::dimRate, ids::dimDepth, ids::dimFb, ids::dimMix }; break;
        case smpl::kDelay:  a = { ids::dlySync, ids::dlyNote, ids::dlyMs, ids::dlyPing, ids::dlyFb, ids::dlyMix, ids::dlyPreLo, ids::dlyPreHi, ids::dlyPostLo, ids::dlyPostHi }; break;
        case smpl::kReverb: a = { ids::revSize, ids::revDecay, ids::revPre, ids::revDamp, ids::revMix, ids::revPreLo, ids::revPreHi, ids::revPostLo, ids::revPostHi, ids::revSync, ids::revDecayNote, ids::revPreNote }; break;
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
    if (auto* q = apvts.getParameter (ids::moduleOn (id))) { q->beginChangeGesture(); q->setValueNotifyingHost (1.0f); q->endChangeGesture(); }   // effects' on params default off
    smpl::Order n;
    pos = pos < 0 || pos > o.n ? o.n : pos;
    for (int k = 0; k <= o.n; ++k) { if (k == pos) n.push (id); if (k < o.n) n.push (o[(size_t) k]); }
    setOrder (n);
    return id;
}

// remove a module; removing the first of a pair promotes the second (its settings move to the first's parameters)
int SmplLvlProcessor::effectiveDelta() const
{
    if (dltAllRaw->load() > 0.5f) return 1;
    for (int id = 0; id < smpl::kNumModules; ++id) if (dltRaw[(size_t) id]->load() > 0.5f) return 2 + id;
    return (int) raw.delta->load();
}

void SmplLvlProcessor::setDelta (int v)
{
    auto set = [] (juce::RangedAudioParameter* q, float norm) { if (q != nullptr && q->getValue() != norm) { q->beginChangeGesture(); q->setValueNotifyingHost (norm); q->endChangeGesture(); } };
    set (apvts.getParameter (ids::delta), 0.0f);   // the old list only plays sessions saved before the per-module params
    set (apvts.getParameter (ids::deltaAll), v == 1 ? 1.0f : 0.0f);
    for (int id = 0; id < smpl::kNumModules; ++id) set (apvts.getParameter (ids::deltaOn (id)), v == 2 + id ? 1.0f : 0.0f);
}

void SmplLvlProcessor::removeModule (int id)
{
    auto o = getOrder();
    if (! o.has (id)) return;
    const int second = smpl::secondOf (id);
    const int dsel = effectiveDelta();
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
    auto prop = apvts.state.getProperty ("order", "<none>").toString();
    if (prop == "<none>") { String d; for (int id : smpl::kDefaultOrder) d << id << ","; prop = d.dropLastCharacters (1); apvts.state.setProperty ("orderV", 2, nullptr); }
    auto t = StringArray::fromTokens (prop, ",", "");
    t.removeEmptyStrings();
    if (apvts.state.getProperty ("orderV", 0).operator int() < 2)   // sessions from before the modular chain (fixed lists)
    {
        if (t.size() == 5) t.insert (jmax (0, t.indexOf ("4")), "5");   // before the de-esser: put it before COMP
        if (t.size() == 6) { t.add ("6"); t.add ("7"); }                    // before EQ and SAT: add them at the end
    }
    smpl::Order o;
    for (auto& v : t) o.push (v.getIntValue());
    if (apvts.state.getProperty ("orderV", 0).operator int() < 3)   // before 1.1.29 the effects ran after the chain: switched-on ones join at its end
    {
        auto on = [this] (const char* id) { for (const auto& c : apvts.state) if (c.getProperty ("id").toString() == id) return (double) c.getProperty ("value") > 0.5; return false; };
        for (int fx : { smpl::kStereo, smpl::kDim, smpl::kDelay, smpl::kReverb })
            if (on (ids::moduleOn (fx)) && ! o.has (fx)) o.push (fx);
        if (smpl::Engine::validOrder (o)) { setOrder (o); return; }
    }
    if (smpl::Engine::validOrder (o)) storeOrder (o);
    setLatencySamples (engine.latencyFor (getOrder()));
}

AudioProcessorEditor* SmplLvlProcessor::createEditor() { return new SmplLvlEditor (*this); }

AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new SmplLvlProcessor(); }
