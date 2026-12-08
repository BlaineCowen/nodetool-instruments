# CHOIRX — DSP Specification (`dsp-spec.md`)

## 1. Signal Flow & Architecture
`CHOIRX` is a Zone-1 pure C++20 choral formant synthesizer (`src/dsp/`, `src/synth/`) wrapped by a thin JUCE 8 `AudioProcessor` (`src/PluginProcessor.*`).

1. **MIDI & Expression Front-End (`ChoirSynth`)**
   - 12-voice polyphonic voice allocator (or expressive legato/portamento mono mode), each voice hosting up to 8 uncorrelated `VirtualSinger` instances.
   - Sample-accurate MIDI dispatch (`NoteOn`, vel-0 `NoteOn` -> `NoteOff`, `NoteOff`, `CC1` Dynamics, `CC11` Expression, `CC64` Sustain, `CC120/123` All Notes/Sound Off, Pitch Wheel), plus end-of-block MIDI drain.
   - Fixed-capacity `std::array<int, 128>` note stacks (`heldNotes`, `sustainedNotes`) — zero heap allocation on note/pedal events.
   - Lock-free SPSC `UiMidiSpscQueue<256>` for UI keyboard events; cached APVTS `std::atomic<float>*` pointers; atomic `scopeL`/`scopeR` + `scopeWriteIdx` (`release`/`acquire`).

2. **Glottal Excitation (`GlottalSource`)**
   - Rosenberg-C / LF-inspired glottal flow derivative with $C^0$-continuous return phase at `p == oq`, controllable Open Quotient (`softness`), closing skew (`effort`), and soft closure saturation.
   - SR-invariant 3-pole Kellet-matched pink noise (`VocalNoise`), SR-invariant jitter/shimmer smoothing, exact `exp(-2*pi*26/sr)` DC blocker, SR-invariant aspiration bandpass (450 Hz–5.7 kHz), and equal-power voiced/whisper crossfade.

3. **Vocal Tract (`FormantBank`)**
   - 5 parallel double-precision Cytomic ZDF-SVF bandpass resonators (`SvfBandpass`) with alternating polarity (`+ - + - +`), Sundberg 6-vowel 2D plane (`OO/MM/EE/OH/AH/EH`), Auto-SATB register tract scaling, soprano F1 jaw tracking, nasal antiformant notch, and chest warmth shelf.

4. **Scoring Stage & Cathedral Reverb (`CathedralReverb`)**
   - 6-tap stereo early reflections + modulated 8x8 Householder FDN with power-of-two unsigned bitmask delay buffers, Cubic Hermite fractional-delay interpolation, SR-invariant ms-based modulation depth (`0.085 ms` Chamber / `0.20 ms` Stage/Cathedral/Abyss), exact exponential HF damping & 75 Hz LF HPF, and dual-window Cubic Hermite `OctaveShimmer`.

5. **Output Stage**
   - Per-sample smoothed `masterVol`, transparent soft-knee limiter (linear up to `0.72`, continuous `tanh` knee approaching `0.97`), denormal & NaN/Inf scrubbing.

---

## 2. Real-Time & Host Contract
- **Supported Sample Rates:** `44.1, 48, 88.2, 96, 192 kHz` (and arbitrary `>= 8 kHz`), including live sample-rate changes via `prepare()`.
- **Reported Latency (PDC):** `0` samples (`setLatencySamples(0)`).
- **Channel Layouts:** Stereo output or Mono output (proper `0.5 * (L + R)` downmix); safe `numChannels == 0 || numSamples == 0` guard.
- **Audio-Thread Guarantees:** Zero heap allocations, zero mutexes/locks, zero syscalls/I/O (`[[clang::nonblocking]]` verified under Clang 23 RTSan).
- **Parameter Smoothing:** Per-sample SR-invariant exponential smoothing on `dynamics` (`~28 ms`), `vowelX`, `vowelY`, `tractShift`, `reverbSize`, `reverbMix`, `masterVol` (`15 ms`), and `pitchBend` (`8 ms`).
- **Voice Stealing & Quick Release:** `forceReleaseQuick()` decays at `-60 dB / 5 ms`; voice stealing crossfades prior output tail over `5 ms` while launching the new voice from `0.0`.
- **State Persistence:** Versioned XML (`schemaVersion = 1`).
- **macOS Portability:** `CMAKE_OSX_DEPLOYMENT_TARGET = 12.0`, Universal2 (`arm64;x86_64`).

---

## 3. Verification Gates & Commands
- **Clang 23 RTSan:** `/opt/homebrew/opt/llvm/bin/clang++ -std=c++20 -O1 -fsanitize=realtime -DDSP_AUDIT_RTSAN=1 -Isrc tests/dsp_audit_test.cpp -o /tmp/choirx_rtsan && /tmp/choirx_rtsan`
- **ASan + UBSan:** `clang++ -std=c++20 -O1 -g -fsanitize=address,undefined -Isrc tests/dsp_audit_test.cpp -o /tmp/choirx_asan && /tmp/choirx_asan`
- **Release Anti-Goodhart:** `clang++ -std=c++20 -O2 -Isrc tests/dsp_audit_test.cpp -o /tmp/choirx_rel && /tmp/choirx_rel`
- **Gates:**
  - Prime block-size invariance (`1, 3, 7, 13, 37, 113, 257, 512` vs `4096`): `maxDiff <= 1e-5`
  - Reset determinism: `maxDiff == 0.0`
  - Multi-SR sweep (`44.1–192 kHz`) + live SR switch: `0` NaN/Inf, peak `<= 1.0`, audible output
  - 5s silence + impulse chaos: `0` NaN/Inf, denormal-free
  - `B = 64` @ 48 kHz tail latency: p99 well below `1333 µs` real-time budget
