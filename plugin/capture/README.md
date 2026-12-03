# smpl-capture

See GUIDE.md for step-by-step workflows (median 1176 / LA-2A, saturation and de-esser models, checking a tonal target).

Plays test signals through a VST3 plug-in while stepping through the parameters you choose, renders offline, and writes sample-aligned FLAC plus measurements. It's built for making training data and for profiling dynamics and saturation.

## Running it

Double-click **smpl-capture.exe**. The window walks through five steps:

1. **Plug-in:** pick from a searchable list of every VST3 effect on your system, made by a DAW-style scan. Waves plug-ins are listed by name, with no WaveShell step.
   - **First run:** everything is scanned. That can take a few minutes with Waves installed.
   - **Later runs:** only new or updated plug-ins are scanned, and the list is saved in your user app-data folder under `SMPL Capture\plugins.xml`.
   - **Crash protection:** each file is scanned in a separate helper process, so a plug-in that crashes is listed as failed instead of closing the app.
   - **Buttons:** *Rescan all* starts over and retries failed files; *Add file...* scans a `.vst3` from anywhere.
   - **Saved setups:** a setup remembers the plug-in by its scan ID, and falls back to its name if an update moves the file.
   - **Context (step 4):** an optional note saved with the capture, for example what the plug-in is, what you set in its window, or what to listen for. It's especially useful for the "Other" type.
   - **Plug-in window:** click *Open plug-in window* to use the plug-in's own interface. Load a preset or set anything you like, then close it. The plug-in's complete state is saved with the capture, and every take starts from it, including settings that have no parameter. Only the controls you pick in step 3 are changed on top of it.
2. **Type:** Compression / dynamics, Saturation / tone, or Other.
3. **Controls:** for each role, choose the plug-in parameter and the values to capture. Below that, set any other parameters you want held fixed.
4. **Render:** how to step through the settings, sweeps, stems, sample rates and output folder. You can also save or load a setup here.
5. **Run:** start the capture, with a progress bar and log. When it finishes, the report opens.

6. **Compare:** score how closely one plug-in matches another.
   - **Reference:** pick a capture folder, for example the plug-in you're trying to match.
   - **Candidate:** either render a plug-in now, or pick a second capture made from the same test signal.
     - **Rendering:** the candidate replays the reference's own test signal, so captures from any version of this tool compare, stems included. Its *Open plug-in window* button sets the candidate's starting point.
     - **Matching controls:** for every control the reference stepped, choose the candidate's matching parameter and how values carry over:
       - *same displayed number*, with an optional sign flip (−36 dB ↔ 36),
       - *same knob position*,
       - *spread over a range* you set.

       A preview shows the value pairs.
   - **Output:**
     - `compare.json`, a small file with every number below.
     - `compare.html`, a report page.
     - A summary on screen:
       - gain difference overall and per test signal (average, 95% and 99%, and % of time over 1 dB),
       - static curve,
       - release times,
       - distortion and H2/H3 (saturation),
       - frequency response,
       - null and loudness on real material.

**More capture types:**
- **Target:** brown, pink and white noise, 16 s each, plus your vocals. It measures the shape a smart EQ steers sound toward once it has settled.
- **De-esser:** sibilance-like noise at 3–10 kHz, steady and in bursts at three levels, plus tones and a sweep it should leave alone. The cut is measured per band.

**Render options:**
- **Adaptive:** a short probe first finds the plug-in's thresholds and how long its release takes. The tool then adds 0.5 dB steps around each threshold, and switches to long tails if the release is slow.
- **Long release tests:** release tails of 12 s instead of 4 s, plus slow level ramps. Use it for opto compressors and levellers.

**Batch queue (Run page):** set up a plug-in and click *Add to batch queue* instead of Start; repeat for the next one, then click *Run queue*. The queue is saved, so it survives a restart.

**Program gain:** every take records its average gain on your vocals (or on pink noise if there are none). That gives a common scale for lining up plug-ins whose knobs are labelled differently.

**Step 7, Consensus:** combine Target captures of several smart EQs into a median target, and optionally see how far a candidate lands from it. It writes `consensus_target.json` and an HTML report.

**Export analysis pack (step 5):** once a capture finishes, this makes a small zip to send for analysis. It holds the settings, measurements, the 1 ms gain envelopes, the test signal and any compare results. That's typically about 10% of the full folder; for example, 153 MB becomes 15 MB. Tick *include take audio* for the full set.

**Audio storage (Render page):**
- **Compact** (default): each take stores only what the gain envelope can't explain (output − input × gain), and only in the parts worth keeping: whole vocal stems, program and level ramps, the edges of level steps, and the starts of bursts, transients and tones. Everything else is silence, which FLAC stores almost for free. Captures are roughly a third to a half the size; the measurements are unaffected (they're made before saving).
- **Full:** every take's complete output, as before.
- **None:** measurements and envelopes only.

`smpl-capture --expand <capture folder>` rebuilds compact takes to ordinary audio (`takes/*.expanded.flac`, to about −115 dB). **Export analysis pack** and **Pack existing captures...** (Run page; pick one capture or a whole folder of them) also convert older full captures to compact audio, so their packs include the audio at a small size.

**Worst moments (Compare report):** the 10 places where the two plug-ins differ most, each with a plot of reference vs candidate gain around it.

It still works from a terminal for scripted runs:

```
smpl-capture --job job.json [out]   re-run a saved setup
smpl-capture --list "Plugin.vst3"   print the plug-in's parameters
smpl-capture --compare <reference> <candidate> [out]   compare two captures (takes paired in order)
smpl-capture --pack <capture folder> [--full]          make an analysis pack zip
smpl-capture --batch job1.json job2.json ...           run several saved setups in a row
smpl-capture --consensus <out> <capture>... [--candidate <capture>]   consensus target from Target captures
smpl-capture --expand <capture folder>                 rebuild compact takes as ordinary audio
smpl-capture --reanalyse <capture folder>              re-measure every segment with this version's analysis (from the stored audio)
```

The steps in more detail:


1. **What you're capturing:**
   1. Compression / dynamics
   2. Saturation / tone
   3. Other
2. **Which parameter is which.** You can type a parameter's number, part of its name, or `?` to list them all.
   - Compression: threshold (or the amount knob on one-knob compressors), ratio, attack, release, knee, mode or character (OPTO / FET / VCA / Fixed...), auto release, sidechain high-pass, makeup, auto gain and mix.
   - Saturation: drive or intensity, type or mode, tone or tilt, bias, quality or oversampling, mix, output and auto gain.
   - Other: a main control, up to three more controls, and a mode.

   Skipped controls stay where they are.
3. **Which values to capture for each control.** Press Enter to accept the suggestion. Otherwise:
   - `n=7` for 7 even steps
   - `-30 dB, -20, -10` in the plug-in's own units
   - `fixed -6` to hold the control at one value
   - `norm: 0, .5, 1` for normalised values
   - `all` or choice names, for switches
4. **Anything else to hold fixed,** e.g. `Level = 0`, to switch off sections you aren't capturing.
5. **How to step through the settings:**
   - every combination
   - a random selection
   - one control at a time, with the others held in the middle
6. **Optional extras:** slow sweeps of the main controls, a folder of vocal stems to include as real material, and the sample rates to render at.

The setup is saved as `job.json` in the output folder, so a capture can be repeated exactly.

## Test signals

**Every type** starts with 1 s of silence, which measures the plug-in's noise floor.

**Compression**
- 1 kHz level staircase from −60 to 0 dBFS in 2 dB steps (the static curve), then back down in 6 dB steps.
- Level steps from −40 dBFS up to −24, −12 and 0 dBFS and back down (attack and release).
- Staircases at 100 Hz and 5 kHz (the detector's frequency dependence).
- Noise bursts (program-dependent release).
- Kick-like transients.
- Pink noise at three levels.
- Release vs. hold time: −40 → −6 dBFS held 50 ms, 200 ms, 1.5 s and 5 s.
- Release vs. drop size: −6 dBFS held 1.5 s, then down by 3, 6, 12 and 24 dB.
- Detector type: sine, square, pink and clipped noise at the same RMS (−18 dBFS). This separates peak, true-peak and RMS detection.
- Burst timing grid: noise bursts 10, 50 and 200 ms long, with gaps of 20, 150 and 500 ms.

**Saturation / tone**
- Tones at 99.7 Hz, 301.3 Hz, 998.6 Hz, 2993.7 Hz, 6007.3 Hz and 10013.7 Hz, at seven levels each (off the sample-rate grid, so aliasing falls between harmonics), 1 s long and measured over the last 0.5 s (harmonics 2–10, THD, even/odd balance). The treble tones show whether tone shaping sits before or after the distortion.
- Tones at 11 and 15 kHz at 0 dBFS (aliasing).
- Intermodulation comes from the IMD grid (60 Hz × 7 kHz is one of its rows).
- IMD grid: low tones of 40, 60 and 120 Hz × high tones of 3, 7 and 12 kHz × levels of −18, −9 and −3 dBFS (4:1).
- Exponential sine sweeps at −36, −24, −18, −12, −6 and 0 dBFS, each followed by 0.5 s of silence. Deconvolving with the inverse sweep separates the response of each harmonic.
- Settled 998.6 Hz tones at −24, −12 and 0 dBFS, 2 s each, measured over the last second (catches stages slower than the 1 s tones).
- Slow level ramps: a sine at 100 Hz, 1 kHz and 5 kHz, from −60 to 0 dBFS and back at 4 dB/s (harmonics and gain at every level, rising and falling).
- Transfer curve: 40 Hz sines at −12, −6 and 0 dBFS, 1 s each; output against input over the last 0.5 s, the input re-phased to the output's fundamental first (0.12.2) so filtering doesn't draw a loop.
- Harmonic steps at 100 Hz and 1 kHz: −30 dBFS for 1 s, −6 dBFS for 2 s, then −30 dBFS for 2 s (how the harmonics settle after a level change).
- Pink noise at three levels.
- Transients and a level step.

**Other**
- A level staircase, tones, sweeps, pink noise, a level step, a two-tone signal and transients.

**Stems:** files from the stems folder are appended. Each file is assigned to train, val or test as a whole, so the same audio never appears in two sets.

## Output

| file | contents |
|---|---|
| `input.flac` | the test signal (mono). Every take is aligned to it sample for sample (the plug-in's latency is removed). |
| `takes/take_NNNN.flac` or `.res.flac` | the output for one parameter setting (full), or its compact residual |
| `takes/sweep_<role>.flac`, `_input.flac`, `_param.npy` | output while one control moves slowly over program material, with its value at every sample |
| `takes.jsonl` | one row per take. **Parameters:** the values in normalised and display form, and the train/val/test split. **Alignment and file:** latency and FLAC gain. **Level:** peak, LUFS in and out, best-fit gain and null residual. **Stereo:** the difference between channels. |
| `segments.jsonl` | one row per take and test segment: what was played (kind, frequency, level, position) and what was measured (see below) |
| `env/<take>_gain.npy` | gain over time: output minus input level in dB, every 1 ms |
| `manifest.json` | **Plug-in:** name, version, file hash and every parameter's held value. **Host settings:** sample rate, block size, latency and render mode. **Capture:** the segment layout, the determinism check and any warnings. |
| `report.html` | plots (static curve, THD against level, frequency response), a table of the takes and the checks |

Measurements per segment, depending on its kind:
- **Every segment:** RMS in and out, gain, crest factor, peak and DC offset.
- **Static curve and tones:** output level, harmonics 2–10 relative to the fundamental, THD, even/odd ratio, and non-harmonic energy (aliasing and noise); every harmonic up to Nyquist (`harmonics_db`), the 8 strongest non-harmonic peaks (`spurs_hz_db`, `worst_spur_db`) and the median level between harmonics (`floor_db`).
- **Transfer curve:** 64 input bins with the mean output while the input rises and while it falls (`transfer_in`, `transfer_up`, `transfer_down`); a gap between the two is bias or memory.
- **Level steps:** gain before, during and after the step; attack and release times (to 90%, and 10–90%); overshoot; and a flag for a release that hadn't finished.
- **Sweeps and noise:** response in ⅓-octave bands.
- **Two-tone signals and the IMD grid:** IMD %, or CCIF d2 and d3.
- **Tones:** also the phase of H2 and H3 relative to the fundamental (`h2_h3_phase_deg`), and H2 to H5 (`harmonic_phase_deg`, 0.13.0).
- **Level ramps:** every 50 ms: input level, gain, H2 / H3 level and phase (`level_track_db`, `gain_track_db`, `h2_track_db`, `h3_track_db`, `h2_phase_deg`, `h3_phase_deg`).
- **Harmonic steps:** fundamental gain, H2 and H3 every 20 ms (`gain_track_db`, `h2_track_db`, `h3_track_db`), with the step times (`up_ms`, `down_ms`).
- **Compact audio** keeps the tones, two-tone signals, sweeps and harmonic steps in full, so harmonics can be followed over time.
- **Transients:** peak gain and body gain.

## Checks

- **Determinism:** the first setting is rendered twice and compared, to catch plug-ins that add noise or random modulation.
- **Clipping:** a take that would clip in FLAC is scaled down and the scaling is recorded (`flac_gain_db`).
- **Latency:** a warning if the latency changes between settings.
- **NaN and infinite values** in the output.

**Licensing:** some commercial plug-ins' licence terms forbid capturing or modelling them, so check before training on a capture.
