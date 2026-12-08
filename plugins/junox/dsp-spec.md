# JUNO-X 60 — DSP Specification (`dsp-spec.md`)

## 1. Architecture & Threading Contract
- **Zone 1 (Pure C++20 DSP Core):** `src/dsp/*`, `src/synth/*` — zero JUCE dependencies, header-only, `noexcept` audio paths, zero heap allocations or blocking primitives on the audio thread.
- **Zone 2 (Plugin Wrapper):** `src/PluginProcessor.{h,cpp}` — caches all 43 APVTS `std::atomic<float>*` pointers in the constructor (`memory_order_relaxed`, verified lock-free via `static_assert`), guards `numSamples <= 0 || numChannels <= 0`, supports Stereo and Mono (`0.5 * (L + R)` downmix), versions state XML (`schemaVersion = 1`) with clamped `presetIndex`.
- **UI/Audio Lock-Free Telemetry:** `JunoLfo::lastOut` (`std::atomic<double>`), `JunoSynth::scopeBuffer` (`std::array<std::atomic<float>, 512>`) synchronized with `memory_order_release` / `memory_order_acquire` on `scopeWritePos`, plus relaxed atomic voice count and SR-invariant peak meters.

## 2. Signal Flow (Per Voice & Master)
1. **DCO (`JunoDco`):** `double`-precision PolyBLEP Sawtooth (with subtle RC charge curvature and SR-invariant discharge slew), comparator PWM Pulse (`4.5%–50%` duty), phase-locked Divide-by-2 Sub-Oscillator, filtered white noise, and exact exponential 12 Hz AC-coupling DC blocker (`exp(-2*pi*12/fs)`).
2. **HPF (`JunoHpf`):** 4-mode TPT 1-pole filter (Position 0: +5 dB 100 Hz bass boost + 26 Hz subsonic HPF; Position 1: 20 Hz DC block; Position 2: 225 Hz HPF; Position 3: 720 Hz HPF) with 15 ms crossfade smoothers and denormal flushing.
3. **VCF (`JunoVcf`):** 4-pole IR3109 OTA-C Zero-Delay Feedback nonlinear trapezoidal ladder running at **2× internal oversampling** with Newton-Raphson solver, $C^1$-smooth monotonic Padé `fastTanh` clamped at `±3.0`, and **4th-order polyphase halfband IIR decimation** (HIIR allpass pair, >60 dB stopband rejection).
4. **VCA & Envelopes (`JunoEnv`, `JunoGateEnv`, `JunoVoice`):** RC exponential ADSR (1.2 ms–3 s attack with 1.28× overshoot, 2 ms–12 s decay/release), click-free GATE envelope, **~3 ms exponential anti-click residual fadeout** on voice steal, and BA662 soft-knee headroom stage.
5. **Arpeggiator & Unison (`JunoArpeggiator`, `JunoSynth`):** Fixed-capacity `std::array` note tables (64 held / 384 sequence / 64 unison stack) and template callbacks — zero `std::vector` or `std::function` allocations on the audio path.
6. **Master Bus & Chorus (`JunoChorus`, `JunoSynth`):** Dual-BBD MN3009 stereo chorus (power-of-two unsigned bitmask delay buffers, 4-point Cubic Hermite interpolation, pre/post Butterworth filters, pre/de-emphasis, smooth mode crossfades), exact exponential 10 Hz master DC blocker, and $C^2$-smooth soft-knee ceiling (`0.78` threshold / `0.98` ceiling).

## 3. Sample-Rate Invariance & Parameter Smoothing
- Supported sample rates: **44.1 kHz, 48 kHz, 88.2 kHz, 96 kHz, 192 kHz** (including live SR switches via `prepare()`).
- All filter poles, DC blockers, idle decays, peak meter decays, and voice-steal fades use exact `std::exp(-1 / (tau * fs))` or bilinear `std::tan(pi * fc / fs)` formulas.
- Per-sample `OnePoleSmoother` instances (8–12 ms) smooth pitch bend, mod wheel, master volume, VCF freq/res/env/lfo/kybd, DCO PWM/sub/noise/lfo, VCA level, LFO rate/delay, master tune, and chorus noise.

## 4. Verification Gates (`tests/dsp_audit_test.cpp`)
- **Clang 23 RTSan (`-fsanitize=realtime` + `[[clang::nonblocking]]`):** 0 violations across `setParameters`, `handleNoteOn/Off`, `handleSustainPedal`, `allNotesOff`, `processSample` (poly, unison, arpeggiator, voice steal).
- **ASan + UBSan:** 0 errors.
- **Multi-SR & Live SR Switch (44.1–192 kHz):** Finite, bounded (`<= 1.0`).
- **Prime Block-Size Invariance (`1, 3, 7, 13, 37, 113, 257, 512` vs `4096`):** Max abs diff `<= 1e-5`.
- **Reset Determinism:** Bit-exact (`<= 1e-6`) before/after `reset()`.
- **`fastTanh` Regression:** Strictly monotonic, bounded `[-1, 1]`, $C^0$/$C^1$ continuous at `±3.0` and `±4.5`.
- **5s Silence + Dirac Impulse Chaos:** 0 NaN/Inf, 0 denormals, finite bounded response.
- **Tail Latency (`B = 64` @ 48 kHz, 6 active voices + chorus):** p99 and max well below 1333 µs budget.
