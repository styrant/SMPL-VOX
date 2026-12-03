// Offline test: runs a mono float32 raw file through the engine.
// usage: engine_test in.f32 out.f32 amount [shape tone gate lowcut]
#include "../Source/SmplLvlDSP.h"
#include <cstdio>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <vector>

int main (int argc, char** argv)
{
    if (argc < 4) { std::fprintf (stderr, "usage: %s in.f32 out.f32 amount [shape tone gate lowcut]\n", argv[0]); return 1; }
    FILE* f = std::fopen (argv[1], "rb");
    if (! f) return 1;
    std::vector<float> x;
    float buf[4096];
    size_t r;
    while ((r = std::fread (buf, 4, 4096, f)) > 0) x.insert (x.end(), buf, buf + r);
    std::fclose (f);

    smpl::Params p;
    p.amount = (float) std::atof (argv[3]);
    p.gateDb = -43;
    if (argc > 4) p.shape = (float) std::atof (argv[4]);
    if (argc > 5) p.tone = std::atoi (argv[5]);
    if (argc > 6) p.gateDb = (float) std::atof (argv[6]);
    if (argc > 7) p.lowCutHz = (float) std::atof (argv[7]);
    if (argc > 8) p.shapeDynamic = std::atoi (argv[8]) != 0;
    if (const char* c = std::getenv ("COMP")) p.compDb = (float) std::atof (c);
    if (const char* c = std::getenv ("AUTOGAIN")) p.compAutoGain = std::atoi (c) != 0;
    if (const char* c = std::getenv ("COMPCHAR")) p.compChar = std::atoi (c);
    if (const char* c = std::getenv ("EQMODE")) p.eqMode = std::atoi (c);
    if (const char* c = std::getenv ("AIR")) p.eqAir = (float) std::atof (c);
    if (const char* c = std::getenv ("AIRMODE")) p.airMode = std::atoi (c);
    if (const char* o = std::getenv ("ORDER"))   // e.g. ORDER=0,1,2,3,4 (lowcut,gate,level,shape,comp)
    { p.order = {}; while (*o) { p.order.push (std::atoi (o)); while (*o && *o != ',') ++o; if (*o) ++o; } }
    if (const char* mb = std::getenv ("MATCH_AT")) (void) mb;
    if (const char* v = std::getenv ("SHAPE_LO")) p.shapeLoHz = (float) std::atof (v);
    if (const char* v = std::getenv ("SHAPE_HI")) p.shapeHiHz = (float) std::atof (v);
    if (const char* v = std::getenv ("DEESS")) p.deessAmount = (float) std::atof (v);
    if (const char* v = std::getenv ("DEESS_THR")) { p.deessThreshDb = (float) std::atof (v); p.deessMode = 2; }
    if (const char* v = std::getenv ("DEESSMODE")) p.deessMode = std::atoi (v);
    if (const char* v = std::getenv ("EQ")) { std::sscanf (v, "%f,%f,%f", &p.eqLowDb, &p.eqMidDb, &p.eqHighDb); }
    if (const char* v = std::getenv ("SAT")) p.satAmount = (float) std::atof (v);
    if (const char* v = std::getenv ("SATLO")) p.satLoHz = (float) std::atof (v);
    if (const char* v = std::getenv ("SATHI")) p.satHiHz = (float) std::atof (v);
    if (const char* v = std::getenv ("SATMODE")) p.satMode = std::atoi (v);
    if (const char* v = std::getenv ("OS")) p.satOS = std::atoi (v);
    if (const char* v = std::getenv ("EQCUT")) p.eqCutHz = (float) std::atof (v);
    if (const char* v = std::getenv ("DELTA")) p.delta = std::atoi (v);
    const bool sweep = argc > 9 && std::atoi (argv[9]) != 0;   // sweep low cut 20->300->20 Hz

    smpl::Engine e;
    e.prepare (48000);
    std::fprintf (stderr, "cal %.2f\n", e.calibration());
    for (size_t i = 0; i < x.size(); i += 480)   // odd block size on purpose
    {
        if (sweep) { const double t = (double) i / 48000; p.lowCutHz = (float) (20 * std::pow (15.0, 0.5 - 0.5 * std::cos (t * 2.0))); }
        if (const char* sw = std::getenv ("SWAP_AT"))   // reverse the chain order at this many seconds (tests the crossfade)
            if (i == (size_t) (std::atof (sw) * 48000) / 480 * 480) std::reverse (p.order.begin(), p.order.end());
        if (const char* mb = std::getenv ("MATCH_AT")) p.matchedBypass = i >= (size_t) (std::atof (mb) * 48000);
        float* ch[1] = { x.data() + i };
        e.process (ch, 1, (int) std::min<size_t> (480, x.size() - i), p);
        if (std::getenv ("PRINT_BANDS") && i % 48000 == 0)   // once per second: shaper EQ per band (dB)
        {
            std::fprintf (stderr, "t=%2zus", i / 48000);
            for (int b = 0; b < e.tele.numBands.load(); ++b) std::fprintf (stderr, " %+5.1f", e.tele.band[(size_t) b].load());
            std::fprintf (stderr, "\n");
        }
    }
    FILE* o = std::fopen (argv[2], "wb");
    std::fwrite (x.data(), 4, x.size(), o);
    std::fclose (o);
}
