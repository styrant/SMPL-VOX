// RES dynamic-bell check (no JUCE): pink noise alone vs pink + a tone at the band, mean cut per case; range 0 must be bit-exact.
#include "../Source/SmplLvlDSP.h"
#include <cstdio>
using namespace smpl;
static double run (double toneHz, double toneDb, double bandHz, double rangeDb, double& maxDiff)
{
    const double sr = 48000; ResEq r; r.prepare (sr);
    ResBand b[2] { ResBand { bandHz, 6, 3, rangeDb }, ResBand { 3150, 6, 3, 0 } };
    PinkGen pg; const double a = std::pow (10.0, toneDb / 20) * std::sqrt (2.0);
    double sum = 0; int cnt = 0; maxDiff = 0;
    for (int i = 0; i < (int) (4 * sr); ++i)
    {
        const double v = 0.1 * pg.next() + (toneHz > 0 ? a * 0.1 * std::sin (2 * kPi * toneHz * i / sr) : 0.0);
        double x[2] = { v, v }; r.process (x, 2, b);
        maxDiff = std::max (maxDiff, std::abs (x[0] - v));
        if (i > sr) { sum += r.reductionDb (0); ++cnt; }
    }
    return sum / cnt;
}
int main()
{
    double d;
    std::printf ("pink only, band 450, range 6: mean cut %.2f dB\n", run (0, 0, 450, 6, d));
    std::printf ("pink + tone 450 at -20 dB (rel. pink rms), range 6: mean cut %.2f dB\n", run (450, -20, 450, 6, d));
    std::printf ("pink + tone 450 at -10 dB, range 6: mean cut %.2f dB\n", run (450, -10, 450, 6, d));
    std::printf ("pink + tone 450 at 0 dB, range 6: mean cut %.2f dB\n", run (450, 0, 450, 6, d));
    std::printf ("pink + tone 1000 at -10 dB, band 450, range 6: mean cut %.2f dB\n", run (1000, -10, 450, 6, d));
    run (450, -10, 450, 0, d); std::printf ("range 0: max |out - in| %.3g\n", d);
    for (double hz : { 200.0, 1000.0, 3150.0, 8000.0 }) std::printf ("pink only, band %.0f, range 6: mean cut %.2f dB\n", hz, run (0, 0, hz, 6, d));
}
