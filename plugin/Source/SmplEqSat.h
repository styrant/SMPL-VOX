// SMPL VOX: simple 3-band EQ and the saturator. Plain C++17, no JUCE dependency.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace smpl
{

// ---------------------------------------------------------------- 3-band EQ
// Low shelf / mid bell / high shelf, gains in dB (+-12). Flat bands are skipped.
class Eq3
{
public:
    static constexpr int kMaxCh = 2;

    // Smooth: a HIGH boost rises only half as much in the sibilance region (a broad dip at kSibHz takes back half the shelf there).
    // Vintage: Smooth plus a gentle 6 dB/oct low-pass at kVintageHz.
    static constexpr double kSibHz = 6750, kSibQ = 1.2, kVintageHz = 18000;

    void prepare (double sampleRate)
    {
        sr = sampleRate; set = { 99, 99, 99, 0, 0, 0, 0 };
        aDetA = 1 - std::exp (-1.0 / (0.03 * sr)); aDetR = 1 - std::exp (-1.0 / (0.15 * sr)); airSet = -1; reset();
    }
    void reset() { for (auto& c : st) for (auto& b : c) b = {}; for (auto& c : ast) for (auto& b : c) b = {}; airMs = 0; airK = 0; airCount = 0; }

    inline void process (double* x, int numCh, float lowDb, float midDb, float highDb, float loHz, float midHz, float hiHz, int mode = 0,
                         float air = 0, int airMode = 0)
    {
        processAir (x, numCh, air, airMode);
        const std::array<float, 7> want { lowDb, midDb, highDb, loHz, midHz, hiHz, (float) mode };
        if (want != set) design (want);
        for (int b = 0; b < 5; ++b)
        {
            if (std::abs (gainDb[b]) < 0.01) continue;
            for (int c = 0; c < numCh; ++c) x[c] = run (co[b], st[c][b], x[c]);
        }
    }

    // magnitude response in dB at frequency f (for the UI)
    static double responseDb (double f, double sr, float lowDb, float midDb, float highDb, float loHz, float midHz, float hiHz, int mode = 0,
                              float air = 0, int airMode = 0)
    {
        Eq3 e; e.sr = sr; e.design ({ lowDb, midDb, highDb, loHz, midHz, hiHz, (float) mode });
        double db = 0;
        if (air > 0) { e.designAir (airMode, airAmount (airMode, air)); for (int b = 0; b < 4; ++b) db += magDb (e.aco[b], f, sr); }   // shown at quiet-input lift
        for (int b = 0; b < 5; ++b) if (std::abs (e.gainDb[b]) >= 0.01) db += magDb (e.co[b], f, sr);
        return db;
    }

private:
    struct Co { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; };
    struct St { double z1 = 0, z2 = 0; };
    static inline double run (const Co& c, St& s, double x)
    {
        const double y = c.b0 * x + s.z1;
        s.z1 = c.b1 * x - c.a1 * y + s.z2;
        s.z2 = c.b2 * x - c.a2 * y;
        return y;
    }
    static double magDb (const Co& c, double f, double sr)
    {
        const double w = 2 * 3.14159265358979323846 * f / sr, cw = std::cos (w), c2 = std::cos (2 * w), sw = std::sin (w), s2 = std::sin (2 * w);
        const double nr = c.b0 + c.b1 * cw + c.b2 * c2, ni = -(c.b1 * sw + c.b2 * s2);
        const double dr = 1 + c.a1 * cw + c.a2 * c2, di = -(c.a1 * sw + c.a2 * s2);
        return 10 * std::log10 ((nr * nr + ni * ni) / (dr * dr + di * di) + 1e-30);
    }
    static Co norm (double b0, double b1, double b2, double a0, double a1, double a2) { return { b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0 }; }

    void design (const std::array<float, 7>& p)
    {
        set = p;
        const double pi = 3.14159265358979323846;
        auto peak = [&] (double f, double db, double q)
        {
            const double A = std::pow (10.0, db / 40), w = 2 * pi * std::min (f, sr * 0.45) / sr, c = std::cos (w), al = std::sin (w) / (2 * q);
            return norm (1 + al * A, -2 * c, 1 - al * A, 1 + al / A, -2 * c, 1 - al / A);
        };
        auto shelf = [&] (double f, double db, bool high)
        {
            const double A = std::pow (10.0, db / 40), w = 2 * pi * std::min (f, sr * 0.45) / sr, c = std::cos (w), al = std::sin (w) / 2 * std::sqrt (2.0), s = 2 * std::sqrt (A) * al;
            if (high) return norm (A * ((A + 1) + (A - 1) * c + s), -2 * A * ((A - 1) + (A + 1) * c), A * ((A + 1) + (A - 1) * c - s),
                                   (A + 1) - (A - 1) * c + s, 2 * ((A - 1) - (A + 1) * c), (A + 1) - (A - 1) * c - s);
            return norm (A * ((A + 1) - (A - 1) * c + s), 2 * A * ((A - 1) - (A + 1) * c), A * ((A + 1) - (A - 1) * c - s),
                         (A + 1) + (A - 1) * c + s, -2 * ((A - 1) + (A + 1) * c), (A + 1) + (A - 1) * c - s);
        };
        co[0] = shelf (p[3], p[0], false);
        co[1] = peak (p[4], p[1], 0.9);
        co[2] = shelf (p[5], p[2], true);
        for (int b = 0; b < 3; ++b) gainDb[b] = p[(size_t) b];
        gainDb[3] = gainDb[4] = 0;
        if (p[6] > 0.5f && p[2] > 0 && kSibHz < sr * 0.45)
        {
            gainDb[3] = -0.5 * magDb (co[2], kSibHz, sr);   // half of what the shelf adds at the sibilance centre
            co[3] = peak (kSibHz, gainDb[3], kSibQ);
        }
        if (p[6] > 1.5f && kVintageHz < sr * 0.49)
        {
            const double K = std::tan (pi * kVintageHz / sr);
            co[4] = norm (K, K, 0, K + 1, K - 1, 0);   // one-pole low-pass (bilinear)
            gainDb[4] = -3;                          // marks the band active
        }
    }

    // ---- AIR: a dynamic top-end lift fitted to three reference "air" processors (four styles).
    // Each style = low shelf + two bells + high shelf, fitted to the measured response at 100% on quiet input (-24 dBFS).
    // The knob scales every gain (dB) by its measured amount curve; louder input gets less lift (measured at -6 dBFS),
    // interpolated in dB of input level between -24 and -6 dBFS peak. Modern is scaled to about the same lift as the others.
    struct AirStyle { double p[10]; double amt[5]; double dyn[4]; };   // p: LS f,g  P1 f,g,q  P2 f,g,q  HS f,g;  amt at 0/25/50/75/100%;  loud/quiet at 25..100%
    static constexpr AirStyle kAir[4] {
        { { 500, 1.911, 1801, -3.037, 1.922, 4506, 3.887, 0.995, 6864, 11.49 }, { 0.000, 0.291, 0.593, 0.814, 1.000 }, { 0.279, 0.260, 0.279, 0.308 } },   // Air 1
        { { 500, 2.705, 1441, -5.972, 1.212, 5067, 10.29, 0.3, 1.034e+04, 10.62 }, { 0.000, 0.319, 0.539, 0.769, 1.000 }, { 0.305, 0.328, 0.349, 0.375 } },   // Air 2
        { { 350.6, 1.471, 1460, -10.38, 0.645, 2356, 11.07, 0.3, 7858, 12.73 }, { 0.000, 0.280, 0.585, 0.816, 1.000 }, { 0.951, 0.823, 0.709, 0.638 } },   // Modern
        { { 235.8, -2.277, 1830, 9.255, 0.519, 2171, -8.525, 0.3, 3209, 14.19 }, { 0.000, 0.581, 0.859, 0.959, 1.000 }, { 0.522, 0.556, 0.565, 0.545 } }   // Vintage
    };
    static double interp5 (const double* v, double a) { const double d = std::clamp (a, 0.0, 1.0) * 4; const int i = std::min (3, (int) d); return v[i] + (v[i + 1] - v[i]) * (d - i); }
    static double airAmount (int m, double a) { return interp5 (kAir[std::clamp (m, 0, 3)].amt, a); }
    static double airDyn (int m, double a)
    {
        const auto& s = kAir[std::clamp (m, 0, 3)];
        const double d = std::clamp (a, 0.25, 1.0) * 4 - 1; const int i = std::min (2, (int) d);
        return s.dyn[i] + (s.dyn[i + 1] - s.dyn[i]) * (d - i);
    }
    void designAir (int m, double k)   // k scales all gains
    {
        const auto& s = kAir[std::clamp (m, 0, 3)].p;
        const double pi = 3.14159265358979323846;
        auto peak = [&] (double f, double db, double q)
        {
            const double A = std::pow (10.0, db / 40), w = 2 * pi * std::min (f, sr * 0.45) / sr, c = std::cos (w), al = std::sin (w) / (2 * q);
            return norm (1 + al * A, -2 * c, 1 - al * A, 1 + al / A, -2 * c, 1 - al / A);
        };
        auto shelf = [&] (double f, double db, bool high)
        {
            const double A = std::pow (10.0, db / 40), w = 2 * pi * std::min (f, sr * 0.45) / sr, c = std::cos (w), al = std::sin (w) / 2 * std::sqrt (2.0), sq = 2 * std::sqrt (A) * al;
            if (high) return norm (A * ((A + 1) + (A - 1) * c + sq), -2 * A * ((A - 1) + (A + 1) * c), A * ((A + 1) + (A - 1) * c - sq),
                                   (A + 1) - (A - 1) * c + sq, 2 * ((A - 1) - (A + 1) * c), (A + 1) - (A - 1) * c - sq);
            return norm (A * ((A + 1) - (A - 1) * c + sq), 2 * A * ((A - 1) - (A + 1) * c), A * ((A + 1) - (A - 1) * c - sq),
                         (A + 1) + (A - 1) * c + sq, -2 * ((A - 1) + (A + 1) * c), (A + 1) + (A - 1) * c - sq);
        };
        aco[0] = shelf (s[0], s[1] * k, false);
        aco[1] = peak (s[2], s[3] * k, s[4]);
        aco[2] = peak (s[5], s[6] * k, s[7]);
        aco[3] = shelf (s[8], s[9] * k, true);
    }
    inline void processAir (double* x, int numCh, float air, int m)
    {
        double e = 0; for (int c = 0; c < numCh; ++c) e += x[c] * x[c];
        e /= std::max (1, numCh);
        airMs += (e - airMs) * (e > airMs ? aDetA : aDetR);
        if (air <= 0 && airK == 0) return;
        if (--airCount <= 0 || m != airMode || air != airSet)   // update the filters every 32 samples (gains glide)
        {
            airCount = 32; airMode = m; airSet = air;
            const double lvl = 10 * std::log10 (airMs + 1e-12) + 3;   // sine-peak equivalent, as the references were measured
            const double t = std::clamp ((lvl + 24) / 18, 0.0, 1.3);   // 0 at -24 dBFS, 1 at -6 dBFS
            const double dyn = 1 + (airDyn (m, air) - 1) * t;
            const double target = air > 0 ? airAmount (m, air) * std::max (0.1, dyn) : 0.0;
            airK += (target - airK) * 0.25;
            if (air <= 0 && airK < 1e-3) { airK = 0; for (auto& c : ast) for (auto& b : c) b = {}; return; }
            designAir (m, airK);
        }
        for (int b = 0; b < 4; ++b) for (int c = 0; c < numCh; ++c) x[c] = run (aco[b], ast[c][b], x[c]);
    }
    Co aco[4];
    St ast[kMaxCh][4];
    double airMs = 0, airK = 0, aDetA = 0.001, aDetR = 0.001; float airSet = -1; int airMode = 0, airCount = 0;

    double sr = 48000;
    std::array<float, 7> set { 99, 99, 99, 0, 0, 0, 0 };
    double gainDb[5] {};
    Co co[5];
    St st[kMaxCh][5];
};

// ---------------------------------------------------------------- saturator
// EVEN (asymmetric, warm) and ODD (symmetric) apply in line with the knob as drive; CRUSH is a heavy
// fixed-drive stage blended in parallel with the knob as mix. 2x oversampled (47-tap linear-phase
// half-band, 23 samples latency), and automatically level-compensated so the knob adds character, not volume.
class Saturator
{
public:
    static constexpr int kMaxCh = 2, kHalf = 16, kMaxOS = 8, kZ = 2 * kHalf * kMaxOS + 1, kLatency = 2 * kHalf;   // each filter delays kHalf base samples at any factor
    enum Mode { clean = 0, even = 1, odd = 2, crush = 3, tube = 4, classA = 5, modelB = 6 };

    void prepare (double sampleRate)
    {
        sr = sampleRate;
        buildFilter();
        if (caTab[0].empty()) buildCaTables();
        aLev = 1 - std::exp (-1.0 / (0.3 * sr));
        moveDecay = std::exp (-1.0 / (0.25 * sr));
        aMix = 1 - std::exp (-1.0 / (0.003 * sr));
        fadeStep = 1.0 / (0.020 * sr);
        dcR = std::exp (-2 * 3.14159265358979323846 * 5.0 / sr); cleanA = -1;
        classAEq[2][0] = peak (60, 1.0, 1.1); classAEq[2][1] = peak (500, 1.0, -0.6); classAEq[2][2] = peak (3000, 1.0, -0.6); classAEq[2][3] = peak (1000, 1.0, 0.0);   // Tube reference's small fixed tone
        classAEq[0][0] = peak (64.8, 4.000, 0.570); classAEq[0][1] = peak (7511.8, 0.524, -9.682); classAEq[0][2] = peak (5463.4, 0.236, -7.656); classAEq[0][3] = peak (6878.6, 0.335, 14.340);   // A-Class Vocal (Mod) tone, fitted to its -24 dB sweeps
        classAEq[1][0] = peak (47.2, 0.861, 1.631); classAEq[1][1] = peak (1405.6, 1.338, -4.920); classAEq[1][2] = peak (6649.2, 0.412, -16.372); classAEq[1][3] = peak (5380.2, 0.245, 15.721);   // A-Class Vocal (Rec) tone -> MODEL B
        for (int m = 0; m < 3; ++m) if (caUserOn[m]) applyUserEq (m);
        caAtt = 1 - std::exp (-1.0 / (0.0005 * sr)); caA = -1;
        reset();
    }

    void reset()
    {
        cv.fill (0); dcX.fill (0); dcY.fill (0); for (auto& c : caq) for (auto& z : c) z = {}; caSet = 0; caEnv.fill (0); caDetZ.fill (0); for (auto& h : caLinH) h.fill (0); for (auto& h : caDisH) h.fill (0); caHdPos.fill (0); caGain.fill (1); caMs.fill (0); for (auto& a : caBz) for (auto& q : a) q = {}; for (auto& a : caBEnv) a.fill (0); for (auto& a : caBGain) a.fill (1); for (auto& z : caPre) z = 0; for (auto& z : caInv) z = 0; for (auto& z : caPreH) z.fill (0);
        for (auto& c : xh) c.fill (0);
        for (auto& c : zh) c.fill (0);
        pin = pout = 1e-9; comp = 1; pos = 0; zpos.fill (0); active = 0;
    }

    int latency() const { return kLatency; }

    // oversampling factor 2, 4 or 8 (latency is the same at every factor)
    void setOversampling (int f)
    {
        f = f >= 8 ? 8 : f >= 4 ? 4 : 2;
        if (f == os) return;
        os = f; buildFilter(); for (auto& c : zh) c.fill (0); zpos.fill (0); cleanA = caA = -1;
    }

    // trimDb: drive into the curve only (the curve's output is scaled back, so it changes grit, not level; CLASS A / MODEL B:
    // after their level stage). mix: wet/dry blend against the latency-matched dry (no filtering on it, so no comb filtering).
    inline void process (double* x, int numCh, float amount, int mode, float trimDb = 0, float mix = 1)
    {
        const double a = std::clamp ((double) amount, 0.0, 1.0);
        const double trimT = std::pow (10.0, std::clamp ((double) trimDb, -24.0, 24.0) / 20), mixT = std::clamp ((double) mix, 0.0, 1.0);
        const bool trimMoving = std::abs (trimT - trimG) > 1e-4 * trimT;
        trimG += (trimT - trimG) * aMix; mixG += (mixT - mixG) * aMix;
        double eIn = 0, eOut = 0;
        // mode change: 10 ms crossfade from the old curve to the new one (an instant swap clicks)
        if (mode != curMode) { prevMode = curMode < 0 ? mode : curMode; curMode = mode; fade = prevMode == mode ? 1.0 : 0.0; }
        const bool fading = fade < 1.0;
        const double wNew = fading ? fade : 1.0;
        auto sh = [&] (int m, double u, int c) { return m == clean ? cleanShape (u, cv[(size_t) c]) : (m == classA || m == modelB || m == tube) ? classAShape (u, c, trimG) : shape (u, a, m); };
        auto shT = [&] (int m, double u, int c) { return sh (m, u * trimG, c) / trimG; };
        auto isCa = [] (int m) { return m == classA || m == modelB || m == tube; };   // TUBE uses the same path (parameter set 2)
        auto caIdx = [] (int m) { return m == tube ? 2 : m - classA; };
        const bool caOn = isCa (mode) || (fading && isCa (prevMode));
        if (caOn) setClassA (a, caIdx (isCa (mode) ? mode : prevMode));
        for (int c = 0; c < numCh; ++c)
        {
            auto& X = xh[(size_t) c];
            X[(size_t) pos] = x[c];
            double xp = 0;
            if (caOn) { xp = classALevel (caShelf (x[c], caPre[(size_t) c], false), c); caPreH[(size_t) c][(size_t) pos] = xp; }   // CLASS A / MODEL B: treble lift, then the level stage (per band when on)
            // polyphase 2x upsampling: two oversampled values per input sample
            double up[kMaxOS];
            for (int ph = 0; ph < os; ++ph)
            {
                double acc = 0;
                for (int k = ph, j = 0; k < nTaps; k += os, ++j) acc += h[(size_t) k] * X[(size_t) ((pos - j + kHist) % kHist)];
                up[ph] = os * acc;
            }
            double upP[kMaxOS] {};   // the pre-shelved signal, upsampled the same way (CLASS A / MODEL B curve input)
            if (caOn)
                for (int ph = 0; ph < os; ++ph)
                {
                    double acc = 0; const auto& XP = caPreH[(size_t) c];
                    for (int k = ph, j = 0; k < nTaps; k += os, ++j) acc += h[(size_t) k] * XP[(size_t) ((pos - j + kHist) % kHist)];
                    upP[ph] = os * acc;
                }
            // nonlinearity at the oversampled rate, then decimate
            auto& Z = zh[(size_t) c];
            if (mode == clean || (fading && prevMode == clean)) setClean (a);
            for (int ph = 0; ph < os; ++ph)
            {
                auto in = [&] (int m) { return isCa (m) ? upP[ph] : up[ph]; };
                Z[(size_t) zpos[(size_t) c]] = fading ? shT (prevMode, in (prevMode), c) * (1 - wNew) + shT (mode, in (mode), c) * wNew : shT (mode, in (mode), c);
                zpos[(size_t) c] = (zpos[(size_t) c] + 1) % kZ;
                caHdPos[(size_t) c] = (caHdPos[(size_t) c] + 1) & 31;
            }
            double y = 0;
            for (int k = 0; k < nTaps; ++k) y += h[(size_t) k] * Z[(size_t) ((zpos[(size_t) c] - os - k + 2 * kZ) % kZ)];   // decimate on the phase-0 sample: whole-sample latency
            { const double d = y - dcX[(size_t) c] + dcR * dcY[(size_t) c]; dcX[(size_t) c] = y; dcY[(size_t) c] = d; y = d; }   // 5 Hz DC block in every mode (asymmetric curves shift the wave's centre); always running so a mode change never starts from stale state
            {   // CLASS A / MODEL B / TUBE: undo the pre shelf (exact inverse), then the unit's tone
                const double wc = (isCa (mode) ? wNew : 0.0) + (fading && isCa (prevMode) ? 1 - wNew : 0.0);
                if (caOn)
                {
                    const double u = caShelf (y, caInv[(size_t) c], true);
                    double e = u; for (int b = 0; b < 4; ++b) e = classAEq[(size_t) caSet][(size_t) b].run (e, caq[(size_t) c][(size_t) b]);
                    y += wc * (u - y) + wc * caWet * (e - u);
                    y *= 1 + wc * (caMake - 1);
                }
            }
            const double dry = X[(size_t) ((pos - kLatency + kHist) % kHist)];   // same latency, no filtering
            eIn += dry * dry;
            eOut += y * y;
            x[c] = y;
            dryOut[(size_t) c] = dry;
        }
        pos = (pos + 1) % kHist;
        if (fading) fade = std::min (1.0, fade + fadeStep);

        // automatic level compensation (slow, only while there is signal)
        // while the drive is moving the level match runs ~12x faster (fast drive moves otherwise jump in level for ~1 s)
        if (std::abs (a - lastA) > 1e-6 || fading || trimMoving) move = 1.0; else move *= moveDecay;
        lastA = a;
        const double rate = aLev * (1 + 11 * move);
        pin += (eIn - pin) * rate; pout += (eOut - pout) * rate;
        const bool wide = mode == clean || mode == tube || mode == classA || mode == modelB;   // CLEAN/TUBE swing more: +18 dB quiet to -18 dB loud at full drive
        const double lo = wide ? 1.0 / 16 : 0.25, hi = wide ? 16.0 : 4.0;
        if (pin > 1e-7 && a > 0.001 && ! isCa (mode)) comp += (std::clamp (std::sqrt (pin / (pout + 1e-12)), lo, hi) - comp) * rate * 4;
        else comp += (1 - comp) * aLev;
        if (comp < lo || comp > hi) comp += (std::clamp (comp, lo, hi) - comp) * fadeStep * 2;   // a mode change glides into the new range (an instant clamp clicks)
        // at 0 the module is bit-transparent (plain delay); 10 ms crossfade when the knob leaves/returns to 0
        active += ((a > 0 ? 1.0 : 0.0) - active) * aMix;
        if (active < 1e-4 && a <= 0) active = 0;
        for (int c = 0; c < numCh; ++c)
        {
            const double d = dryOut[(size_t) c], v = d + mixG * (x[c] * comp - d);
            x[c] = active <= 0 ? d : d + active * (v - d);
        }
    }

    // static transfer curve (for the UI)
    static double curve (double u, double a, int mode) { return shape (u, a, mode); }

private:
    // CLEAN: one static curve fitted to every tone of the reference capture (Saturation type, drive 2..10, 100 Hz/300 Hz/1 kHz,
    // -36..0 dBFS). Drive is input gain (+4 dB per knob step) with the output scaled back 2 dB per step, like the reference.
    // The curve's bias follows the signal's peak (it walks negative once the peak passes kCTh), which keeps the clipped wave
    // off-centre at every level: mostly 2nd harmonic below the knee, a fixed even-rich pattern when driven hard.
    static constexpr int kCN = 801; static constexpr double kCLo = -8, kCStep = 0.02, kCBeta = 0.281296, kCTh = 0.611923, kCOff = -5.720431;
    static constexpr double kCT[kCN] = {
-1.106472, -1.106441, -1.106409, -1.106378, -1.106346, -1.106315, -1.106284, -1.106252, -1.106221, -1.106189,
-1.106158, -1.106126, -1.106095, -1.106063, -1.106032, -1.106001, -1.105969, -1.105938, -1.105906, -1.105875,
-1.105843, -1.105812, -1.105781, -1.105749, -1.105718, -1.105686, -1.105655, -1.105623, -1.105592, -1.105561,
-1.105529, -1.105498, -1.105466, -1.105435, -1.105403, -1.105372, -1.105341, -1.105309, -1.105278, -1.105246,
-1.105215, -1.105183, -1.105152, -1.105120, -1.105089, -1.105058, -1.105026, -1.104995, -1.104963, -1.104932,
-1.104900, -1.104869, -1.104838, -1.104806, -1.104775, -1.104743, -1.104712, -1.104680, -1.104649, -1.104618,
-1.104586, -1.104555, -1.104523, -1.104492, -1.104460, -1.104429, -1.104398, -1.104366, -1.104335, -1.104303,
-1.104272, -1.104240, -1.104209, -1.104177, -1.104146, -1.104115, -1.104083, -1.104052, -1.104020, -1.103989,
-1.103957, -1.103926, -1.103895, -1.103863, -1.103832, -1.103800, -1.103769, -1.103737, -1.103706, -1.103675,
-1.103643, -1.103612, -1.103580, -1.103549, -1.103517, -1.103486, -1.103455, -1.103423, -1.103392, -1.103360,
-1.103329, -1.103297, -1.103266, -1.103234, -1.103203, -1.103172, -1.103140, -1.103109, -1.103077, -1.103046,
-1.103014, -1.102983, -1.102952, -1.102920, -1.102889, -1.102857, -1.102826, -1.102794, -1.102763, -1.102732,
-1.102700, -1.102669, -1.102637, -1.102606, -1.102574, -1.102543, -1.102512, -1.102480, -1.102449, -1.102417,
-1.102386, -1.102354, -1.102323, -1.102291, -1.102260, -1.102229, -1.102197, -1.102166, -1.102134, -1.102103,
-1.102071, -1.102040, -1.102009, -1.101977, -1.101946, -1.101914, -1.101883, -1.101851, -1.101820, -1.101789,
-1.101757, -1.101728, -1.101702, -1.101679, -1.101659, -1.101641, -1.101625, -1.101611, -1.101598, -1.101587,
-1.101577, -1.101568, -1.101560, -1.101553, -1.101546, -1.101540, -1.101534, -1.101529, -1.101525, -1.101521,
-1.101517, -1.101513, -1.101510, -1.101507, -1.101504, -1.101502, -1.101499, -1.101497, -1.101495, -1.101493,
-1.101491, -1.101489, -1.101488, -1.101486, -1.101485, -1.101484, -1.101482, -1.101481, -1.101480, -1.101479,
-1.101478, -1.101477, -1.101476, -1.101475, -1.101474, -1.101473, -1.101473, -1.101472, -1.101471, -1.101470,
-1.101470, -1.101469, -1.101469, -1.101468, -1.101467, -1.101467, -1.101466, -1.101466, -1.101465, -1.101465,
-1.101464, -1.101463, -1.101463, -1.101462, -1.101462, -1.101462, -1.101461, -1.101461, -1.101460, -1.101460,
-1.101459, -1.101459, -1.101458, -1.101458, -1.101458, -1.101457, -1.101457, -1.101456, -1.101456, -1.101456,
-1.101455, -1.101455, -1.101454, -1.101454, -1.101454, -1.101453, -1.101453, -1.101452, -1.101452, -1.101452,
-1.101451, -1.101451, -1.101450, -1.101450, -1.101450, -1.101449, -1.101449, -1.101448, -1.101448, -1.101448,
-1.101447, -1.101447, -1.101447, -1.101446, -1.101446, -1.101445, -1.101445, -1.101444, -1.101443, -1.101443,
-1.101442, -1.101440, -1.101439, -1.101437, -1.101435, -1.101432, -1.101429, -1.101424, -1.101419, -1.101411,
-1.101401, -1.101388, -1.101371, -1.101348, -1.101317, -1.101277, -1.101223, -1.101150, -1.101054, -1.100927,
-1.100758, -1.100536, -1.100244, -1.099864, -1.099373, -1.098742, -1.097938, -1.096925, -1.095662, -1.094103,
-1.092206, -1.089926, -1.087224, -1.084072, -1.080452, -1.076367, -1.071836, -1.066907, -1.061648, -1.056152,
-1.050532, -1.044891, -1.039257, -1.033636, -1.028034, -1.022457, -1.016908, -1.011393, -1.005915, -1.000477,
-0.995082, -0.989732, -0.984429, -0.979173, -0.973966, -0.968808, -0.963697, -0.958635, -0.953619, -0.948648,
-0.943721, -0.938834, -0.933987, -0.929174, -0.924394, -0.919643, -0.914917, -0.910211, -0.905521, -0.900842,
-0.896169, -0.891489, -0.886768, -0.881967, -0.877049, -0.871979, -0.866723, -0.861248, -0.855523, -0.849517,
-0.843202, -0.836552, -0.829545, -0.822163, -0.814392, -0.806229, -0.797674, -0.788739, -0.779448, -0.769834,
-0.759945, -0.749832, -0.739515, -0.729009, -0.718324, -0.707469, -0.696452, -0.685278, -0.673950, -0.662470,
-0.650836, -0.639044, -0.627086, -0.614954, -0.602634, -0.590110, -0.577358, -0.564328, -0.550981, -0.537287,
-0.523234, -0.508826, -0.494086, -0.479055, -0.463798, -0.448400, -0.432949, -0.417473, -0.401980, -0.386474,
-0.370957, -0.355424, -0.339869, -0.324274, -0.308459, -0.292138, -0.275105, -0.257244, -0.238555, -0.219167,
-0.199361, -0.179474, -0.159588, -0.139702, -0.119816, -0.099930, -0.080025, -0.060050, -0.040028, -0.020008,
0.000000, 0.019973, 0.039857, 0.059673, 0.079468, 0.099251, 0.119046, 0.138913, 0.158889, 0.178975,
0.199133, 0.219255, 0.239112, 0.258512, 0.277341, 0.295563, 0.313207, 0.330365, 0.347176, 0.363753,
0.380144, 0.396377, 0.412464, 0.428401, 0.444168, 0.459733, 0.475054, 0.490106, 0.504861, 0.519289,
0.533355, 0.547020, 0.560245, 0.572988, 0.585208, 0.596866, 0.607782, 0.617349, 0.625166, 0.631186,
0.635601, 0.638719, 0.640861, 0.642309, 0.643281, 0.643938, 0.644389, 0.644706, 0.644939, 0.645117,
0.645262, 0.645388, 0.645498, 0.645594, 0.645679, 0.645754, 0.645821, 0.645881, 0.645934, 0.645982,
0.646025, 0.646065, 0.646102, 0.646135, 0.646167, 0.646196, 0.646224, 0.646251, 0.646277, 0.646303,
0.646328, 0.646353, 0.646379, 0.646406, 0.646434, 0.646466, 0.646500, 0.646540, 0.646584, 0.646636,
0.646696, 0.646767, 0.646851, 0.646952, 0.647073, 0.647219, 0.647396, 0.647609, 0.647866, 0.648176,
0.648546, 0.648987, 0.649508, 0.650117, 0.650822, 0.651628, 0.652538, 0.653547, 0.654649, 0.655830,
0.657071, 0.658351, 0.659666, 0.661017, 0.662404, 0.663828, 0.665287, 0.666783, 0.668316, 0.669886,
0.671492, 0.673136, 0.674816, 0.676532, 0.678286, 0.680076, 0.681902, 0.683764, 0.685662, 0.687595,
0.689563, 0.691565, 0.693602, 0.695672, 0.697774, 0.699909, 0.702075, 0.704272, 0.706499, 0.708755,
0.711039, 0.713350, 0.715687, 0.718049, 0.720435, 0.722844, 0.725275, 0.727726, 0.730196, 0.732685,
0.735189, 0.737709, 0.740243, 0.742788, 0.745345, 0.747911, 0.750485, 0.753065, 0.755650, 0.758238,
0.760827, 0.763417, 0.766001, 0.768576, 0.771137, 0.773680, 0.776200, 0.778693, 0.781155, 0.783583,
0.785972, 0.788319, 0.790621, 0.792874, 0.795077, 0.797227, 0.799321, 0.801357, 0.803334, 0.805250,
0.807105, 0.808896, 0.810624, 0.812288, 0.813888, 0.815424, 0.816895, 0.818304, 0.819649, 0.820932,
0.822155, 0.823317, 0.824420, 0.825466, 0.826457, 0.827393, 0.828276, 0.829108, 0.829892, 0.830628,
0.831318, 0.831965, 0.832570, 0.833135, 0.833662, 0.834154, 0.834611, 0.835035, 0.835429, 0.835793,
0.836131, 0.836443, 0.836730, 0.836995, 0.837239, 0.837463, 0.837669, 0.837857, 0.838030, 0.838187,
0.838331, 0.838463, 0.838582, 0.838691, 0.838790, 0.838879, 0.838961, 0.839034, 0.839101, 0.839161,
0.839215, 0.839264, 0.839307, 0.839347, 0.839382, 0.839414, 0.839443, 0.839468, 0.839491, 0.839511,
0.839529, 0.839545, 0.839560, 0.839572, 0.839584, 0.839594, 0.839603, 0.839611, 0.839618, 0.839624,
0.839629, 0.839634, 0.839638, 0.839642, 0.839645, 0.839648, 0.839651, 0.839653, 0.839655, 0.839657,
0.839658, 0.839659, 0.839661, 0.839662, 0.839664, 0.839665, 0.839666, 0.839668, 0.839669, 0.839670,
0.839672, 0.839673, 0.839675, 0.839676, 0.839677, 0.839679, 0.839680, 0.839682, 0.839683, 0.839684,
0.839686, 0.839687, 0.839688, 0.839690, 0.839691, 0.839693, 0.839694, 0.839695, 0.839697, 0.839698,
0.839700, 0.839701, 0.839702, 0.839704, 0.839705, 0.839706, 0.839708, 0.839709, 0.839711, 0.839712,
0.839713, 0.839715, 0.839716, 0.839718, 0.839719, 0.839720, 0.839722, 0.839723, 0.839724, 0.839726,
0.839727, 0.839729, 0.839730, 0.839731, 0.839733, 0.839734, 0.839736, 0.839737, 0.839738, 0.839740,
0.839741, 0.839742, 0.839744, 0.839745, 0.839747, 0.839748, 0.839749, 0.839751, 0.839752, 0.839754,
0.839755, 0.839756, 0.839758, 0.839759, 0.839760, 0.839762, 0.839763, 0.839765, 0.839766, 0.839767,
0.839769, 0.839770, 0.839771, 0.839773, 0.839774, 0.839776, 0.839777, 0.839778, 0.839780, 0.839781,
0.839783, 0.839784, 0.839785, 0.839787, 0.839788, 0.839789, 0.839791, 0.839792, 0.839794, 0.839795,
0.839796, 0.839798, 0.839799, 0.839801, 0.839802, 0.839803, 0.839805, 0.839806, 0.839807, 0.839809,
0.839810, 0.839812, 0.839813, 0.839814, 0.839816, 0.839817, 0.839819, 0.839820, 0.839821, 0.839823,
0.839824, 0.839825, 0.839827, 0.839828, 0.839830, 0.839831, 0.839832, 0.839834, 0.839835, 0.839837,
0.839838, 0.839839, 0.839841, 0.839842, 0.839843, 0.839845, 0.839846, 0.839848, 0.839849, 0.839850,
0.839852, 0.839853, 0.839855, 0.839856, 0.839857, 0.839859, 0.839860, 0.839861, 0.839863, 0.839864,
0.839866
    };
    static double cleanCurve (double u)
    {
        const double p = (std::clamp (u, kCLo, -kCLo) - kCLo) / kCStep;
        const int i = std::clamp ((int) p, 0, kCN - 2); const double t = p - i;
        const double y0 = kCT[std::max (0, i - 1)], y1 = kCT[i], y2 = kCT[i + 1], y3 = kCT[std::min (kCN - 1, i + 2)];
        return y1 + 0.5 * t * (y2 - y0 + t * (2 * y0 - 5 * y1 + 4 * y2 - y3 + t * (3 * (y1 - y2) + y3 - y0)));   // Catmull-Rom
    }
    void setClean (double a)
    {
        if (a == cleanA) return;
        cleanA = a;
        const double d = 10 * std::clamp (a, 0.0, 1.0), osr = os * sr;
        cG = std::pow (10.0, (4 * d + kCOff) / 20); cK = std::pow (10.0, -(2 * d + kCOff) / 20);
        cKc = 1 - std::exp (-1 / (0.001 * osr)); cKr = 1 - std::exp (-1 / (0.1 * osr));   // bias detector: 1 ms attack, 100 ms release
        cWet = std::min (1.0, a / 0.2);                                                  // blend in from dry over the first two steps
    }
    inline double cleanShape (double x, double& env) const
    {
        const double u = cG * x, r = std::abs (u);
        env += (r - env) * (r > env ? cKc : cKr);
        const double b = -kCBeta * std::max (0.0, env - kCTh);
        return x + cWet * (cK * (cleanCurve (u + b) - cleanCurve (b)) - x);
    }
    double cleanA = -1, cG = 1, cC = 1, cP = 3, cB = 0, cK = 1, cKc = 0, cKr = 0, cWet = 0, dcR = 0.9993;
    std::array<double, kMaxCh> cv {}, dcX {}, dcY {};

    // CLASS A / MODEL B (v4, 1.0.4): fitted in the time domain to a reference class-A vocal strip ("Mod" -> CLASS A, "Rec" -> MODEL B)
    // at 11 drive steps (tones at 6 frequencies x 7 levels: fundamental level and 2nd-5th harmonics; two-tone IMD). Structure:
    //   1st-order treble lift -> peak detector (fast attack, per-drive release) -> range-limited gain (threshold, ratio, max range),
    //   smoothed with the measured attack / release -> curve y = (s(G g u + b) - s(b)) / (G s'(b)), unity small-signal gain,
    //   s = a fitted table curve per mode (kCaKnots; p in kCa is unused)
    //   -> exact inverse of the lift -> the unit's tone EQ -> fixed make-up (unity at 1 kHz, -12 dBFS). No slow level match.
    // The level stage's fast detector ripples the gain inside each cycle, which is where most of MODEL B's harmonics come from.
    // Plus level-independent 2nd / 3rd harmonics (Chebyshev terms normalised by the signal's amplitude): the reference keeps a
    // harmonic floor even on quiet input.
public:
    struct CaRow { double gDb, b, tDb, rangeDb, detRelMs, atkMs, relMs, makeDb, c2, c3; };
    // bnd (all 0 = one full-band gain): [0] sigma, how far each band's detector moves from the full-band level to its own band;
    // [1..3] crossovers Hz (0 = 80 / 3000 / 9000); then per band low / high / top: threshold offset dB, range offset dB,
    // make-up dB, log2 release scale. Bands: low = LP(x), high = HP(x - low), mid = the rest; top = HP(x), stacked on high.
    struct CaSet { double p, shelfHz, shelfDb, ratio, detAtkMs, detShelfHz, detShelfDb; CaRow rows[11]; double harmDelay = 0; double bnd[16] {}; };   // harmDelay: distortion vs clean part, base samples
private:
    static constexpr CaSet kCa[3] {
      // Mod (1.1.22): band split refit, run Mod2_20261207_080119 (pband2). Before: fitted on psim (plugin code) to the v3 capture, Mod2_20261204_041450.json, prep 31bdfbaebad6. Was: table curve, pre shelf 15819.7 Hz +18.000 dB, ratio 29.9943, detector attack 0.0233 ms, detector shelf 2484 Hz -12.54 dB
      { 0.826, 6088.78, 10.7619, 4.3779, 0.0620429, 3411.27, -18.5974, {
        { -0.128122, -0.0132746, -28.3402, 7.84058, 0.1, 24.8152, 43.1802, 6.4985, -0.01775, -0.00209151 },
        { -0.128122, -0.0132746, -28.3402, 7.84058, 0.1, 24.8152, 43.1802, 6.4985, -0.01775, -0.00209151 },
        { 4.10777, -0.00505153, -31.8758, 8.79123, 0.1, 18.087, 36.4433, 7.77899, -0.0176561, -0.000854368 },
        { 4.86146, -0.0043523, -32.3823, 9.31431, 0.1, 21.2918, 35.4855, 8.03349, -0.0175099, -0.00175025 },
        { 9.39892, 0.0160899, -33.8473, 10.7839, 0.1, 27.1562, 57.0759, 8.814, -0.0153702, 0.000366714 },
        { 11.0285, 0.0283093, -36.1793, 13.311, 0.1, 36.6502, 74.1863, 9.87903, -0.0150608, -0.00371238 },
        { 10.2604, 0.0608427, -18.7671, 38.2384, 0.113047, 8.74579, 357.81, 7.83956, -0.0128432, -0.00482173 },
        { 12.936, 0.0190264, -20.2485, 40, 0.255377, 19.7969, 325.621, 8.73965, -0.0164076, -0.00525723 },
        { 14.5103, 0.0345309, -19.3346, 40, 0.240046, 0.5, 201.438, 9.45627, -0.0141985, 0.0036071 },
        { 18.2867, 0.0284822, -23.6189, 40, 0.592994, 0.5, 308.01, 11.8205, -0.0157614, 0.00870782 },
        { 23.2979, 0.0941627, -29.283, 40, 50.9143, 0.5, 15.4751, 15.3762, 0.00144506, 0.00660762 } }, 0.119319, { 0.70001, 121.377, 3623.53, 9157.61, -1.64075, 1.8678, 1.89497, -0.936672, -1.21708, -1.34085, 2.63227, -1, -10.6473, 1.37679, 8.56605, -0.884951 } },
      // Rec (1.1.22): band split refit, run Rec2_20261207_075926 (pband2). Before: table curve, pre shelf 17645.9 Hz +15.144 dB, ratio 2.0282, detector attack 0.0969 ms, detector shelf 5026 Hz -12.79 dB
      { 5.974, 3283.65, 7.12941, 1.9603, 3.50717, 15000, -24, {
        { -15.3515, 0.0694993, -18.9944, 39.6174, 5.32955, 24.8567, 93.8716, 2.35079, -0.000961597, -0.000441565 },
        { -15.3515, 0.0694993, -18.9944, 39.6174, 5.32955, 24.8567, 93.8716, 2.35079, -0.000961597, -0.000441565 },
        { -18.2383, 0.0783503, -20.8045, 19.7415, 51.3987, 2.61412, 5, 3.26841, -0.00135682, 0.000923831 },
        { -21.7642, 0.0262395, -25.9031, 13.5291, 19.7881, 3.49423, 5, 3.91649, -0.00483723, 0.00132408 },
        { -13.2733, 0.0164095, -28.8314, 14.9461, 10.9783, 8.53853, 6.23528, 4.96098, -0.00604589, 0.00115237 },
        { -11.8293, 0.0206492, -31.0142, 14.0606, 14.6402, 6.27477, 5.44822, 5.99892, -0.0055913, 0.00156441 },
        { -6.78176, 0.0182355, -34.088, 12.6533, 15.7418, 5.50891, 5, 6.84332, -0.00677579, 0.00133013 },
        { -0.335354, 0.0282879, -42.598, 16.368, 19.8572, 2.67942, 5, 10.1076, -0.00541838, 0.00184999 },
        { 1.28206, 0.0143818, -39.4511, 14.151, 13.4561, 8.56396, 5, 9.09789, 0.00262204, 0.00173176 },
        { 4.38421, 0.0434137, -45.218, 11.1426, 4.63166, 11.8264, 15.9077, 9.74886, 0.00263711, 0.004135 },
        { 10.1673, 0.0716805, -49.0097, 15.0946, 47.3525, 2.41401, 5, 12.833, 0.00586488, 0.00322452 } }, -0.0206372, { 0.668627, 260.667, 1138.62, 5727.77, -6.08326, 1.33944, 0.50647, -0.0738951, 2.36956, -5.47935, -2.24869, -1, 7.96421, -0.599736, 5.42761, -1 } },
      // Tube: symmetric table curve, pre shelf 47.7 Hz +1.211 dB, no level stage (range ~0), no H2 term
      { 0.80077, 47.75, 1.2106, 11.25557, 0.70218, 1000.0, 0.000, {
        {  -0.9155,  0.00000,  -30.203,  0.0000,    5.609,    1.0,    0.0,   0.133,  0.000000,  0.000245 },
        {   1.3071,  0.00000,  -29.442,  0.0000,    6.744,    1.0,    0.0,   0.202,  0.000000,  0.000588 },
        {   1.9197,  0.00000,  -28.680,  0.0000,    8.107,    1.0,  149.0,   0.228,  0.000000,  0.000174 },
        {   4.3546,  0.00000,  -27.919,  0.0000,    9.747,    1.0,    1.0,   0.381,  0.000000,  0.000271 },
        {   7.1090,  0.00000,  -27.157,  0.0000,   11.717,    1.0,    1.0,   0.708,  0.000000,  0.000367 },
        {   9.8955,  0.00000,  -26.776,  0.0000,   12.848,    1.0,    1.0,   1.315,  0.000000,  0.000682 },
        {  12.6820,  0.00000,  -26.395,  0.0000,   14.087,    1.0,    1.0,   2.524,  0.000000,  0.000997 },
        {  15.9250,  0.00000,  -26.015,  0.0000,   15.446,    1.0,    1.0,   4.968,  0.000000,  0.000767 },
        {  19.1680,  0.00000,  -25.634,  0.0000,   16.935,    1.0,    1.0,   7.860,  0.000000,  0.000537 },
        {  22.3172,  0.00000,  -24.872,  0.0000,   20.360,    1.0,    1.0,  10.807,  0.000000,  0.000614 },
        {  25.0345,  0.00000,  -24.110,  0.0000,   24.477,    1.0,    1.0,  13.365,  0.000000,  0.000557 } } }
    };
    void setClassA (double a, int set)
    {
        if (a == caA && set == caSet) return;
        caA = a; caSet = set;
        const auto& S = caUserOn[set] ? caUser[set] : kCa[set];
        const double d = std::clamp (a, 0.0, 1.0) * 10; const int i = std::min (9, (int) d); const double t = d - i;
        const auto& L = S.rows[i]; const auto& R = S.rows[i + 1];
        auto mix = [t] (double l, double r) { return l + (r - l) * t; };
        caP = S.p; caG = std::pow (10.0, mix (L.gDb, R.gDb) / 20); caB = mix (L.b, R.b); caT = mix (L.tDb, R.tDb); caRange = mix (L.rangeDb, R.rangeDb);
        caK = 2e-4 / (caG * (sClip (caB + 1e-4) - sClip (caB - 1e-4))); caS0 = sClip (caB);
        caR1 = 1 - 1 / S.ratio;
        caMake = std::pow (10.0, mix (L.makeDb, R.makeDb) / 20); caC2 = mix (L.c2, R.c2); caC3 = mix (L.c3, R.c3);
        caWet = 1;   // the reference already colours at 0%: full tone at every drive
        caHd = std::clamp (S.harmDelay, -1.9, 1.9);
        auto co = [this] (double ms) { return 1 - std::exp (-1.0 / (std::max (ms, 0.005) * 1e-3 * sr)); };
        caAtt = co (S.detAtkMs); caDetRel = co (mix (L.detRelMs, R.detRelMs));
        caAtk = co (mix (L.atkMs, R.atkMs) / 2.2); caRel = co (mix (L.relMs, R.relMs) / 2.2);
        const double g = std::pow (10.0, S.shelfDb / 20), w = std::tan (3.14159265358979323846 * S.shelfHz / sr), a0 = 1 + w;
        caSb0 = (g + w) / a0; caSb1 = (w - g) / a0; caSa1 = (w - 1) / a0;   // lift: (b0 + b1 z^-1) / (1 + a1 z^-1)
        const double gd = std::pow (10.0, S.detShelfDb / 20), wd = std::tan (3.14159265358979323846 * S.detShelfHz / sr), ad = 1 + wd;
        caDb0 = (gd + wd) / ad; caDb1 = (wd - gd) / ad; caDa1 = (wd - 1) / ad;   // detector-only shelf: the units compress lows harder than highs
        const double* B = S.bnd; caBandOn = false; for (int k = 0; k < 16; ++k) caBandOn |= B[k] != 0;
        caSig = std::clamp (B[0], 0.0, 1.0);
        const double fx[3] { B[1] > 0 ? B[1] : 80.0, B[2] > 0 ? B[2] : 3000.0, B[3] > 0 ? B[3] : 9000.0 };
        for (int k = 0; k < 3; ++k) caXo[(size_t) k] = Bq::pass (sr, std::min (fx[k], 0.45 * sr), k == 0);
        for (int b = 0; b < 3; ++b)
        {
            const double* q = B + 4 + 4 * b; const double sc = std::pow (2.0, std::clamp (q[3], -6.0, 6.0));
            caBT[(size_t) b] = caT + q[0]; caBR[(size_t) b] = std::max (0.0, caRange + q[1]); caBM[(size_t) b] = std::pow (10.0, q[2] / 20);
            caBDetRel[(size_t) b] = co (mix (L.detRelMs, R.detRelMs) * sc); caBRel[(size_t) b] = co (mix (L.relMs, R.relMs) * sc / 2.2);
        }
    }
    struct Bq   // 2nd-order Butterworth low / high pass (transposed direct form II)
    {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        static Bq pass (double fs, double f, bool low)
        {
            const double w = 2 * 3.14159265358979323846 * f / fs, cw = std::cos (w), al = std::sin (w) / (2 * 0.70710678118654752), a0 = 1 + al;
            Bq q; q.a1 = -2 * cw / a0; q.a2 = (1 - al) / a0;
            if (low) { q.b0 = q.b2 = (1 - cw) / 2 / a0; q.b1 = (1 - cw) / a0; } else { q.b0 = q.b2 = (1 + cw) / 2 / a0; q.b1 = -(1 + cw) / a0; }
            return q;
        }
        inline double run (double x, std::array<double, 2>& z) const { const double y = b0 * x + z[0]; z[0] = b1 * x - a1 * y + z[1]; z[1] = b2 * x - a2 * y; return y; }
    };
    inline double caShelf (double x, double& z, bool inverse) const   // 1st-order high shelf, or its exact inverse
    {
        const double b0 = inverse ? 1 / caSb0 : caSb0, b1 = inverse ? caSa1 / caSb0 : caSb1, a1 = inverse ? caSb1 / caSb0 : caSa1;
        const double y = b0 * x + z; z = b1 * x - a1 * y; return y;
    }
    // curve: log-slope knots at +-kCaKn (positive side, then negative), linear between, flat beyond; integrated once into a table
    static constexpr double kCaKn[11] { 0.05, 0.1, 0.2, 0.35, 0.5, 0.7, 1.0, 1.4, 2.0, 3.0, 5.0 };
    static constexpr double kCaKnots[3][22] {
        { 0.031471, 0.033293, 0.045843, -0.017007, -0.113356, -0.598859, -0.343586, -1.413743, -0.255928, -0.742916, -1.093355, 0.021536, 0.008850, -0.032954, -0.043503, -0.226014, -0.423095, -0.746802, -0.911677, -8.000000, -8.000000, -0.790751 },
        { 0.021549, 0.002457, -0.126572, -0.415375, -0.476380, -0.678886, -0.889585, -0.404264, -1.849139, -0.346646, -8.000000, 0.000201, -0.075660, -0.193858, -0.439978, -0.476361, -0.769583, -0.704314, -0.579715, -0.234925, -3.928552, -8.000000 },
        { -0.004447, -0.012081, -0.031772, -0.088092, -0.202871, -0.382928, -0.900577, -3.326734, -5.221850, -5.838659, -6.138363, -0.004447, -0.012081, -0.031772, -0.088092, -0.202871, -0.382928, -0.900577, -3.326734, -5.221850, -5.838659, -6.138363 } };
    static constexpr double kCaU0 = -16, kCaDu = 0.004; static constexpr int kCaNu = 8001;
public:
    // Fitting: run a parameter set other than the built-in tables (the fitter simulates with this exact code).
    // eq: 4 peaks as (Hz, Q, dB). Call after prepare().
    void setUserClassA (int set, const CaSet& S, const double* knots22, const double* eq12)
    {
        caUser[set] = S; std::copy (knots22, knots22 + 22, caUserKnots[set]); std::copy (eq12, eq12 + 12, caUserEq[set]); caUserOn[set] = true;
        buildCaTables(); applyUserEq (set); caA = -1;
    }
private:
    CaSet caUser[3] {}; double caUserKnots[3][22] {}, caUserEq[3][12] {}; bool caUserOn[3] {};
    void applyUserEq (int m) { for (int b = 0; b < 4; ++b) classAEq[(size_t) m][(size_t) b] = peak (caUserEq[m][3 * b], caUserEq[m][3 * b + 1], caUserEq[m][3 * b + 2]); }
    std::vector<double> caTab[3];
    void buildCaTables()
    {
        for (int m = 0; m < 3; ++m)
        {
            const double* kp = caUserOn[m] ? caUserKnots[m] : kCaKnots[m]; const double* kq = kp + 11;
            auto ls = [&] (double u) { const double a = std::abs (u); const double* k = u >= 0 ? kp : kq; if (a <= kCaKn[0]) return k[0] * a / kCaKn[0];
                for (int j = 1; j < 11; ++j) if (a <= kCaKn[j]) return k[j - 1] + (k[j] - k[j - 1]) * (a - kCaKn[j - 1]) / (kCaKn[j] - kCaKn[j - 1]); return k[10]; };
            auto& t = caTab[m]; t.assign (kCaNu, 0.0); const int c = (kCaNu - 1) / 2;
            for (int i = c + 1; i < kCaNu; ++i) { const double u = kCaU0 + i * kCaDu; t[(size_t) i] = t[(size_t) i - 1] + kCaDu * 0.5 * (std::exp (ls (u)) + std::exp (ls (u - kCaDu))); }
            for (int i = c - 1; i >= 0; --i) { const double u = kCaU0 + i * kCaDu; t[(size_t) i] = t[(size_t) i + 1] - kCaDu * 0.5 * (std::exp (ls (u)) + std::exp (ls (u + kCaDu))); }
        }
    }
    inline double sClip (double u) const
    {
        const auto& t = caTab[caSet]; const double p = (std::clamp (u, kCaU0, -kCaU0) - kCaU0) / kCaDu; const int i = std::min (kCaNu - 2, (int) p);
        return t[(size_t) i] + (t[(size_t) i + 1] - t[(size_t) i]) * (p - i);
    }
    // peak detector -> range-limited static gain -> attack / release smoothing. Returns the curve input: x itself, or with
    // bands on, x with each band scaled by its gain relative to the mid band's (the mid gain is applied at the curve).
    inline double classALevel (double x, int c)
    {
        auto& z = caDetZ[(size_t) c]; const double xd = caDb0 * x + z; z = caDb1 * x - caDa1 * xd;
        auto& e = caEnv[(size_t) c]; const double r = std::abs (xd);
        e += (r > e ? caAtt : caDetRel) * (r - e);
        auto law = [this] (double env, double T, double Rg) { const double cdb = std::max (0.0, 20 * std::log10 (std::max (env, 1e-9)) - T) * caR1;
                                                              return std::pow (10.0, -Rg * (1 - std::exp (-cdb / std::max (Rg, 1e-3))) / 20); };
        auto& g = caGain[(size_t) c];
        if (! caBandOn) { const double want = law (e, caT, caRange); g += (want < g ? caAtk : caRel) * (want - g); return x; }
        auto& Z = caBz[(size_t) c]; auto& E = caBEnv[(size_t) c]; auto& G = caBGain[(size_t) c];
        auto split = [&] (double v, int o, double* s)   // s: mid, low, high, top
        { s[1] = caXo[0].run (v, Z[(size_t) o]); const double rest = v - s[1]; s[2] = caXo[1].run (rest, Z[(size_t) o + 1]); s[0] = rest - s[2]; s[3] = caXo[2].run (v, Z[(size_t) o + 2]); };
        double sx[4], sd[4]; split (x, 0, sx); split (xd, 3, sd);
        for (int b = 0; b < 4; ++b) { const double rb = std::abs (sd[b]); auto& eb = E[(size_t) b]; eb += (rb > eb ? caAtt : (b ? caBDetRel[(size_t) b - 1] : caDetRel)) * (rb - eb); }
        auto lv = [&] (int b) { return (1 - caSig) * e + caSig * E[(size_t) b]; };
        { const double want = law (lv (0), caT, caRange); g += (want < g ? caAtk : caRel) * (want - g); }
        double y = x;
        for (int b = 1; b < 4; ++b)
        {
            const double want = law (lv (b), caBT[(size_t) b - 1], caBR[(size_t) b - 1]); auto& gb = G[(size_t) b - 1];
            gb += (want < gb ? caAtk : caBRel[(size_t) b - 1]) * (want - gb);
            y += (caBM[(size_t) b - 1] * gb / std::max (g, 1e-6) - 1) * sx[b];
        }
        return y;
    }
    bool caBandOn = false; double caSig = 0; std::array<Bq, 3> caXo {}; std::array<double, 3> caBT {}, caBR {}, caBM {}, caBDetRel {}, caBRel {};
    std::array<std::array<std::array<double, 2>, 6>, kMaxCh> caBz {}; std::array<std::array<double, 4>, kMaxCh> caBEnv {}; std::array<std::array<double, 3>, kMaxCh> caBGain {};
    // level-independent harmonics on v (the level-staged curve input), at the 2x rate; ms tracks v's mean square over ~20 ms
    inline double caHarm (double v, int c)
    {
        auto& m = caMs[(size_t) c]; m += caMsA * (v * v - m);
        const double A = std::max (std::sqrt (2 * m), std::abs (v)) + 1e-9;   // never below the sample itself: a click after silence must not divide by ~0
        return caC2 * (2 * v * v - A * A) / A + caC3 * (4 * v * v * v - 3 * A * A * v) / (A * A);
    }
    // x arrives multiplied by the SAT trim (tr), so the trim drives the curve harder without changing level
    inline double classAShape (double x, int c, double)
    {
        const double g = caGain[(size_t) c], y = caK * (sClip (caG * g * x + caB) - caS0) + caHarm (g * x, c);
        if (caHd == 0) return x + caWet * (y - x);
        // harmonic delay: the distortion (y - g x) shifted against the clean part g x by a fraction of a sample.
        // Written to slot caHdPos (advanced once per oversampled sample), so a second call in a crossfade is harmless.
        auto& L = caLinH[(size_t) c]; auto& D = caDisH[(size_t) c]; const int p = caHdPos[(size_t) c];
        L[(size_t) p] = g * x; D[(size_t) p] = y - g * x;
        auto at = [p] (const std::array<double, 32>& h, double d) { const int i = (int) d; const double f = d - i; return h[(size_t) ((p - i) & 31)] * (1 - f) + h[(size_t) ((p - i - 1) & 31)] * f; };
        return at (L, std::max (0.0, -caHd) * os) + at (D, std::max (0.0, caHd) * os);
    }
    std::array<double, kMaxCh> caEnv {}, caGain {}, caPre {}, caInv {}, caMs {}, caDetZ {};
    std::array<std::array<double, 32>, kMaxCh> caLinH {}, caDisH {}; std::array<int, kMaxCh> caHdPos {}; double caHd = 0;
    double caC2 = 0, caC3 = 0, caMsA = 0.001;
    std::array<std::array<double, 64>, kMaxCh> caPreH {};   // 64 = kHist (declared below)
    double caA = -1, caG = 1, caB = 0, caK = 1, caS0 = 0, caWet = 0, caP = 2, caT = -30, caRange = 10, caR1 = 0.5, caMake = 1;
    double caAtt = 0.04, caDetRel = 0.001, caAtk = 0.002, caRel = 0.0002, caSb0 = 1, caSb1 = 0, caSa1 = 0, caDb0 = 1, caDb1 = 0, caDa1 = 0; int caSet = 0;

    struct Peak
    {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        inline double run (double x, std::array<double, 2>& z) const { const double y = b0 * x + z[0]; z[0] = b1 * x - a1 * y + z[1]; z[1] = b2 * x - a2 * y; return y; }
    };
    Peak peak (double f, double q, double db) const
    {
        const double A = std::pow (10.0, db / 40), w = 2 * 3.14159265358979323846 * f / sr, al = std::sin (w) / (2 * q), a0 = 1 + al / A;
        Peak p; p.b0 = (1 + al * A) / a0; p.b1 = -2 * std::cos (w) / a0; p.b2 = (1 - al * A) / a0; p.a1 = p.b1; p.a2 = (1 - al / A) / a0; return p;
    }
    std::array<std::array<Peak, 4>, 3> classAEq {};
    std::array<std::array<std::array<double, 2>, 4>, kMaxCh> caq {};

    static inline double shape (double u, double a, int mode)
    {
        if (a <= 0) return u;
        if (mode == crush)
        {
            const double wet = std::tanh (18 * u + 0.12) - std::tanh (0.12);
            return u * (1 - a) + wet * 0.35 * a;                          // parallel blend; knob = mix
        }
        double nl;
        if (mode == even) { const double d = 1 + 4 * a, b = 0.25 * a; nl = (std::tanh (d * (u + b)) - std::tanh (d * b)) / std::tanh (d); }
        else              { const double d = 1 + 5 * a; nl = std::tanh (d * u) / std::tanh (d); }
        const double m = std::min (1.0, a * 10);                          // continuous from 0
        return u + m * (nl - u);
    }

    static constexpr int kHist = 64;
    double sr = 48000, aLev = 0.001, aMix = 0.01, pin = 1e-9, pout = 1e-9, comp = 1, active = 0, lastA = 0, move = 0, moveDecay = 0.9999, trimG = 1, mixG = 1;
    std::array<double, kMaxCh> dryOut {};
    std::array<double, kZ> h {};
    int os = 4, nTaps = 2 * kHalf * 4 + 1;
    void buildFilter()
    {
        // windowed-sinc low-pass at the oversampled rate, cutoff just under the base-rate Nyquist, Blackman window
        constexpr double kCut = 0.91;
        nTaps = 2 * kHalf * os + 1;
        const int M = nTaps - 1; const double pi = 3.14159265358979323846;
        double sum = 0;
        for (int i = 0; i < nTaps; ++i)
        {
            const double n = i - M / 2.0, s = n == 0 ? kCut / os : std::sin (pi * n * kCut / os) / (pi * n);   // cutoff 0.91 x base Nyquist: stopband starts at Nyquist, so nothing above it folds back
            const double w = 0.42 - 0.5 * std::cos (2 * pi * i / M) + 0.08 * std::cos (4 * pi * i / M);
            h[(size_t) i] = s * w; sum += h[(size_t) i];
        }
        for (int i = 0; i < nTaps; ++i) h[(size_t) i] /= sum;
        caMsA = 1 - std::exp (-1.0 / (0.02 * os * sr));
    }
    std::array<std::array<double, kHist>, kMaxCh> xh {};
    std::array<std::array<double, kZ>, kMaxCh> zh {};
    std::array<int, kMaxCh> zpos {};
    int pos = 0;
    int curMode = -1, prevMode = 0; double fade = 1.0, fadeStep = 1.0 / 480;
};

} // namespace smpl
