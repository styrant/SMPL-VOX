// LIMIT module offline check: runs smpl::Limiter on a mono float32 file (48 kHz).
// usage: limit_test in.f32 out.f32 style speed auto thr ceil drive clip hard(0..1) [on]
#include "../Source/SmplLimit.h"
#include <cstdio>
#include <cstdlib>
#include <vector>

int main (int argc, char** argv)
{
    if (argc < 11) { std::printf ("usage: limit_test in.f32 out.f32 style speed auto thr ceil drive clip hard [on]\n"); return 1; }
    FILE* f = std::fopen (argv[1], "rb"); if (! f) return 2;
    std::fseek (f, 0, SEEK_END); const long n = std::ftell (f) / 4; std::fseek (f, 0, SEEK_SET);
    std::vector<float> x ((size_t) n); std::fread (x.data(), 4, (size_t) n, f); std::fclose (f);
    smpl::LimitParams p;
    p.style = std::atoi (argv[3]); p.speed = std::atoi (argv[4]); p.autoGain = std::atoi (argv[5]) != 0;
    p.thrDb = (float) std::atof (argv[6]); p.ceilDb = (float) std::atof (argv[7]); p.driveDb = (float) std::atof (argv[8]);
    p.clipDb = (float) std::atof (argv[9]); p.hard = (float) std::atof (argv[10]); p.on = argc > 11 ? std::atoi (argv[11]) != 0 : true;
    smpl::Limiter L; L.prepare (48000);
    std::vector<float> y ((size_t) n);
    double grMax = 0, clMax = 0;
    for (long i = 0; i < n; ++i)
    {
        double v[1] = { x[(size_t) i] };
        L.process (v, 1, p);
        y[(size_t) i] = (float) v[0];
        grMax = std::max (grMax, L.limGrDb()); clMax = std::max (clMax, L.clipGrDb());
    }
    // write output advanced by the latency so it lines up with the input
    const int lat = L.latency();
    FILE* g = std::fopen (argv[2], "wb"); if (! g) return 3;
    std::fwrite (y.data() + lat, 4, (size_t) (n - lat), g);
    std::vector<float> z ((size_t) lat, 0.0f); std::fwrite (z.data(), 4, (size_t) lat, g); std::fclose (g);
    std::printf ("latency %d  max GR %.2f dB  max clip %.2f dB\n", lat, grMax, clMax);
    return 0;
}
