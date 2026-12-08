# BassX DSP Specification (`dsp-spec.md`)

## 1. Architecture & Zone Boundary
- **Zone 1 (Pure C++20 DSP Core, zero JUCE/OS headers):** `Source/DSP/`
  - `DspUtils.h`: `fastTanh` (strictly monotonic $C^1$ Padé clamped to `[-3.0, 3.0]`), `adaaTanhF1` / `Adaa1Tanh`, `FastRng` (deterministic xorshift32), `OnePoleLP`, `StringLossFilter`, `Allpass1`, `DCBlocker` (`exp(-2πfc/fs)`), `Biquad` (double-precision TDF-II), `TptSVF` (Cytomic ZDF-SVF), `WaveguideDelay` (power-of-two bitmasked circular delay with Cubic Lagrange, Cubic Hermite, and linear reads), `ParamSmoother`.
  - `BassVoiceEngine.h`: Strict monophonic 5-string physical bass (B0–G2) with last-note-priority legato stack, smoothed pitch bend (±2 st) and Mod Wheel vibrato (5.2 Hz, ±38 cents, clean zero-return reset).
  - `PhysicalString.h`: Dual-polarization bidirectional waveguide with analytical phase-delay compensation, SR-invariant T60 loop damping, SR-invariant nut pole and 3-stage stiffness dispersion allpass cascade, fretboard collision buzz, 7 ms anti-click choke ramp, and finite-aperture magnetic pickup sensing.
  - `PickupModel.h`: Reluctance nonlinearity + double-precision ZDF-SVF coil resonances + smoothed hoisted-trig neck/bridge blend + 3-band active preamp + 10 Hz DC blocker.
  - `BodyResonator.h`: 10-mode parallel body/acoustic cavity modal bank + 18 Hz DC blocker.
  - `BassCompressor.h`: 85 Hz sidechain HPF + $C^1$ quadratic soft knee + dual-stage dB-domain optical envelope smoothing + hoisted attack/release coefficients.
  - `TubeAmpModel.h`: 4× oversampled cascaded dual-triode/6550 amplifier with matched 4× linear Butterworth latency/phase alignment for DarkGrit bi-amp clean sub (<165 Hz), SR-invariant cathode bias & iron transformer flux lag, dedicated 8 Hz post-iron DC blocker, SVT/B-15 tone stack, and exact measured host PDC reporting (`getLatencySamples()`).
  - `CabinetModel.h`: Multi-stage physical speaker cabinet filters + SR-invariant woofer excursion compression + smoothed parallel DI/Cab blend.
  - `StudioEffects.h`: `AnalogSubOctaver` (OC-2 phase-locked flip-flop divider) + `StudioMasterChain` (150 Hz complementary crossover, quadrature-oscillator Cubic Hermite BBD stereo chorus, 4-line Hadamard FDN studio room, DC blockers, stereo-linked limiter).
- **Zone 2 (JUCE Host Adapter):** `Source/PluginProcessor.{h,cpp}`
  - Cached lock-free `std::atomic<float>*` APVTS pointers (`memory_order_relaxed` + `static_assert(is_always_lock_free)`).
  - `juce::ScopedNoDenormals`, `numSamples <= 0 || numChannels <= 0` guard, true mono downmix `0.5f * (L + R)`, sample-accurate MIDI dispatch with end-of-block drain, host PDC via `setLatencySamples(tubeAmp.getLatencySamples())`, and `schemaVersion = 1` state serialization.

## 2. Sample Rates, Latency & Determinism
- **Supported sample rates:** 44.1, 48, 88.2, 96, 192 kHz (plus live SR switches via `prepare()`).
- **Host PDC:** `TubeAmpModel::getLatencySamples()` (measured impulse group delay of the 4× Butterworth anti-aliasing cascade, ~1–2 samples at 48 kHz).
- **Block-size invariance:** Sample-accurate state evolution independent of host buffer partitioning (`1, 3, 7, 13, 37, 113, 257, 512` samples, error `<= 1e-5`).
- **Reset determinism:** `reset()` clears all waveguide, filter, envelope, and smoother states for bit-identical repeatable renders.

## 3. Verification Gates (`Tests/dsp_audit_test.cpp`)
1. **Clang 23 RTSan:** `[[clang::nonblocking]]` over `noteOn`, `noteOff`, `setPitchBend`, `setModWheel`, `setSustainPedal`, `allNotesOff`, and full chain sample processing (`-fsanitize=realtime`).
2. **ASan + UBSan:** Zero memory safety or undefined behavior issues (`-fsanitize=address,undefined`).
3. **Anti-Goodhart Release (`-O2`) Gates:**
   - `fastTanh` strict monotonicity and `[-1, 1]` bounds across `[-100, 100]`, plus `Adaa1Tanh` boundedness and continuity.
   - Mod Wheel `-> 0` vibrato clean reset (offset returns to `0.0`, no frozen detune).
   - DarkGrit bi-amp `lowClean` vs `tubeOut` latency/phase alignment check (`getLatencySamples() >= 1`, zero comb notch at 165 Hz crossover).
   - Multi-SR sweep (`44.1, 48, 88.2, 96, 192 kHz` + live SR switch), Prime block-size invariance (`<= 1e-5`), Reset determinism, 5 s silence stability + impulse chaos, and `B = 64` @ 48 kHz tail-latency benchmark (median/p99/max µs).
