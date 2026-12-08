# GuitarX DSP Specification (`dsp-spec.md`)

## 1. Architecture & Zone Boundary
- **Zone 1 (Pure C++20 DSP Core, zero JUCE/OS headers):** `src/dsp/`, `src/synth/`
  - `DspUtils.h`: `fastTanh` (strictly monotonic $C^1$ Padé clamped to `[-3.0, 3.0]`), `adaaTanhF1`, deterministic `FastRng` (with `reset()`), `OnePole`, `DcBlocker` (exact `exp(-2πfc/fs)` cutoff API), `FirstOrderAllpass`, `Biquad` (double-precision TDF-II), `FracDelayLine` (power-of-two bitmasked circular delay with Linear, Cubic Hermite, and 3rd-order Lagrange interpolation), `ParamSmoother`, lock-free `GuitarTelemetry`.
  - `GuitarString.h`: Dual-polarization waveguide with analytical phase-delay compensation, hoisted/cached loop filter + dispersion + pickup fret geometry math, SR-invariant DC blocker (`0.3 Hz`), SR-invariant glide/envelope/dispersion coefficients, and smooth 3 ms raised-cosine re-pluck damping fade (zero single-sample click).
  - `PickupModel.h`: 5-way pickup matrix, humbucker dual-coil spatial comb, reluctance saturation, RLC resonant pickup + tone pot filters, archtop/hollowbody modal resonators, and SR-invariant 7.5 Hz DC blocker.
  - `AmpAndCab.h`: Properly phase-aligned 4× cascaded polyphase IIR `Halfband2x` oversampler (`H_HB(z) = 0.5*(A(z^2) + z^-1*B(z^2))`), DC-operating-point-balanced 12AX7/6L6/EL34/EL84 tube stages, SR-invariant 12 Hz interstage/power DC blockers, interactive passive 3-band tone stack, parametric cabinet models, and exact measured PDC reporting (`getLatencySamples()`).
  - `GuitarPedals.h`: Smoothed optical tremolo, Cubic Hermite quadrature BBD stereo chorus, Cubic Hermite stereo ping-pong tape delay with SR-invariant delay-time smoother, and 3-spring surf tank / 8-line Hadamard FDN + Cubic Hermite dual-window shimmer hall with click-free mix/bypass smoothers.
  - `GuitarEngine.h`: 6-string fretboard voice allocator with fixed-capacity zero-allocation `pendingNotes` strum buffer (`std::array<PendingNote, 64>`), sympathetic bridge coupling, speaker-to-string acoustic feedback, smoothed master gain, SR-invariant master DC blockers (`4.5 Hz`), and SR/block-invariant peak meter decay.
- **Zone 2 (JUCE Host Adapter):** `src/PluginProcessor.{h,cpp}`
  - Cached lock-free `std::atomic<float>*` APVTS pointers (`memory_order_relaxed` + `static_assert(is_always_lock_free)`).
  - `juce::ScopedNoDenormals`, `numSamples <= 0 || numChannels <= 0` guard, mono (`0.5*(L+R)`) and stereo bus support, lock-free APVTS preset application, host PDC via `setLatencySamples(engine.getLatencySamples())`, and `schemaVersion = 1` state serialization.

## 2. Sample Rates, Latency & Determinism
- **Supported sample rates:** 44.1, 48, 88.2, 96, 192 kHz (plus live SR switches via `prepare()`).
- **Host PDC:** `AmpAndCab::getLatencySamples()` (measured 4× `Halfband2x` cascade impulse latency, ~2 samples at 48 kHz).
- **Block-size invariance:** Sample-accurate state evolution independent of host buffer size (`1, 3, 7, 13, 37, 113, 257, 512` samples, error `<= 1e-5`).
- **Reset determinism:** `reset()` clears all waveguides, RNG seeds, filters, pedal lines, and smoothers for bit-identical repeatable renders.

## 3. Verification Gates (`tests/dsp_audit_test.cpp`)
1. **Clang 23 RTSan:** `[[clang::nonblocking]]` over `noteOn` (including multi-note chord strums), `noteOff`, `setParameters`, `setPitchBend`, `setModWheel`, `setSustainPedal`, `allNotesOff`, and `processBlock` (`-fsanitize=realtime`).
2. **ASan + UBSan:** Zero memory safety or undefined behavior issues (`-fsanitize=address,undefined`).
3. **Anti-Goodhart Release (`-O2`) Gates:**
   - `Halfband2x` `fs/4` (12 kHz @ 48 kHz) passband gain within `±0.5 dB` (proves `-24.5 dB` notch is eliminated).
   - 15 kHz sine @ 48 kHz through 4× `Halfband2x` `upsample -> tanh(4*x) -> downsample` alias spurs `<= -60 dBFS`.
   - `fastTanh` strict monotonicity/bounds, host PDC `>= 1`, Multi-SR (`44.1–192 kHz` + live SR switch), Prime block-size invariance (`<= 1e-5`), Reset determinism, 5 s silence + impulse chaos, and `B = 64` @ 48 kHz tail-latency benchmark.
