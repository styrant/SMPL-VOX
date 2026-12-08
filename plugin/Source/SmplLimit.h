#pragma once
// LIMIT module: three styles.
//   Vocal : peak limiter (no lookahead) + optional autogain, timings fitted per speed to the vocal limiter capture.
//           The autogain follows the limiter's gain reduction (fast up, slow down), so a steady level comes out
//           unchanged while level jumps are cut and drops are lifted for a moment.
//   Clip  : drive, then a clipper at the ceiling; HARD blends a tanh curve (0) into a hard clip (1). 4x oversampled.
//   Hybrid: Vocal limiter, then the clipper (CLIP = drive into it).
// Fixed latency kLatency in every style (the oversampling filters), stereo-linked detection.
#include <array>
#include <cmath>
#include <algorithm>
#include <vector>

namespace smpl
{
struct LimitParams
{
    bool  on = true;          // off: both stages fade out (latency stays)
    int   style = 0;          // 0 Vocal, 1 Clip, 2 Hybrid
    int   speed = 1;          // 0 Fast, 1 Medium, 2 Slow, 3 Ultra Slow
    bool  autoGain = true;
    float thrDb = -12, ceilDb = -1, driveDb = 6, clipDb = 3, hard = 0.3f;   // hard 0..1
};

class Limiter
{
public:
    static constexpr int kMaxCh = 2, kOS = 4, kHalf = 12, kTaps = 2 * kHalf * kOS + 1, kLatency = 2 * kHalf, kHist = 64, kZ = 2 * kTaps;
    // per speed: limiter release, autogain attack, autogain release, gain-reduction smoothing (ms)
    struct Speed { double relMs, agAtkMs, agRelMs, grSmoothMs; };
    // fitted to the vocal limiter capture's gain envelopes, thresholds -36 / -24 / -12 (fitlimit/fit.py, 2026-12-07; 1.7-1.9 dB RMS)
    static constexpr Speed kSpeeds[4] = { { 10.0, 6.50, 509, 106 }, { 10.0, 4.51, 487, 173 }, { 10.0, 4.11, 470, 220 }, { 27.1, 4.05, 330, 500 } };

    void prepare (double sampleRate)
    {
        sr = sampleRate;
        // Kaiser-windowed sinc, cutoff at the base-rate Nyquist (shared by up- and down-sampling)
        const double beta = 7.0, fc = 0.5 / kOS;
        auto i0 = [] (double x) { double s = 1, t = 1; for (int k = 1; k < 30; ++k) { t *= (x / (2 * k)) * (x / (2 * k)); s += t; } return s; };
        double sum = 0;
        for (int k = 0; k < kTaps; ++k)
        {
            const double n = k - (kTaps - 1) / 2.0, u = n / ((kTaps - 1) / 2.0);
            const double sinc = n == 0 ? 2 * fc : std::sin (2 * kPi * fc * n) / (kPi * n);
            h[(size_t) k] = sinc * i0 (beta * std::sqrt (std::max (0.0, 1 - u * u))) / i0 (beta);
            sum += h[(size_t) k];
        }
        for (auto& v : h) v *= kOS / sum / kOS;   // unity DC gain per polyphase branch after the x kOS below
        aWet = 1 - std::exp (-1.0 / (0.02 * sr));
        aPar = 1 - std::exp (-1.0 / (0.01 * sr));
        pkRel = std::exp (-1.0 / (0.25 * sr));
        reset();
    }

    void reset()
    {
        for (auto& c : xh) c.fill (0);
        for (auto& c : zh) c.fill (0);
        for (auto& c : dh) c.fill (0);
        pos = zpos = 0; env = 0; gr = 0; ag = 0; first = true;
        pk = 0; grOut = 0; clipOut = 0;
    }

    int latency() const { return kLatency; }
    double peakDb() const { return 20 * std::log10 (pk + 1e-9); }    // level the active handle refers to (input, or into the clipper in Clip)
    double limGrDb() const { return grOut; }                          // limiter gain reduction (dB, >= 0)
    double clipGrDb() const { return clipOut; }                       // peak level the clipper removed (dB, >= 0)

    inline void process (double* x, int numCh, const LimitParams& p)
    {
        if (first) { snap (p); first = false; }
        grOut *= pkRel; clipOut *= pkRel;   // meter hold decay
        const int st = std::clamp (p.style, 0, 2);
        const double limT = ! p.on || st == 1 ? 0.0 : 1.0, clipT = ! p.on || st == 0 ? 0.0 : 1.0;
        limWet += (limT - limWet) * aWet; clipWet += (clipT - clipWet) * aWet;
        if (std::abs (limWet - limT) < 1e-6) limWet = limT;
        if (std::abs (clipWet - clipT) < 1e-6) clipWet = clipT;
        thr += (p.thrDb - thr) * aPar; ceil += (p.ceilDb - ceil) * aPar; hard += (std::clamp ((double) p.hard, 0.0, 1.0) - hard) * aPar;
        const double drvT = st == 1 ? p.driveDb : st == 2 ? p.clipDb : 0.0;
        drive += (drvT - drive) * aPar;
        autoW += ((p.autoGain ? 1.0 : 0.0) - autoW) * aWet;
        setSpeed (std::clamp (p.speed, 0, 3));

        // limiter (stereo-linked peak detector, instant attack)
        double lv = 0; for (int c = 0; c < numCh; ++c) lv = std::max (lv, std::abs (x[c]));
        double gLin = 1;
        if (limWet > 0)
        {
            env = std::max (lv, env * aR);
            const double t = std::min (0.0, thr - 20 * std::log10 (env + 1e-12));
            gr = t < gr ? t : t + (gr - t) * aS;
            const double tg = -gr;
            ag = tg + (ag - tg) * (tg > ag ? aA : aD);
            const double g = gr + autoW * ag;
            gLin = 1 + limWet * (std::pow (10.0, g / 20) - 1);
            grOut = std::max (grOut, -gr * limWet);
        }
        else { env = 0; gr = 0; ag = 0; }
        const double drvG = std::pow (10.0, drive / 20);
        pk = std::max (st == 1 ? lv * drvG : lv, pk * pkRel);

        if (clipWet <= 0)
        {
            for (int c = 0; c < numCh; ++c) { const double u = x[c] * gLin; xh[(size_t) c][(size_t) pos] = u * drvG; x[c] = delay (c, u); }
            advance();
            return;
        }
        const double cl = std::pow (10.0, ceil / 20), hd = hard;
        double pin = 0, pout = 0;
        for (int c = 0; c < numCh; ++c)
        {
            const double u = x[c] * gLin;
            const double dry = delay (c, u);
            auto& X = xh[(size_t) c];
            X[(size_t) pos] = u * drvG;
            auto& Z = zh[(size_t) c];
            for (int ph = 0; ph < kOS; ++ph)
            {
                double acc = 0;
                for (int k = ph, j = 0; k < kTaps; k += kOS, ++j) acc += h[(size_t) k] * X[(size_t) ((pos - j + kHist) % kHist)];
                const double v = kOS * acc, y = cl * curve (v / cl, hd);
                pin = std::max (pin, std::abs (v)); pout = std::max (pout, std::abs (y));
                Z[(size_t) ((zpos + ph) % kZ)] = y;
            }
            double y = 0;
            const int z0 = zpos + kOS - 1;   // newest oversampled value
            for (int k = 0; k < kTaps; ++k) y += h[(size_t) k] * Z[(size_t) ((z0 - (kOS - 1) - k + 2 * kZ) % kZ)];
            x[c] = dry + clipWet * (y - dry);
        }
        if (pin > 1e-9 && pout > 1e-12) clipOut = std::max (clipOut, clipWet * std::max (0.0, 20 * std::log10 (pin / pout)));
        zpos = (zpos + kOS) % kZ;
        advance();
    }

    // soft (tanh) to hard clip, ceiling at |u| = 1
    static inline double curve (double u, double hard)
    {
        const double hc = std::clamp (u, -1.0, 1.0);
        return hard >= 1 ? hc : hard * hc + (1 - hard) * std::tanh (u);
    }

private:
    static constexpr double kPi = 3.14159265358979323846;
    inline double delay (int c, double v)
    {
        auto& D = dh[(size_t) c];
        D[(size_t) pos] = v;
        return D[(size_t) ((pos - kLatency + kHist) % kHist)];
    }
    inline void advance() { pos = (pos + 1) % kHist; }
    void setSpeed (int s)
    {
        if (s == curSpeed) return;
        curSpeed = s;
        auto co = [this] (double ms) { return ms <= 0 ? 0.0 : std::exp (-1.0 / (ms * 1e-3 * sr)); };
        const auto& k = kSpeeds[s];
        aR = co (k.relMs); aA = co (k.agAtkMs); aD = co (k.agRelMs); aS = co (k.grSmoothMs);
    }
    void snap (const LimitParams& p)
    {
        thr = p.thrDb; ceil = p.ceilDb; hard = std::clamp ((double) p.hard, 0.0, 1.0);
        drive = p.style == 1 ? p.driveDb : p.style == 2 ? p.clipDb : 0.0;
        limWet = ! p.on || p.style == 1 ? 0.0 : 1.0; clipWet = ! p.on || p.style == 0 ? 0.0 : 1.0; autoW = p.autoGain ? 1.0 : 0.0;
    }

    double sr = 48000;
    std::array<double, kTaps> h {};
    std::array<std::array<double, kHist>, kMaxCh> xh {}, dh {};
    std::array<std::array<double, kZ>, kMaxCh> zh {};
    int pos = 0, zpos = 0, curSpeed = -1;
    bool first = true;
    double aR = 0, aA = 0, aD = 0, aS = 0, aWet = 0, aPar = 0, pkRel = 0;
    double env = 0, gr = 0, ag = 0, limWet = 1, clipWet = 0, autoW = 1, thr = -12, ceil = -1, hard = 0.3, drive = 0;
    double pk = 0, grOut = 0, clipOut = 0;
};
}
