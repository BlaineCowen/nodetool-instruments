# HammondX B-3 DSP Specification (`dsp-spec.md`)

## 1. Architecture & Threading Contract
- **Zone 1 (Pure C++20 DSP Core):** `source/dsp/` (`HammondConstants`, `TonewheelGenerator`, `ScannerVibrato`, `TubePreamp`, `LeslieSimulator`, `SpringReverb`, `HammondEngine`) compiled as static library `hammondx_dsp` with zero JUCE dependency.
- **RT-Safe MIDI CC Handling:** `HammondXProcessor::handleMidiMessage()` inside `processBlock()` performs zero `juce::String` allocations and zero `APVTS::getParameter()->setValueNotifyingHost()` calls. CC#1 (Leslie Speed), CC#7/11 (Swell), and CC#12–20 (Upper Drawbars) update audio-thread override state directly and publish atomic pending updates flushed on the message thread via `flushPendingMidiCcToHost()`.
- **Lock-Free UI MIDI & Telemetry:** Virtual keyboard events travel over a 256-slot SPSC ring buffer (`MidiKeyboardStateListener`). Rotor angles, RPMs, and SR-invariant peak meters publish via `std::atomic<float>`.

## 2. Sample-Rate & Host Contract
- **Supported Sample Rates:** 44.1, 48, 88.2, 96, 192 kHz (and live `prepare()` re-initialization).
- **Host Edge Cases:** Guards `numChannels <= 0 || numSamples <= 0`; supports Stereo and Mono output buses (`0.5 * (L + R)` mono downmix).
- **Latency (PDC):** `4` samples reported via `setLatencySamples(engine_.getLatencySamples())` for the 2-stage polyphase halfband IIR 4× oversampling in `TubePreamp`.
- **State Persistence:** `schemaVersion = 1` stored in APVTS XML state.
- **macOS Build Target:** `CMAKE_CXX_STANDARD 20`, `CMAKE_OSX_DEPLOYMENT_TARGET = 12.0`, Universal2 (`arm64;x86_64`).

## 3. DSP Math & Signal Flow
1. **91-Tonewheel Generator (`TonewheelGenerator`):**
   - Exact 60 Hz synchronous gear ratios with band-limited wavetables, resistive busbar loading, bin crosstalk, and 9-contact staggered keybed.
   - Per-sample drawbar smoothing (`tau = 12 ms`); SR-invariant percussion attack (`1 - exp(-1 / (0.0012 * sr))`) and decay; MIDI vel-0 `noteOn` maps to `noteOff`; `allNotesOff()` smoothly releases all held contacts without step clicks.
   - Fast idle phase advance when no keys or click tails are active.
2. **Mechanical Capacitive Scanner Vibrato (`ScannerVibrato`):**
   - 6.89 Hz rotor, 4-point Cubic Hermite delay with power-of-two bitmask, LC line box resonance, deterministic `reset()`.
3. **AO-28 Tube Preamp (`TubePreamp`):**
   - Expression swell loudness contour + 4× polyphase IIR oversampled asymmetric triode & 6550 push-pull stage (hoisted `tanh(biasShift)` outside 4× inner loop) + SR-invariant DC blockers.
4. **Leslie 122/147 Rotary Speaker (`LeslieSimulator`):**
   - 800 Hz Linkwitz-Riley 4th-order crossover, dual-inertia motors, Cubic Hermite Doppler delays, smoothed `hornLevel` / `micDistance` / `stereoWidth` / `cabinetRes` / bypass crossfade.
   - Cabinet early-reflection ring buffer `kCabDelaySize = 2048` (`6.73 ms @ 192 kHz = 1292` samples, unclamped).
5. **3-Spring Reverb (`SpringReverb`):**
   - 6-stage SR-invariant time-scaled dispersive allpass chain (`0.045–0.104 ms`), 3 Householder-coupled damped springs, smoothed `mix` & `decay` with click-free ramp to zero.
6. **Master Soft-Ceiling (`HammondEngine`):**
   - Exact $C^1$-continuous threshold at `±0.92` (`0.92 + 0.08 * tanh((x - 0.92) / 0.08)`, slope `1.0` both sides), stereo-linked peak detector with overflow-proof **ADAA1 `tanh`**.
   - Portable denormal flushing (`|x| < 1e-20f -> 0`) across all feedback loops.

## 4. Verification Gates (`tests/dsp_audit_test.cpp`)
- **Clang 23 RTSan (`-fsanitize=realtime`):** Zero real-time violations across `setParams`, `handleMidiNoteOn`, `handleMidiNoteOff`, `allNotesOff`, `processSample`, `processBlock`.
- **ASan + UBSan:** Zero memory or undefined-behavior errors.
- **Multi-SR Sweep:** 44.1 / 48 / 88.2 / 96 / 192 kHz + live SR switch + 192 kHz Leslie cabinet tap unclamped check (`1292 < 2048`).
- **Prime Block-Size Invariance:** Block sizes `{1, 3, 7, 13, 37, 113, 257, 512}` vs `4096` within `<= 1e-5`.
- **Reset Determinism:** Identical output (`<= 1e-7`) after `reset()`.
- **Targeted Regressions:** `softCeilingCurve` $C^1$ slope continuity at `±0.92`; vel-0 `noteOn` -> `noteOff`; smooth `allNotesOff()` slew bound.
- **Silence + Chaos:** 5 s silence stays `<= 1e-7`; extreme chord/drive/MIDI chaos yields 0 NaN/Inf.
- **Tail Latency:** `B = 64` @ 48 kHz median / p99 / max well below `1333 µs`.
