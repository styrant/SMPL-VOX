// SMPL VOX de-esser. Plain C++17, no JUCE dependency.
//
// Two modes, constant latency (one STFT frame: 512 samples at 44.1/48 kHz, 1024 at 88.2 kHz and up):
//
//  SMART (spectral):  STFT with sqrt-Hann windows, 75 % overlap (perfect reconstruction when idle).
//    - relative detection: sibilance-band (4-14 kHz) vs body-band (0.5-3 kHz) ratio, compared with a
//      slowly learned baseline of this voice, so it behaves the same at any level
//    - only acts on noise-like content (spectral flatness of the sibilance band), so bright sung notes
//      and harmonics are left alone
//    - per-bin reduction weighted towards the bins that stick out, edges tapered
//    - lookahead is inherent (the frame sees the whole 's' before it is played); release ~25 ms,
//      driven by the detector so the gain comes back as soon as the 's' ends
//
//  MANUAL (classic): threshold on a high-passed (5 kHz) peak detector with ~2 ms lookahead,
//    4:1 wideband gain reduction (max 20 dB), fast attack, 40 ms release.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <vector>

namespace smpl
{

constexpr double kPiD = 3.14159265358979323846;

class DeEsser
{
public:
    static constexpr int kMaxCh = 2;

    void prepare (double sampleRate)
    {
        sr = sampleRate;
        N = sr >= 88000 ? 1024 : 512;
        H = N / 4;
        win.resize ((size_t) N);
        for (int i = 0; i < N; ++i) win[(size_t) i] = std::sqrt (0.5 - 0.5 * std::cos (2 * kPiD * i / N));   // periodic sqrt-Hann
        // bit reversal + twiddles
        rev.resize ((size_t) N); tw.resize ((size_t) N / 2);
        int bits = 0; while ((1 << bits) < N) ++bits;
        for (int i = 0; i < N; ++i) { int r = 0; for (int b = 0; b < bits; ++b) if (i & (1 << b)) r |= 1 << (bits - 1 - b); rev[(size_t) i] = r; }
        for (int i = 0; i < N / 2; ++i) tw[(size_t) i] = std::polar (1.0, -2 * kPiD * i / N);
        for (int c = 0; c < kMaxCh; ++c)
        {
            inQ[c].assign ((size_t) N, 0.0); outQ[c].assign ((size_t) N, 0.0);
            spec[c].assign ((size_t) N, {});
            dly[c].assign ((size_t) N + 1, 0.0);
        }
        red.assign ((size_t) N / 2 + 1, 0.0);
        binHz = sr / N;
        kBody0 = bin (500); kBody1 = bin (3000);
        bandLo = -1; setBand (curLo, curHi);
        relCoef = 1 - std::exp (-H / (0.025 * sr));
        baseCoef = 1 - std::exp (-H / (1.5 * sr));
        envA = 1 - std::exp (-1.0 / (0.0005 * sr)); envR = std::exp (-1.0 / (0.04 * sr));
        look = std::max (1, N - (int) (0.002 * sr));
        // SMART 2: wideband de-esser fitted to a reference capture (threshold stepped 0..-60 dB, steady and burst sibilance,
        // tones, pink; 0.20 dB rms gain error). Side-chain 6th-order HP 4087 Hz + 2nd-order LP 11.6 kHz, 2.15 ms power
        // detector, soft knee (R 3.86, knee 28.6 dB), 1.84 ms attack / 2.91 ms release, 1 ms look-ahead.
        s2D = 1 - std::exp (-1.0 / (0.00215 * sr)); s2A = 1 - std::exp (-1.0 / (0.001844 * sr)); s2R = 1 - std::exp (-1.0 / (0.002912 * sr));
        look2 = std::clamp (N - (int) std::lround (0.001 * sr), 1, N);
        reset();
    }

    void reset()
    {
        for (int c = 0; c < kMaxCh; ++c)
        {
            std::fill (inQ[c].begin(), inQ[c].end(), 0.0); std::fill (outQ[c].begin(), outQ[c].end(), 0.0);
            std::fill (dly[c].begin(), dly[c].end(), 0.0);
        }
        std::fill (red.begin(), red.end(), 0.0);
        count = 0; dpos = 0; baseline = 0; haveBase = false; active = false; bandRed = 0;
        env = 0; mGain = 0; mix = 1; hp[0].reset(); hp[1].reset();
        for (auto& f : s2f) f.reset();
        s2E = 0; s2G = 0; w2 = 0; wideRed = 0;
        for (auto& f : bpf) f.reset();
        sw = 0;
    }

    // sibilance band: lo 2-10 kHz, hi 6-16 kHz (4 k / 14 k = the original fixed bands of every mode)
    void setBand (double lo, double hi)
    {
        lo = std::clamp (lo, 2000.0, 10000.0); hi = std::clamp (std::max (hi, lo * 1.5), 6000.0, 16000.0);
        curLo = lo; curHi = hi;
        if (lo == bandLo && hi == bandHi) return;
        bandLo = lo; bandHi = hi;
        const int o0 = kSib0, o1 = kSib1;
        kSib0 = bin (lo * 0.8); kSibFull = bin (lo * 1.125); kSibTop = bin (std::min (hi * 6.0 / 7.0, sr * 0.42)); kSib1 = bin (std::min (hi * 15.0 / 14.0, sr * 0.45));
        kSibFull = std::max (kSibFull, kSib0 + 1); kSibTop = std::max (kSibTop, kSibFull + 1); kSib1 = std::max (kSib1, kSibTop);
        if (! red.empty()) for (int k = std::min (o0, kSib0); k <= std::max (o1, kSib1) && k < (int) red.size(); ++k) if (k < kSib0 || k > kSib1) red[(size_t) k] = 0;
        const double mhz = 5000 * lo / 4000;
        hp[0].hp (sr, mhz); hp[1].hp (sr, mhz);
        const double q6[3] = { 0.51764, 0.70711, 1.93185 };
        for (int k = 0; k < 3; ++k) s2f[k].set (sr, kS2Hp * lo / 4000, q6[k], true);
        s2f[3].set (sr, std::min (kS2Lp * hi / 14000, 0.45 * sr), 0.70711, false);
        for (int c = 0; c < kMaxCh; ++c) { bpf[c * 2].set (sr, lo, 0.70711, true); bpf[c * 2 + 1].set (sr, std::min (hi, 0.45 * sr), 0.70711, false); }
    }

    int latency() const { return N; }
    double reductionDb() const { return smartNow ? bandRed : (w2 > 0.5 ? s2G : mGain); }

    // amount 0..1 (smart, smart 2); thresholdDb (manual); mode 0 Smart, 1 Smart 2 (fitted wideband), 2 Manual.
    // rangeDb caps the reduction (>= 24 = no cap); split[mode]: true = only the band is turned down.
    inline void process (double* x, int numCh, double amount, double thresholdDb, int mode, double rangeDb = 24, const bool* split = nullptr)
    {
        rng = rangeDb; splitS = split ? split[0] : true;
        const bool splitW = split ? (mode == 1 ? split[1] : mode == 2 ? split[2] : (w2 > 0.5 ? split[1] : split[2])) : false;
        const bool smart = mode == 0;
        smartNow = smart;
        // delay line (manual path, and keeps both modes time-aligned)
        for (int c = 0; c < numCh; ++c) dly[c][(size_t) dpos] = x[c];
        const int rd = (dpos + 1) % (N + 1);                 // N samples ago
        const int rl = (dpos + 1 + (N - look)) % (N + 1);    // 'look' samples ago (manual detector, ~2 ms ahead of output)

        // ---- smart: streaming STFT (always running, so switching modes is seamless)
        double ys[kMaxCh];
        for (int c = 0; c < numCh; ++c)
        {
            inQ[c][(size_t) (N - H + count)] = x[c];
            ys[c] = outQ[c][(size_t) count];
        }
        if (++count == H)
        {
            count = 0;
            frame (numCh, amount);
        }

        // ---- manual: wideband, threshold on HF peak level
        double mono = 0;
        for (int c = 0; c < numCh; ++c) mono += dly[c][(size_t) rl];
        mono /= numCh;
        const double h = std::abs (hp[1].run (hp[0].run (mono)));
        env = h > env ? env + (h - env) * envA : env * envR;
        const double L = 20 * std::log10 (env + 1e-9);
        const double gr = std::min (std::min (20.0, rng), std::max (0.0, (L - thresholdDb) * 0.75));
        mGain = gr > mGain ? mGain + (gr - mGain) * 0.3 : mGain + (gr - mGain) * (1 - envR);
        // ---- smart 2: fitted wideband path (amount 0..1 -> the reference's threshold 0..-60 dB)
        {
            const int r2 = (dpos + 1 + (N - look2)) % (N + 1);
            double m2 = 0;
            for (int c = 0; c < numCh; ++c) m2 += dly[c][(size_t) r2];
            m2 /= numCh;
            for (auto& f : s2f) m2 = f.run (m2);
            s2E += (m2 * m2 - s2E) * s2D;
            const double o = 10 * std::log10 (s2E + 1e-20) - (kS2Kthr * (-60.0 * std::clamp (amount, 0.0, 1.0)) + kS2Off);
            const double sl = 1 - 1 / kS2R;
            const double t = 2 * o < -kS2W ? 0.0 : (2 * o > kS2W ? o * sl : sl * (o + kS2W / 2) * (o + kS2W / 2) / (2 * kS2W));
            s2G += (std::min (t, rng < 24 ? rng : 1e9) - s2G) * (std::min (t, rng < 24 ? rng : 1e9) > s2G ? s2A : s2R);
            if (amount <= 0) s2G = 0;
        }
        w2 = mode == 1 ? std::min (1.0, w2 + 1.0 / (0.01 * sr)) : std::max (0.0, w2 - 1.0 / (0.01 * sr));
        const double mg = std::pow (10.0, -(mGain * (1 - w2) + s2G * w2) / 20);
        sw = splitW ? std::min (1.0, sw + 1.0 / (0.01 * sr)) : std::max (0.0, sw - 1.0 / (0.01 * sr));

        // ---- 10 ms crossfade between modes
        mix = smart ? std::min (1.0, mix + 1.0 / (0.01 * sr)) : std::max (0.0, mix - 1.0 / (0.01 * sr));
        for (int c = 0; c < numCh; ++c)
        {
            const double d = dly[c][(size_t) rd];
            double m = d * mg;
            if (sw > 0) { const double b = bpf[c * 2 + 1].run (bpf[c * 2].run (d)); m = m * (1 - sw) + (d - b + b * mg) * sw; }
            else { bpf[c * 2].run (d); bpf[c * 2 + 1].run (d); }
            x[c] = mix >= 1 ? ys[c] : (mix <= 0 ? m : ys[c] * mix + m * (1 - mix));
        }
        dpos = (dpos + 1) % (N + 1);
    }

private:
    struct Bq   // RBJ high/low-pass section
    {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        void set (double s, double f, double q, bool high)
        {
            const double w = 2 * kPiD * f / s, c = std::cos (w), al = std::sin (w) / (2 * q), a0 = 1 + al;
            b0 = (high ? (1 + c) : (1 - c)) / 2 / a0; b1 = (high ? -(1 + c) : (1 - c)) / a0; b2 = b0; a1 = -2 * c / a0; a2 = (1 - al) / a0;
        }
        void reset() { z1 = z2 = 0; }
        inline double run (double x) { const double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
    };
    static constexpr double kS2Hp = 4086.76, kS2Lp = 11629.85, kS2R = 3.8567, kS2W = 28.594, kS2Kthr = 1.02145, kS2Off = 1.9538;
    std::array<Bq, 4> s2f {};
    double s2D = 0.01, s2A = 0.01, s2R = 0.01, s2E = 0, s2G = 0, w2 = 0;
    int look2 = 1;

    struct HP   // 2nd-order high-pass (RBJ, Q 0.707)
    {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        void hp (double s, double f)
        {
            const double w = 2 * kPiD * f / s, c = std::cos (w), al = std::sin (w) / (2 * 0.7071), a0 = 1 + al;
            b0 = (1 + c) / 2 / a0; b1 = -(1 + c) / a0; b2 = b0; a1 = -2 * c / a0; a2 = (1 - al) / a0;
        }
        void reset() { z1 = z2 = 0; }
        inline double run (double x) { const double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
    };

    int bin (double hz) const { return std::clamp ((int) std::lround (hz / binHz), 1, N / 2); }

    void fft (std::vector<std::complex<double>>& a, bool inverse) const
    {
        for (int i = 0; i < N; ++i) if (i < rev[(size_t) i]) std::swap (a[(size_t) i], a[(size_t) rev[(size_t) i]]);
        for (int len = 2; len <= N; len <<= 1)
        {
            const int step = N / len;
            for (int i = 0; i < N; i += len)
                for (int j = 0; j < len / 2; ++j)
                {
                    auto w = tw[(size_t) (j * step)]; if (inverse) w = std::conj (w);
                    const auto u = a[(size_t) (i + j)], v = a[(size_t) (i + j + len / 2)] * w;
                    a[(size_t) (i + j)] = u + v; a[(size_t) (i + j + len / 2)] = u - v;
                }
        }
    }

    void frame (int numCh, double amount)
    {
        const int K = N / 2;
        for (int c = 0; c < numCh; ++c)
        {
            for (int i = 0; i < N; ++i) spec[c][(size_t) i] = inQ[c][(size_t) i] * win[(size_t) i];
            fft (spec[c], false);
        }

        // ---- detection on the summed power spectrum
        double body = 1e-20, sib = 1e-20, logSum = 0, total = 1e-20;
        std::vector<double>& P = pw; P.assign ((size_t) K + 1, 0.0);
        for (int k = 1; k <= K; ++k)
        {
            for (int c = 0; c < numCh; ++c) P[(size_t) k] += std::norm (spec[c][(size_t) k]);
            total += P[(size_t) k];
        }
        for (int k = kBody0; k <= kBody1; ++k) body += P[(size_t) k];
        body /= (kBody1 - kBody0 + 1);
        int ns = 0;
        for (int k = kSibFull; k <= kSibTop; ++k) { sib += P[(size_t) k]; logSum += std::log (P[(size_t) k] + 1e-30); ++ns; }
        const double sibMean = sib / ns;
        const double flat = std::exp (logSum / ns) / (sibMean + 1e-30);          // 0 tonal .. 1 noise
        const double R = 10 * std::log10 (sibMean / body);
        const double levelDb = 10 * std::log10 (total * 4.0 / ((double) N * N) + 1e-20);   // rough frame level (dBFS)
        const bool audible = levelDb > -65;

        if (audible && ! haveBase) { baseline = R; haveBase = true; }
        const double excess = haveBase ? R - baseline : 0;
        const double thr = 4.0;
        active = audible && (active ? excess > thr - 2 : excess > thr);
        if (audible && ! active) baseline += (R - baseline) * baseCoef;            // learn this voice's normal brightness

        // noise-likeness: sibilants are flat, bright vowels/harmonics are peaky
        const double noisy = std::clamp ((flat - 0.08) / (0.25 - 0.08), 0.0, 1.0);
        double target = 0;
        if (active && amount > 0)
            target = std::min (4.0 + 10.0 * amount, std::max (0.0, excess - 1.0) * 0.6 * amount) * noisy;  // pull the 's' back towards the baseline

        // ---- per-bin reduction, weighted towards bins that stick out
        const double meanDb = 10 * std::log10 (sibMean + 1e-30);
        double sum = 0; int cnt = 0;
        for (int k = kSib0; k <= kSib1; ++k)
        {
            double edge = 1;
            if (k < kSibFull) edge = double (k - kSib0) / std::max (1, kSibFull - kSib0);
            else if (k > kSibTop) edge = 1 - double (k - kSibTop) / std::max (1, kSib1 - kSibTop);
            const double wb = std::clamp (1 + (10 * std::log10 (P[(size_t) k] + 1e-30) - meanDb) / 10, 0.4, 1.6);
            const double t = std::min (target * wb * edge, rng);
            double& r = red[(size_t) k];
            r = t > r ? t : r + (t - r) * relCoef;                                  // attack: immediate (frame lookahead); release ~25 ms
            sum += r; ++cnt;
        }
        bandRed = cnt ? sum / cnt : 0;
        { const double t = std::min (target, rng); wideRed = t > wideRed ? t : wideRed + (t - wideRed) * relCoef; }
        if (! splitS) bandRed = wideRed;
        const double wg = std::pow (10.0, -wideRed / 20);

        // ---- apply, resynthesise, overlap-add
        for (int c = 0; c < numCh; ++c)
        {
            auto& S = spec[c];
            if (! splitS) for (int k = 0; k < N; ++k) S[(size_t) k] *= wg;
            else for (int k = kSib0; k <= kSib1; ++k)
            {
                const double g = std::pow (10.0, -red[(size_t) k] / 20);
                S[(size_t) k] *= g;
                if (k > 0 && k < K) S[(size_t) (N - k)] *= g;
            }
            fft (S, true);
            auto& O = outQ[c];
            std::copy (O.begin() + H, O.end(), O.begin());
            std::fill (O.end() - H, O.end(), 0.0);
            const double scale = 1.0 / (2.0 * N);   // inverse FFT is unnormalised (/N); sqrt-Hann^2 = Hann sums to 2 at 75 % overlap (/2)
            for (int i = 0; i < N; ++i) O[(size_t) i] += S[(size_t) i].real() * win[(size_t) i] * scale;
            std::copy (inQ[c].begin() + H, inQ[c].end(), inQ[c].begin());
        }
    }

    double sr = 48000, binHz = 93.75;
    int N = 512, H = 128, count = 0, dpos = 0, look = 416;
    int kBody0 = 5, kBody1 = 32, kSib0 = 34, kSibFull = 48, kSibTop = 128, kSib1 = 160;
    std::vector<double> win, red, pw;
    std::vector<int> rev;
    std::vector<std::complex<double>> tw;
    std::vector<double> inQ[kMaxCh], outQ[kMaxCh], dly[kMaxCh];
    std::vector<std::complex<double>> spec[kMaxCh];
    double relCoef = 0.1, baseCoef = 0.001, baseline = 0, bandRed = 0;
    bool haveBase = false, active = false, smartNow = true;
    HP hp[2];
    std::array<Bq, 2 * kMaxCh> bpf {};
    double curLo = 4000, curHi = 14000, bandLo = -1, bandHi = -1, rng = 24, wideRed = 0, sw = 0;
    bool splitS = true;
    double envA = 0, envR = 0, env = 0, mGain = 0, mix = 1;
};

} // namespace smpl
