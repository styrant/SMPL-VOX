# Working rules (keep usage low)

- Find code with `grep -n`, then read ~20–40 lines around it; don't re-read whole large files.
- Debug cheapest-first: check units/gain/scaling, file vs in-memory data and what's written to disk before deep numeric analysis.
- Test with the smallest job (1 take, no sweeps); filter output to the one result line.
- Fitting: screen on slices, keep the top few candidates, one full run at the end; no per-iteration logs.
- Replies: short — what changed, the result, what the user must do. Detail only on request.
- Prefer CLI tests over GUI/Xvfb runs; click through the GUI only when the change is GUI-only, and say when it was skipped.
- CI: one scheduled check (~15 min) with a single filtered `gh api` call.
- Batch related work into one pass and one report.

# Handoff (2026-12-05)

**1.5.1 installed 2026-12-08** (backup of 1.5.0 in `H:\Plugin Tests\installed_backup_1.5.0.vst3`) (1.5.0 = full release, tag v1.5.0, JUCE 9.0.7; repo now github.com/styrant/SMPL-VOX). Focus view = draft B (`resdraft/redesign/layout_draft.html`): spectrum / module panel / chain at the bottom (one row, up to 12 per row, `kTileCols`, `kFocusH` 346; spectrum takes the rest). Panel: header bar (title, delta, power, 1|2 tabs, TUNE key, style pills; SHAPE uses its switch), body keeps the old width (panel - kLeftW), left-aligned. View popup row "Labels" OFF/ON (prefs "labels", global; popup 230x222): off = tile shows dot + name (30 px, long names shrink), on = old tile with value + bar (52 px). Snapshot env LABELS=1 (restores the pref after). Snapshots `resdraft/v116` (+ `lab/`).

**1.1.29 installed 2026-12-08** (backup of 1.1.28 in `H:\Plugin Tests\installed_backup_1.1.28.vst3`): effects are chain modules. Ids kStereo 15, kDim 16, kDelay 17, kReverb 18, kDim2 19 (kNumModules 20, `smpl::isFx`). Power params = the old onStereo/onDim/onDly/onRev (+ new onDim2; addModule sets power on since their defaults are off); new params dltStereo/dltDim/dltDly/dltRev/dltDim2 and dimType2..dimMix2 (DIMENSION 2 uses p2.fx). Rack split into stereo()/dimension(i)/delay()/reverb() with per-effect resets; Engine::fxModule. Trailing effects (after the last non-FX module) run after the latency pad exactly as before, so migrated sessions are bit-identical (engine_test STEREO=1 FX=sdyr [HAAS, DIMTYPE, DELTA]: 6 cases 0.0 vs 1.1.28); mid-chain effects run in place. Order storage: two 64-bit words, 5 bits/id, seqlock (`storeOrder`/`loadPacked`); state "orderV" 3. Migration (orderV < 3): effects whose on param is set join the end in the old order (editor_snapshot MIGTEST=1). Tail counts delay/reverb only when in the chain. Editor: no fixed FX row; picker lists STEREO/DIMENSION(1/2)/DELAY/REVERB; long focus titles push delta/power down a row. Known gap: automation that switched an FX on later in an old session finds it outside the chain. Pre-install review fixes (same 1.1.29): audio thread reads the order with `tryLoadPacked` (64 tries) and keeps `audioOrder` if a write is in progress (no unbounded spin); LP fader fills from the top (`GateFader::fillTop`), so OFF shows no fill; empty chain clears the focus title; tonal line ignores FILTER when it is switched off; picker hides "0/2"; effects picked from "+" go to the chain end (modules still go after the selected one); effects show greyed on mono tracks (they don't run there). Rechecked: 6 identity renders 0.0, MIGTEST unchanged, snapshots `resdraft/v1129r`. Sessions saved in 1.1.29 open in 1.1.28 with the default order.

**1.1.28 installed 2026-12-08** (backup of 1.1.27 in `H:\Plugin Tests\installed_backup_1.1.27.vst3`): FILTER gets LP + slopes. Params lcSlope / hcSlope (choice 6/12/18/24/36/48 dB, default 24) and hiCut (1k-20k log, >= kHiCutOff 19500 = off, default off). DSP: `slopeSections()` in SmplLvlDSP.h = N biquads Q .707 (+ 1st-order for 6/18); lc/hc arrays [kMaxCh][5]; 24 = the old two-section HP, renders bit-identical to 1.1.27 (engine_test, lowcut 90 and off). Slopes checked with sines 1 oct from 1 kHz: all six HP and LP match theory to 0.2 dB (engine_test env LCSLOPE, LPF, LPSLOPE). UI: card front HP + LP faders, back HP/LP SLOPE grids, focus faders + slope grids, tile "80 Hz / 12.0k", curve includes both. Snapshot env LPTEST=1. EQ CUT/HCUT kept.

**1.1.27 installed 2026-12-08** (backup of 1.1.26 in `H:\Plugin Tests\installed_backup_1.1.26.vst3`): style popup Size row S/M/L/XL = scale 0.8/1.0/1.25/1.5 (`setUiScale`; stored in prefs "scale" like a corner drag, so global, not per session); popup now 230x190. Pro comp style: captures in `H:\Plugin Tests\Pro C2 Vocal` (threshold 6 steps + sweep, fixed attack/release), not fitted yet.

**1.1.26 installed 2026-12-08** (backup of 1.1.25 in `H:\Plugin Tests\installed_backup_1.1.25.vst3`). UI redesign phase 1, sound unchanged. Mockup: `H:\Plugin Tests\resdraft\redesign\mockup.html`.
- Two views (header toggle, focus first): Focus = spectrum + tiles (8 cols, chain then "+" then FX) + the selected module's full panel (left column: power, delta, 1|2 instance tabs, style list, TUNE key); Grid = 4-col scrolling cards with flip (front basics, back extras; flip button bottom-right).
- Advanced panel / cog removed: its controls are on card backs and in Focus; delta chain is the header link icon. LOW CUT shown as FILTER.
- UI state in apvts.state: uiView, uiSel, uiFlip (bitmask). Snapshot: `editor_snapshot` with VIEWTEST=1 writes _grid, _grid_back, _focus<id>.
- Fixes during check: add slot uid -1 clashed with dragId -1 (never laid out); restored selection marks its tile; knob values shrink to fit; card knobs 44 (SHAPE back 40).
- Not exercised: GUI clicks, flip animation, drag reorder. Old AdvancedPanel/Slot classes still in the file, unused.
- Phase 2 (needs DSP go-ahead): FILTER LP + slopes (EQ CUT/HCUT STAY — user 2026-12-08: filters have uses outside EQ), gate ATTACK/HOLD/RELEASE/RANGE, second SHAPE, FX as reorderable modules. Backups `*.bak-20261208-pre1126`.

**1.1.25 installed 2026-12-07** (backup of 1.1.24 in `H:\Plugin Tests\installed_backup_1.1.24.vst3`). Add menu: LIMIT name was missing from the picker names array (static_assert now checks it). Slot bodies scale down below 111 wide (scaleK = w/111) instead of laying out narrower, so full chains (9 slots, ~98-104 wide) keep the 111 layout; 111-116.5 unchanged, wider still scales up to 1.2. LIMIT Hybrid narrowed to 110 (left 40, knobs 17 in 19 cells, gain meters 9+17). Full slots keep a kBodyM = 4 margin each side (body scaled into w - 8); RES layout shifted to span cx-54..cx+55. Min content-to-divider gap now ~4.5 px in every chain checked. Checked with editor_snapshot ORDER=0,1,2,3,4,5,6,7,13,14 and ORDER=0,1,2,3,5,4,6,7,14 LIMTEST=1. Backups `*.bak-20261207-pre1125`.

**1.1.24 installed 2026-12-07** (backup of 1.1.23 in `H:\Plugin Tests\installed_backup_1.1.23.vst3`). Delta chain: new bool param `dltChain` ("Delta Through Chain", default off), toggle "Delta chain" OFF/ON in the Advanced panel under TUNE Formant. On: the delta module's out - in replaces the signal and runs through the later modules and FX (`p.deltaChain` in SmplLvlDSP.h). Delta All and no-delta unchanged. Checks: engine_test with DELTACHAIN=1 (De-Ess last: on = off; De-Ess before COMP+EQ: differs; no delta vs 1.1.22: -235 dB). Backups `*.bak-20261207-pre1124`.

**1.1.23 installed 2026-12-07** (backup of 1.1.22 in `H:\Plugin Tests\installed_backup_1.1.22.vst3`). New LIMIT module (id 14, not in the default chain, added from +):
- DSP `Source/SmplLimit.h` (`smpl::Limiter`): styles Vocal (peak limiter + autogain, per-speed timings `kSpeeds` fitted to `H:\Plugin Tests\Vocal Limiter`), Clip (drive + tanh-to-hard clipper at CEIL, 4x oversampled), Hybrid (limiter then clipper). Fixed 24-sample latency, counted only while LIMIT is in the chain (like TUNE).
- Params limStyle, limSpeed, limAuto, limThr, limCeil (-48..0), limDrive, limClip, limHard; onLimit, dltLimit. Order packing: count moved to the top 4 bits (15 modules).
- UI: speed pill (cycles), AUTO pill, peak meter with THR (red) / CEIL (amber) dashes, LIM / CLIP gain meters with 3 dB labels. Draft: `H:\Plugin Tests\resdraft\limit_draft.html`.
- Fit tooling `H:\Plugin Tests\fitlimit` (limsim.dll + fit.py; run with NOHP=1 DET=0). Model vs reference gain envelope 1.7-1.9 dB RMS (doing nothing: 2.5-3.6). Not modelled: the reference's low-frequency cut (about -8 dB at 50 Hz, near-zero phase, so not a plain filter).
- Checks: `limit_test` target (C++ = fit model to 0.002 dB; clipper transparent when off, latency 24), `editor_snapshot` with LIMTEST=1 and ORDER including 14, DELTATEST passes, engine without LIMIT identical to 1.1.22 (7e-15).
- Backups `*.bak-20261207-pre1123`. Nothing committed.

**1.1.22 installed 2026-12-07** (backup of 1.1.21 in `H:\Plugin Tests\installed_backup_1.1.21.vst3`). It contains:
- **CLASS A / MODEL B band rebuild:** pband2 tables in `kCa`; the engine matches the tested pband2 engine exactly. Header backup: `Source/SmplEqSat.h.bak-20261207-pre1122`.
- **Per-module delta params** `dltAll`, `dltLowCut` .. `dltRes`:
  - The delta buttons write these, so automation no longer shifts when a module is added.
  - The old "Delta" list still plays older sessions. Delta-list automation recorded before 1.1.21 lands one module late from De-Ess on, because "Res" was added to the list; re-record it on the new params.
  - Code: `SmplLvlProcessor::effectiveDelta()` / `setDelta()`. Check: `editor_snapshot` with DELTATEST=1 (all cases pass). The GUI click path was not exercised.

Notes on the band rebuild:
- The reference is a multiband encoder (dry + band compressors around 80 Hz / 3 kHz / 9 kHz, top band stacked). This was confirmed from its two-tone captures: our single gain ducked the high tones 3–6 dB too much.
- `SmplEqSat.h` has a band split (`CaSet::bnd[16]`). All zeros gives the old single-gain sound (verified to within 3e-8).
- Fit tooling in `fitclassa/psim`:
  - `fitps2.py`: new band parameters; env vars `START_<mode>`, `SIG0_<mode>`, `WIMD`, `RELMIN`, `WPG`.
  - `psim.cpp`, `pslib*.py`, `feats.py`: two-tone per-tone gains added.
  - Backups are `*.pre_bands`.
  - Prep dir: `prep2_7370ac6c0478`.
- Scoring: `fitclassa/peval/suite.py` has a new "Two-tone gains" row.
- Best fit is **pband2** (`psim/pipe_pband2.json`; runs `Mod2_20261207_080119`, `Rec2_20261207_075926`):
  - Rec: clearly better than v115 (two-tone 3.01 → 1.29, sweeps 3.29 → 1.77, transients 1.62 → 1.08); slightly worse on push vs level, ramp gain, transfer curve and H2/H3 phase.
  - Mod: mixed (two-tone 3.43 → 1.67, 11k/15k 2.90 → 1.91, IMD 4.73 → 4.96, clicks 5.68 → 6.32). The aliasing worry is resolved:
  - `suite.py` runs the engine at 2× unless `OS=4` is set; the plugin defaults to 4× (Saturation Quality "4x").
  - At 4×, Mod pband2's spur equals the reference's (+0.2 dB below it); v115 is 5 dB under it. Full 4× scores: `fitclassa/peval/suite_os4.txt`.
  - Score with `OS=4` from now on.
- Next: the user checks CLASS A / MODEL B and the delta automation in their DAW. Nothing is committed.

State: **1.1.21 installed 2026-12-07** (backup of 1.1.20 in `H:\Plugin Tests\installed_backup_1.1.20.vst3`): RES module (id 13, in the default chain between DE-ESS and COMP): two cut-only dynamic bells (ResEq in SmplLvlDSP.h; narrow band vs the ~2-oct band around it, pink-corrected), params res1Freq..res2Rel, Range defaults 0 (transparent); UI band tabs 1/2 + six mini knobs + GR meter + per-tab LEARN (3 s of input above -50 dBFS, most prominent 1/6 oct over its octave, 150 Hz-10 kHz, sets Freq + Range 3 dB); bands drawn on the main display (drag = freq, wheel = Q). Checks: `tests/res_test.cpp` (res_test target), `editor_snapshot` with RESTEST=1. Previously: **1.1.20 installed 2026-12-06** (backup of 1.1.19 in `H:\Plugin Tests\installed_backup_1.1.19.vst3`): XV level-free shape fit + its own output level table (kXVDrive/kXVLevel, auto gain off only); 1.25 → 0.77 dB RMS; plugin vs model 0.01–0.02 dB (`fit1176/check/check_xv20.py`). Previously: **1.1.19 installed 2026-12-06** (backup of 1.1.18 in `H:\Plugin Tests\installed_backup_1.1.18.vst3`): XV refit on the XVOX 101-step knob law (kXV in SmplLvlDSP.h; 1.45 → 1.25 dB RMS plugin-as-run; plugin vs model 0.01–0.02 dB, `fit1176/check/check_xv.py`). **1B / 2B probe refit: DONE 2026-12-05, no DSP change** (joint fit worsens vocals; the two reference units disagree 3–4 dB on the probe). Results in `fit1176/OPTO_REFIT_NOTES.md`. Open option (user's call): base each character on one reference unit. The plan below is kept for reference.

- **Captures done:** `H:\Plugin Tests\RF-1B probe` and `H:\Plugin Tests\Tube KC-1 probe` (jobs in `H:\Plugin Tests\fit1176\*_probe_job.json`).
  - RVOX probe stimulus (174.1 s); 18 takes each: 9 threshold steps × attack 0 (1B) / 0.5 (2B), release 0.5.
  - RF-1B: deterministic, latency 64. KC-1: NOT deterministic (renders differ up to −11.3 dBFS; −66.6 on the old vocal capture). Check KC-1 gain-curve consistency first; if unreliable, fit RF-1B probe alone or down-weight KC-1.
- **Steps:**
  1. Build probe datasets (prep.py style, CELL env per attack/release; then make_avg.py-style averaging of RF-1B + KC-1 at matched gain), alongside ds_avg/a0_r5 (1B) and ds_avg/a5_r5 (2B).
  2. Refit with `fit1176/fit_opto.py` (gpu_sim_opto, plugin-as-run: no lookahead, no hold) on old + probe data together.
  3. Held-out checks (HOLD env), score vs current constants. Baseline: 1B 0.771, 2B 0.751. Details in `fit1176/OPTO_REFIT_NOTES.md`.
  4. Report. DSP change (k1B/k2B in SmplLvlDSP.h, version 1.1.19), build and install only with the user's explicit go-ahead.
- Run smpl-capture by full path: `H:\Plugin Tests\build\smpl_capture_artefacts\Release\smpl-capture.exe`.
