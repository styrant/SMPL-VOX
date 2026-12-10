// SMPL-LVL DSP engine. Plain C++17, no JUCE dependency, so it can be tested standalone.
//
// Signal path:  in gain -> low cut (pre) -> tone shaper -> leveller -> low cut (post) -> out gain
//
// Leveller behaviour was measured from the reference plugin (see analysis/FINDINGS.md):
//   - K-weighting-style RMS detector (~50 ms), calibrated with self-fed pink noise so that
//     pink at -18 dBFS RMS reads -18 dB (with a -1.7 dB fit to the reference renders)
//   - fixed 3:1 toward the target (default -18 dB), max +14 dB boost
//   - instant attack, 4 dB/s release
//   - gate: below threshold gain = -24 + 12 * amount dB, opens instantly, closes at 30 dB/s
//   - amount scales the gain in dB; amount 0 = leveller off
#pragma once

#include "SmplDeEss.h"
#include "SmplEqSat.h"
#include "SmplTune.h"
#include "SmplFx.h"
#include "SmplLimit.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <vector>

namespace smpl
{

constexpr double kPi = 3.14159265358979323846;

struct Biquad
{
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    double z1 = 0, z2 = 0;

    void reset() { z1 = z2 = 0; }

    inline double run (double x)
    {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }

    void set (double nb0, double nb1, double nb2, double a0, double na1, double na2)
    {
        b0 = nb0 / a0; b1 = nb1 / a0; b2 = nb2 / a0; a1 = na1 / a0; a2 = na2 / a0;
    }

    void highPass (double sr, double f, double q)
    {
        const double w = 2 * kPi * f / sr, c = std::cos (w), al = std::sin (w) / (2 * q);
        set ((1 + c) / 2, -(1 + c), (1 + c) / 2, 1 + al, -2 * c, 1 - al);
    }

    void lowPass (double sr, double f, double q)
    {
        const double w = 2 * kPi * f / sr, c = std::cos (w), al = std::sin (w) / (2 * q);
        set ((1 - c) / 2, 1 - c, (1 - c) / 2, 1 + al, -2 * c, 1 - al);
    }

    void highPass1 (double sr, double f) { const double k = std::tan (kPi * f / sr); set (1, -1, 0, 1 + k, k - 1, 0); }   // 6 dB/oct
    void lowPass1 (double sr, double f)  { const double k = std::tan (kPi * f / sr); set (k, k, 0, 1 + k, k - 1, 0); }

    void bandPass (double sr, double f, double q)
    {
        const double w = 2 * kPi * f / sr, c = std::cos (w), al = std::sin (w) / (2 * q);
        set (al, 0, -al, 1 + al, -2 * c, 1 - al);
    }

    void highShelf (double sr, double f, double db, double q)
    {
        const double A = std::pow (10.0, db / 40), w = 2 * kPi * f / sr, c = std::cos (w);
        const double al = std::sin (w) / (2 * q), s = 2 * std::sqrt (A) * al;
        set (A * ((A + 1) + (A - 1) * c + s), -2 * A * ((A - 1) + (A + 1) * c), A * ((A + 1) + (A - 1) * c - s),
             (A + 1) - (A - 1) * c + s, 2 * ((A - 1) - (A + 1) * c), (A + 1) - (A - 1) * c - s);
    }

    void peak (double sr, double f, double db, double q)
    {
        const double A = std::pow (10.0, db / 40), w = 2 * kPi * f / sr, c = std::cos (w), al = std::sin (w) / (2 * q);
        set (1 + al * A, -2 * c, 1 - al * A, 1 + al / A, -2 * c, 1 - al / A);
    }
};

// Small deterministic noise generators used for self-calibration.
struct Rng
{
    uint32_t s = 0x1234567u;
    inline double next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return (s / 4294967295.0) * 2.0 - 1.0; }
};

struct PinkGen   // Paul Kellett's refined pink filter
{
    Rng r; double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;
    inline double next()
    {
        const double w = r.next();
        b0 = .99886 * b0 + w * .0555179; b1 = .99332 * b1 + w * .0750759; b2 = .969 * b2 + w * .153852;
        b3 = .8665 * b3 + w * .3104856;  b4 = .55 * b4 + w * .5329522;    b5 = -.7616 * b5 - w * .016898;
        const double p = b0 + b1 + b2 + b3 + b4 + b5 + b6 + w * .5362; b6 = w * .115926; return p;
    }
};

// RES: two cut-only dynamic bells. Each band compares its narrow-band level with the level around it (a ~2-octave band
// minus the narrow band), corrected so pink noise reads 0 dB; the excess over the threshold is cut, at most Range dB. No lookahead, no latency.
struct ResBand { double hz = 450, q = 6, thrDb = 3, rangeDb = 0, atkMs = 3.3, relMs = 80; };
class ResEq
{
public:
    static constexpr int kBands = 2, kMaxCh = 2, kSub = 16;
    static constexpr double kWideQ = 0.7, kGateDb = -60;

    void prepare (double sampleRate) { sr = sampleRate; pA = std::exp (-1.0 / (0.01 * sr)); reset(); }
    void reset()
    {
        for (auto& b : st) { b.nb.reset(); b.wb.reset(); for (auto& f : b.cut) { f = Biquad(); } b.pn = b.pw = 0; b.gr = 0; b.grSet = 0; b.cnt = 0; b.init = false; }
    }
    double reductionDb (int k) const { return st[k].gr; }

    // pink power through a constant-peak band-pass of quality q, up to a constant: integral of |H|^2 / f
    static double pinkPow (double q)
    {
        const double b = 2 - 1 / (q * q), d = std::sqrt (4 - b * b);
        return (1 / (2 * q * q)) * (2 / d) * (kPi / 2 + std::atan (b / d));
    }

    inline void process (double* x, int numCh, const ResBand* p)
    {
        double m = 0; for (int c = 0; c < numCh; ++c) m += x[c]; m /= numCh;
        for (int k = 0; k < kBands; ++k)
        {
            auto& b = st[k];
            if (--b.cnt <= 0) { b.cnt = kSub; update (b, p[k]); }
            const double n = b.nb.run (m), w = b.wb.run (m);
            b.pn = pA * b.pn + (1 - pA) * n * n; b.pw = pA * b.pw + (1 - pA) * w * w;
            if (b.grSet > 1e-4) for (int c = 0; c < numCh; ++c) x[c] = b.cut[c].run (x[c]);
        }
    }

private:
    struct St { Biquad nb, wb, cut[kMaxCh]; double pn = 0, pw = 0, gr = 0, grSet = 0, hz = 450, q = 6, pinkCorr = 0; int cnt = 0; bool init = false; };
    void update (St& b, const ResBand& p)
    {
        const double hzT = std::min (std::max (p.hz, 20.0), 0.45 * sr), qT = std::min (std::max (p.q, 0.8), 20.0);
        const bool first = ! b.init;
        if (first) { b.hz = hzT; b.q = qT; b.init = true; }
        const double hz0 = b.hz, q0 = b.q;
        b.hz *= std::pow (hzT / b.hz, 0.06); b.q += 0.06 * (qT - b.q);   // ~6 ms glide
        const bool moved = first || std::abs (b.hz / hz0 - 1) > 1e-5 || std::abs (b.q - q0) > 1e-4;
        if (moved) { b.nb.bandPass (sr, b.hz, b.q); b.wb.bandPass (sr, b.hz, kWideQ); b.pinkCorr = 10 * std::log10 (pinkPow (b.q) / (pinkPow (kWideQ) - pinkPow (b.q))); }
        const double lw = 10 * std::log10 (b.pw + 1e-20);
        const double sur = std::max (b.pw - b.pn, 1e-3 * b.pw);   // around the band, without it
        const double ex = 10 * std::log10 ((b.pn + 1e-20) / (sur + 1e-20)) - b.pinkCorr;
        const double tgt = lw < kGateDb || p.rangeDb <= 0 ? 0.0 : std::min (std::max (ex - p.thrDb, 0.0), p.rangeDb);
        const double ms = tgt > b.gr ? p.atkMs : p.relMs;
        b.gr = tgt + (b.gr - tgt) * std::exp (-kSub / (std::max (0.1, ms) * 1e-3 * sr));
        if (moved || std::abs (b.gr - b.grSet) > 0.005)
        {
            b.grSet = b.gr < 1e-4 ? 0.0 : b.gr;
            if (b.grSet > 0) for (auto& f : b.cut) f.peak (sr, b.hz, -b.grSet, b.q);
            else for (auto& f : b.cut) f.reset();
        }
    }
    double sr = 48000, pA = 0.99;
    St st[kBands];
};

// Ids 8..11 are the second instance of COMP / DE-ESS / EQ / SAT; 15..18 the effects (stereo only), 19 the second DIMENSION.
enum Module { kLowCut = 0, kGate = 1, kLevel = 2, kShape = 3, kComp = 4, kDeEss = 5, kEq = 6, kSat = 7,
              kComp2 = 8, kDeEss2 = 9, kEq2 = 10, kSat2 = 11, kTune = 12, kRes = 13, kLimit = 14,
              kStereo = 15, kDim = 16, kDelay = 17, kReverb = 18, kDim2 = 19, kNumModules = 20 };
constexpr int baseModule (int id) { return id == kComp2 ? kComp : id == kDeEss2 ? kDeEss : id == kEq2 ? kEq : id == kSat2 ? kSat : id == kDim2 ? kDim : id; }
constexpr int instanceOf (int id) { return (id >= kComp2 && id <= kSat2) || id == kDim2 ? 1 : 0; }
constexpr int secondOf (int id) { return id == kComp ? kComp2 : id == kDeEss ? kDeEss2 : id == kEq ? kEq2 : id == kSat ? kSat2 : id == kDim ? kDim2 : -1; }
constexpr bool isFx (int id) { return id >= kStereo && id <= kDim2; }

// Variable-length chain: n module ids in signal order, each id at most once.
struct Order
{
    std::array<int, kNumModules> id {};
    int n = 0;
    constexpr Order() = default;
    constexpr Order (std::initializer_list<int> l) { for (int v : l) id[(size_t) n++] = v; }
    int* begin() { return id.data(); }             int* end() { return id.data() + n; }
    const int* begin() const { return id.data(); } const int* end() const { return id.data() + n; }
    int& operator[] (size_t k) { return id[k]; }   int operator[] (size_t k) const { return id[k]; }
    int size() const { return n; }
    void push (int v) { if (n < kNumModules) id[(size_t) n++] = v; }
    bool has (int v) const { for (int k = 0; k < n; ++k) if (id[(size_t) k] == v) return true; return false; }
    bool operator== (const Order& o) const { if (n != o.n) return false; for (int k = 0; k < n; ++k) if (id[(size_t) k] != o.id[(size_t) k]) return false; return true; }
    bool operator!= (const Order& o) const { return ! (*this == o); }
};
constexpr Order kDefaultOrder { kLowCut, kLevel, kShape, kDeEss, kRes, kComp, kEq };

// FILTER slopes 6/12/18/24/36/48 dB/oct: number of 2nd-order sections (Q .707) and whether a 1st-order one is added
inline void slopeSections (int idx, int& nb, bool& odd)
{
    static constexpr int N[6] = { 0, 1, 1, 2, 3, 4 };
    static constexpr bool O[6] = { true, false, true, false, false, false };
    idx = idx < 0 ? 0 : idx > 5 ? 5 : idx; nb = N[idx]; odd = O[idx];
}

struct Params
{
    float inGainDb = 0, outGainDb = 0;
    float amount = 0.5f;        // 0..1 leveller
    float gateDb = -80;         // <= -80 = off
    int   gateMode = 0;         // 0 Smooth, 1 Hard
    float lowCutHz = 0;         // 0 = off
    int   lowCutSlope = 3;      // FILTER HP slope index (slopeSections), 3 = 24 dB/oct
    float hiCutHz = 0;          // FILTER LP, 0 = off
    int   hiCutSlope = 3;
    Order order = kDefaultOrder;   // module ids in signal order (see Module)
    float deessAmount = 0;        // smart mode, 0..1
    float deessThreshDb = -35;    // manual mode
    int   deessMode = 0;          // 0 Smart (spectral), 1 Smart 2 (fitted wideband), 2 Manual (threshold)
    float deessRange = 24, deessLo = 4000, deessHi = 14000;   // max reduction (>= 24 none), sibilance band
    bool  deessSplit[3] { true, false, false };               // per mode: band only vs wideband
    float eqCutHz = 0;            // EQ CUT high-pass, 0 = off
    float eqHcutHz = 0;           // EQ HCUT low-pass, 0 = off
    float eqLowDb = 0, eqMidDb = 0, eqHighDb = 0, eqLoHz = 120, eqMidHz = 1500, eqHiHz = 5500;
    int   eqMode = 0;
    float eqAir = 0;              // 0..1 dynamic top-end lift (EQ module)
    int   airMode = 0;            // 0 Air 1 (top full, presence half), 1 Air 2 (presence full, top half), 2 Modern, 3 Vintage           // 0 Clean (plain shelf), 1 Smooth (HIGH boost rises half as much around 6.75 kHz), 2 Vintage (Smooth + 6 dB/oct low-pass at 18 kHz)
    float satAmount = 0;          // 0..1
    float satLoHz = 60, satHiHz = 20000;   // SAT only drives this band; below/above pass through clean
    float satTrimDb = 0;          // drive into the SAT curve (level-neutral)
    float satMix = 1;             // 0..1 wet/dry
    int   satOS = 4;              // oversampling 2, 4 or 8
    int   satMode = 0;            // 0 clean (fitted), 1 even, 2 odd, 3 crush, 4 tube (fitted, odd-only), 5 class A (fitted: level stage + bias + tone), 6 model B (same, A-Class Rec)
    float shape = 0;            // 0..1
    int   tone = 1;             // 0 brown, 1 pink, 2 white, 3 Uni-Vox, 4..12 genres (All Hits .. High)
    float targetDb = -18;
    float shapeSpeedS = 0.4f;
    float shapeBoostDb = 6, shapeCutDb = 6;   // most the shaper may boost / cut a band
    float shapeLoHz = 20, shapeHiHz = 20000;   // bands outside this range are left untouched
    bool  shapeDynamic = false; // false = learn the average and apply a slow, near-static EQ
    float compDb = 0;           // one-knob compressor amount (dB of drive into the curve); 0 = off
    bool  compAutoGain = true;  // remove the compressor's built-in makeup and hold the loudness steady
    int   compChar = 0;         // 0 = Classic (original one-knob curve), 1 = 76 (FET-style median), 2 = 1B (fast tube opto-style), 3 = 2B (slower attack), 4 = XV (fast one-knob vocal comp), 5 = Pro (soft-knee vocal comp, threshold = -amount)
    bool  bypass = false;
    bool  matchedBypass = false;  // hear the dry input at the processed loudness (processing keeps running)
    int   delta = 0;              // 0 off, 1 whole plugin (processed - dry), 2 + module id: that module's output - its input
    bool  deltaChain = false;     // module delta: the delta replaces the signal and runs through the rest of the chain and FX
    float tuneTimeMs = 25.0f, tuneMix = 1.0f, tuneHum = 0.0f; int tuneKey = 0, tuneScale = 1; bool tuneOn = true, tuneFormant = true;   // TUNE
    int tuneNoteMask = 0xfff; std::array<int, 12> tuneBias {};   // TUNE per note: allowed pitch classes; bias 0 none, 1 up, 2 down
    std::array<ResBand, 2> res { ResBand { 450 }, ResBand { 3150 } };   // RES bands (rangeDb 0 = band idle)
    LimitParams limit;            // LIMIT (style Vocal / Clip / Hybrid)
    float stereoWidth = 0;        // FX: STEREO amount 0..1 (0 = off), after the module chain
    smpl::fx::Params fx;          // FX: STEREO Haas, DIMENSION, DELAY, REVERB (after STEREO)
};

class Engine
{
public:
    static constexpr int kMaxCh = 2;
    static constexpr int kMaxBands = 8;
    static constexpr double kRatioSlope = 0.6621;     // ~3:1 toward the target
    static constexpr double kMaxBoost = 14.0;
    static constexpr double kCalFit = -4.65;         // pink-noise calibration, fitted to reference captures

    // Telemetry for the UI (written on the audio thread, read on the message thread).
    struct Telemetry
    {
        std::atomic<float> inDb { -120 }, outDb { -120 }, detDb { -120 }, gainDb { 0 }, compGr { 0 }, compGain { 0 }, deessGr { 0 }, compGr2 { 0 }, compGain2 { 0 }, deessGr2 { 0 }, resGr1 { 0 }, resGr2 { 0 }, limPk { -120 }, limGr { 0 }, limClip { 0 }, tuneHz { 0 }, tuneCents { 0 }, inPk { -120 }, outPk { -120 };
        std::atomic<bool>  inClip { false }, outClip { false };   // set on a sample >= -0.01 dBFS; the UI clears them
        std::atomic<bool>  gated { false }, shaperOn { false };
        std::atomic<int>   numBands { 0 };
        std::array<std::atomic<float>, kMaxBands> band {};
        std::array<float, kMaxBands> bandHz {};
    } tele;

    void prepare (double sampleRate)
    {
        sr = sampleRate;
        det[0].highShelf (sr, 1500, 4, .707);
        det[1].highPass (sr, 38, .5);
        gdet[0] = det[0]; gdet[1] = det[1];
        hRise = 1 - std::exp (-1.0 / (0.0001 * sr)); hFall = std::exp (-1.0 / (0.008 * sr));
        for (int c = 0; c < kMaxCh; ++c) { kDry[c][0] = kWet[c][0] = det[0]; kDry[c][1] = kWet[c][1] = det[1]; }
        luA = std::exp (-1.0 / (kLufsWindowS * sr));
        detAlpha = std::exp (-1.0 / (0.05 * sr));
        cal = 0;
        cal = -18.0 - measurePink() + kCalFit;
        initShaper();
        for (auto& d : deessI) d.prepare (sr);
        resEq.prepare (sr);
        for (auto& e : eq3I) e.prepare (sr);
        for (auto& t : satSt) t.sat.prepare (sr);
        prepareComp();
        tuner.prepare (sr);
        limiter.prepare (sr);
        curLat = latencyFor (order);
        for (auto& d : dryDly) d.assign ((size_t) maxLatency() + 1, 0.0);
        for (int c = 0; c < kMaxCh; ++c) { dPre[c].assign ((size_t) maxLatency() + 1, 0.0); dOut[c].assign ((size_t) maxLatency() + 1, 0.0); padBuf[c].assign ((size_t) maxLatency() + 1, 0.0); }
        dPos = 0;
        stBuf.assign ((size_t) std::max (1, (int) std::lround (kStereoDelayS * sr)), 0.0);
        fxRack.prepare (sr);
        lcCur = kLcIdle; lcSet = -1; lcActive = false;
        hcCur = hcIdle(); hcSet = -1; hcActive = false;
        reset();
    }

    void reset()
    {
        for (auto& b : det) b.reset();
        ms = 0; g = 0; lastL = -120; lvSt = lvGs = lvGg = lvPk = 0; lvClosed = false; lvHold = 0; gms = 0; gg = 0; hPk = 0; gateClosed = false; holdLeft = 0; shMs = 0; shL = -120;
        for (auto& t : compSt) t.clear(); learnT = 0; fade = 1; orderInit = false;
        luDry = luWet = 0; matchDb = 0; mb = 0;
        for (auto& c : kDry) for (auto& b : c) b.reset();
        for (auto& c : kWet) for (auto& b : c) b.reset();
        for (auto& b : gdet) b.reset();
        for (auto& d : deessI) d.reset();
        resEq.reset();
        for (auto& e : eq3I) e.reset();
        for (auto& t : satSt) t.clear();
        for (auto& e : eqCut) { for (auto& f : e.f) f.reset(); e.cur = kLcIdle; e.set = -1; e.active = false; }
        for (auto& e : eqHcut) { for (auto& f : e.f) f.reset(); e.cur = hcIdle(); e.set = -1; e.active = false; }
        for (auto& b : padBuf) std::fill (b.begin(), b.end(), 0.0);
        for (auto& d : dryDly) std::fill (d.begin(), d.end(), 0.0);
        tuner.reset();
        dryPos = 0;
        for (auto& c : lc) for (auto& b : c) b.reset();
        for (auto& b : ana) for (auto& f : b) f.reset();
        for (auto& f : anaHp) f.reset();
        for (auto& c : eq) for (auto& b : c) b.reset();
        std::fill (std::begin (E), std::end (E), 1e-9);
        std::fill (std::begin (gs), std::end (gs), 0.0);
        std::fill (std::begin (gApplied), std::end (gApplied), 99.0);
        haveLong = false;
        inMs = outMs = 0; inPk = outPk = 0; clipIn = clipOut = false;
        std::fill (stBuf.begin(), stBuf.end(), 0.0); stPos = 0; stW = 0; fxRack.reset();
    }

    // ch: array of channel pointers (1 or 2), processed in place.
    // Modules run in p.order; a reorder ducks the output for ~5 ms so the switch doesn't click.
    // p2: settings for the second instances (ids 8..11), same field names; nullptr = same as p.
    void process (float* const* ch, int numCh, int n, const Params& p, const Params* p2 = nullptr)
    {
        numCh = std::min (numCh, kMaxCh);
        if (numCh <= 0 || n <= 0) return;

        const double inG = std::pow (10.0, p.inGainDb / 20), outG = std::pow (10.0, p.outGainDb / 20);
        const double meterA = std::exp (-1.0 / (0.3 * sr));
        const double pkRel = std::pow (10.0, -1.0 / sr);   // sample peak falls 20 dB/s

        if (p.bypass)
        {
            for (int s = 0; s < n; ++s)
            {
                double m = 0, d[kMaxCh], a = 0;
                delayDry (ch, numCh, s, d);
                for (int c = 0; c < numCh; ++c) { const double v = d[c] * inG; m += v * v; a = std::max (a, std::abs (v)); ch[c][s] = (float) (v * outG); }
                peakIn (a, pkRel); peakOut (a * outG, pkRel);
                m /= numCh;
                inMs = meterA * inMs + (1 - meterA) * m;
                outMs = meterA * outMs + (1 - meterA) * m * outG * outG;
            }
            publish (false);
            wasBypassed = true;
            return;
        }
        if (wasBypassed) { wasBypassed = false; tuner.reset(); }   // TUNE was not running: drop its stale buffer

        if (! validOrder (p.order)) return;
        if (! orderInit) { order = p.order; orderInit = true; curLat = latencyFor (order); }
        tuner.setParams (p.tuneTimeMs, p.tuneKey, p.tuneScale, p.tuneHum, p.tuneMix, ! p.tuneOn, p.tuneFormant);
        tuner.setNotes (p.tuneNoteMask, p.tuneBias);

        const bool shOn = p.shape > 0;
        const Params* PI[2] = { &p, p2 ? p2 : &p };
        bool compOnI[2];
        for (int i = 0; i < 2; ++i)
        {
            compOnI[i] = PI[i]->compDb > 0.05f;
            if (! compOnI[i] || PI[i]->compChar != compSt[i].lastCompChar) compSt[i].clearEnv();
            compSt[i].lastCompChar = PI[i]->compChar;
        }
        const double ea = std::exp (-1.0 / (std::max (0.02f, p.shapeSpeedS) * sr));
        const double fadeStep = 1.0 / (0.005 * sr);
        const double stA = 1 - std::exp (-1.0 / (0.02 * sr));   // STEREO amount smoothing
        const double mbStep = 1.0 / (0.02 * sr), matchA = 1 - std::exp (-1.0 / (0.3 * sr));   // 20 ms A/B crossfade

        int done = 0;
        while (done < n)
        {
            const int len = std::min (kSub, n - done);
            updateLowCut (p.lowCutHz, p.lowCutSlope, len);
            updateHiCut (p.hiCutHz, p.hiCutSlope, len);
            for (int i = 0; i < 2; ++i) { updateEqCut (i, PI[i]->eqCutHz, len); updateEqHcut (i, PI[i]->eqHcutHz, len); }
            for (int s = done; s < done + len; ++s)
            {
                // order changes: fade out, swap, fade back in
                if (p.order != order) { fade -= fadeStep; if (fade <= 0) { fade = 0; enterChain (order, p.order); order = p.order; curLat = latencyFor (order); } }
                else fade = std::min (1.0, fade + fadeStep);

                double x[kMaxCh], dry[kMaxCh];
                double mIn = 0, aIn = 0;
                for (int c = 0; c < numCh; ++c) { x[c] = ch[c][s] * inG; mIn += x[c] * x[c]; aIn = std::max (aIn, std::abs (x[c])); }
                peakIn (aIn, pkRel);
                delayDry (ch, numCh, s, dry);   // dry path aligned with the processed (latency-delayed) path
                inMs = meterA * inMs + (1 - meterA) * (mIn / numCh);

                // delta: capture the chosen module's input, compare with its output (latency-aligned)
                const int dm = p.delta >= 2 ? p.delta - 2 : -1;
                double before[kMaxCh] {}, dk[kMaxCh] {};
                int latUpTo = 0, latAt = 0;
                int tail = order.size(); while (tail > 0 && isFx (order[(size_t) tail - 1])) --tail;   // trailing effects
                auto pad = [&] { for (int c = 0; c < numCh; ++c) x[c] = ring (padBuf[c], x[c], latency() - latUpTo); };
                for (int k = 0; k < order.size(); ++k)
                {
                    const int id = order[(size_t) k];
                    if (k == tail) pad();   // pad to the fixed latency, so adding / removing modules never changes it
                    if (id == dm) for (int c = 0; c < numCh; ++c) before[c] = x[c];
                    const int inst = instanceOf (id);
                    const Params& q = *PI[inst];
                    useInst (inst);
                    switch (baseModule (id))
                    {
                        case kLowCut: for (int c = 0; c < numCh; ++c) x[c] = hiCut (c, lowCut (c, x[c])); break;
                        case kGate:   gateModule (x, numCh, p); break;
                        case kLevel:  levelModule (x, numCh, p); break;
                        case kShape:  if (shOn) shapeModule (x, numCh, ea); break;
                        case kEq:     runEqCut (inst, x, numCh); runEqHcut (inst, x, numCh); EQ->process (x, numCh, q.eqLowDb, q.eqMidDb, q.eqHighDb, q.eqLoHz, q.eqMidHz, q.eqHiHz, q.eqMode, q.eqAir, q.airMode); break;
                        case kSat:    satModule (x, numCh, q); break;
                        case kDeEss:  DS->setBand (q.deessLo, q.deessHi); DS->process (x, numCh, q.deessAmount, q.deessThreshDb, q.deessMode, q.deessRange, q.deessSplit); break;
                        case kComp:   compModule (x, numCh, q, compOnI[inst]); break;
                        case kTune:   tuner.process (x, numCh); break;
                        case kRes:    resEq.process (x, numCh, p.res.data()); break;
                        case kLimit:  limiter.process (x, numCh, p.limit); break;
                        case kStereo: case kDim: case kDelay: case kReverb: if (numCh == 2) fxModule (id, x, p, q, stA); break;
                        default: break;
                    }
                    latUpTo += moduleLatency (id);
                    if (id == dm)
                    {
                        for (int c = 0; c < numCh; ++c) dk[c] = x[c] - ring (dPre[c], before[c], moduleLatency (id));
                        latAt = k >= tail ? latency() : latUpTo;   // a trailing effect runs after the pad
                        if (p.deltaChain) for (int c = 0; c < numCh; ++c) x[c] = dk[c];   // the rest of the chain processes the delta
                    }
                }
                if (tail == order.size()) pad();
                if (p.delta == 1)       for (int c = 0; c < numCh; ++c) dk[c] = x[c] - dry[c] * inG;          // everything SMPL VOX changes
                else if (dm >= 0)       for (int c = 0; c < numCh; ++c) dk[c] = ring (dOut[c], dk[c], latency() - latAt, true);   // align to full latency
                dPos = (dPos + 1) % (int) dPre[0].size();

                // loudness of dry input and processed output (K-weighted, ~3 s window, as in short-term LUFS)
                double pd = 0, pw = 0;
                for (int c = 0; c < numCh; ++c)
                {
                    x[c] *= outG * fade;
                    const double kd = kDry[c][1].run (kDry[c][0].run (dry[c]));
                    const double kw = kWet[c][1].run (kWet[c][0].run (x[c]));
                    pd += kd * kd; pw += kw * kw;
                }
                luDry = luA * luDry + (1 - luA) * pd;
                luWet = luA * luWet + (1 - luA) * pw;
                const double lDry = 10 * std::log10 (luDry + 1e-20) - 0.691, lWet = 10 * std::log10 (luWet + 1e-20) - 0.691;
                if (lDry > kLufsGate && lWet > kLufsGate)   // only track while there is real signal
                    matchDb += (std::clamp (lWet - lDry, -24.0, 24.0) - matchDb) * matchA;
                mb = p.matchedBypass ? std::min (1.0, mb + mbStep) : std::max (0.0, mb - mbStep);
                const double mg = std::pow (10.0, matchDb / 20);

                double mOut = 0, aOut = 0;
                for (int c = 0; c < numCh; ++c)
                {
                    double v = mb > 0 ? x[c] * (1 - mb) + dry[c] * mg * mb : x[c];
                    if (p.delta == 1 || (dm >= 0 && ! p.deltaChain)) v = dk[c] * outG * fade;
                    mOut += v * v; aOut = std::max (aOut, std::abs (v));
                    ch[c][s] = (float) v;
                }
                outMs = meterA * outMs + (1 - meterA) * (mOut / numCh);
                peakOut (aOut, pkRel);
            }

            if (shOn) updateShaper (p, len);
            else std::fill (std::begin (gs), std::begin (gs) + nb, 0.0);
            done += len;
        }

        publish (shOn);
    }

    static constexpr double kStereoDelayS = 0.008604;   // measured: side = input delayed 8.604 ms, gain = amount
    std::vector<double> stBuf; int stPos = 0; double stW = 0;
    smpl::fx::Rack fxRack;

    // delta delay lines (one write per sample at dPos; read d samples back)
    std::vector<double> dPre[kMaxCh], dOut[kMaxCh], padBuf[kMaxCh];
    int dPos = 0;
    inline double ring (std::vector<double>& b, double in, int d, bool = false)
    {
        const int L = (int) b.size();
        b[(size_t) dPos] = in;
        return b[(size_t) ((dPos - std::clamp (d, 0, L - 1) + L) % L)];
    }

    // ring buffer delaying the dry signal by the plugin latency
    inline void delayDry (float* const* ch, int numCh, int s, double* out)
    {
        const int L = (int) dryDly[0].size();
        const int rd = (dryPos - std::min (curLat, L - 1) + L) % L;
        for (int c = 0; c < numCh; ++c) { dryDly[c][(size_t) dryPos] = ch[c][s]; out[c] = dryDly[c][(size_t) rd]; }
        dryPos = (dryPos + 1) % L;
    }

    static bool validOrder (const Order& o)
    {
        if (o.n < 0 || o.n > kNumModules) return false;
        int seen = 0;
        for (int id : o) { if (id < 0 || id >= kNumModules || (seen & (1 << id))) return false; seen |= 1 << id; }
        return true;
    }

    double calibration() const { return cal; }
    // fixed: room for two of each latent module (de-ess, sat, comp); unused room is padded at the end of the chain
    int baseLatency() const { return 2 * (deessI[0].latency() + Saturator::kLatency + compLA); }
    // TUNE's latency counts only while TUNE is in the chain
    int latencyFor (const Order& o) const { return baseLatency() + (o.has (kTune) ? tuner.latency() : 0) + (o.has (kLimit) ? Limiter::kLatency : 0); }
    int maxLatency() const { return baseLatency() + tuner.latency() + Limiter::kLatency; }
    int latency() const { return curLat; }
    int moduleLatency (int id) const { const int b = baseModule (id); return b == kDeEss ? deessI[0].latency() : b == kSat ? Saturator::kLatency : b == kComp ? compLA : b == kTune ? tuner.latency() : b == kLimit ? Limiter::kLatency : 0; }

private:
    static constexpr int kSub = 32;
    static constexpr double kLcIdle = 10.0;          // low cut glides to/from 10 Hz when switched off/on
    static constexpr double kGateHystDb = 3.0, kGateHoldS = 0.05, kGateOpenDbPerSec = 2500.0;

    double sr = 48000;
    Order order = kDefaultOrder;
    DeEsser deessI[2]; DeEsser* DS = &deessI[0];
    Eq3 eq3I[2]; Eq3* EQ = &eq3I[0];
    Tuner tuner;
    ResEq resEq;
    Limiter limiter;
    int curLat = 0;
    std::vector<double> dryDly[kMaxCh];   // delays the dry/bypass path by the de-esser latency
    int dryPos = 0;
    bool orderInit = false;
    double fade = 1.0;

    // gain-matched bypass: loudness of dry and processed signal
    static constexpr double kLufsWindowS = 1.5, kLufsGate = -60.0;
    Biquad kDry[kMaxCh][2], kWet[kMaxCh][2];
    double luA = 0, luDry = 0, luWet = 0, matchDb = 0, mb = 0;

    // leveller: K-weighting-style RMS detector (also used, as a copy, by the gate)
    Biquad det[2];
    double detAlpha = 0, cal = 0, ms = 0, g = 0, lastL = -120;

    // gate: own detector at its position in the chain
    Biquad gdet[2];
    double gms = 0, gg = 0;   // gate gain in dB (0 open, -24 closed; -80 in Hard)
    double hPk = 0, hRise = 0.2, hFall = 0.999;
    bool gateClosed = false;
    int holdLeft = 0;
    static constexpr double kGateClosedDb = -24.0;

    // shaper input level (so it only learns from real signal)
    double shMs = 0, shL = -120;

    inline double detect (Biquad* f, double& state, const double* x, int numCh) const
    {
        double m = 0;
        for (int c = 0; c < numCh; ++c) m += x[c];
        m /= numCh;
        const double k = f[1].run (f[0].run (m));
        state = detAlpha * state + (1 - detAlpha) * k * k;
        return 10 * std::log10 (state + 1e-12) + cal;
    }

    // Gate SMOOTH: 3 dB hysteresis, 50 ms hold, opens in ~10 ms, closes at 30 dB/s to -24 dB.
    // Gate HARD: fast peak detector (0.1 ms rise / 8 ms fall), 4 dB hysteresis, 10 ms hold, opens in ~0.5 ms, closes at 1500 dB/s to -80 dB (~55 ms).
    inline void gateModule (double* x, int numCh, const Params& p)
    {
        const bool hard = p.gateMode == 1;
        double pk = 0; for (int c = 0; c < numCh; ++c) pk = std::max (pk, std::abs (x[c]));
        hPk = pk > hPk ? hPk + (pk - hPk) * hRise : hPk * hFall;
        const double Ls = detect (gdet, gms, x, numCh);
        const double L = hard ? 20 * std::log10 (hPk + 1e-9) - 3.0 : Ls;   // sine peak -> rms-equivalent, like the threshold scale
        const double hyst = hard ? 4.0 : kGateHystDb, holdS = hard ? 0.010 : kGateHoldS;
        const bool on = p.gateDb > -80;
        if (! on) gateClosed = false;
        else if (gateClosed) { if (L >= p.gateDb) gateClosed = false; }
        else if (L < p.gateDb - hyst) { if (++holdLeft > (int) (holdS * sr)) { gateClosed = true; holdLeft = 0; } }
        else holdLeft = 0;

        const double target = gateClosed ? (hard ? -80.0 : kGateClosedDb) : 0.0;
        const double down = hard ? 1500.0 : 30.0, up = hard ? 160000.0 : kGateOpenDbPerSec;
        gg = gg > target ? std::max (target, gg - down / sr) : std::min (target, gg + up / sr);
        if (gg < -1e-6)
        {
            const double lin = std::pow (10.0, gg / 20);
            for (int c = 0; c < numCh; ++c) x[c] *= lin;
        }
    }

    // Leveller, calibrated against a 20-setting capture of the reference leveller (balances to pink noise, adjusts the
    // volume in linear ramps like manual riding):
    //   detector: K-weighted power, 15 ms rise / 0.39 s fall; target = pink-noise-calibrated level
    //   gain:     ~3:1 toward the target x amount, max +14 dB; moves in straight dB ramps (down 250 dB/s, up 9.7 dB/s)
    //   gate:     part of the leveller (only while it's on): own 3.6 ms detector, opens above -39.5 (or on a peak above
    //             -31 dBFS, so quiet but dense material like breathy noise opens it while steady low tones don't), closes 3.9 dB lower
    //             after 82 ms, -25.4 dB deep, closes at 34 dB/s x amount^0.95, opens at 571 dB/s
    static constexpr double kLvAttackS = 0.01462, kLvReleaseS = 0.3871, kLvDownDbS = 250.0, kLvUpDbS = 9.660;
    static constexpr double kLvGateDb = -39.5, kLvGateOpenPeakDb = -31.0, kLvGateHystDb = 3.924, kLvGateHoldS = 0.08186, kLvGateDepthDb = -25.42,
                            kLvGateCloseDbS = 34.0, kLvGateCloseExp = 0.9489, kLvGateOpenDbS = 571.2, kLvGateDetS = 0.003613;
    double lvSt = 0, lvGs = 0, lvGg = 0, lvPk = 0;
    bool lvClosed = false;
    int lvHold = 0;

    inline void levelModule (double* x, int numCh, const Params& p)
    {
        double m = 0;
        for (int c = 0; c < numCh; ++c) m += x[c];
        m /= numCh;
        const double k = det[1].run (det[0].run (m)), k2 = k * k;
        double pk = 0; for (int c = 0; c < numCh; ++c) pk = std::max (pk, std::abs (x[c]));
        lvPk = std::max (pk, lvPk * std::exp (-1.0 / (0.02 * sr)));
        const double aa = std::exp (-1.0 / (kLvAttackS * sr)), ar = std::exp (-1.0 / (kLvReleaseS * sr)), ag = std::exp (-1.0 / (kLvGateDetS * sr));
        lvSt = k2 > lvSt ? aa * lvSt + (1 - aa) * k2 : ar * lvSt + (1 - ar) * k2;
        lvGs = ag * lvGs + (1 - ag) * k2;
        const double L = 10 * std::log10 (lvSt + 1e-12) + cal, Lg = 10 * std::log10 (lvGs + 1e-12) + cal;
        lastL = L;
        const double gt = std::min (kMaxBoost, kRatioSlope * (p.targetDb - L)) * p.amount;
        // below the gate level (silence, DAW stopped, room tone) the gain may fall but never rises: otherwise it creeps to the
        // +14 dB maximum during a pause and the first word after it comes in boosted
        const bool quiet = Lg < kLvGateDb - kLvGateHystDb && 20 * std::log10 (lvPk + 1e-9) < kLvGateOpenPeakDb;
        g = gt < g ? std::max (gt, g - kLvDownDbS / sr) : quiet ? g : std::min (gt, g + kLvUpDbS / sr);
        // the leveller's own gate: quiet passages (room, breaths) are pulled down instead of being lifted
        const bool on = p.amount > 0;
        if (! on) lvClosed = false;
        else if (lvClosed) { if (Lg >= kLvGateDb || 20 * std::log10 (lvPk + 1e-9) >= kLvGateOpenPeakDb) lvClosed = false; }
        else if (Lg < kLvGateDb - kLvGateHystDb) { if (++lvHold > (int) (kLvGateHoldS * sr)) { lvClosed = true; lvHold = 0; } }
        else lvHold = 0;
        const double tgt = lvClosed ? kLvGateDepthDb : 0.0;
        lvGg = lvGg > tgt ? std::max (tgt, lvGg - kLvGateCloseDbS * std::pow (std::max (p.amount, 1e-3f), kLvGateCloseExp) / sr)
                          : std::min (tgt, lvGg + kLvGateOpenDbS / sr);
        const double total = g + lvGg;
        if (std::abs (total) > 1e-6)
        {
            const double lin = std::pow (10.0, total / 20);
            for (int c = 0; c < numCh; ++c) x[c] *= lin;
        }
    }

    inline void shapeModule (double* x, int numCh, double ea)
    {
        double a = 0;
        for (int c = 0; c < numCh; ++c) a += x[c];
        a /= numCh;
        a = anaHp[1].run (anaHp[0].run (a));   // the shaper ignores sub-bass (<60 Hz): vocals carry no tone there
        shMs = detAlpha * shMs + (1 - detAlpha) * a * a;
        shL = 10 * std::log10 (shMs + 1e-12);
        if (shapeListening())   // only learn from real signal: never from silence or the noise floor
            for (int b = 0; b < nb; ++b)
            {
                double y = a;
                for (auto& f : ana[b]) y = f.run (y);
                E[b] = ea * E[b] + (1 - ea) * y * y;
            }
        for (int c = 0; c < numCh; ++c)
        {
            double y = x[c];
            for (int b = 0; b < nb; ++b) y = eq[c][b].run (y);
            x[c] = y;
        }
    }
    double inMs = 0, outMs = 0, inPk = 0, outPk = 0;
    bool clipIn = false, clipOut = false, wasBypassed = false;
    inline void peakIn (double a, double rel)  { inPk = std::max (a, inPk * rel);  if (a >= 0.999) clipIn = true; }
    inline void peakOut (double a, double rel) { outPk = std::max (a, outPk * rel); if (a >= 0.999) clipOut = true; }

    // FILTER: high-pass (lc) and low-pass (hc), per channel up to four 2nd-order sections [0..3] plus a 1st-order one [4]
    Biquad lc[kMaxCh][5], hc[kMaxCh][5];
    double lcCur = kLcIdle, lcSet = -1;   // smoothed cutoff (Hz) and the value the coefficients were last set for
    double hcCur = 22000, hcSet = -1;
    bool lcActive = false, hcActive = false, lcOdd = false, hcOdd = false;
    int lcNb = 2, hcNb = 2;

    // tone shaper
    int nb = 0;
    double fb[kMaxBands] {};
    Biquad ana[kMaxBands][2];
    Biquad anaHp[2];   // 70 Hz, 24 dB/oct high-pass on the shaper's analysis (vocal and reference noises alike)
    Biquad eq[kMaxCh][kMaxBands];
    double E[kMaxBands] {}, EL[kMaxBands] {}, gs[kMaxBands] {}, gApplied[kMaxBands] {};
    bool haveLong = false;
    double learnT = 0;
    static constexpr double kShapeFloorDb = -55.0;   // shaper ignores signal below this detector level
    bool shapeListening() const { return ! gateClosed && shL > kShapeFloorDb; }
    double ref[13][kMaxBands] {};   // kNumTargets

    // Measured targets (index 3..12): offset from pink per shaper band, renormalised to shares.
    //   4..12 genres: median change the reference applies to 10 vocal stems at Amount 100 %, full edge / boost / cut range
    //   3 Uni-Vox: median across plugins (Nectar5, SmartEQ, magic.CURVE = median of the 9 genre curves; old magic.CURVE captures dropped).  v4 (4 Dec 2026, shapetarget/univox_v4.py); v3 used noise captures:
    //     -1.6 -2.2 0.7 2.2 2.0 2.7 2.5 0.8.  Was "Vocal": -2.0 -1.0 0.4 1.0 1.1 0.2 0.1 -1.3
public:
    static constexpr int kNumTargets = 13;
    static double targetOffsetDb (int t, double hz)
    {
        static constexpr double f[] = { 125, 250, 500, 1000, 2000, 4000, 8000, 12000 };
        static constexpr double d[kNumTargets - 3][8] = {
            {  -1.9,  -2.2,  -2.2,   0.2,   1.4,   2.4,   2.2,   1.9 },   // Uni-Vox
            {  -3.8,  -2.7,  -2.8,   0.3,   1.7,   3.3,   4.7,   4.7 },   // All Hits
            {  -1.6,  -1.9,  -2.6,   0.1,   1.9,   2.4,   2.7,   2.5 },   // Country
            {  -5.0,  -3.3,  -3.1,   0.6,   2.0,   4.2,   5.4,   5.6 },   // Electronic
            {  -4.9,  -2.4,  -2.2,   0.7,   1.8,   2.8,   4.4,   4.3 },   // Latin
            {  -2.6,  -2.8,  -2.7,  -0.1,   1.5,   3.6,   4.9,   4.9 },   // Hip-Hop
            {  -5.4,  -2.9,  -2.9,   0.9,   2.0,   3.9,   5.2,   5.3 },   // Pop
            {  -2.1,  -1.5,  -2.0,  -0.1,   0.8,   2.2,   3.9,   4.1 },   // Low
            {  -5.2,  -1.9,  -2.3,   0.6,   1.4,   2.9,   4.5,   4.6 },   // Mid
            {  -7.4,  -3.3,  -2.7,   1.6,   2.4,   4.1,   4.9,   4.8 },   // High
        };
        if (t < 3 || t >= kNumTargets) return 0;
        for (int i = 0; i < 8; ++i) if (std::abs (hz - f[i]) < 1) return d[t - 3][i];
        return 0;
    }
private:

    // ---------------- one-knob compressor ----------------
    // Calibrated against 20-setting captures of the reference (static curve fitted to 0.003 dB; dynamics fitted to its
    // 1 ms gain envelope on steps, holds, drops, bursts, noise of different crest factors and a vocal: 0.50 dB RMS).
    //   static:    out = G*a / (1 + (G-1)*a) on the detected level a, G = 10^(D/20): a smooth limit with a fixed point at
    //              0 dBFS, so full-scale peaks stay at full scale at every setting
    //   detector:  linked TRUE peak (4x interpolated), seen 1.33 ms early (lookahead); held 3.4 ms (steady on tones)
    //   slow path: charges in dB (0.21 s) while the level stays up, releases at 0.71 s x (D/18)^-0.48, faster for
    //              bigger drops; a second 39 ms release stage gives the reference's soft start
    //   output:    max(fast, slow), 0.46 ms attack (eases down before the peak), 5.5 ms release smoothing
    static constexpr int kTpHalf = 10;   // true-peak interpolator: +-10 input samples (Kaiser-windowed sinc)
    // Classic comp: design Q, joint GPU fit (fitclassic/fit_designs12.py, gpu_sim_v14) over five RVox captures incl. release and probe tests, 2026-12-05.
    // Release speed follows how deep the instant peak level sits in compression (fast below the knee, slow near the ceiling);
    // the slow path's big-drop speed-up starts only after the level has stayed down for a moment.
    static constexpr double kCompLookaheadS = 64.0 / 48000.0, kCompAttackS = 0.0001274,
                            kCompHoldS = 0.0002059, kCompHoldSlowS = 0.0027622, kCompFastRelS = 0.00001, kCompChargeS = 0.1886024, kCompSlowRelS = 12.0746674, kCompSlowRelExp = -0.3859546,
                            kCompGapK = 19.8246241, kCompGapExp = 0.0011441, kCompSlow2S = 0.0012937, kCompSmoothS = 0.0043292, kCompTrimDb = -0.1410944,
                            kCompFastOffDb = -0.1656573, kCompSpeedDelayS = 0.0025127, kCompSpeedGapDb = 0.5205074, kCompRelK = 2.3446101, kCompRelExp = 2.5251785;
    int compLA = 0;
    struct CompSt
    {
        double cEf = 0, cEs = -120, cEs2 = -120, cE2 = -120, cGr = 0, cNet = 0;
        double cEh = 0;   // slow-path peak (own hold)
        double cCnt = 0;  // 0..1: how long the level has stayed below the slow envelope
        int cHold = 0, cHoldS = 0, lastCompChar = 0, cDPos = 0, cTpPos = 0;
        std::array<std::vector<double>, kMaxCh> cDly;
        std::array<std::array<double, 2 * kTpHalf>, kMaxCh> cTp {};
        void clearEnv() { cEf = cEh = 0; cEs = cEs2 = cE2 = -120; cHold = cHoldS = 0; cGr = 0; cNet = 0; cCnt = 0; }
        void clear() { clearEnv(); for (auto& d : cDly) std::fill (d.begin(), d.end(), 0.0); for (auto& c : cTp) c.fill (0); cDPos = cTpPos = 0; }
    };
    CompSt compSt[2]; CompSt* C = &compSt[0];
    std::array<std::array<double, 2 * kTpHalf>, 3> cTpCoef {};

    void prepareComp()
    {
        // the audio waits for the lookahead plus the interpolator's half length
        compLA = (int) std::lround (kCompLookaheadS * sr) + kTpHalf;
        for (auto& t : compSt) { for (auto& d : t.cDly) d.assign ((size_t) compLA + 1, 0.0); t.clear(); }
        auto i0 = [] (double x) { double s = 1, t = 1; for (int k = 1; k < 30; ++k) { t *= (x / 2) / k; s += t * t; } return s; };
        const double beta = 8.0;
        for (int ph = 1; ph <= 3; ++ph)
            for (int j = 0; j < 2 * kTpHalf; ++j)
            {
                const double t = (j - (kTpHalf - 1)) - ph / 4.0;   // distance from the interpolated point
                const double sinc = std::abs (t) < 1e-12 ? 1.0 : std::sin (3.14159265358979323846 * t) / (3.14159265358979323846 * t);
                const double u = t / kTpHalf, w = std::abs (u) < 1 ? i0 (beta * std::sqrt (1 - u * u)) / i0 (beta) : 0.0;
                cTpCoef[(size_t) ph - 1][(size_t) j] = sinc * w;
            }
    }
    // true peak of the sample kTpHalf - 1 steps back (max of it and three interpolated points towards the next one)
    inline double truePeak (const double* x, int numCh)
    {
        double tp = 0;
        for (int c = 0; c < numCh; ++c)
        {
            auto& r = C->cTp[(size_t) c];
            r[(size_t) C->cTpPos] = x[c];
            const double centre = r[(size_t) ((C->cTpPos + 1 + kTpHalf - 1) % (2 * kTpHalf))];
            tp = std::max (tp, std::abs (centre));
            for (int ph = 0; ph < 3; ++ph)
            {
                double y = 0;
                for (int j = 0; j < 2 * kTpHalf; ++j) y += cTpCoef[(size_t) ph][(size_t) j] * r[(size_t) ((C->cTpPos + 1 + j) % (2 * kTpHalf))];
                tp = std::max (tp, std::abs (y));
            }
        }
        C->cTpPos = (C->cTpPos + 1) % (2 * kTpHalf);
        return tp;
    }
    // SAT range: split into low / band / high by subtraction (low = LP(x), high = HP(x - low), band = the rest), so the three
    // always sum back to x exactly. Only the band is saturated; low and high are delayed by the saturator's latency and added back.
    inline void satModule (double* x, int numCh, const Params& p)
    {
        const double lo = std::clamp ((double) p.satLoHz, 20.0, 0.45 * sr), hi = std::clamp ((double) p.satHiHz, lo * 1.5, 0.45 * sr);
        const bool split = p.satAmount > 0 && (lo > 21 || hi < 0.45 * sr - 1);
        if (lo != S->satLoSet || hi != S->satHiSet)
        {
            S->satLoSet = lo; S->satHiSet = hi;
            for (int c = 0; c < kMaxCh; ++c) { S->satLp[c].lowPass (sr, lo, 0.7071); S->satHp[c].highPass (sr, hi, 0.7071); }
        }
        const int L = (int) S->satSide[0].size();
        double side[kMaxCh] {};
        for (int c = 0; c < numCh; ++c)
        {
            const double low = S->satLp[c].run (x[c]), rest = x[c] - low, high = S->satHp[c].run (rest);
            side[c] = split ? low + high : 0.0;
            if (split) x[c] = rest - high;
        }
        S->sat.setOversampling (p.satOS);
        S->sat.process (x, numCh, p.satAmount, p.satMode, p.satTrimDb, p.satMix);
        for (int c = 0; c < numCh; ++c)
        {
            auto& d = S->satSide[(size_t) c];
            const double late = d[(size_t) ((S->satPos + 1) % L)];
            d[(size_t) S->satPos] = side[c];
            x[c] += late;
        }
        S->satPos = (S->satPos + 1) % L;
    }
    struct SatSt
    {
        Saturator sat;
        Biquad satLp[kMaxCh], satHp[kMaxCh];
        std::array<std::array<double, Saturator::kLatency + 1>, kMaxCh> satSide {};
        int satPos = 0; double satLoSet = -1, satHiSet = -1;
        void clear() { sat.reset(); for (auto& b : satLp) b.reset(); for (auto& b : satHp) b.reset(); for (auto& d : satSide) d.fill (0); satPos = 0; }
    };
    SatSt satSt[2]; SatSt* S = &satSt[0];
    inline void useInst (int i) { C = &compSt[i]; S = &satSt[i]; DS = &deessI[i]; EQ = &eq3I[i]; }

    // EQ CUT: 12 dB/oct high-pass per EQ instance, glides like the low cut (off = 10 Hz, then bypassed)
    struct CutSt { Biquad f[kMaxCh]; double cur = 10.0, set = -1; bool active = false; };
    CutSt eqCut[2];
    void updateEqCut (int i, float hz, int n)
    {
        auto& e = eqCut[i];
        const double target = hz > 0 ? (double) hz : kLcIdle;
        if (! e.active && hz > 0) { for (auto& b : e.f) b.reset(); e.cur = kLcIdle; }
        e.cur = std::exp (std::log (e.cur) + (std::log (target) - std::log (e.cur)) * (1 - std::exp (-n / (0.03 * sr))));
        e.active = hz > 0 || e.cur > kLcIdle * 1.05;
        if (e.active && std::abs (e.cur - e.set) > e.cur * 0.002)
        {
            e.set = e.cur; Biquad h; h.highPass (sr, e.cur, .7071);
            for (auto& b : e.f) { b.b0 = h.b0; b.b1 = h.b1; b.b2 = h.b2; b.a1 = h.a1; b.a2 = h.a2; }
        }
    }
    inline void runEqCut (int i, double* x, int numCh) { if (eqCut[i].active) for (int c = 0; c < numCh; ++c) x[c] = eqCut[i].f[c].run (x[c]); }
    // EQ HCUT: 12 dB/oct low-pass, glides the same way (off = 0.45 x sr, max 22 kHz, then bypassed)
    CutSt eqHcut[2];
    double hcIdle() const { return std::min (22000.0, 0.45 * sr); }
    void updateEqHcut (int i, float hz, int n)
    {
        auto& e = eqHcut[i];
        const double idle = hcIdle(), target = hz > 0 ? std::min ((double) hz, idle) : idle;
        if (! e.active) { if (hz > 0) for (auto& b : e.f) b.reset(); e.cur = idle; }   // also covers a reset before the sample rate was known
        e.cur = std::exp (std::log (e.cur) + (std::log (target) - std::log (e.cur)) * (1 - std::exp (-n / (0.03 * sr))));
        e.active = hz > 0 || e.cur < idle * 0.95;
        if (e.active && std::abs (e.cur - e.set) > e.cur * 0.002)
        {
            e.set = e.cur; Biquad h; h.lowPass (sr, e.cur, .7071);
            for (auto& b : e.f) { b.b0 = h.b0; b.b1 = h.b1; b.b2 = h.b2; b.a1 = h.a1; b.a2 = h.a2; }
        }
    }
    inline void runEqHcut (int i, double* x, int numCh) { if (eqHcut[i].active) for (int c = 0; c < numCh; ++c) x[c] = eqHcut[i].f[c].run (x[c]); }
    void enterChain (const Order& from, const Order& to)   // modules that join the chain start from a clean state
    {
        for (int id : to)
        {
            if (from.has (id)) continue;
            const int b = baseModule (id), i = instanceOf (id);
            if (b == kComp) compSt[i].clear();
            else if (b == kSat) satSt[i].clear();
            else if (b == kDeEss) deessI[i].reset();
            else if (b == kEq) { eq3I[i].reset(); for (auto& f : eqCut[i].f) f.reset(); for (auto& f : eqHcut[i].f) f.reset(); }
            else if (b == kTune) tuner.reset();   // its buffer still holds audio from when it left
            else if (b == kRes) resEq.reset();
            else if (b == kLimit) limiter.reset();
            else if (b == kStereo) { std::fill (stBuf.begin(), stBuf.end(), 0.0); stPos = 0; stW = 0; fxRack.resetStereo(); }
            else if (b == kDim) fxRack.resetDim (i);
            else if (b == kDelay) fxRack.resetDelay();
            else if (b == kReverb) fxRack.resetReverb();
        }
    }

    // effects (stereo only). STEREO width (measured): the mid, delayed 8.6 ms, is added to L and taken from R;
    // mid is untouched, so it folds back to mono exactly. Then Haas. The STEREO amount and the other effects use the
    // first instance's params; DIMENSION 2 uses the second's (q).
    inline void fxModule (int id, double* x, const Params& p, const Params& q, double stA)
    {
        switch (baseModule (id))
        {
            case kStereo:
                if (! stBuf.empty())
                {
                    stW += (p.stereoWidth - stW) * stA;
                    const double m = 0.5 * (x[0] + x[1]), d = stBuf[(size_t) stPos];
                    stBuf[(size_t) stPos] = m; stPos = (stPos + 1) % (int) stBuf.size();
                    if (stW > 1e-6) { const double sd = stW * d; x[0] += sd; x[1] -= sd; }
                }
                fxRack.stereo (x, p.fx); break;
            case kDim:    fxRack.dimension (instanceOf (id), x, q.fx); break;
            case kDelay:  fxRack.delay (x, p.fx); break;
            case kReverb: fxRack.reverb (x, p.fx); break;
            default: break;
        }
    }

    // the audio is delayed by the lookahead (always, so latency never changes); the gain comes from the early signal
    inline void compModule (double* x, int numCh, const Params& p, bool on)
    {
        const double tp = truePeak (x, numCh);
        const int L = compLA + 1;
        if (p.compChar >= 1 && p.compChar <= 5)
        {   // fitted characters (76, 1B): no lookahead; linked sample-peak detector on the delayed (output-aligned) audio
            double pk = 0;
            for (int c = 0; c < numCh; ++c)
            {
                auto& d = C->cDly[(size_t) c];
                d[(size_t) C->cDPos] = x[c];
                x[c] = d[(size_t) ((C->cDPos + 1) % L)];
                pk = std::max (pk, std::abs (x[c]));
            }
            C->cDPos = (C->cDPos + 1) % L;
            const double cg = on ? compFitted (pk, p, p.compChar == 5 ? kPro : p.compChar == 4 ? kXV : p.compChar == 3 ? k2B : p.compChar == 2 ? k1B : k76) : 1.0;
            for (int c = 0; c < numCh; ++c) x[c] *= cg;
            return;
        }
        const double cg = on ? compressor (tp, p) : 1.0;
        for (int c = 0; c < numCh; ++c)
        {
            auto& d = C->cDly[(size_t) c];
            d[(size_t) C->cDPos] = x[c];
            x[c] = d[(size_t) ((C->cDPos + 1) % L)] * cg;
        }
        C->cDPos = (C->cDPos + 1) % L;
    }
    // Auto gain reference: net gain at this peak level is removed (loudness-matched on a levelled vocal).
    static constexpr double kAutoRefPeakDb = -12.0;
    static double compGainDb (double peakDb, double D)
    {
        const double G = std::pow (10.0, D / 20), a = std::pow (10.0, peakDb / 20);
        return 20 * std::log10 (G / (1 + (G - 1) * a));
    }
    static double autoMakeup (double D) { return compGainDb (kAutoRefPeakDb, D); }

    // Fitted characters. Both use the same detector and gain curve; only the settings differ.
    // Drive = knob dB into a 0 dBFS threshold; soft knee; no built-in makeup.
    struct FitChar { double attackS, fastRelS, chargeS, slowRelS, slowRelExp, gapK, gapExp, slow2S, smoothS, ratio, kneeDb;
                     double driveLo = 1, driveHi = 1e9; };   // drive range the release scaling was fitted over (clamped outside it)
    // 76: fitted to 7 reference captures of FET-style units (ratio 4, attack 4, release 7, Input stepped), median of each setting (outliers dropped).
    static constexpr FitChar k76 { 0.0005561, 0.0001, 0.2355, 0.9063, -0.4517, 0.05052, 0.2115, 0.05550, 0.06090, 5.613, 22.21 };
    // 1B / 2B: one model fitted to the average of two tube opto-style references (RF-1B, Tube KC-1; CM-1B left out as the outlier),
    // ratio 3, threshold stepped, gain envelopes averaged at matched programme gain.
    // 1B = fast attack, mid release (about 1 ms / 130 ms); 2B = mid attack, mid release (about 12 ms / 185 ms).
    static constexpr FitChar k1B { 0.000112492, 0.0001, 0.000940557, 0.0385577, 2.86091, 0.727298, 0.00453784, 0.00478105, 0.0658136, 3.36148, 26.4347, 21.0, 36.2 };
    // XV: fitted to a one-knob vocal compressor (XVOX), Amount stepped 11..100% (0% is bypass there), drive axis from its measured
    // 101-step knob law (gain averaged over a tone/pink staircase), plugin-as-run (no hold). Shape fitted level-free (0.41 dB RMS);
    // its own output level vs drive (kXVLevel) taken from the 101-step knob capture; 0.77 dB RMS with level (1.25 in 1.1.19).
    static constexpr FitChar kXV { 3.83806e-07, 0.0001, 2.09216e-05, 2.11467, -0.964516, 3.47255, 0.000883109, 0.000120428, 0.000174601, 6.75541, 33.1407, 5.98523, 58.4997 };
    // XV output level (dB) at drive (dB), Amount 5..100 % in 5 % steps, 0 at drive 0; used when auto gain is off.
    static constexpr double kXVDrive[] { 0.00, 1.96, 5.30, 8.72, 12.03, 15.15, 18.05, 20.76, 23.32, 25.79, 28.18, 30.58, 33.02, 35.54, 38.18, 40.94, 43.92, 47.10, 50.58, 54.34, 58.50 };
    static constexpr double kXVLevel[] { 0.00, 0.04, 1.54, 3.31, 5.18, 7.10, 9.06, 11.04, 13.04, 15.10, 17.22, 19.44, 21.79, 24.32, 27.05, 30.01, 33.28, 36.84, 40.82, 45.20, 50.10 };
    static double xvLevel (double D)
    {
        constexpr int n = (int) std::size (kXVDrive);
        if (D <= kXVDrive[0]) return kXVLevel[0];
        for (int i = 1; i < n; ++i)
            if (D <= kXVDrive[i])
                return kXVLevel[i - 1] + (kXVLevel[i] - kXVLevel[i - 1]) * (D - kXVDrive[i - 1]) / (kXVDrive[i] - kXVDrive[i - 1]);
        return kXVLevel[n - 1];
    }
    // Pro: fitted to a soft-knee vocal compressor (vocal style, fixed attack/release), threshold 0..-60 dB stepped, plugin-as-run
    // (no lookahead), its own auto makeup removed before fitting: 0.49 dB RMS on the gain envelopes. Drive = kProDoff + kProDs * amount.
    static constexpr FitChar kPro { 0.000456, 0.0001, 0.447252, 1.226168, -1.638652, 0.329409, 0.523635, 0.003092, 0.090917, 6.716509, 30.729557, 1.0, 60.0 };
    static constexpr double kProDoff = -1.076761, kProDs = 1.011512;
    static double proLevel (double amt) { const double t = -amt; return 0.0013888889 * t * t - 0.2083333333 * t + 0.64; }   // its makeup at threshold -amt (auto gain off)
    static constexpr FitChar k2B { 0.0037897, 0.0001, 0.00209925, 0.181908, 0.658202, 0.381875, 0.224847, 0.0044459, 0.02189, 3.67901, 32.6373, 13.2, 33.5 };
    static double grFitted (double overDb, const FitChar& k)   // soft-knee gain reduction (dB, >= 0) for the detector level above threshold
    {
        const double s = 1 - 1 / k.ratio, w = k.kneeDb;
        if (2 * overDb < -w) return 0;
        if (2 * overDb > w) return overDb * s;
        return s * (overDb + w / 2) * (overDb + w / 2) / (2 * w);
    }
    inline double compFitted (double pk, const Params& p, const FitChar& k)
    {
        const double D = &k == &kPro ? kProDoff + kProDs * p.compDb : p.compDb;
        if (pk >= C->cEf) C->cEf = pk; else C->cEf *= std::exp (-1.0 / (k.fastRelS * sr));
        const double fd = 20 * std::log10 (C->cEf + 1e-9);
        if (fd > C->cEs) C->cEs += (fd - C->cEs) / (k.chargeS * sr);
        else
        {
            const double gap = (C->cEs - fd) / 20;
            C->cEs += (fd - C->cEs) / (k.slowRelS * std::pow (std::clamp (D, std::max (1.0, k.driveLo), k.driveHi) / 18.0, k.slowRelExp) * sr) * (1 + k.gapK * std::pow (gap, k.gapExp));
        }
        C->cEs2 = C->cEs > C->cEs2 ? C->cEs : C->cEs2 + (C->cEs - C->cEs2) * std::min (1.0, 1.0 / (k.slow2S * sr));
        const double m = std::max (fd, C->cEs2);
        C->cE2 = m > C->cE2 ? C->cE2 + (m - C->cE2) * (1 - std::exp (-1.0 / (k.attackS * sr))) : C->cE2 + (m - C->cE2) / (k.smoothS * sr);
        C->cGr = grFitted (C->cE2 + D, k);
        double net = -C->cGr;
        if (p.compAutoGain) net += grFitted (kAutoRefPeakDb + D, k);   // same fixed loudness compensation as the Classic curve
        else if (&k == &kXV) net += xvLevel (D);
        else if (&k == &kPro) net += proLevel (p.compDb);
        C->cNet = net;
        return std::pow (10.0, net / 20);
    }

    inline double compressor (double pk, const Params& p)
    {
        const double D = p.compDb;
        if (pk >= C->cEf) { C->cEf = pk; C->cHold = (int) (kCompHoldS * sr); }
        else if (C->cHold > 0) --C->cHold;
        else C->cEf *= std::exp (-1.0 / (kCompFastRelS * sr));
        if (pk >= C->cEh) { C->cEh = pk; C->cHoldS = (int) (kCompHoldSlowS * sr); }
        else if (C->cHoldS > 0) --C->cHoldS;
        else C->cEh *= std::exp (-1.0 / (kCompFastRelS * sr));
        const double fd = 20 * std::log10 (C->cEf + 1e-9) - kCompFastOffDb, hd = 20 * std::log10 (C->cEh + 1e-9);
        if (hd > C->cEs) { C->cEs += (hd - C->cEs) / (kCompChargeS * sr); C->cCnt = 0; }
        else
        {
            const double gap = (C->cEs - hd) / 20;   // drops release faster, once the level has stayed down for a moment
            C->cCnt = hd > C->cEs - kCompSpeedGapDb ? 0.0 : std::min (1.0, C->cCnt + 1.0 / std::max (1.0, kCompSpeedDelayS * sr));
            C->cEs += (hd - C->cEs) / (kCompSlowRelS * std::pow (std::max (D, 1.0) / 18.0, kCompSlowRelExp) * sr) * (1 + kCompGapK * std::pow (gap, kCompGapExp) * C->cCnt);
        }
        C->cEs2 = C->cEs > C->cEs2 ? C->cEs : C->cEs2 + (C->cEs - C->cEs2) * std::min (1.0, 1.0 / (kCompSlow2S * sr));
        const double m = std::max (fd, C->cEs2);
        // release: quick while the instant peak sits below the knee, slower the deeper it sits in compression
        const double q = (std::pow (10.0, D / 20) - 1) * std::pow (10.0, fd / 20);
        C->cE2 = m > C->cE2 ? C->cE2 + (m - C->cE2) * (1 - std::exp (-1.0 / (kCompAttackS * sr)))
                            : C->cE2 + (m - C->cE2) / (kCompSmoothS * sr * (1 + kCompRelK * std::pow (q, kCompRelExp)));
        const double gain = compGainDb (C->cE2, D);
        C->cGr = D - gain;
        double net = gain + kCompTrimDb * std::min (1.0, D / 2);   // the reference's small output trim, faded in from 0
        if (p.compAutoGain) net -= autoMakeup (D);                  // fixed compensation: no tracking, so no pumping
        C->cNet = net;
        return std::pow (10.0, net / 20);
    }

    void publish (bool shOn)
    {
        tele.compGr = (float) compSt[0].cGr;  tele.compGr2 = (float) compSt[1].cGr;
        tele.compGain = (float) compSt[0].cNet; tele.compGain2 = (float) compSt[1].cNet;
        tele.tuneHz = (float) (order.has (kTune) ? tuner.detectedHz() : 0.0); tele.tuneCents = (float) tuner.correctionCents();
        tele.deessGr = (float) deessI[0].reductionDb(); tele.deessGr2 = (float) deessI[1].reductionDb();
        tele.resGr1 = (float) resEq.reductionDb (0); tele.resGr2 = (float) resEq.reductionDb (1);
        tele.limPk = (float) limiter.peakDb(); tele.limGr = (float) limiter.limGrDb(); tele.limClip = (float) limiter.clipGrDb();
        tele.inDb = (float) (10 * std::log10 (inMs + 1e-12));
        tele.outDb = (float) (10 * std::log10 (outMs + 1e-12));
        tele.inPk = (float) (20 * std::log10 (inPk + 1e-9)); tele.outPk = (float) (20 * std::log10 (outPk + 1e-9));
        if (clipIn) { tele.inClip = true; clipIn = false; }
        if (clipOut) { tele.outClip = true; clipOut = false; }
        tele.detDb = (float) lastL;
        tele.gainDb = (float) g;
        tele.gated = gateClosed;
        tele.shaperOn = shOn;
        for (int b = 0; b < nb; ++b) tele.band[(size_t) b] = (float) gs[b];
    }

    // Smooth the cutoff (~30 ms, in log frequency) and update coefficients without resetting filter state,
    // so turning the knob doesn't click or zipper.
    static void setSlope (Biquad (&f)[kMaxCh][5], int idx, int& nb, bool& odd, double& set)
    {
        int n2; bool o; slopeSections (idx, n2, o);
        if (n2 == nb && o == odd) return;
        for (auto& c : f) { for (int k = nb; k < n2; ++k) c[k].reset(); if (o && ! odd) c[4].reset(); }   // sections joining start clean
        nb = n2; odd = o; set = -1;
    }
    static void copyCoefs (Biquad (&f)[kMaxCh][5], const Biquad& h, const Biquad& h1)
    {
        for (auto& c : f)
        {
            for (int k = 0; k < 4; ++k) { c[k].b0 = h.b0; c[k].b1 = h.b1; c[k].b2 = h.b2; c[k].a1 = h.a1; c[k].a2 = h.a2; }
            c[4].b0 = h1.b0; c[4].b1 = h1.b1; c[4].b2 = h1.b2; c[4].a1 = h1.a1; c[4].a2 = h1.a2;
        }
    }
    void updateHiCut (float hz, int slope, int n)
    {
        setSlope (hc, slope, hcNb, hcOdd, hcSet);
        const double idle = hcIdle(), target = hz > 0 ? std::min ((double) hz, idle) : idle;
        if (! hcActive) { if (hz > 0) for (auto& c : hc) for (auto& b : c) b.reset(); hcCur = idle; }
        hcCur = std::exp (std::log (hcCur) + (std::log (target) - std::log (hcCur)) * (1 - std::exp (-n / (0.03 * sr))));
        hcActive = hz > 0 || hcCur < idle * 0.95;
        if (hcActive && std::abs (hcCur - hcSet) > hcCur * 0.002)
        {
            hcSet = hcCur; Biquad h, h1; h.lowPass (sr, hcCur, .707); h1.lowPass1 (sr, hcCur);
            copyCoefs (hc, h, h1);
        }
    }
    inline double hiCut (int c, double x)
    {
        if (! hcActive) return x;
        if (hcOdd) x = hc[c][4].run (x);
        for (int k = 0; k < hcNb; ++k) x = hc[c][k].run (x);
        return x;
    }

    void updateLowCut (float hz, int slope, int n)
    {
        setSlope (lc, slope, lcNb, lcOdd, lcSet);
        const double target = hz > 0 ? (double) hz : kLcIdle;
        if (! lcActive && hz > 0) { for (auto& c : lc) for (auto& b : c) b.reset(); lcCur = kLcIdle; }
        const double k = 1 - std::exp (-n / (0.03 * sr));
        lcCur = std::exp (std::log (lcCur) + (std::log (target) - std::log (lcCur)) * k);
        lcActive = hz > 0 || lcCur > kLcIdle * 1.05;
        if (lcActive && std::abs (lcCur - lcSet) > lcCur * 0.002)
        {
            lcSet = lcCur;
            Biquad h, h1; h.highPass (sr, lcCur, .707); h1.highPass1 (sr, lcCur);
            copyCoefs (lc, h, h1);
        }
    }

    inline double lowCut (int c, double x)
    {
        if (! lcActive) return x;
        if (lcOdd) x = lc[c][4].run (x);
        for (int k = 0; k < lcNb; ++k) x = lc[c][k].run (x);
        return x;
    }

    double measurePink()
    {
        Biquad f[2] = { det[0], det[1] };
        f[0].reset(); f[1].reset();
        PinkGen pg;
        double si = 0, so = 0;
        const int N = (int) (sr * 4);
        for (int i = 0; i < N; ++i)
        {
            const double p = pg.next();
            const double k = f[1].run (f[0].run (p));
            if (i > sr) { si += p * p; so += k * k; }
        }
        return 10 * std::log10 (so / si) - 18;
    }

    static void shares (const double* e, int n, double* out)
    {
        double t = 1e-20;
        for (int b = 0; b < n; ++b) t += e[b];
        for (int b = 0; b < n; ++b) out[b] = 10 * std::log10 (e[b] / t + 1e-20);
    }

    void initShaper()
    {
        static constexpr double kBands[] = { 125, 250, 500, 1000, 2000, 4000, 8000, 12000 };
        nb = 0;
        for (double f : kBands) if (f < sr * .42) fb[nb++] = f;
        tele.numBands = nb;
        anaHp[0].highPass (sr, 70, .707); anaHp[1] = anaHp[0];
        for (int b = 0; b < nb; ++b)
        {
            tele.bandHz[(size_t) b] = (float) fb[b];
            ana[b][0].bandPass (sr, fb[b], 1.41);
            ana[b][1].bandPass (sr, fb[b], 1.41);
        }

        // self-fed reference noises measured through the same band filters
        for (int t = 0; t < 3; ++t)
        {
            Biquad hp[2]; hp[0].highPass (sr, 70, .707); hp[1] = hp[0];
            Biquad bank[kMaxBands][2];
            for (int b = 0; b < nb; ++b) { bank[b][0] = ana[b][0]; bank[b][1] = ana[b][1]; bank[b][0].reset(); bank[b][1].reset(); }
            double e[kMaxBands] {};
            Rng r; PinkGen pg; double br = 0;
            const int N = (int) (sr * 2), skip = (int) (sr * .3);
            for (int i = 0; i < N; ++i)
            {
                double x;
                if (t == 0) { br = .998 * br + r.next() * .05; x = br; }   // brown
                else if (t == 1) x = pg.next();                               // pink
                else x = r.next();                                            // white
                const double xh = hp[1].run (hp[0].run (x));                  // no target below ~60 Hz
                for (int b = 0; b < nb; ++b)
                {
                    const double y = bank[b][1].run (bank[b][0].run (xh));
                    if (i > skip) e[b] += y * y;
                }
            }
            shares (e, nb, ref[t]);
        }
        // measured targets = pink reference + their curve, renormalised to shares
        for (int k = 3; k < kNumTargets; ++k)
        {
            double t = 0;
            for (int b = 0; b < nb; ++b) { ref[k][b] = ref[1][b] + targetOffsetDb (k, fb[b]); t += std::pow (10.0, ref[k][b] / 10); }
            for (int b = 0; b < nb; ++b) ref[k][b] -= 10 * std::log10 (t);
        }
    }

    void updateShaper (const Params& p, int n)
    {
        const double sh = p.shape, Rb = p.shapeBoostDb, Rc = p.shapeCutDb, R = std::max (Rb, Rc);
        if (! shapeListening())
            return;   // hold the current EQ while there's nothing to measure (silence, noise floor, gate closed)

        {
            // long-term (~8 s) average spectrum; learns quickly at first, then settles
            learnT += n / sr;
            const double a = std::exp (-n / (std::clamp (learnT, 0.5, 8.0) * sr));
            if (! haveLong) { std::copy (E, E + nb, EL); haveLong = true; }
            else for (int b = 0; b < nb; ++b) EL[b] = a * EL[b] + (1 - a) * E[b];
        }

        // static mode corrects the learned average; dynamic mode follows the current spectrum
        double cur[kMaxBands];
        shares (p.shapeDynamic || ! haveLong ? E : EL, nb, cur);

        const double* rf = ref[std::clamp (p.tone, 0, kNumTargets - 1)];

        double tg[kMaxBands];
        bool active[kMaxBands];
        for (int b = 0; b < nb; ++b)
        {
            active[b] = fb[b] >= p.shapeLoHz && fb[b] <= p.shapeHiHz;
            const double lim = (b == 0 || fb[b] >= 6000) ? Rb / 2 : Rb;   // gentler boost on lowest band and sibilance range
            tg[b] = active[b] ? std::clamp ((rf[b] - cur[b]) * sh, -Rc, lim) : 0.0;
        }
        // keep loudness of the corrected range unchanged (leveller handles level); excluded bands stay at 0 dB
        double t = 0, t0 = 0;
        for (int b = 0; b < nb; ++b)
            if (active[b]) { const double e = std::pow (10.0, cur[b] / 10); t += e * std::pow (10.0, tg[b] / 10); t0 += e; }
        const double off = t0 > 0 ? std::clamp (-10 * std::log10 (t / t0), -R, R) : 0.0;
        for (int b = 0; b < nb; ++b) if (! active[b]) tg[b] = -off;   // cancels the offset added below

        const double k = 1 - std::exp (-n / ((p.shapeDynamic ? 0.05 : 1.0) * sr));
        for (int b = 0; b < nb; ++b)
        {
            gs[b] += (tg[b] + off - gs[b]) * k;
            if (std::abs (gs[b] - gApplied[b]) > .02)
            {
                gApplied[b] = gs[b];
                for (auto& c : eq) c[b].peak (sr, fb[b], gs[b], 1.0);
            }
        }
    }
};

} // namespace smpl
