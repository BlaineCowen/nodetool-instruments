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
   `regress_*.txt` script (ensemble, horn, trombone, clarinet, flute). A `DIFFERS` means the
   neutral articulation no longer equals the upstream engine. The solo trumpet was retuned on
   purpose and is not in the gate; score it instead:
   `$PY plugins/physix/tools/articulation/trumpet_timbre.py score` should end with about
   `harm_err=5.27 dB  hnr3k_err=-0.5 dB  centroid_ratio=0.93  loud-soft_err=-3.8 dB`
   (the noise figure is the human variation's wobble at vibrato 0.14; see ARTICULATIONS.md).

4. **Continuum**:
   `clang++ -std=c++20 -O2 -o $OUT/render_brass plugins/physix/tools/render_brass.cpp && $PY plugins/physix/tools/articulation/brass_sweep.py $OUT/render_brass $OUT/sweep`
   Every line should start with `OK`. A `BAD` line names the axis or blend that jumped or reversed.

   Known: `BAD axis tongue`, `BAD blend Sustain->Legato`, and sometimes `BAD blend Soft Attack->Staccatissimo`
   (see ARTICULATIONS.md, Known limits).

4b. **Coverage matrix**:
   `clang++ -std=c++20 -O2 -pthread -o $OUT/brass_coverage plugins/physix/tools/brass_coverage.cpp && $OUT/brass_coverage | tail -1`
   Takes about 35 s. Known: 2 failures in 2592: Legato clarinet E4, and one articulation on the
   trumpet G3 at velocity 0.2 / Breath Pressure 0.3, 44.1 kHz (a speaking-threshold corner; which
   articulation fails there moves with the human variation). Both in ARTICULATIONS.md.
   Any other `FAIL` line is a regression.

4c. **Light "d" tongue** (Tongue d <-> t / CC28 below 0; trumpet, trombone, horn):
   `for i in trumpet trombone horn; do $PY plugins/physix/tools/articulation/tongue_d_check.py $OUT/render_brass $OUT/tongue_d_$i $i | tail -1; done`
   should print `tongue d check (<instrument>): ALL PASSED` three times (about 25 s each). It renders a tongued crescendo scale and repeated notes at
   Tongue +1, 0, -0.5 and -1, and checks that the dips get shallower toward "d", that the lightest "d"
   is still a dip (about -7.5 dB), that it does not click (burst over 3 kHz at or under the steady
   tone; a hissing tongue leak once put it at +8 dB) and that the same-bore notes are in tune.
   Listen too: a "d" should sound like a soft re-articulation, not a break.

5. **End to end through the plugin** (the real check):
   `$PY plugins/physix/tools/articulation/brass_e2e.py $OUT/e2e` should end with
   `11/11 end-to-end checks passed`. `CC22 mute` is fragile: its centroid zero-pads a 0.3 s
   clip, so a spiky trumpet wave splashes into the edge frames. It failed (open 1900 -> cup
   1600-1780 Hz) with earlier trumpet settings while the frames inside read about 1200 Hz with
   the cup, as they should; it passes with the current ones. It drives the built VST3 with keyswitches (every named
   articulation), the CC21 blend sweep, the CC22 mute and CC23 wah, CC24-26 flutter, shake and
   growl, a CC1 crescendo, and pitch bend.

6. **Listen**: open `$OUT/e2e/physix_brass_articulations_demo.wav` (with hall). It plays every
   articulation as G4-C5-E5 (2.4 s each, in keyswitch order), then the Sustain-to-Staccato
   continuum, then the mute sweep and wah, flutter, shake and growl ramps, the crescendo, and
   the bend. Compare it with the previous demo if one exists.

7. **In a host** (optional): copy `build/plugins/physix/PhysixBrass_artefacts/Release/VST3/Physix Brass.vst3`
   to `~/Library/Audio/Plug-Ins/VST3/`, then reload it in the DAW. The editor's articulation strip
   should show `Playing: A -> B @ blend`, and keyswitches C-1..F#0 (MIDI 0-18) should be tinted on its keyboard.

Report what ran and what you heard. Keep "verified" separate from "not verified".
