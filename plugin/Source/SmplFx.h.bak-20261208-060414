#pragma once
// FX page DSP (after the module chain, stereo only): STEREO Haas mode, DIMENSION (chorus / flanger / phaser),
// DELAY and REVERB. Everything runs per sample on doubles.
//   DIMENSION Blend: one modulated signal s, added to L and taken from R -> L + R is exactly the dry sum (mono safe),
//                    s is low-cut at 150 Hz so the low end stays untouched. Vintage: the conventional effect on each side.
//   DELAY / REVERB:  wet only is added to the dry signal (bus style). Each has a pre filter (on the signal going in,
//                    "send EQ") and a post filter (on the wet coming out); the delay's post filter sits inside the
//                    feedback loop, so repeats darken / thin as they fade.
#include <cmath>
#include <vector>
#include <array>
#include <algorithm>

namespace smpl::fx
{
static constexpr double kPi = 3.14159265358979323846;

struct Biquad
{
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    void set (bool high, double hz, double sr, double q = 0.7071)
    {
        hz = std::clamp (hz, 5.0, sr * 0.45);
        const double w = 2 * kPi * hz / sr, c = std::cos (w), al = std::sin (w) / (2 * q), a0 = 1 + al;
        if (high) { b0 = (1 + c) / 2 / a0; b1 = -(1 + c) / a0; }
        else      { b0 = (1 - c) / 2 / a0; b1 = (1 - c) / a0; }
        b2 = b0; a1 = -2 * c / a0; a2 = (1 - al) / a0;
    }
    double run (double x) { const double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
    void reset() { z1 = z2 = 0; }
};

// low cut + high cut pair; a band edge at its limit (<= 20 Hz / >= 20 kHz) is skipped
struct Band
{
    Biquad lo, hi; bool useLo = false, useHi = false; double loHz = -1, hiHz = -1;
    void set (double l, double h, double sr)
    {
        if (l != loHz) { loHz = l; useLo = l > 20.5; if (useLo) lo.set (true, l, sr); }
        if (h != hiHz) { hiHz = h; useHi = h < 19900; if (useHi) hi.set (false, h, sr); }
    }
    double run (double x) { if (useLo) x = lo.run (x); if (useHi) x = hi.run (x); return x; }
    void reset() { lo.reset(); hi.reset(); }
};

struct Line   // fractional delay line (cubic interpolation)
{
    std::vector<double> b; int w = 0;
    void init (int n) { b.assign ((size_t) std::max (8, n), 0.0); w = 0; }
    void push (double x) { b[(size_t) w] = x; w = (w + 1) % (int) b.size(); }
    double at (double d) const   // d samples behind the newest sample (d >= 1)
    {
        const int n = (int) b.size(); d = std::clamp (d, 1.0, (double) n - 3);
        const int i = (int) d; const double f = d - i;
        auto s = [&] (int k) { return b[(size_t) (((w - 1 - k) % n + n) % n)]; };
        const double y0 = s (i - 1), y1 = s (i), y2 = s (i + 1), y3 = s (i + 2);
        const double c1 = 0.5 * (y2 - y0), c2 = y0 - 2.5 * y1 + 2 * y2 - 0.5 * y3, c3 = 0.5 * (y3 - y0) + 1.5 * (y1 - y2);
        return ((c3 * f + c2) * f + c1) * f + y1;
    }
    void clear() { std::fill (b.begin(), b.end(), 0.0); }
};

struct Params
{
    int    stereoMode = 0;  float haasMs = 12;                       // STEREO: 0 Width (the engine's own), 1 Haas
    float  haas = 0;                                                    // Haas amount 0..1 (0 = off)
    bool   dimOn = false;   int dimType = 0, dimMode = 0;             // 0 chorus 1 flanger 2 phaser; 0 blend 1 vintage
    float  dimRate = 0.6f, dimDepth = 0.4f, dimFb = 0, dimMix = 0.5f;
    bool   dlyOn = false, dlySync = true, dlyPing = false; int dlyNote = 5; float dlyMs = 250, dlyFb = 0.3f, dlyMix = 0.2f;
    float  dlyPreLo = 200, dlyPreHi = 8000, dlyPostLo = 20, dlyPostHi = 20000;
    bool   revOn = false;   float revSize = 0.5f, revDecay = 1.8f, revPreMs = 20, revDamp = 0.5f, revMix = 0.2f;
    float  revPreLo = 600, revPreHi = 10000, revPostLo = 20, revPostHi = 20000;
    bool   revSync = false; int revDecayNote = 3, revPreNote = 1;   // synced: T60 = the note length, pre-delay = its note
    double bpm = 120;
};

// note values for DELAY sync, in quarter notes
static constexpr int kNumNotes = 12;
inline const char* noteName (int i) { static const char* n[kNumNotes] = { "1/32", "1/16T", "1/16", "1/16D", "1/8T", "1/8", "1/8D", "1/4T", "1/4", "1/4D", "1/2", "1/1" }; return n[std::clamp (i, 0, kNumNotes - 1)]; }
static constexpr int kNumDecayNotes = 7, kNumPreNotes = 5;
inline const char* decayNoteName (int i) { static const char* n[kNumDecayNotes] = { "1/8", "1/4", "1/2", "1/1", "2 bars", "4 bars", "8 bars" }; return n[std::clamp (i, 0, kNumDecayNotes - 1)]; }
inline double decayNoteQuarters (int i) { static const double q[kNumDecayNotes] = { 0.5, 1, 2, 4, 8, 16, 32 }; return q[std::clamp (i, 0, kNumDecayNotes - 1)]; }
inline const char* preNoteName (int i) { static const char* n[kNumPreNotes] = { "1/128", "1/64", "1/32", "1/16T", "1/16" }; return n[std::clamp (i, 0, kNumPreNotes - 1)]; }
inline double preNoteQuarters (int i) { static const double q[kNumPreNotes] = { 1.0 / 32, 1.0 / 16, 0.125, 1.0 / 6, 0.25 }; return q[std::clamp (i, 0, kNumPreNotes - 1)]; }
inline double noteQuarters (int i) { static const double q[kNumNotes] = { 0.125, 1.0 / 6, 0.25, 0.375, 1.0 / 3, 0.5, 0.75, 2.0 / 3, 1, 1.5, 2, 4 }; return q[std::clamp (i, 0, kNumNotes - 1)]; }

class Rack
{
public:
    void prepare (double sampleRate)
    {
        sr = sampleRate;
        haasL.init ((int) (0.05 * sr) + 8);
        for (auto& l : dimL) l.init ((int) (0.03 * sr) + 8);
        for (auto& l : dlyL) l.init ((int) (2.1 * sr) + 8);
        preL.init ((int) (0.65 * sr) + 8);   // synced 1/16 at 25 bpm
        static const int base[8] = { 1557, 1617, 1491, 1422, 1277, 1356, 1188, 1116 };   // samples at 44.1 k, mutually prime-ish
        for (int i = 0; i < 8; ++i) { fdn[(size_t) i].init ((int) (base[i] * 2.2 * sr / 44100) + 8); fdnLen[(size_t) i] = base[i] * sr / 44100; }
        static const int ap[4] = { 142, 107, 379, 277 };
        for (int i = 0; i < 4; ++i) { diff[(size_t) i].init ((int) (ap[i] * sr / 44100) + 2); diffLen[(size_t) i] = (int) (ap[i] * sr / 44100); }
        blendCut.set (true, 150, sr);
        reset();
    }
    void reset()
    {
        haasL.clear(); for (auto& l : dimL) l.clear(); for (auto& l : dlyL) l.clear(); preL.clear();
        for (auto& l : fdn) l.clear(); for (auto& l : diff) l.clear();
        for (auto& b : bands) b.reset(); blendCut.reset();
        for (auto& c : apz) c.fill (0); phFb.fill (0); dlyFbS.fill (0); lpS.fill (0);
        lfo = 0; haasS = 0; dimW = dlyW = revW = 0; dlyT = -1;
    }
    // x: one stereo sample, in place
    void process (double* x, const Params& p)
    {
        const double sm = 1 - std::exp (-1.0 / (0.02 * sr));   // 20 ms parameter smoothing
        // ---- STEREO, Haas: R is the input R crossfaded toward a delayed copy of itself (vintage: changes the mono sum)
        haasL.push (x[1]);
        haasS += ((p.stereoMode == 1 ? p.haas : 0.0f) - haasS) * sm;
        if (haasS > 1e-6) x[1] += haasS * (haasL.at (p.haasMs * 1e-3 * sr) - x[1]);
        // ---- DIMENSION
        dimW += ((p.dimOn ? p.dimMix : 0.0f) - dimW) * sm;
        lfo += p.dimRate / sr; if (lfo >= 1) lfo -= 1;
        if (dimW > 1e-6 || p.dimOn) dimension (x, p);
        // ---- DELAY
        dlyW += ((p.dlyOn ? p.dlyMix : 0.0f) - dlyW) * sm;
        if (dlyW > 1e-6 || p.dlyOn) delay (x, p);
        // ---- REVERB
        revW += ((p.revOn ? p.revMix : 0.0f) - revW) * sm;
        if (revW > 1e-6 || p.revOn) reverb (x, p);
    }

private:
    double sr = 48000;
    Line haasL; double haasS = 0;
    std::array<Line, 2> dimL; double lfo = 0, dimW = 0; std::array<std::array<double, 6>, 2> apz {}; std::array<double, 2> phFb {};
    Biquad blendCut;
    std::array<Line, 2> dlyL; double dlyW = 0, dlyT = -1; std::array<double, 2> dlyFbS {}, lpS {};
    Line preL; std::array<Line, 8> fdn; std::array<double, 8> fdnLen {}; std::array<Line, 4> diff; std::array<int, 4> diffLen {}; double revW = 0;
    std::array<double, 8> damp {};
    std::array<Band, 7> bands;   // 0/1 delay pre L/R, 2/3 delay post (in loop) L/R, 4 reverb pre (mono), 5/6 reverb post L/R

    double voice (int c, double in, double ph, const Params& p)   // one modulated voice, input pushed by the caller
    {
        const double s = std::sin (2 * kPi * ph);
        if (p.dimType == 0) return dimL[(size_t) c].at ((0.007 + 0.005 * p.dimDepth * (0.5 + 0.5 * s)) * sr);             // chorus 7-12 ms
        if (p.dimType == 1) return dimL[(size_t) c].at ((0.0007 + 0.004 * p.dimDepth * (0.5 + 0.5 * s)) * sr);            // flanger 0.7-4.7 ms
        // phaser: 6 first-order allpasses swept 200 Hz .. 200 Hz * 2^(depth * 4.3)
        const double fc = 200 * std::pow (2.0, p.dimDepth * 4.3 * (0.5 + 0.5 * s)), t = std::tan (kPi * std::min (fc, sr * 0.45) / sr), a = (t - 1) / (t + 1);
        double y = in + p.dimFb * phFb[(size_t) c];
        for (auto& z : apz[(size_t) c]) { const double o = a * y + z; z = y - a * o; y = o; }
        phFb[(size_t) c] = y; return y;
    }
    void dimension (double* x, const Params& p)
    {
        if (p.dimMode == 0)
        {   // Blend: the mid feeds two voices (LFO 180 degrees apart); their difference goes to the sides only
            const double m = 0.5 * (x[0] + x[1]);
            const double fbIn = p.dimType == 1 ? p.dimFb * lpS[0] : 0.0;
            dimL[0].push (m + fbIn); dimL[1].push (m + (p.dimType == 1 ? p.dimFb * lpS[1] : 0.0));
            const double a = voice (0, m, lfo, p), b = voice (1, m, std::fmod (lfo + 0.5, 1.0), p);
            lpS[0] = a; lpS[1] = b;
            const double s = blendCut.run (0.5 * (a - b)) * dimW * 2;
            x[0] += s; x[1] -= s;
        }
        else
        {   // Vintage: each side through its own voice (LFO 90 degrees apart), mixed with the dry
            for (int c = 0; c < 2; ++c)
            {
                dimL[(size_t) c].push (x[c] + (p.dimType == 1 ? p.dimFb * lpS[(size_t) c] : 0.0));
                const double v = voice (c, x[c], std::fmod (lfo + 0.25 * c, 1.0), p); lpS[(size_t) c] = v;
                x[c] += dimW * (v - x[c]);
            }
        }
    }
    void delay (double* x, const Params& p)
    {
        const double want = p.dlySync ? noteQuarters (p.dlyNote) * 60.0 / std::clamp (p.bpm, 20.0, 400.0) : p.dlyMs * 1e-3;
        const double t = std::clamp (want, 0.001, 2.0) * sr;
        dlyT = dlyT < 0 ? t : dlyT + (t - dlyT) * (1 - std::exp (-1.0 / (0.05 * sr)));   // glide on time changes
        for (int c = 0; c < 2; ++c) { bands[(size_t) c].set (p.dlyPreLo, p.dlyPreHi, sr); bands[(size_t) c + 2].set (p.dlyPostLo, p.dlyPostHi, sr); }
        double in[2];
        if (p.dlyPing) { in[0] = bands[0].run (0.5 * (x[0] + x[1])); in[1] = 0; }
        else for (int c = 0; c < 2; ++c) in[c] = bands[(size_t) c].run (x[c]);
        double tap[2]; for (int c = 0; c < 2; ++c) tap[c] = bands[(size_t) c + 2].run (dlyL[(size_t) c].at (dlyT));
        const double fb = std::min (0.95f, p.dlyFb);
        if (p.dlyPing) { dlyL[0].push (in[0] + fb * tap[1]); dlyL[1].push (fb * tap[0]); }
        else for (int c = 0; c < 2; ++c) dlyL[(size_t) c].push (in[c] + fb * tap[c]);
        for (int c = 0; c < 2; ++c) x[c] += dlyW * tap[c];
    }
    void reverb (double* x, const Params& p)
    {
        bands[4].set (p.revPreLo, p.revPreHi, sr); bands[5].set (p.revPostLo, p.revPostHi, sr); bands[6].set (p.revPostLo, p.revPostHi, sr);
        preL.push (bands[4].run (0.5 * (x[0] + x[1])));
        const double qs = 60.0 / std::clamp (p.bpm, 25.0, 400.0);   // seconds per quarter note
        const double preS = p.revSync ? preNoteQuarters (p.revPreNote) * qs : p.revPreMs * 1e-3;
        const double t60 = std::clamp (p.revSync ? decayNoteQuarters (p.revDecayNote) * qs : (double) p.revDecay, 0.1, 30.0);
        double u = preL.at (std::clamp (preS * sr, 1.0, 0.64 * sr));
        for (int i = 0; i < 4; ++i)   // input diffusion: 4 series allpasses (g 0.7 / 0.6)
        {
            const double g = i < 2 ? 0.7 : 0.6, d = diff[(size_t) i].at (diffLen[(size_t) i]), v = u + g * d;
            diff[(size_t) i].push (v); u = d - g * v;
        }
        const double scale = 0.35 + 1.65 * p.revSize;   // line lengths x0.35 .. x2.0
        const double dampHz = 20000 * std::pow (0.05, p.revDamp), dc = std::exp (-2 * kPi * dampHz / sr);
        double o[8];
        for (int i = 0; i < 8; ++i)
        {
            const double len = fdnLen[(size_t) i] * scale, g = std::pow (10.0, -3 * len / (t60 * 1.18 * sr));   // x1.18: the diffusers and damping shorten the tail
            double v = fdn[(size_t) i].at (len) * g;
            damp[(size_t) i] = v + dc * (damp[(size_t) i] - v); o[i] = damp[(size_t) i];   // one-pole high damping per line
        }
        double sum = 0; for (double v : o) sum += v; sum *= 2.0 / 8;   // Householder mixing: v - (2/N) sum
        for (int i = 0; i < 8; ++i) fdn[(size_t) i].push (o[i] - sum + u * (i & 1 ? -0.5 : 0.5));
        const double l = (o[0] - o[2] + o[4] - o[6]) * 0.5, r = (o[1] - o[3] + o[5] - o[7]) * 0.5;
        x[0] += revW * bands[5].run (l); x[1] += revW * bands[6].run (r);
    }
};
}
