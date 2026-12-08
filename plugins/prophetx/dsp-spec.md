# PROPHET-X 5 — DSP Specification (`dsp-spec.md`)

## 1. Architecture & Threading Contract
- **Zone 1 (Pure C++20 DSP Core):** `src/dsp/*`, `src/synth/*` — zero JUCE dependencies, header-only, `noexcept` audio paths, zero heap allocations on the audio thread (`ProphetSynth::unisonNoteStack` uses fixed `std::array<int, 64>` + count).
- **Zone 2 (Plugin Wrapper):** `src/PluginProcessor.{h,cpp}` — caches all 60 APVTS `std::atomic<float>*` pointers in the constructor (`memory_order_relaxed`, verified lock-free via `static_assert`).
- **UI/Audio Lock-Free Synchronization:**
  - Stereo oscilloscope ring buffers `scopeL`/`scopeR` use `std::array<std::atomic<float>, 512>` with `memory_order_release` / `memory_order_acquire` on `scopeWritePos`.
  - UI wheel dirty flags (`pitchBendDirty`, `modWheelDirty`) use `release` / `acquire` ordering.
  - `ProphetSynth::activeVoiceLimitAtomic` (`std::atomic<int>`) eliminates the `params.voiceMode` UI/audio race.
- **Host Contract:** Guards `numSamples <= 0 || numChannels <= 0`, supports Stereo and Mono (`0.5 * (L + R)` downmix), handles CC1/CC64/CC120/CC123/PitchWheel, versions state XML (`schemaVersion = 1`) with clamped `presetIndex`, and configures macOS Universal2 (`arm64;x86_64`) in `CMakeLists.txt`.

## 2. Signal Flow (Per Voice & Master)
1. **Dual VCOs (`ProphetVcoPair`):** `double`-precision PolyBLEP + subsample Hard Sync + PolyBLAMP Triangle with per-voice Vintage calibration tolerances and Poly-Mod / Wheel-Mod routing.
2. **Global LFO & Noise (`ProphetLfo`):** Saw/Tri/Sqr LFO and SR-invariant HF-smoothed white noise (`1 - exp(-2*pi*min(12000, 0.42*sr)/sr)`).
3. **4× Oversampled Dual-Revision VCF (`ProphetFilter`):** REV 2 (SSM2040) & REV 3 (CEM3320) ZDF 4-pole OTA ladder using $C^1$-smooth monotonic Padé `fastTanh`/`fastTanhD` clamped at `±3.0`, followed by an **SR-invariant 4th-order Butterworth decimation lowpass** (`fc = 0.43 * sr` at `4x` rate) with denormal flushing.
4. **DC Blocker, VCA & Voice Allocation (`ProphetVoice`, `ProphetSynth`):**
   - Exact exponential 12 Hz `DcBlocker` placed **immediately after the asymmetric Rev2/Rev3 filter** (before VCA) so filter DC bias never modulates the VCA envelope.
   - ~3 ms exponential anti-click residual fadeout on voice steal; smooth release (no hard `reset()` click) on 10→5 voice mode switches.
   - Per-sample `OnePoleSmoother`s on cutoff, resonance, master volume, mod wheel, pitch bend, mixer levels, filter env amt, pulse widths, and unison detune.
5. **Companion Vintage Studio FX (`ProphetFx`):**
   - **BBD Chorus & Tape Delay:** Power-of-two unsigned bitmask circular buffers, 4-point Cubic Hermite fractional interpolation, SR-invariant lowpass filters (`1 - exp(-2*pi*fc/sr)`), smoothed delay time, and **15 ms smoothed mix/bypass crossfades**.
   - **Plate Reverb:** 2-stage allpass diffusion + 4-channel Hadamard FDN with SR-invariant HF damping (`1 - exp(-2*pi*min(3600, 0.40*sr)/sr)`) and smoothed mix/bypass crossfade.

## 3. Sample-Rate Invariance & Verification Gates (`tests/dsp_audit_test.cpp`)
- Supported sample rates: **44.1, 48, 88.2, 96, 192 kHz** (including live SR switch).
- **Clang 23 RTSan (`-fsanitize=realtime` + `[[clang::nonblocking]]`):** 0 violations across 5-voice, 10-voice, 10→5 switch, unison stack, sustain, voice steal, and full FX.
- **ASan + UBSan:** 0 errors.
- **Prime Block-Size Invariance (`1, 3, 7, 13, 37, 113, 257, 512` vs `4096`):** `<= 1e-5`.
- **Reset Determinism:** Bit-exact (`<= 1e-6`).
- **`fastTanh`/`fastTanhD` Regression:** Strictly monotonic, `|y| <= 1.0`, zero jump at `±3.0` and `±4.5`.
- **5s Silence + Dirac Chaos:** 0 NaN/Inf, 0 denormals.
- **Tail Latency (`B = 64` @ 48 kHz, 10 voices + Chorus + Delay + Reverb):** well below 1333 µs budget.
