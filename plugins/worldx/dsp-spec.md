# WorldX DSP Specification (`dsp-spec.md`)

## 1. Architecture & Zone Boundary
- **Zone 1 (Pure C++20 DSP Core, zero JUCE/OS headers):** `src/dsp/`, `src/synth/`
  - `DspMath.h`: Strictly monotonic $C^1$ `softClip` & `fastTanh` clamped to `[-3.0, 3.0]` (`<= 1.0` for all finite inputs), overflow-proof `adaaTanhF1`, deterministic `NoiseGen` (with `reset()`), `OnePole`, exact `exp(-2π*18/fs)` `DcBlocker`, `Allpass1`, `Biquad`, double-precision modulation-safe `ZdfSvf`, power-of-two Cubic Hermite `DelayLine`, `ModalBody<N>`, SR-invariant `Envelope`.
  - **6 Physical Instrument Voices:**
    - `DudukVoice.h`: Closed-open cylindrical bore + double-reed reflection + apricot-wood modal formants + SR-invariant attack scoop & `vibDelayEnv` decay.
    - `ShakuhachiVoice.h`: Open-open bamboo bore + Bickley air-jet + double-precision `ZdfSvf` overblow resonance + SR-invariant meri/chiff/vibrato decays.
    - `ErhuVoice.h`: Two-segment stick-slip bowed string + python-skin hexagonal modal box + SR-invariant `vibDelayEnv` decay.
    - `OudVoice.h`: Double-course plucked waveguide + pear-shaped bowl modal body + SR-invariant `energyDecay` (`tau = 0.2976 s`).
    - `PluckedExoticVoice.h` (Koto / Sitar): Parabolic jawari unilateral bridge buzz with exact ADAA1 anti-aliased sine fold + cached scale-tuned 6-string sympathetic taraf bank + SR-invariant `energyDecay` (`tau = 0.347 s`).
    - `CimbalomVoice.h`: Triple-course hammered metallic waveguides + dispersion + soundboard modes + SR-invariant `energyDecay` (`tau = 0.4167 s`).
  - `WorldScales.h`: 7 world/microtonal scales + `TanpuraDrone` (4-string jawari drone with hoisted root pitch & filter cutoffs).
  - `WorldReverb.h`: `WorldSpaceProcessor` with Cubic Hermite (`DelayLine::read()`) stereo ping-pong echo (SR-invariant min delay + smoothed echo time) and 8-channel Walsh-Hadamard FDN reverb (SR-invariant modulation depth `0.08 ms`, Cubic Hermite reads, and hoisted per-space-type damping cutoffs — zero per-sample `std::exp`).
  - `WorldEngine.h`: 8-voice polyphonic/legato engine with hoisted per-voice stereo `cos`/`sin` pan gains, hoisted/smoothed master gain, idle-gated 24-band UI spectrum analyzer with SR-invariant meter/spectrum decays, and smooth `allNotesOff()` release.
- **Zone 2 (JUCE Host Adapter):** `src/PluginProcessor.{h,cpp}`
  - All 20 APVTS `std::atomic<float>*` pointers cached in constructor (`memory_order_relaxed` + `static_assert(is_always_lock_free)`).
  - `juce::ScopedNoDenormals`, `numSamples <= 0 || numChannels <= 0` guard, true mono downmix `0.5f * (L + R)`, sample-accurate MIDI dispatch with end-of-block drain (`samplePosition >= numSamples`), smooth `AllNotesOff`/`AllSoundOff -> engine.allNotesOff()`, and `schemaVersion = 1` state serialization.

## 2. Sample Rates, Latency & Determinism
- **Supported sample rates:** 44.1, 48, 88.2, 96, 192 kHz (plus live SR switches via `prepare()`).
- **Host PDC:** 0 samples (zero lookahead/oversampling latency in signal path).
- **Block-size invariance:** Sample-accurate state evolution independent of host buffer partitioning (`1, 3, 7, 13, 37, 113, 257, 512` samples, error `<= 1e-5`).
- **Reset determinism:** `reset()` clears all waveguides, RNG seeds, filters, FDN/echo phases, and smoothers for bit-identical repeatable renders.

## 3. Verification Gates (`tests/dsp_audit_test.cpp`)
1. **Clang 23 RTSan:** `[[clang::nonblocking]]` over `setParams`, `noteOn`, `noteOff`, `setModWheel`, `setPitchBend`, `setSustainPedal`, `allNotesOff`, and `processSample` across all 6 instruments (`-fsanitize=realtime`).
2. **ASan + UBSan:** Zero memory safety or undefined behavior issues (`-fsanitize=address,undefined`).
3. **Anti-Goodhart Release (`-O2`) Gates:**
   - `softClip(10.0f) <= 1.0f` and strict monotonicity / `[-1, 1]` bounds of `softClip` & `fastTanh`.
   - 48 kHz vs 192 kHz Oud, Cimbalom, and Sitar (`PluckedExoticVoice`) decay parity.
   - Multi-SR sweep (`44.1–192 kHz` + live SR switch), Prime block-size invariance (`<= 1e-5`), Reset determinism, 5 s silence + impulse chaos, and `B = 64` @ 48 kHz tail-latency benchmark.
