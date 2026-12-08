# MOOGX D — DSP Specification (`dsp-spec.md`)

## 1. Architecture & Threading Contract
- **Zone 1 (Pure C++20 DSP Core):** `src/dsp/*`, `src/synth/*` — zero JUCE dependencies, header-only, `noexcept` audio paths, zero heap allocations on the audio thread (`MoogSynth::heldNotes_` uses fixed `std::array<HeldNote, 64>` + count).
- **Zone 2 (Plugin Wrapper):** `src/PluginProcessor.{h,cpp}` — caches all 52 APVTS `std::atomic<float>*` pointers in the constructor (`memory_order_relaxed`, verified lock-free via `static_assert`). MIDI CC#1 updates `MoogSynth::setMidiModWheel()` directly on the audio thread (zero `setValueNotifyingHost` in `processBlock`). `applyFactoryPreset()` and `setStateInformation()` update APVTS atomics only (zero UI-thread `synth_.setParams()` races).
- **Host Contract:** Guards `numSamples <= 0 || numChannels <= 0`, supports Stereo and Mono (`0.5 * (L + R)` downmix), handles CC64 sustain pedal + CC120/123 + pitch wheel + CC#1, versions state XML (`schemaVersion = 1`) with clamped `presetIndex`, and configures macOS Universal2 (`arm64;x86_64`) in `CMakeLists.txt`.

## 2. Signal Flow (Per Voice & Master)
1. **3× Discrete VCOs (`MoogVco`):** `double`-precision PolyBLEP + PolyBLAMP Triangle, Sharktooth / Reverse Saw, Sawtooth, Square, Wide/Narrow Pulse, thermal drift generator (`ThermalDrift`), and analog bandwidth softening.
2. **CP3 Transistor Mixer (`MoogMixer`):** Audio-taper channel levels, post-VCA overload feedback loop (with DC blocker & LP filter), SR-invariant overload LED decay, and $C^1$-smooth monotonic asymmetric saturation curve (zero slope kink, zero DC offset at silence) followed by an exact exponential 10 Hz DC blocker.
3. **4× Oversampled ZDF 24 dB/oct Transistor Ladder (`MoogLadderFilter`):** Exact implicit trapezoidal Newton-Raphson solver with Sherman-Morrison elimination using $C^1$-smooth monotonic Padé `fastTanh` (`±3.0` clamp) + analytical derivative `fastTanhAndDeriv`, plus 4th-order Butterworth decimation filter.
4. **Envelopes & Voice (`MoogContour`, `MoogVoice`):** Dual RC exponential ADS contours, cached portamento time constant (zero per-sample `exp` when glide is unchanged/off), **log2/octave-space smoothed cutoff**, keyboard tracking, filter FM, and CC64 sustain support.
5. **Companion Studio FX & Master (`MoogFx`, `MoogSynth`):**
   - `WarmTapeDelay`: power-of-two unsigned bitmask circular buffer, 4-point Cubic Hermite interpolation, 35 ms smoothed delay time, wow/flutter modulation, and smoothed mix bypass.
   - `StudioPlateReverb`: 2-stage allpass diffuser + 4-channel Hadamard FDN with SR-invariant damping and smoothed mix bypass.
   - Master 8 Hz exact exponential DC blockers, smoothed volume, and lock-free `scopeRing_` (`release`/`acquire` on `scopeWritePos_`).

## 3. Sample-Rate Invariance & Verification Gates (`tests/dsp_audit_test.cpp`)
- Supported sample rates: **44.1, 48, 88.2, 96, 192 kHz** (including live SR switch).
- **Clang 23 RTSan (`-fsanitize=realtime` + `[[clang::nonblocking]]`):** 0 violations across Mono, Para3, Poly4, sustain, voice steal, mod wheel, pitch bend, FX.
- **ASan + UBSan:** 0 errors.
- **Prime Block-Size Invariance (`1, 3, 7, 13, 37, 113, 257, 512` vs `4096`):** `<= 1e-5`.
- **Reset Determinism:** Bit-exact (`<= 1e-6`).
- **`fastTanh` Regression:** Strictly monotonic, `|y| <= 1.0`, zero jump at `±3.0` and `±4.5`.
- **5s Silence + Dirac Chaos:** 0 NaN/Inf, 0 denormals.
- **Tail Latency (`B = 64` @ 48 kHz, 4 voices Poly4 + Delay + Reverb):** well below 1333 µs budget.
