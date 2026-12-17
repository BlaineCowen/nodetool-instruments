---
name: verify
description: Prove a change to Physix Brass works - build, run the unit and audit tests, check the neutral path is bit-exact with upstream, then drive the built VST3 with keyswitches, CCs and pitch bend and listen to the demo render.
---

# Verify Physix Brass

Run from the repo root. Python is the modelled-instruments venv:
`PY=~/Projects/modelled-instruments/.venv/bin/python`. Use a scratch dir for output: `OUT=$(mktemp -d)`.

1. **Build** (configure once with `cmake -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64`):
   `cmake --build build --config Release --target PhysixBrass_All physix_brass_tests physix_dsp_audit_test --parallel`
   Expect exit 0.

2. **Tests**: `./build/plugins/physix/physix_brass_tests | tail -1` should print
   `ALL PHYSIX BRASS TESTS PASSED.`, and `./build/plugins/physix/physix_dsp_audit_test | grep FAIL`
   should print nothing.

3. **Regression gate**: `plugins/physix/tools/brass_regress.sh` should print `BIT-EXACT` for every
   `regress_*.txt` script. A `DIFFERS` means the neutral articulation no longer equals the
   upstream engine.

4. **Continuum**:
   `clang++ -std=c++20 -O2 -o $OUT/render_brass plugins/physix/tools/render_brass.cpp && $PY plugins/physix/tools/articulation/brass_sweep.py $OUT/render_brass $OUT/sweep`
   Every line should start with `OK`. A `BAD` line names the axis or blend that jumped or reversed.

5. **End to end through the plugin** (the real check):
   `$PY plugins/physix/tools/articulation/brass_e2e.py $OUT/e2e` should end with
   `11/11 end-to-end checks passed`. It drives the built VST3 with keyswitches (every named
   articulation), the CC21 blend sweep, the CC22 mute and CC23 wah, CC24-26 flutter, shake and
   growl, a CC1 crescendo, and pitch bend.

6. **Listen**: open `$OUT/e2e/physix_brass_articulations_demo.wav` (with hall). It plays every
   articulation as G4-C5-E5 (2.4 s each, in keyswitch order), then the Sustain-to-Staccato
   continuum, then the mute sweep and wah, flutter, shake and growl ramps, the crescendo, and
   the bend. Compare it with the previous demo if one exists.

7. **In a host** (optional): copy `build/plugins/physix/PhysixBrass_artefacts/Release/VST3/Physix Brass.vst3`
   to `~/Library/Audio/Plug-Ins/VST3/`, then reload it in the DAW. The editor's articulation strip
   should show `Playing: A -> B @ blend`, and keyswitches C0-F#1 should be tinted on its keyboard.

Report what ran and what you heard. Keep "verified" separate from "not verified".
