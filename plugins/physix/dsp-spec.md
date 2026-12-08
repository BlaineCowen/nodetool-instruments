# Physix Suite — DSP Specification (`dsp-spec.md`)

**Suite:** Physix Physical Modeling Suite (`PhysixPiano`, `PhysixStrings`, `PhysixBrass`, `PhysixPercussion`, `PhysixPlucked`)  
**Standard:** C++20, Pure Zone-1 DSP headers (zero JUCE dependencies in physics cores), macOS 12.0+ Universal2 (`arm64;x86_64`).

---

## 1. Real-Time Thread Safety & Host Contract (All 5 Plugins)
- **Zero locks, allocations, or syscalls on audio thread:**
  - All APVTS `std::atomic<float>*` parameter pointers cached once in processor constructors (`static_assert(is_always_lock_free)`), loaded with `std::memory_order_relaxed`.
  - Audio-to-UI telemetry uses wait-free SPSC `physix_rt::TripleBuffer<T>` (`src/dsp/DspSafety.h`) — zero `std::mutex` or `try_lock()` in `processBlock()`.
  - `MidiFilePlayer` publishes immutable sorted `SequenceSnapshot` structs via `std::atomic<const SequenceSnapshot*>` with off-thread retention, lock-free atomic seek requests, and fixed-capacity `BlockEvents` output (zero `SpinLock`, zero `MidiBuffer::addEvent()` allocation).
  - `CommutedExciter` publishes immutable IR snapshots atomically with off-thread retention and pre-built fallback IR in `prepare()`.
- **Host edge cases:**
  - `numSamples <= 0 || numChannels <= 0` guarded before any channel pointer access.
  - Mono output downmixes `0.5f * (L + R)`.
  - Piano dual partitioned convolution (`soundboardConv_` + `sympatheticConv_`) sub-blocks arbitrarily oversized host buffers (`N > maxBlockSize`) and reports exact PDC via `setLatencySamples()`.
  - `AllNotesOff` / `AllSoundOff` smoothly releases/damps active voices (`synth_.allNotesOff()`) without hard-clicking `reset()`.
  - State XML embeds `schemaVersion="1"` in `getStateInformation()` / `setStateInformation()`.
  - All async `FileChooser::launchAsync` callbacks guard lifetime via `juce::Component::SafePointer` and use portable OS directories.

## 2. Sample-Rate Invariance & Denormal Policy
- **Supported sample rates:** `44.1, 48, 88.2, 96, 192 kHz` plus live SR switching via `prepare()`.
- **Exact exponential time constants:** All DC blockers (`dcPoleFromCutoff`), FDN feedback damping (`fdnLpFromRef48k`), envelope smoothers, and energy meters scale via `exp(-2*pi*fc/fs)` or `exp(-1/(tau*fs))`.
- **Portable denormal flushing:** `physix_rt::flushDenormal()` (`|x| < 1e-24 -> 0.0`) applied to all IIR/SVF/FDN/waveguide feedback states in addition to `juce::ScopedNoDenormals`.
- **Deterministic `reset()`:** Restores all resonator states, PRNG seeds, clocks, and learned intonation tables (`learnedIntonation_.fill(1.0)`) for bit-exact repeatability.

## 3. Per-Instrument Physics Summary
1. **PhysixPiano (`PianoSynth`):** 24-voice polyphony; 5 paradigms (Bidirectional 3-string Weinreich Waveguide with treble-safe dispersion budget, 48-mode TPT-SVF Modal, CFL-bounded `subSteps_ <= 16` FDTD stiff string, Hybrid, and wait-free Commuted IR); live `spec_` forwarding on active voices; 24-mode + 8-ch Hadamard `ModalSoundboard` + dual partitioned IR convolution.
2. **PhysixStrings (`BowedStringSynth`):** 8-voice × 4-player dual-polarization (transverse + torsional) bowed waveguides with implicit Newton-Raphson elasto-plastic rosin friction, CC64 sustain, 5 ms voice-steal de-click, and 16-mode stereo `StringBodyResonator` (SR-reconfigured on `prepare()`) + 8-ch Concert Hall FDN.
3. **PhysixBrass (`BrassSynth`):** 8-voice × 3-player `WebsterHornBore` (Lip-Reed with ms-based Cuivré steepening, Single-Reed Clarinet, Air-Jet Flute, 4-section Kelly-Lochbaum bell), smooth 20 ms solo/ensemble crossfade across `ensembleSpread` `[0.15..0.35]`, CC64 sustain, 5 ms voice-steal de-click, and 8-ch Hall FDN.
4. **PhysixPercussion (`PercussionSynth`):** 12-voice 32-mode TPT-SVF `NonlinearModalBody` (Marimba, Vibraphone, Timpani, von Karman Plate, Snare with `kBotDelaySize=256` + DC-blocked unilateral wire bed, Tubular Bell), cached `baseG` when steady, SR-invariant energy envelope, smooth 5 ms retrigger de-click, 20 ms AllNotesOff choke, and 8-ch Hall FDN.
5. **PhysixPlucked (`PluckedSynth`):** 12-voice dual-polarization Kirchhoff-Carrier `PluckedString` with SR-invariant `durNorm`, cached phase-delay/loop-gain updates, passive unilateral fretboard collision, matched low-passed sympathetic bridge coupling (`sympBusLp_ - prevBridgeLp`), 4 ms voice-steal de-click, and 14-mode `PluckedBodyResonator` + 4-ch Room FDN.

## 4. Verification Gates (`tests/dsp_audit_test.cpp` + CTest)
- **Clang RTSan (`-fsanitize=realtime`):** All 5 engines' audio-path methods wrapped in `[[clang::nonblocking]]` — 0 violations.
- **ASan + UBSan (`-fsanitize=address,undefined`):** 0 memory errors or undefined behavior.
- **Multi-SR (`44.1..192 kHz` + live SR switch):** Finite, bounded (`<= 1.01`), Piano C8 pitch within `±5%`, Strings live 48k→96k body parity (`maxDiff == 0`), Brass `reset()` bit-exact determinism (`maxDiff == 0`), Percussion 192k glide/bottom-head parity, Plucked 48k vs 192k level parity within `±2.0 dB`.
- **Prime block-size invariance (`1, 3, 7, 13, 37, 113, 257, 512` vs `4096`):** `maxAbsDiff <= 1e-5`.
- **Silence & Impulse Chaos (5 s silence + polyphonic bursts):** 0 NaN/Inf, `peak <= 1.01`.
- **Tail Latency (`B = 64` @ 48 kHz, budget `1333 µs`):** Median, p99, and max well below real-time deadline for all 5 engines.
