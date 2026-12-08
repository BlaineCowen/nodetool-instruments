# DRUMX DSP Specification (`dsp-spec.md`)

## 1. Architecture & Threading Contract
- **Zone 1 (Pure C++20 DSP Core):** `Source/DSP/` (`DspUtils.h`, `DrumVoice.h`, `MembraneSynth.h`, `KickVoice.h`, `SnareVoice.h`, `ClapVoice.h`, `TomVoice.h`, `CymbalVoice.h`, `RoomReverb.h`, `MasterBus.h`, `DrumEngine.h`) — zero JUCE or OS UI dependencies.
- **Zone 2 (Host & Plugin Wrapper):** `Source/PluginProcessor.{h,cpp}` — caches `std::atomic<float>*` APVTS pointers in constructor, enforces `ScopedNoDenormals`, guards `numSamples <= 0 || numChannels <= 0`, supports mono downmix `0.5*(L+R)`, drains MIDI events with `samplePosition >= numSamples`, and reports exact PDC via `setLatencySamples(engine.getLatencySamples())`.
- **Real-Time Safety (Lock-Free / Allocation-Free):**
  - Zero heap allocations, zero locks (`std::mutex`/`SpinLock`/`CriticalSection`), and zero syscalls in `processBlock()`, `processSample()`, and `triggerVoice()`.
  - UI kit preset selection (`applyKitPreset`) writes exclusively through APVTS; audio thread pulls atomics each block.
  - Sequencer pattern cells are stored as lock-free packed `std::atomic<uint32_t>` entries; transport reset uses atomic `seqResetPending` flag (`release`/`acquire`); oscilloscope uses `std::array<std::atomic<float>, 1024>` with `release`/`acquire` on `scopeWriteIdx`.

## 2. Sample Rates, Latency (PDC) & Determinism
- **Supported Sample Rates:** 44.1 kHz, 48 kHz, 88.2 kHz, 96 kHz, 192 kHz, including live sample-rate changes via `prepare(sr)`.
- **Reported Latency (PDC):** Exact 1.5 ms lookahead peak limiter delay (`std::lround(0.0015 * sr)` samples, bounded to `[8, 511]`, e.g., 72 samples @ 48 kHz, 288 samples @ 192 kHz).
- **Determinism:** Deterministic `xoshiro128++` PRNG re-seeded in `reset()`; identical state and triggers produce bit-exact output after `reset()`.
- **Block-Size Invariance:** Sample-accurate internal processing and per-sample parameter smoothing yield `<= 1e-5` max error across prime block sizes (`1, 3, 7, 13, 37, 113, 257, 512` vs `4096`).

## 3. Signal Processing & Numerical Guarantees
- **Physical Voices (8):** Modal 2D circular membranes (`MembraneSynth<8/10/12>`) with physical amplitude-dependent nonlinear tension (`f = f0 * sqrt(1 + k * E)` updated at SR-invariant 12 kHz control rate), Hunt–Crossley nonlinear beater/stick contact (`HuntCrossleyExciter`, felt-to-wood/plastic compliance & hysteresis coupled against head displacement) for kick and toms, passive bidirectional batter-head ↔ air-cavity ↔ 3-mode resonant-head coupling + 2 maple shell wood modes, coupled-form complex modal resonators with per-hit complex injection phase and azimuthal strike-angle modulation, deterministic per-hit natural variation (strike position, contact stiffness/duration, tension micro-jitter, mode phases, stick/beater angle, and micro-dynamics), head-driven physical snare wires (4-mode snare-side resonant head driving 8 physical wire-strand masses via SR-invariant symplectic Euler one-sided Hertzian contact + 5 helical steel coil modes + subtle sympathetic wire buzz excited by kick and toms), two-plate coupled B20 bronze hi-hats (10 top + 8 bottom modes with passive one-sided Hertzian rim collision, viscous contact friction, unidirectional high-mode scatter, continuous `hihatPedalPressure` tightness, velocity/accent tip-vs-shank strike mapping, and physical plate-closure collision "chick" choke), 3-tier 18-mode bronze plate ride/crash with passive von Kármán nonlinear modal energy cascade (velocity-dependent 100–300 ms low→mid→high bloom and bow-vs-edge strike position replacing the legacy PM cluster), and 5-hand micro-flammed clap with independent stereo `tailHpL/R` SVFs and SR-invariant noise bandwidth scaling (`sqrt(sr/48000)`).
- **Filters:** Double-precision Cytomic ZDF-SVF (`SvfFilter`) with denormal flushing (`1e-24`).
- **Nonlinearities & DC Blocking:** First-order antiderivative anti-aliased (ADAA1) `AnalogSaturator` (`ln(cosh(x))` overflow-proof formulation) followed immediately by SR-invariant `DcBlocker` (`r = exp(-2*pi*10/sr)`).
- **Acoustic Room & Kit Integration (`RoomReverb`, `DrumEngine`):** Non-recursive sympathetic drum coupling across Kick, Snare (head-driven wires), LowTom, and HighTom (dedicated dual-head sympathetic resonators on kick/toms + resonant-head wire excitation on snare); fixed-size 2048-sample scatter-write stereo overhead microphone pair with physical 3D distance fractional-sample ITD delays (1.17–3.73 ms), inverse-distance ILD attenuation, SR-invariant 9.2 kHz one-pole air absorption LPF, and 115 Hz proximity HPF scaled smoothly by `room_mix`; plus 6-tap stereo early reflections + 8-channel Walsh-Hadamard FDN using power-of-two bitmasked buffers, Cubic Hermite fractional delay interpolation, SR-invariant one-pole wall absorption (`exp(-2*pi*fc/sr)`), and 15 ms per-sample parameter smoothing (`mix`, `size`, `damping`).
- **Master Bus (`MasterBus`):** Transient shaper -> ZDF-SVF 62 Hz low-shelf & 10 kHz high-shelf -> 85 Hz SC-HPF stereo-linked VCA compressor (dB-domain smoothing + 6 dB $C^1$ quadratic soft knee) -> ADAA1 tape saturator -> $O(1)$ monotonic-deque 1.5 ms lookahead peak limiter (dB-domain smoothing, ceiling `0.92`) -> DC blocker.
- **State Persistence:** Versioned XML (`schemaVersion = 1`) with full NaN/range clamping on all restored APVTS parameters and sequencer cells.

## 4. Verification Gates (`Tests/dsp_audit_test.cpp`)
1. Clang 23 RTSan (`-fsanitize=realtime` + `[[clang::nonblocking]]`): 0 violations.
2. ASan + UBSan (`-fsanitize=address,undefined`): 0 errors.
3. Multi-SR sweep (`44.1, 48, 88.2, 96, 192 kHz` + live SR switch): 0 NaN/Inf, valid scaled PDC, bounded peaks and DC `< 5e-3`.
4. Prime block-size invariance (`1, 3, 7, 13, 37, 113, 257, 512` vs `4096`): `maxAbsDiff <= 1e-5`.
5. Reset determinism: `maxAbsDiff <= 1e-7`.
6. Targeted regressions: limiter peak control (`<= 0.96`), tape DC offset (`< 1e-3`), smooth room size automation.
7. 5 s silence + impulse chaos: 0 NaN/Inf.
8. `B = 64` tail latency benchmark @ 48 kHz and 96 kHz.
