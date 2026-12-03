# Handoff notes (for a new Claude Code session)

Read CLAUDE.md first. v1.0.0 is the first full GitHub release (tag v1.0.0); later builds go to the rolling "latest" pre-release until the user says otherwise. Branch: `ccr-eb620521-xdmhuj` (commit and push there; no PRs). CI publishes the installer to the rolling `latest` pre-release; the capture tool is a CI artifact only (never on the release).

## User rules
- UI changes: HTML draft first; "commit changes" = build it into the VST.
- Rebuild a model from scratch if faster than patching. Extra latency is fine for quality.
- Never name the commercial reference plug-ins in the product or repo; call them "reference captures".
- Isolate modules when comparing (other SMPL VOX modules off, Level = 0).

## Current state (SMPL VOX 1.0.5, smpl-capture 0.13.0)
- **Modular chain** (`SmplLvlDSP.h` `Order`, `PluginProcessor.cpp` `addModule`/`removeModule`/`setOrder`): ids LOW CUT 0, GATE 1, LEVEL 2, SHAPE 3,
  COMP 4, DE-ESS 5, EQ 6, SAT 7, second instances COMP 2..SAT 2 = 8..11 (param ids end in "2"), TUNE 12. Default chain LOW CUT, LEVEL, SHAPE, DE-ESS, COMP, EQ.
  Order is saved as the "order" comma string ("orderV" 2). Removing a first instance promotes the second. Chain edits are not host parameters
  (no undo/automation). Modules re-entering the chain reset their state. The editor adds from "+" / divider "+", reorders by the grip,
  removes by × or by dragging out of the row; the cog panel's 1 | 2 switches EQ/COMP/SAT settings between instances.
- **Latency**: 1218 at 48 kHz without TUNE (2 × (de-ess 512 + sat 23 + comp lookahead 74)); +2032 when TUNE is in the chain (3250).
- **TUNE** (`SmplTune.h`): YIN on a ~12 kHz decimated copy (32 ms window, 5 ms hop, 80–1000 Hz), full-rate refine, note hysteresis 0.15 st,
  speed tc = 0.4·(1−speed)², humanize fades out between 20 and 40 cents, TD-PSOLA (Hann grains of 2P, fractional synthesis spacing),
  unvoiced audio dry with a 10 ms crossfade. Fixed ring buffers (no allocation in process). ~2 % CPU of real time.
  Test: `tests/tune_test.cpp` (synthetic segments within ±3.5 c; real vocal median error 23.6 → 8.2 c at speed 100).
- **Meters**: 300 ms RMS bar, sample-peak hold marker, clip light latched on any sample ≥ −0.01 dBFS (3 s, click to clear).
- **COMP** (`plugin/Source/SmplLvlDSP.h`, compModule): fitted to two reference captures. Static curve out = G·a/(1+(G−1)a), G=10^(D/20).
  Linked true-peak detector (4× Kaiser-sinc, ±10 taps), lookahead 64 + 10 = compLA 74, hold 3.369 ms, slow stage charge 0.2068 s,
  release 0.7098·(D/18)^−0.4758 with gap speed-up k 0.3457 exp 0.6068, second slow stage 38.5 ms, attack 0.4586 ms, smoothing 5.5 ms, trim −0.2198 dB.
- **Leveller** (levelModule): matched to a reference leveller. K-weighted detector 15 ms rise / 0.387 s fall, kCalFit −4.65, slope 0.6621, max boost 14 dB,
  ramps down 250 / up 9.66 dB/s. Built-in gate: own 3.6 ms detector, opens at Lg ≥ −39.5 or peak ≥ −31 dBFS (20 ms decay), hysteresis 3.924 dB, hold 82 ms,
  depth −25.42 dB, closes 34·amount^0.949 dB/s, opens 571 dB/s. Error 13 → 1.06 dB. CI DSP check: +8.3 vs +9.0 reference (±1.5).
- **Capture tool** (`plugin/capture/`): see README.md and GUIDE.md. Compact audio storage (residual vs 1 ms gain envelope, kept regions; rebuild ≈ −115 dB),
  `--expand`, `--pack` and "Pack existing captures..." convert older full captures. Per-take `program_gain_db` lines plug-ins up.

## Fitting workflow
- `tools/fit/comp_sim.cpp`, `tools/fit/level_sim.cpp`: fast multithreaded simulators. They load float32 datasets once, read parameter lines on stdin and print the loss.
  Build: `g++ -O3 -march=native -pthread`. Drive them from a Python optimiser (Nelder-Mead / random restarts).
- Screen ideas on slices first, then one full run. Beware knife-edge thresholds; keep full-precision parameters.

## Pending / next
0. **SAT CLEAN** (1.0.3): one static curve (801-point table) + peak-following bias, fitted with `H:\Plugin Tests\fitclean\fit4.py` to the `Saturation Smooth` capture; drive = +4 dB in / -2 dB out per knob step. SAT oversampling 2x/4x/8x (settings panel, default 4x), filter cutoff 0.91 x Nyquist, SAT latency 32 at every factor. TUBE refit: see SAT TUBE below.
0. **SAT TUBE** (1.0.5): runs through the CLASS A path as parameter set 2 (symmetric table curve, pre shelf 48 Hz +1.2 dB and its inverse, tiny H3 term,
   no level stage, fixed make-up: unity at 1 kHz -12 dBFS; no automatic level match any more). Fitted with `H:\Plugin Tests\fittube\fitT.py` (18 s)
   on the recapture `H:\Plugin Tests\Saturn 2 v2` (0.13.0, 11 drives). Plugin level vs 1.0.4: push 5.4 -> 0.6 dB, H2-H5 6.0 -> 4.5 dB, transfer 31 -> 6 %,
   step / ramp gain ~5 -> 0.5 dB. The reference is not deterministic (noise ~-103 dBFS): not modelled yet.
0. **SAT CLASS A / MODEL B** (v4, 1.0.4): table curve per mode (22 log-slope knots), fitted with `H:\Plugin Tests\fitclassa\v4` (sim7.cpp + fit8.py, tables from emit8.py)
   on the capture `H:\Plugin Tests\Class A, Class B v2`. Plugin-level check of all versions: `H:\Plugin Tests\fitclassa\peval\peval.py`.
   vs 1.0.3: H2-H5 error 12.4 -> 9.2 dB (CLASS A), 11.3 -> 10.0 dB (MODEL B); H6-H10 17.6 -> 12.5, 15.6 -> 7.8 dB; level behaviour unchanged.
   Left: harmonic phase ~90-100 deg off in every version (never fitted); CLASS A reference has a 2.3 % transfer loop (memory), ours 0.6 %.
   Fast refits: `fit9.py <Mod|Rec>` + `sim9.cpp` (same model as fit8/sim7; grouped finite-difference Jacobian, all sets of one step in one batched
   call on every core, restarts when the trust region collapses): CLASS A 48 s, MODEL B 4 min (fit8: ~52 / ~78 min).
   `smpl-capture --reanalyse <folder>` (0.13.0) re-measures an old capture with the current analysis; tones now also give H2-H5 phase (`harmonic_phase_deg`).
1. **Median 1176**: user captured all their 1176s (ratio 4, atk 4, rel 7, Input stepped, saturation tests on). Pack them, fit each to the COMP model,
   line up by program gain, take medians (drop outliers) → new COMP character. Then LA-2A the same way (Peak Reduction stepped, long tails).
2. Smooth high shelf (sibilance region ~6.5–7 kHz boosted half as much).
3. Saturation models by flavour (fix SAT engine first: level-independent drive, smoother curve, 4× OS).
4. De-esser models.
5. Re-check the shaper's Vocal target with a consensus of smart EQs (Target captures + `--consensus`).
