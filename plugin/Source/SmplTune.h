// SMPL VOX TUNE: real-time pitch correction. Plain C++17, no JUCE.
//
//   detector:  YIN on a 4x-decimated mono copy (~12 kHz), 32 ms window, hop ~5 ms; 80..1000 Hz;
//              parabolic interpolation; voiced when the YIN dip is below 0.2 and the level is above -55 dB
//   target:    nearest note of the chosen key / scale, with hysteresis so a held note doesn't flip
//   time:      glide of the correction, ms (0 = instant)
//   mix:       share of the correction applied (0 = none, 1 = all the way to the note)
//   humanize:  lets small deviations through in proportion (fully up to 20 cents, fading out by 40)
//   shifter:   LPC residual (formants removed: 24th order, 25 ms window every 5 ms, smoothed over half the pitch)
//              played by a resampling read head at the pitch ratio; when it drifts half a period from the output time
//              it crossfades to the copy exactly one period away (same waveform), then the same formant filter is put
//              back at the output. No grain overlap, so no comb notch; formants stay put. (1.1.9; PSOLA grains: shiftMode 0)
//              Unvoiced audio (breaths, sibilants) is the untouched input, crossfaded in over 10 ms.
//   latency:   fixed: half the detector window + two of the longest periods (~42 ms at 48 kHz)
#pragma once

#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <vector>

namespace smpl
{

// fixed-capacity FIFO (no allocation on the audio thread); indices are absolute, oldest entries drop when full
template <typename T, int Cap>
struct Ring
{
    std::array<T, Cap> a {};
    long long head = 0, tail = 0;
    bool empty() const { return head == tail; }
    long long size() const { return tail - head; }
    void clear() { head = tail = 0; }
    void push_back (const T& v) { if (tail - head == Cap) ++head; a[(size_t) (tail % Cap)] = v; ++tail; }
    void pop_front() { if (head < tail) ++head; }
    T& at (long long i) { return a[(size_t) (i % Cap)]; }
    const T& at (long long i) const { return a[(size_t) (i % Cap)]; }
    T& front() { return at (head); } const T& front() const { return at (head); }
    T& back() { return at (tail - 1); } const T& back() const { return at (tail - 1); }
    template <typename R, typename V> struct It
    {
        R* r; long long i;
        V& operator*() const { return r->at (i); }
        It& operator++() { ++i; return *this; }
        bool operator!= (const It& o) const { return i != o.i; }
    };
    It<Ring, T> begin() { return { this, head }; } It<Ring, T> end() { return { this, tail }; }
    It<const Ring, const T> begin() const { return { this, head }; } It<const Ring, const T> end() const { return { this, tail }; }
};

class Tuner
{
public:
    static constexpr int kMaxCh = 2;

    void prepare (double sampleRate)
    {
        sr = sampleRate;
        D = std::max (1, (int) std::lround (sr / 12000.0));
        dsr = sr / D;
        W = (int) std::lround (0.032 * dsr);                 // detector window (decimated samples)
        tauMin = (int) std::floor (dsr / kMaxHz);
        tauMax = std::min (W / 2, (int) std::ceil (dsr / kMinHz));
        hopD = std::max (1, (int) std::lround (0.005 * dsr));
        pMax = (int) std::ceil (sr / kMinHz);
        lat = W * D / 2 + 2 * pMax + 64;
        N = 1; while (N < lat * 4 + 4 * pMax) N <<= 1;
        for (auto& b : in) b.assign ((size_t) N, 0.0);
        for (auto& b : out) b.assign ((size_t) N, 0.0);
        wsum.assign ((size_t) N, 0.0);
        mono.assign ((size_t) N, 0.0);
        for (auto& b : res) b.assign ((size_t) N, 0.0);
        lpHop = std::max (16, (int) std::lround (0.005 * sr));
        lpWin = std::max (64, (int) std::lround (0.025 * sr));
        lpWinF.resize ((size_t) lpWin);
        for (int i = 0; i < lpWin; ++i) lpWinF[(size_t) i] = 0.5 - 0.5 * std::cos (2 * 3.14159265358979323846 * (i + 0.5) / lpWin);
        dec.assign ((size_t) W * 4, 0.0);
        diff.assign ((size_t) tauMax + 2, 0.0);
        // anti-alias before decimation: two 2nd-order low-passes at 0.4 of the new Nyquist
        const double fc = 0.4 * dsr / 2, w = 2 * 3.14159265358979323846 * fc / sr, c = std::cos (w), al = std::sin (w) / (2 * 0.7071);
        const double b0 = (1 - c) / 2 / (1 + al), b1 = (1 - c) / (1 + al), a1 = -2 * c / (1 + al), a2 = (1 - al) / (1 + al);
        for (auto& f : aa) { f.b0 = b0; f.b1 = b1; f.b2 = b0; f.a1 = a1; f.a2 = a2; }
        vmA = 1 - std::exp (-1.0 / (vmMs * 0.001 * sr));
        fStep = 1.0 / (0.02 * sr);
        fillN = (long long) (onsetFillMs * 0.001 * sr);
        reset();
    }

    void reset()
    {
        for (auto& b : in) std::fill (b.begin(), b.end(), 0.0);
        for (auto& b : out) std::fill (b.begin(), b.end(), 0.0);
        std::fill (wsum.begin(), wsum.end(), 0.0);
        std::fill (mono.begin(), mono.end(), 0.0);
        for (auto& b : res) std::fill (b.begin(), b.end(), 0.0);
        for (auto& s : anaB) s.fill (0.0);
        for (auto& s : synB) s.fill (0.0);
        lpf.clear(); lpCount = 0; lpCurA = lpCurS = 0;
        rp = -1; xf = 0;
        { LpFrame f; f.t = 0; f.k.fill (0.0); lpf.push_back (f); }
        std::fill (dec.begin(), dec.end(), 0.0);
        for (auto& f : aa) f.z1 = f.z2 = 0;
        n = 0; decPos = 0; decCount = 0; hopCount = 0; lvl = 0;
        track.clear(); vCur = 0;
        marks.clear(); nextMark = 0;
        synth = -(1LL << 60); synthF = -1;   // "not started": the next placeGrains re-anchors on the marks
        corr = corr1 = 0; noteCur = -1; voicedMix = 0; wsS = 0; fG = formant ? 1 : 0;
        lastHz = 0; lastCents = 0; lastVoiced = false;
    }

    int latency() const { return lat; }
    // correction shape (fitted offline, tests/tune_fit)
    double hyst = 0.01;   // semitones past the midpoint before switching to the next note (fit: ~0)
    int poles = 1;        // 1: one-pole glide, 2: two cascaded one-poles (S-shaped start)
    bool snapPeaks = false; double winF = 1.0; int winMode = 0; double taper = 0.5;
    double lagF = 0.5;
    double tcScale = 1.5, tcFloor = 0.002;   // glide time constant = scale x Time + floor (s); 2 ms with the centred detector (was 8)
    double onsetFillMs = 16, vmMs = 5, onsetS = 0.010;   // note starts: voicing reach-ahead, dry/wet fade, glide head start
    int shiftMode = 1;    // 0: PSOLA grains, 1: resampling read head that jumps whole periods to stay in time (no grain overlap)
    int refC = 1;            // full-rate refinement window: 0 = latest samples, 1 = centred on the frame time
    double refSpan = 0.08;   // refinement search, fraction of the period each way (covers ~1.3 semitones)
    bool lpMode = true;   // LP-PSOLA: shift the LPC residual (pulse-like), re-apply the formant filter at the output
    int normMode = 0;     // 0: divide by the window sum per sample, 1: by its smoothed value

    // telemetry
    double detectedHz() const { return lastHz; }
    double correctionCents() const { return lastCents; }   // applied shift
    bool voiced() const { return lastVoiced; }

    // time in ms; humanize, mix 0..1; key 0 = C; scale 0 chromatic, 1 major, 2 minor
    void setParams (double timeMs, int keyIdx, int scaleIdx, double humanize01, double mix01 = 1, bool bypassed = false, bool keepFormants = true)
    {
        bypass = bypassed; formant = keepFormants;
        timeS = std::clamp (timeMs, 0.0, 2000.0) / 1000; mix = std::clamp (mix01, 0.0, 1.0); key = ((keyIdx % 12) + 12) % 12; scale = scaleIdx; hum = std::clamp (humanize01, 0.0, 1.0);
    }

    // per pitch class (0 = C): allowed notes (bit set) and bias 0 none, 1 up (catches flat singing from below), 2 down
    // (catches sharp singing from above)
    void setNotes (int mask, const std::array<int, 12>& b) { noteMask = mask & 0xfff; noteBias = b; }
    double biasSemis = 0.3;   // how far an arrow moves the halfway point between two notes

    // one sample, in place (x[c], numCh 1 or 2)
    inline void process (double* x, int numCh)
    {
        const int msk = N - 1, w = (int) (n & msk);
        double m = 0;
        for (int c = 0; c < numCh; ++c) { in[(size_t) c][(size_t) w] = x[c]; m += x[c]; }
        m /= numCh;
        mono[(size_t) w] = m;
        if (lpMode)
        {
            // centred analysis: coefficients for time u come from the window around u, so the residual at a note
            // start is already whitened with the note's own formants (no gain jump when they are put back)
            if (++lpCount >= lpHop) { lpCount = 0; lpAnalyse(); }
            const long long u = n - lpWin / 2;
            if (u >= 0)
            {
                double k[kOrd]; coefAt (u, k, lpCurA);
                const int wu = (int) (u & msk);
                for (int c = 0; c < numCh; ++c) res[(size_t) c][(size_t) wu] = latticeA (anaB[(size_t) c], k, in[(size_t) c][(size_t) wu]);
            }
        }
        lvl = 0.9995 * lvl + 0.0005 * m * m;

        // decimated detector feed
        const double lp = aa[1].run (aa[0].run (m));
        if (++decCount >= D)
        {
            decCount = 0;
            dec[(size_t) decPos] = lp; decPos = (decPos + 1) % (int) dec.size();
            if (++hopCount >= hopD) { hopCount = 0; analyse(); }
        }

        // pitch marks and grains up to what the detector has covered
        if (shiftMode == 0) { placeMarks(); placeGrains(); }

        // output: the input time n - lat
        const long long t = n - lat;
        const int r = (int) (t & msk);
        const double v = ! bypass && voicedAt (t) ? 1.0 : 0.0;
        voicedMix += (v - voicedMix) * vmA;
        const double ws0 = wsum[(size_t) r];
        wsS += (ws0 - wsS) * wsA;
        const double ws = normMode == 1 ? std::max (wsS, 0.5 * ws0) : ws0;
        if (shiftMode == 1)
        {
            const double wet[kMaxCh] = { 0, 0 };
            // Formant off: the read head plays the input itself, so formants move with the pitch. Switching crossfades
            // the two paths over ~20 ms; the formant path keeps running so its filter state is current when faded in.
            const double fT = formant ? 1.0 : 0.0;
            fG = std::abs (fT - fG) < fStep ? fT : fG + (fT > fG ? fStep : -fStep);
            double wv[kMaxCh], wi[kMaxCh]; readHead (t, numCh, wv, lpMode && fG < 1 ? wi : nullptr);
            if (lpMode)
            {
                double k[kOrd]; coefAt (t, k, lpCurS);
                for (int c = 0; c < numCh; ++c)
                {
                    const double dryE = res[(size_t) c][(size_t) r];
                    const double xf_ = latticeS (synB[(size_t) c], k, dryE + (wv[c] - dryE) * voicedMix);
                    if (fG >= 1) { x[c] = xf_; continue; }
                    const double dry = in[(size_t) c][(size_t) r], xp = dry + (wi[c] - dry) * voicedMix;
                    x[c] = xp + (xf_ - xp) * fG;
                }
            }
            else for (int c = 0; c < numCh; ++c) { const double dry = in[(size_t) c][(size_t) r]; x[c] = dry + (wv[c] - dry) * voicedMix; }
            (void) wet;
            ++n;
            return;
        }
        if (lpMode)
        {
            double k[kOrd]; coefAt (t, k, lpCurS);
            for (int c = 0; c < numCh; ++c)
            {
                const double dryE = res[(size_t) c][(size_t) r];
                const double wetE = ws > 0.2 ? out[(size_t) c][(size_t) r] / ws : dryE;
                x[c] = latticeS (synB[(size_t) c], k, dryE + (wetE - dryE) * voicedMix);
                out[(size_t) c][(size_t) r] = 0;
            }
            wsum[(size_t) r] = 0;
            ++n;
            return;
        }
        for (int c = 0; c < numCh; ++c)
        {
            const double dry = in[(size_t) c][(size_t) r];
            const double wet = ws > 0.2 ? out[(size_t) c][(size_t) r] / ws : dry;
            x[c] = dry + (wet - dry) * voicedMix;
            out[(size_t) c][(size_t) r] = 0;
        }
        wsum[(size_t) r] = 0;
        ++n;
    }

private:
    static constexpr double kMinHz = 80, kMaxHz = 1000, kYinThresh = 0.2, kGateDb = -55;
    struct LP { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
                inline double run (double x) { const double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; } };
    struct Frame { long long t; double period; double ratio; bool voiced; };   // t: input time at the window centre

    double sr = 48000, dsr = 12000;
    int D = 4, W = 384, tauMin = 12, tauMax = 150, hopD = 60, pMax = 600, lat = 2000, N = 8192;
    std::array<std::vector<double>, kMaxCh> in, out;
    std::vector<double> wsum, mono, dec, diff;
    LP aa[2];
    long long n = 0;
    int decPos = 0, decCount = 0, hopCount = 0;
    double lvl = 0;
    Ring<Frame, 128> track;
    Ring<std::pair<double, double>, 512> marks;   // analysis mark time (fractional), period there
    long long vCur = 0;   // voicedAt cursor (its time only moves forward)
    double nextMark = 0; long long synth = -1; double synthF = -1;
    double corr = 0, corr1 = 0, voicedMix = 0, wsS = 0, wsA = 0.002;
    int noteCur = -1;
    double timeS = 0.025, mix = 1, hum = 0; int key = 0, scale = 1;
    double lastHz = 0, lastCents = 0; bool lastVoiced = false;
    double vmA = 0.002; long long fillN = 0;
    bool bypass = false, formant = true;
    int noteMask = 0xfff; std::array<int, 12> noteBias {};
    double fG = 1, fStep = 1.0 / 960;   // formant path gain and its per-sample ramp (20 ms at 48 kHz; set in prepare)

    // --- resampling read head: plays the (residual) input at the pitch ratio; when it drifts half a period from the
    // output time it crossfades to a copy exactly one period away, which for a periodic signal is the same waveform
    double rp = -1, rpX = 0; int xf = 0, xfLen = 1;
    static inline double herm (const std::vector<double>& b, double pos, int msk)
    {
        const long long i = (long long) std::floor (pos); const double f = pos - (double) i;
        const double y0 = b[(size_t) ((i - 1) & msk)], y1 = b[(size_t) (i & msk)], y2 = b[(size_t) ((i + 1) & msk)], y3 = b[(size_t) ((i + 2) & msk)];
        const double c1 = 0.5 * (y2 - y0), c2 = y0 - 2.5 * y1 + 2 * y2 - 0.5 * y3, c3 = 0.5 * (y3 - y0) + 1.5 * (y1 - y2);
        return ((c3 * f + c2) * f + c1) * f + y1;
    }
    void readHead (long long t, int numCh, double* wv, double* wvIn = nullptr)
    {
        const int msk = N - 1; const double tt = (double) t;
        if (rp < 0 || std::abs (rp - tt) > 0.25 * N) { rp = tt; xf = 0; }
        double P, rt; bool vo; frameAt (t, P, rt, vo);
        const double rate = ! bypass && vo ? rt : 1.0;
        if (xf == 0)
        {
            const double d = rp - tt;
            double amt = 0;
            if (vo && P > 8) { if (d > 0.5 * P) amt = -P; else if (d < -0.5 * P) amt = P; }
            else if (std::abs (d) > 0.5) amt = -d;
            if (amt != 0)
            {
                rpX = rp + amt;
                xfLen = xf = std::max (16, (int) std::lround (vo ? std::clamp (P, 0.002 * sr, 0.012 * sr) : 0.005 * sr));
            }
        }
        for (int c = 0; c < numCh; ++c)
        {
            const auto& src = lpMode ? res[(size_t) c] : in[(size_t) c];
            double v = herm (src, rp, msk);
            if (xf > 0) { const double g = (double) xf / xfLen; v = v * g + herm (src, rpX, msk) * (1 - g); }
            wv[c] = v;
            if (wvIn != nullptr)
            {
                double u = herm (in[(size_t) c], rp, msk);
                if (xf > 0) { const double g = (double) xf / xfLen; u = u * g + herm (in[(size_t) c], rpX, msk) * (1 - g); }
                wvIn[c] = u;
            }
        }
        rp += rate;
        if (xf > 0) { rpX += rate; if (--xf == 0) rp = rpX; }
    }

    // --- LPC (LP-PSOLA): reflection coefficients every 5 ms from a 25 ms window, lag-windowed so harmonics aren't fitted
    static constexpr int kOrd = 24;
    struct LpFrame { long long t; std::array<double, kOrd> k; };   // t: input time from which these coefficients apply
    std::array<std::vector<double>, kMaxCh> res; std::vector<double> lpWinF;
    std::array<std::array<double, kOrd + 1>, kMaxCh> anaB {};   // analysis lattice states
    std::array<std::array<double, kOrd + 1>, kMaxCh> synB {};
    Ring<LpFrame, 64> lpf; long long lpCurA = 0, lpCurS = 0;
    int lpHop = 240, lpWin = 1200, lpCount = 0;

    void lpAnalyse()
    {
        const int msk = N - 1;
        double r[kOrd + 1] {};
        std::vector<double> buf ((size_t) lpWin);
        for (int i = 0; i < lpWin; ++i) buf[(size_t) i] = mono[(size_t) ((n - lpWin + 1 + i) & msk)] * lpWinF[(size_t) i];
        for (int l = 0; l <= kOrd; ++l) { double s = 0; for (int i = l; i < lpWin; ++i) s += buf[(size_t) i] * buf[(size_t) (i - l)]; r[l] = s; }
        LpFrame f; f.t = n - lpWin / 2; f.k.fill (0.0);
        if (r[0] > 1e-10)
        {
            // lag window: Gaussian smoothing of the spectrum by about half the pitch (so the envelope can't follow single harmonics)
            const double fb = std::max (60.0, lagF * (lastHz > 0 ? lastHz : 200.0)), g = 2 * 3.14159265358979323846 * fb / sr;
            r[0] *= 1.0001;
            for (int l = 1; l <= kOrd; ++l) r[l] *= std::exp (-0.5 * g * g * l * l);
            double a[kOrd + 1] {}, tmp[kOrd + 1]; a[0] = 1; double E = r[0];
            for (int i = 1; i <= kOrd; ++i)
            {
                double acc = r[i]; for (int j = 1; j < i; ++j) acc += a[j] * r[i - j];
                const double ki = std::clamp (-acc / E, -0.999, 0.999);
                f.k[(size_t) i - 1] = ki;
                for (int j = 0; j <= i; ++j) tmp[j] = a[j];
                for (int j = 1; j < i; ++j) a[j] = tmp[j] + ki * tmp[i - j];
                a[i] = ki; E *= 1 - ki * ki;
            }
        }
        lpf.push_back (f);
    }
    // coefficients at time u: interpolated over one hop from the previous frame to the one that starts at or before u
    void coefAt (long long u, double* k, long long& lpCur)
    {
        if (lpf.empty()) { std::fill (k, k + kOrd, 0.0); return; }
        long long i = std::min (std::max (lpCur, lpf.head), lpf.tail - 1);
        while (i > lpf.head && lpf.at (i).t > u) --i;
        while (i + 1 < lpf.tail && lpf.at (i + 1).t <= u) ++i;
        lpCur = i;
        const LpFrame& b = lpf.at (i);
        if (i == lpf.head || u < b.t) { for (int j = 0; j < kOrd; ++j) k[j] = b.k[(size_t) j]; return; }
        const LpFrame& a = lpf.at (i - 1);
        const double q = std::clamp ((double) (u - b.t) / lpHop, 0.0, 1.0);
        for (int j = 0; j < kOrd; ++j) k[j] = a.k[(size_t) j] + (b.k[(size_t) j] - a.k[(size_t) j]) * q;
    }
    // analysis (inverse) lattice: x -> residual; state bs[i] = b_i(n - 1)
    static double latticeA (std::array<double, kOrd + 1>& bs, const double* k, double x)
    {
        double f = x, bPrev = bs[0]; bs[0] = x;
        for (int i = 0; i < kOrd; ++i)
        {
            const double fi = f + k[i] * bPrev, bi = bPrev + k[i] * f;
            f = fi; bPrev = bs[(size_t) i + 1]; bs[(size_t) i + 1] = bi;
        }
        return f;
    }
    // synthesis lattice: residual -> x (exact inverse of latticeA for the same coefficients)
    static double latticeS (std::array<double, kOrd + 1>& bs, const double* k, double e)
    {
        double f = e;
        for (int i = kOrd - 1; i >= 0; --i) f -= k[i] * bs[(size_t) i];
        // f is now f_0 = output; rebuild backward errors b_i(n) from the forward errors
        double fi = f; double nb[kOrd + 1]; nb[0] = f;
        for (int i = 0; i < kOrd; ++i) { nb[i + 1] = bs[(size_t) i] + k[i] * fi; fi = fi + k[i] * bs[(size_t) i]; }
        for (int i = 0; i <= kOrd; ++i) bs[(size_t) i] = nb[i];
        return f;
    }

    // --- detector (YIN, cumulative mean normalised difference)
    void analyse()
    {
        const int L = (int) dec.size();
        auto at = [&] (int k) { return dec[(size_t) ((decPos - W + k + 2 * L) % L)]; };
        const int len = W - tauMax;
        diff[0] = 1;
        double run = 0; int best = -1;
        for (int tau = 1; tau <= tauMax; ++tau)
        {
            double d = 0;
            for (int j = 0; j < len; ++j) { const double e = at (j) - at (j + tau); d += e * e; }
            run += d;
            diff[(size_t) tau] = run > 0 ? d * tau / run : 1;
        }
        for (int tau = tauMin; tau < tauMax; ++tau)
            if (diff[(size_t) tau] < kYinThresh)
            {
                while (tau + 1 < tauMax && diff[(size_t) tau + 1] < diff[(size_t) tau]) ++tau;
                best = tau; break;
            }
        const double db = 10 * std::log10 (lvl + 1e-20);
        Frame f { n - (long long) W * D / 2, 0, 1.0, false };
        if (best > 0 && db > kGateDb)
        {
            const double a = diff[(size_t) best - 1], b = diff[(size_t) best], c = diff[(size_t) best + 1];
            const double den = a - 2 * b + c, off = std::abs (den) > 1e-12 ? 0.5 * (a - c) / den : 0.0;
            const double tauF = best + std::clamp (off, -1.0, 1.0);
            const double hz = sr / refine (tauF * D);
            f.voiced = true;
            f.period = sr / hz;
            f.ratio = std::pow (2.0, correct (hz) / 1200.0);
            lastHz = hz;
        }
        else { noteCur = -1; corr += (0 - corr) * 0.3; corr1 += (0 - corr1) * 0.3; f.period = 0.005 * sr; lastHz = 0; }
        lastVoiced = f.voiced; lastCents = f.voiced ? 1200 * std::log2 (f.ratio) : 0;
        track.push_back (f);
        while (track.size() > 2 && track.front().t < n - 2 * (long long) lat - (long long) W * D) track.pop_front();
    }

    // full-rate refinement of the period around the decimated estimate (plain difference + parabola)
    double refine (double tau0)
    {
        const int sp = std::max (D, (int) std::lround (refSpan * tau0));
        const int msk = N - 1, len = std::min ((int) (W * D) - (int) tau0 - 2 * sp - 2, 2 * (int) tau0 + 64);
        if (len < 64) return tau0;
        // window [st, st + len + tau]: centred on the frame time (n - W*D/2) so the pitch belongs to the time it is stamped with
        const long long st = refC == 1 ? n - (long long) W * D / 2 - (len + (long long) tau0) / 2 : n - len - (long long) tau0 - sp - 2;
        auto d = [&] (int tau) { double e = 0; for (int j = 0; j < len; ++j) { const double v = mono[(size_t) ((st + j) & msk)] - mono[(size_t) ((st + j + tau) & msk)]; e += v * v; } return e; };
        int bt = (int) std::lround (tau0); double bd = d (bt);
        for (int t = (int) tau0 - sp; t <= (int) tau0 + sp; ++t) { const double v = d (t); if (v < bd) { bd = v; bt = t; } }
        const double a = d (bt - 1), c = d (bt + 1), den = a - 2 * bd + c;
        return bt + (den > 1e-20 ? std::clamp (0.5 * (a - c) / den, -1.0, 1.0) : 0.0);
    }

    // cents to move this pitch
    double correct (double hz)
    {
        static constexpr int majorS[] = { 0, 2, 4, 5, 7, 9, 11 }, minorS[] = { 0, 2, 3, 5, 7, 8, 10 };
        const double midi = 69 + 12 * std::log2 (hz / 440.0);
        auto pcOf = [] (int note) { return (note % 12 + 12) % 12; };
        auto allowed = [&] (int note)
        {
            if (! (noteMask >> pcOf (note) & 1)) return false;
            if (scale == 0) return true;
            const int pc = pcOf (note - key);
            for (int s : (scale == 1 ? majorS : minorS)) if (s == pc) return true;
            return false;
        };
        // the allowed notes either side of m; the split between them is halfway, moved by the notes' arrows
        auto pick = [&] (double m)
        {
            int lo = INT_MIN, hi = INT_MIN;
            for (int k = (int) std::floor (m); k >= (int) std::floor (m) - 12; --k) if (allowed (k)) { lo = k; break; }
            for (int k = (int) std::floor (m) + 1; k <= (int) std::floor (m) + 13; ++k) if (allowed (k)) { hi = k; break; }
            if (lo == INT_MIN) return hi;
            if (hi == INT_MIN) return lo;
            double split = 0.5 * (lo + hi);
            if (noteBias[(size_t) pcOf (hi)] == 1) split -= biasSemis;   // upper note catches flat pitches
            if (noteBias[(size_t) pcOf (lo)] == 2) split += biasSemis;   // lower note catches sharp pitches
            split = std::clamp (split, lo + 0.05, hi - 0.05);
            return m >= split ? hi : lo;
        };
        const int cand = pick (midi);
        if (cand == INT_MIN) { noteCur = -1; corr += (0 - corr) * 0.3; corr1 = corr; return corr; }   // every note excluded
        // hysteresis: stay on the current note until the pitch is clearly past the split
        const bool onset = noteCur < 0;
        if (noteCur < 0 || ! allowed (noteCur)) noteCur = cand;
        else if (cand != noteCur && pick (midi + (cand > noteCur ? -hyst : hyst)) == cand) noteCur = cand;
        double dev = (noteCur - midi) * 100;   // cents
        dev *= 1 - hum * std::clamp ((40 - std::abs (dev)) / 20, 0.0, 1.0);   // humanize fades out between 20 and 40 cents
        dev *= mix;
        const double tc = tcScale * timeS + tcFloor;   // glide time constant: fitted to the pitch capture and real vocals (Time 0 still has ~2 ms)
        const double hopS = (double) hopD / dsr;
        if (onset && onsetS > 0) { corr1 = corr = corr + (dev - corr) * (tc < 1e-4 ? 1.0 : 1 - std::exp (-onsetS / tc)); return corr; }
        const double a = tc < 1e-4 ? 1.0 : 1 - std::exp (-hopS / (poles == 2 ? tc / 2 : tc));
        corr1 += (dev - corr1) * a;
        corr = poles == 2 ? corr + (corr1 - corr) * a : corr1;
        return corr;
    }

    // --- interpolated track at input time t
    bool voicedAt (long long t)
    {
        if (track.empty()) return false;
        long long i = std::min (std::max (vCur, track.head), track.tail - 1);
        while (i > track.head && track.at (i).t > t) --i;
        while (i + 1 < track.tail && track.at (i + 1).t <= t) ++i;
        vCur = i;
        if (track.at (i).voiced) return true;
        // note start: the detector needs half its window before it calls a frame voiced; reach ahead that far
        for (long long j = i + 1; j < track.tail && track.at (j).t - t <= fillN; ++j) if (track.at (j).voiced) return true;
        return false;
    }
    void frameAt (long long t, double& period, double& ratio, bool& vo) const
    {
        if (track.empty()) { period = 0.005 * sr; ratio = 1; vo = false; return; }
        const Frame* a = &track.front(); const Frame* b = a;
        for (auto& f : track) { b = &f; if (f.t > t) break; a = &f; }
        vo = a->voiced && b->voiced;
        if (! vo)
        {
            const Frame* v = a->voiced ? a : b;
            if (! v->voiced) for (auto& f : track) if (f.t > t && f.t - t <= fillN && f.voiced) { v = &f; break; }
            period = v->voiced ? v->period : 0.005 * sr; ratio = v->voiced ? v->ratio : 1; vo = v->voiced; return;
        }
        const double k = b->t > a->t ? std::clamp ((double) (t - a->t) / (double) (b->t - a->t), 0.0, 1.0) : 0.0;
        period = a->period + (b->period - a->period) * k;
        ratio = a->ratio + (b->ratio - a->ratio) * k;
    }

    // analysis marks: one period apart, snapped to the largest peak near the expected place
    void placeMarks()
    {
        const long long known = track.empty() ? -1 : track.back().t;   // the detector has covered input up to here
        const int msk = N - 1;
        if (nextMark < (double) (n - (long long) N / 2)) nextMark = (double) (n - lat);     // start / after a gap
        while (nextMark + pMax / 2 < (double) known)
        {
            double P, r; bool vo;
            frameAt ((long long) nextMark, P, r, vo);
            double mk = nextMark;
            if (vo && snapPeaks)
            {
                const int s = (int) (P / 3); double bv = -1; const long long c0 = (long long) nextMark;
                for (long long k = c0 - s; k <= c0 + s; ++k)
                {
                    const double v = std::abs (mono[(size_t) (k & msk)]);
                    if (v > bv) { bv = v; mk = (double) k; }
                }
                if (! marks.empty() && mk <= marks.back().first + P / 2) mk = marks.back().first + P;
            }
            marks.push_back ({ mk, P });
            nextMark = mk + P;   // fractional: whole-sample steps made the output drift flat/sharp by (P - round P) / P
        }
        while (marks.size() > 2 && marks.front().first < (double) (n - lat - 3 * (long long) pMax)) marks.pop_front();
    }

    // synthesis marks period / ratio apart; each takes the grain of the nearest analysis mark
    void placeGrains()
    {
        if (marks.size() < 2) return;
        const int msk = N - 1;
        if (synth < n - lat)   // start, or after a gap: continue from the first mark not yet played
        {
            synth = (long long) marks.back().first;
            for (auto& mk : marks) if (mk.first >= (double) (n - lat)) { synth = (long long) std::ceil (mk.first); break; }
            synthF = (double) synth;
        }
        while ((double) synth < marks.back().first && synth < n - lat + 2 * (long long) pMax)
        {
            double P, r; bool vo;
            frameAt (synth, P, r, vo);
            // nearest analysis mark
            const std::pair<double, double>* a = &marks.front();
            for (auto& mk : marks) if (std::abs (mk.first - synthF) < std::abs (a->first - synthF)) a = &mk;
            const double S = std::max (8.0, P / (vo ? r : 1.0));   // spacing to the next synthesis mark
            const double flat = 0.5 * S * (1 - taper), tw = std::max (1.0, S * taper);
            const int h = winMode == 1 ? (int) std::ceil (0.5 * S * (1 + taper)) + 1 : std::max (8, (int) std::lround (a->second * winF));
            const double off = synthF - (double) synth;
            // grain centred on the fractional analysis mark, laid at the fractional synthesis mark (linear interpolation)
            const double s0 = a->first - (synthF - (double) synth);
            const long long si = (long long) std::floor (s0); const double fr = s0 - (double) si;
            for (int j = -h; j <= h; ++j)
            {
                double win;
                if (winMode == 1)
                {
                    // flat-topped grain one spacing long, cosine overlaps of taper x spacing: the grains sum to 1 and only
                    // overlap in the tapers, so less of the output is two copies of the waveform out of phase
                    const double u = std::abs ((double) j - off);
                    win = u <= flat ? 1.0 : u >= flat + tw ? 0.0 : 0.5 + 0.5 * std::cos (3.14159265358979323846 * (u - flat) / tw);
                }
                else win = 0.5 + 0.5 * std::cos (3.14159265358979323846 * j / h);
                const int s1 = (int) ((si + j) & msk), s2 = (int) ((si + j + 1) & msk), dst = (int) ((synth + j) & msk);
                for (int c = 0; c < kMaxCh; ++c)
                {
                    const auto& src = lpMode ? res[(size_t) c] : in[(size_t) c];
                    out[(size_t) c][(size_t) dst] += (src[(size_t) s1] * (1 - fr) + src[(size_t) s2] * fr) * win;
                }
                wsum[(size_t) dst] += win;
            }
            synthF += std::max (8.0, P / (vo ? r : 1.0));
            synth = std::llround (synthF);
        }
    }
};

} // namespace smpl
