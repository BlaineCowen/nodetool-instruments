# DREADX — DSP Specification (`dsp-spec.md`)

## 1. Signal Flow & Architecture
`DREADX` is a Zone-1 pure C++20 3-layer horror & psychological tension synthesizer (`src/dsp/`, `src/synth/`) wrapped by a thin JUCE 8 `AudioProcessor` (`src/PluginProcessor.*`).

1. **Voice Allocator & MIDI Front-End (`DreadEngine`)**
   - 6-voice polyphonic engine with `DRONE HOLD` latch (`physicallyHeld = !latch`), CC64 sustain pedal, vel-0 `NoteOn` -> `NoteOff`, CC1 Mod Wheel -> DREAD macro, Pitch Bend, All Notes/Sound Off, and 5 ms anti-click voice-steal micro-fade.
   - Lock-free SPSC `DreadUiMidiSpscQueue<256>` for UI keyboard notes; cached APVTS `std::atomic<float>*` raw pointers; atomic `scopeL`/`scopeR`/`scopeWriteIdx` (`release`/`acquire`), atomic `modWheel`, and atomic `currentProgramIndex`.

2. **Layer A — Physical Bowed Metal / Waterphone / Spring Tank (`BowedMetalEngine`)**
   - 10 coupled-form modal resonators (`ModalResonator`), Friedlander stick-slip nonlinear bow exciter, Föppl-von Kármán cubic plate coupling, dual Cubic Hermite spring tank loops with 8-stage allpass dispersion, SR-invariant `ChaosLFO`, and exact `exp(-2*pi*5/sr)` DC blockers.

3. **Layer B — Hurdy-Gurdy Drone & Infinite Shepard-Risset Riser (`DreadDroneEngine`)**
   - 5 PolyBLEP band-limited sawtooth oscillators (`polyBlepSaw`) driven through per-oscillator 1st-order ADAA hyperbolic tangent saturators (`AdaaTanh`), double-precision Cytomic `TptSvf` wooden body formants, sub-harmonic beating rumble, or 8-octave click-free Shepard-Risset tension riser.

4. **Layer C — Atmospheric Horror Texture (`HorrorTexture`)**
   - SR-invariant stereo pink noise, 3-band stereo `TptSvf` formants, Poisson Geiger crackle, scraped-wire modal bank, shortwave static, and constexpr-ratio microtonal spectral clusters.

5. **Master DREAD Edge & Stage 4 FX (`DreadEffects`)**
   - Per-sample smoothed `effDread` driving double-precision `presenceHpL`/`presenceHpR` (`TptSvf`) and $C^1$-monotonic `fastTanh` (clamped at `±3.0`).
   - Corrupted analog tape warper (Cubic Hermite wow/flutter, SR-invariant dropout smoother, asymmetric oxide saturation followed immediately by `tapeDcL`/`tapeDcR` DC blockers BEFORE the FDN).
   - 8x8 Householder FDN Abyssal Cavern with **Cubic Hermite** fractional-delay reads, SR-invariant ms-based modulation depth, hoisted FDN damping coefficients, 6 downward `DarkPitchShifter` units (uncapped up to 192 kHz, hoisted 2200 Hz LP), continuous ghost-shift pitch mapping, and automatic idle bypass when `fxMix == 0`.
   - Transparent clip-safe soft limiter + denormal/NaN scrubbing.

---

## 2. Real-Time & Host Contract
- **Supported Sample Rates:** `44.1, 48, 88.2, 96, 192 kHz` (and live SR switching via `prepare()`).
- **Reported Latency (PDC):** `0` samples (`setLatencySamples(0)`).
- **Channel Layouts:** Stereo or Mono output (`0.5 * (L + R)` downmix); safe `numChannels == 0 || numSamples == 0` guard before buffer pointer access.
- **Audio-Thread Guarantees:** Zero heap allocations, zero SpinLocks/mutexes, zero syscalls (`[[clang::nonblocking]]` verified under Clang 23 RTSan).
- **State Persistence:** Versioned XML (`schemaVersion = 1`).
- **macOS Portability:** `CMAKE_OSX_DEPLOYMENT_TARGET = 12.0`, Universal2 (`arm64;x86_64`).

---

## 3. Verification Gates & Commands
- **Clang 23 RTSan:** `/opt/homebrew/opt/llvm/bin/clang++ -std=c++20 -O1 -fsanitize=realtime -DDSP_AUDIT_RTSAN=1 -Isrc tests/dsp_audit_test.cpp -o /tmp/dreadx_rtsan && /tmp/dreadx_rtsan`
- **ASan + UBSan:** `clang++ -std=c++20 -O1 -g -fsanitize=address,undefined -Isrc tests/dsp_audit_test.cpp -o /tmp/dreadx_asan && /tmp/dreadx_asan`
- **Release Anti-Goodhart:** `clang++ -std=c++20 -O2 -Isrc tests/dsp_audit_test.cpp -o /tmp/dreadx_rel && /tmp/dreadx_rel`
- **Gates:**
  - Prime block-size invariance (`1, 3, 7, 13, 37, 113, 257, 512` vs `4096`): `maxDiff <= 1e-5`
  - Reset determinism: `maxDiff == 0.0`
  - Multi-SR sweep (`44.1–192 kHz`) + live SR switch: `0` NaN/Inf, peak `<= 1.0`, audible
  - PolyBLEP sawtooth alias suppression, `droneHold` clean release, CC64 sustain, `fastTanh`/`adaaTanhF1` continuity
  - 5s silence + chaos: `0` NaN/Inf, `0` denormals
  - `B = 64` @ 48 kHz tail latency: p99 well below `1333 µs` real-time budget
