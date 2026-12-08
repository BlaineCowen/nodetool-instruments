# STRATA (`grainy`) — DSP Specification (`dsp-spec.md`)

## 1. Signal Flow & Architecture
`STRATA` is a cinematic polyphonic granular synthesizer (8 voices, 128 grains) with an integrated analog tape / tempo-synced ping-pong delay / 8x8 Householder FDN shimmer reverb chain (`Source/DSP/`).

1. **Sample Bank & Memory Management (`SampleBank`)**
   - 12 procedurally synthesized stereo orchestral/cinematic sources plus user sample loading.
   - Wait-free audio-thread sample access via `getSampleRaw()` (`std::atomic<const SampleData*>`), with off-thread retention of retired user samples (`retiredUserSamples`) so `processBlock()` never acquires a `SpinLock` or drops a `std::shared_ptr` refcount.

2. **Real-Time MIDI & Modulation Front-End (`StrataAudioProcessor`, `Modulation.h`)**
   - Lock-free SPSC `StrataUiMidiSpscQueue<256>` replaces `juce::MidiMessageCollector` and `MidiKeyboardState::processNextMidiBuffer()` on the audio thread (bridged via a message-thread `MidiKeyboardStateListener`).
   - Deterministic fixed-interval (`kModControlInterval = 16` samples) updates for `lfo1`, `lfo2` (`double`-phase `DriftLfo`), and 2:3 Lissajous `orbitPhase`, sliced jointly with sample-accurate MIDI timestamps so host block size has zero effect on modulation phase or audio output.
   - `CinematicEnvelope` uses SR-invariant `sustainAlpha = 1 - exp(-1/(0.0104*sr))` and denormal flushing.

3. **Granular Synthesis Engine (`GranularEngine`, `WindowFunctions.h`, `ZdfFilter.h`, `PitchQuantizer.h`)**
   - 8 voices / 128 grains with 4-point Cubic Hermite interpolation (`hermiteSample` using branch-only wrapping, zero `%` in inner loop), SR-invariant `scanSpeed` (`scanSpeed * (srcSr / sampleRate) / srcLen`), and precomputed 2000-pt LUT grain windows (`WindowFunctions.h`, aligned to all piecewise knots, max error `4.8e-5 < 1e-4` vs analytic).
   - Persistent per-voice `filterUpdateCounter` (16-sample decimation) independent of block boundaries.
   - Double-precision Cytomic `ZdfFilter` with $C^\infty$-smooth internal resonance soft-limiting (`8.0 * tanh(x / 8.0)`) and denormal flushing.

4. **Cinematic Effects Chain (`CinematicEffects`)**
   - All filter/smoother coefficients discretized from physical Hz / seconds via `1 - exp(-2*pi*fc/sr)` or `1 - exp(-1/(tau*sr))`:
     - Analog tape warmth (hoisted `tapeLpAlpha` & `1/tanh(drive)`).
     - Tempo-synced ping-pong delay (SR-invariant delay smoother, 3.4 kHz LPF, 92 Hz HPF, 0.25 ms stereo offset).
     - 8x8 Householder FDN shimmer reverb (4 stereo allpass diffusers, SR-invariant FDN damping & 27 Hz HPF, hoisted equal-power dry/wet `cos`/`sin`, dual-Hann `OctaveShimmerShifter` with 55 ms window uncapped up to 192 kHz + SR-invariant 350 Hz–3.65 kHz bandpass + 76 Hz shimmer DC blocker).
   - Pervasive denormal and NaN/Inf scrubbing across all delay lines and filter states.

---

## 2. Real-Time & Host Contract
- **Supported Sample Rates:** `44.1, 48, 88.2, 96, 192 kHz` (and live SR switches via `prepareToPlay()`).
- **Reported Latency (PDC):** `0` samples (`setLatencySamples(0)`).
- **Audio-Thread Guarantees:** Zero heap allocations, zero mutexes/SpinLocks, zero `shared_ptr` destruction on audio thread (`[[clang::nonblocking]]` verified on pure-C++ DSP primitives under Clang 23 RTSan).
- **State Persistence:** Versioned XML (`schemaVersion = 1`).
- **macOS Portability:** `CMAKE_OSX_DEPLOYMENT_TARGET = 12.0`, Universal2 (`arm64;x86_64`).

---

## 3. Verification Gates & Commands
- **Pure-C++ Primitives (`ZdfFilter`, `WindowFunctions`, `Modulation`, `PitchQuantizer`):**
  - Clang 23 RTSan: `/opt/homebrew/opt/llvm/bin/clang++ -std=c++20 -O1 -fsanitize=realtime -DDSP_AUDIT_RTSAN=1 -ISource Tests/dsp_audit_test.cpp -o /tmp/grainy_rtsan && /tmp/grainy_rtsan`
  - ASan + UBSan: `clang++ -std=c++20 -O1 -g -fsanitize=address,undefined -ISource Tests/dsp_audit_test.cpp -o /tmp/grainy_asan && /tmp/grainy_asan`
  - Release `-O2`: `clang++ -std=c++20 -O2 -ISource Tests/dsp_audit_test.cpp -o /tmp/grainy_rel && /tmp/grainy_rel`
- **Full Engine (`GranularEngine` + `CinematicEffects` + `StrataAudioProcessor`):**
  - CMake Release target `StrataDspAudit` + ASan/UBSan full-engine test binary
- **Gates:**
  - Prime block-size invariance (`1, 3, 7, 13, 37, 113, 257, 512` vs `4096`): `maxDiff <= 1e-5`
  - Reset determinism: `maxDiff == 0.0`
  - Multi-SR sweep (`44.1–192 kHz`) + live SR switch: `0` NaN/Inf, finite & audible
  - `ZdfFilter` $C^\infty$ continuity across state > 8.0 + `WindowFunctions` LUT accuracy vs analytic `< 1e-4`
  - 5s silence + impulse/freeze/shimmer chaos: `0` NaN/Inf, `0` denormals
  - `B = 64` @ 48 kHz tail latency: p99 well below `1333 µs` real-time budget
