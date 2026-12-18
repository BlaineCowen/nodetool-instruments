# nodetool-instruments (fork)

Fork of `nodetool-ai/nodetool-instruments` (AGPL-3.0): 15 JUCE plugins. Work here is on
**Physix Brass** (`plugins/physix/brass`): an articulation continuum and MIDI control on top
of the upstream physical model. See `plugins/physix/brass/ARTICULATIONS.md`.

- `origin` is the fork (BlaineCowen), `upstream` is nodetool-ai. Upstream's first commit is `7d122b6`.
- AGPL: code from here must not be copied into `~/Projects/modelled-instruments` unless that
  project becomes AGPL too. Measured numbers (slur dips, timings) may be reused; code may not.
- `dsp-spec.md` rules apply to the audio thread: no locks, allocations or syscalls; new state goes in
  `reset()`; time constants are scaled in `prepare()`; block-size and sample-rate invariant.

## Verification

- Configure (once): `cmake -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64`
- Build brass + tests: `cmake --build build --config Release --target PhysixBrass_All physix_brass_tests physix_dsp_audit_test --parallel`
- Tests (ctest finds none, because the top-level CMakeLists has no `enable_testing()`, so run the binaries):
  `./build/plugins/physix/physix_brass_tests && ./build/plugins/physix/physix_dsp_audit_test`.
  If `plugins/physix/src/dsp` (shared) is touched, also run `physix_tests`, `physix_strings_tests`,
  `physix_percussion_tests` and `physix_plucked_tests`.
- Sanitizers: configure a separate build dir with `-DPHYSIX_ENABLE_ASAN=ON -DPHYSIX_ENABLE_UBSAN=ON`
  (pass `-DFETCHCONTENT_SOURCE_DIR_JUCE=$PWD/build/_deps/juce-src` to skip a re-download).
  Apple clang has no RTSan.
- Regression (neutral articulation must equal upstream bit for bit, for every instrument but the
  retuned solo trumpet): `plugins/physix/tools/brass_regress.sh`
- Trumpet timbre against a sampled trumpet: `~/Projects/modelled-instruments/.venv/bin/python plugins/physix/tools/articulation/trumpet_timbre.py score`
  (numbers in ARTICULATIONS.md, Trumpet timbre)
- Articulation coverage matrix (about 35 s; 2 known failures, listed in ARTICULATIONS.md):
  `clang++ -std=c++20 -O2 -pthread -o /tmp/brass_coverage plugins/physix/tools/brass_coverage.cpp && /tmp/brass_coverage | tail -1`
- Lint: none.
- See it work: `.claude/skills/verify/SKILL.md`. It renders the built VST3 through DawDreamer
  with keyswitches, CCs and pitch bend, and writes a demo WAV to listen to. Python deps (numpy,
  soundfile, librosa, dawdreamer) come from `~/Projects/modelled-instruments/.venv`.

## Watch for
- If the diff branches on a float parameter being exactly at its default (`!= 0.0`), snap it within half
  a step first: a host hands a default back as about -2e-8. The tongue control once sent default notes
  down the "d" path in the plugin only; `render_brass` sets exact values and never showed it.
- If the diff touches the tongue (`TongueValve`, `tongueTo`, `articulationFor`, the noteOn line logic),
  run `tongue_d_check.py` (verify skill 4c) and listen to a soft scale: the "d" once clicked from
  jet noise through the half-closed tongue, which no other check measured.

- If the diff touches `WebsterHornBore.h`, `BrassSynth.h` or `AeroacousticExciters.h`, run
  `brass_regress.sh`. Any articulation behaviour must be exactly idle at the neutral point
  (factors of 1.0, offsets of 0, guarded branches).
- If the diff adds state to the bore or synth, add it to `reset()` and check the audit test's
  bit-exact `reset()` and block-size invariance.
- If the diff touches pitch gestures, make sure `trackIntonation` stays frozen while the pitch
  moves, or the per-note intonation table gets poisoned.
- If the diff touches `MidiFilePlayer.h` (shared by all 5 Physix plugins), build and run all six
  test binaries.
- After rebuilding, reload the plugin in the host. A running instance keeps the old code.
- If the diff touches the trumpet's lips, bell or radiation, run `trumpet_timbre.py score` and also
  `score --notes 76,77,79,80,81,83`. The default scores even notes at two velocities only; a
  steepening that darkened loud G5-B5 by 15-20 dB at h3 slipped past it once.
