# IMPACTX DSP Specification (`dsp-spec.md`)

## 1. Architecture & Threading Contract
- **Zone 1 (Pure C++20 DSP Core):** `src/dsp/` (`DspUtils.h`, `TaikoEngine.h`, `MetalImpact.h`, `TrailerFxVoices.h`, `ScoringStageFx.h`) and `src/synth/` (`ImpactTypes.h`, `ImpactPresets.h`, `ImpactSequencer.h`, `ImpactEngine.h`) — zero JUCE or OS UI dependencies (`impactx_dsp` INTERFACE target).
- **Zone 2 (Host & Plugin Wrapper):** `src/PluginProcessor.{h,cpp}` — caches `std::atomic<float>*` APVTS pointers in constructor, enforces `ScopedNoDenormals`, guards `numSamples <= 0 || numChannels <= 0`, supports mono downmix `0.5*(L+R)` without allocation, reports exact PDC via `setLatencySamples(engine_.getLatencySamples())`, and handles `AllNotesOff`/`AllSoundOff` via soft voice release (`engine_.allNotesOff()`).
- **Real-Time Safety (Lock-Free / Allocation-Free):**
  - Zero heap allocations, zero locks (`SpinLock`/`std::mutex`/`CriticalSection`), and zero syscalls in `processBlock()`, `processSample()`, `handleMidiNoteOn()`, `handleMidiNoteOff()`, and `triggerPad()`.
  - UI audition triggers use a lock-free SPSC ring buffer; step-sequencer edits use atomic step cells + `patternDirty_` release/acquire flag; UI telemetry uses a wait-free 3-slot triple buffer; 24-band UI spectrum SVFs are gated off when editor is closed or signal is idle.

## 2. Sample Rates, Latency (PDC) & Determinism
- **Supported Sample Rates:** 44.1 kHz, 48 kHz, 88.2 kHz, 96 kHz, 192 kHz, including live sample-rate changes via `prepare(sr)`. `prepare()` preserves user pad/master parameters and sequencer patterns (factory preset 0 is loaded once in `ImpactEngine()` constructor).
- **Reported Latency (PDC):** Exact 2.5 ms lookahead peak limiter delay (`std::lround(0.0025 * sr)` samples, bounded to `[16, 1023]`, e.g., 120 samples @ 48 kHz, 480 samples @ 192 kHz).
- **Determinism:** Deterministic `FastRng` and voice/filter/cursor resets guarantee bit-exact output after `reset()`.
- **Block-Size Invariance:** Sample-accurate internal rendering and per-sample parameter smoothing yield `<= 1e-5` max error across prime block sizes (`1, 3, 7, 13, 37, 113, 257, 512` vs `4096`).

## 3. Signal Processing & Numerical Guarantees
- **War Drums (`TaikoVoice`):** 6-drummer ensemble flam with 6 Bessel circular membrane modes, wooden shell SVF, and ADAA1 membrane/tape saturation.
- **Metallic Percussion (`MetalImpactVoice`):** 12-mode inharmonic modal bank with SR-invariant Föppl-von Kármán energy cascade (`bowEnvCoeff_`, `bloomEnvCoeff_`, `lowEnergyCoeff_`, `thudFreqDecay_`) and ADAA1 tape saturation.
- **Trailer FX (`TrailerFxVoices.h`):**
  - `SubDropVoice`: 80 -> 26 Hz exponential sub sweep + ADAA1 odd-harmonic saturation.
  - `BraaamVoice`: 5-osc PolyBLEP saw+pulse stack with exact falling-edge phase `(phase >= 0.32) ? (phase - 0.32) : (phase + 0.68)`, sub-octave lock, dual formant SVFs, and ADAA1 pre/post saturation.
  - `RiserVoice` & `WhooshVoice`: precomputed SR-invariant exponential decay constants hoisted into `prepare()` + ADAA1 tape saturation.
- **Filters:** Double-precision Cytomic ZDF-SVF (`SvfFilter` and `LowShelfFilter`) with denormal flushing (`1e-24`).
- **Scoring Stage Reverb (`ScoringStageReverb`):** 8x8 Householder FDN + pre-delay with power-of-two bitmasked buffers, Cubic Hermite fractional interpolation, SR-invariant modulation depth (`0.0458 ms`), and per-sample delay/feedback/damping smoothing.
- **Master Slam Bus (`MasterSlamBus`):** Cytomic ZDF-SVF 50 Hz low-shelf + <82 Hz mono tightener -> transient shaper -> 85 Hz SC-HPF dB-domain 4:1 parallel slam compressor with 6 dB $C^1$ quadratic soft knee -> ADAA1 asymmetric `AdaaTransformerPunch` -> immediate SR-invariant 16 Hz `DcBlocker` -> output trim (`-36 .. +6 dB`, matching UI) -> $O(1)$ power-of-two monotonic-deque 2.5 ms lookahead peak limiter (dB-domain smoothing, `-1.0 dBFS` ceiling `0.891`) -> 8 Hz `DcBlocker` + $C^1$-smooth safety ceiling (`0.895` knee, `0.950` asymptote).
- **State Persistence:** Versioned XML (`schemaVersion = 1`) with full NaN/bounds clamping on all restored APVTS parameters, preset/pad indices, and step pattern velocities.

## 4. Verification Gates (`tests/dsp_audit_test.cpp`)
1. Clang 23 RTSan (`-fsanitize=realtime` + `[[clang::nonblocking]]`): 0 violations.
2. ASan + UBSan (`-fsanitize=address,undefined`): 0 errors.
3. Multi-SR sweep (`44.1, 48, 88.2, 96, 192 kHz` + live SR switch + param preservation): 0 NaN/Inf, scaled PDC `< 1024`, bounded peaks and DC `< 5e-3`.
4. Prime block-size invariance (`1, 3, 7, 13, 37, 113, 257, 512` vs `4096`): `maxAbsDiff <= 1e-5`.
5. Reset determinism: `maxAbsDiff <= 1e-7`.
6. Targeted regressions: `BraaamVoice` PolyBLEP falling-edge & aliasing check, `MasterSlamBus` DC `< 1e-3` after `transformerPunch`, limiter peak control `<= 0.96`, `allNotesOff()` soft release.
7. 5 s silence + impulse chaos: 0 NaN/Inf, clean silence `< 1e-6`.
8. `B = 64` tail latency benchmark @ 48 kHz and 96 kHz.
