// Offline TUNE test: tune_test in.f32 out.f32 (env TIME ms, MIX 0..100, KEY 0..11, SCALE 0 chromatic / 1 major / 2 minor, HUM 0..100); writes track.txt
#include "SmplTune.h"
#include <cstdio>
#include <cstdlib>
#include <chrono>
int main (int argc, char** argv)
{
    FILE* f = std::fopen (argv[1], "rb"); std::vector<float> x; float b[4096]; size_t r;
    while ((r = std::fread (b, 4, 4096, f)) > 0) x.insert (x.end(), b, b + r); std::fclose (f);
    smpl::Tuner t; t.prepare (48000);
    auto E = [] (const char* k, double d) { const char* v = std::getenv (k); return v ? std::atof (v) : d; };
    t.setParams (E ("TIME", 0), (int) E ("KEY", 9), (int) E ("SCALE", 0), E ("HUM", 0) / 100, E ("MIX", 100) / 100);
    FILE* p = std::fopen ("track.txt", "w");
    auto t0 = std::chrono::steady_clock::now();
    for (size_t i = 0; i < x.size(); ++i)
    {
        double v = x[i]; t.process (&v, 1); x[i] = (float) v;
        if (i % 480 == 0) std::fprintf (p, "%zu %.2f %.1f\n", i, t.detectedHz(), t.correctionCents());
    }
    const double s = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
    std::fclose (p);
    std::fprintf (stderr, "latency %d  cpu %.3f x realtime\n", t.latency(), s / (x.size() / 48000.0));
    FILE* o = std::fopen (argv[2], "wb"); std::fwrite (x.data(), 4, x.size(), o); std::fclose (o);
}
