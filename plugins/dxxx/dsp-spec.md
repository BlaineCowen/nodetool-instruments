# DXXX DSP Specification (`dsp-spec.md`)

## 1. Architecture & Threading Contract
- **Zone 1 (Pure C++20 DSP Core):** `Source/DSP/` (`DX7Tables`, `DX7Patch`, `DX7Algorithms`, `DX7Envelope`, `DX7LFO`, `DX7Voice`, `EffectsChain`, `SynthEngine`). Zero JUCE headers, zero heap allocations in audio-thread methods (`noteOn`, `noteOff`, `setPatch`, `setSustainPedal`, `setPitchBend`, `setModWheel`, `allNotesOff`, `processBlock`).
- **POD Patch Transfer:** `DXXXPatch` uses `FixedString<32>` for `name` and `category` (`static_assert(std::is_trivially_copyable_v<DXXXPatch>)`). UI-to-audio patch edits and presets traverse a lock-free SPSC queue (`kPatchQueueSize = 8`).
- **Cached APVTS Parameters:** All 16 `std::atomic<float>*` APVTS pointers are cached once in `DXXXAudioProcessor::cacheParameterPointers()`.
- **Lock-Free MIDI & Demo Sequencer:** Virtual keyboard events travel over a 256-slot SPSC ring buffer (`MidiKeyboardStateListener`). `MidiDemoPlayer` pre-builds immutable song event tables in its constructor and dispatches sample-accurate events on the audio thread via atomic song requests.
- **Lock-Free Telemetry:** `scopeBuf_`, `scopeWritePos_`, `peakL_`, `peakR_`, `activeVoices_`, `lampL_`, `lampR_` are `std::atomic`. `DX7Tables::initialize()` is thread-safe via `std::call_once` with acquire-load fast path.

## 2. Sample-Rate & Host Contract
- **Supported Sample Rates:** 44.1, 48, 88.2, 96, 192 kHz (and live `prepare()` re-initialization).
- **Host Edge Cases:** Guards `numChannels <= 0 || numSamples <= 0`; supports Stereo and Mono output buses (`0.5 * (L + R)` mono downmix using pre-allocated scratch buffers).
- **Latency (PDC):** `0` samples (reported explicitly via `setLatencySamples(0)`).
- **State Persistence:** `schemaVersion = 1`; serializes APVTS parameters plus full custom 6-operator FM patch / SysEx data (`FM_PATCH` XML node).
- **macOS Build Target:** `CMAKE_OSX_DEPLOYMENT_TARGET = 12.0`, Universal2 (`arm64;x86_64`).

## 3. DSP Math & Signal Flow
1. **24-Voice 6-Op FM Core (`DX7Voice`):**
   - 32 Yamaha DX7 algorithms, 24-bit phase accumulators, 2-sample averaged self-feedback, 4-rate/4-level operator EGs and Pitch EG, KLS, KRS, velocity sensitivity.
   - SR-invariant DAC reconstruction LPFs (`1 - exp(-2*pi*fc/sr)` at 13.5 kHz MkI / 17 kHz MkII).
   - **Click-Free Voice Stealing:** Stolen or retriggered active voices are handed off to a fixed 8-slot `stealPool_` with a 4.0 ms raised-cosine fade-out; `allNotesOff()` applies an 8.0 ms raised-cosine fade-out.
   - **Control Smoothing:** Pitch bend & mod wheel smoothed per-sample (`tau = 5 ms`), stereo spread (`tau = 10 ms`), peak meters decay with SR-invariant `tau = 80 ms`.
2. **Vintage Studio FX Rack (`EffectsChain`):**
   - Per-sample exponential smoothing (`tau = 10 ms`) on all 14 FX parameters including smooth `cabSimEnabled` wet/dry crossfade.
   - **Preamp:** Baxandall low/high shelves + overflow-proof **ADAA1 `tanh`** asymmetric triode warmth + exact SR-invariant DC blocker (`exp(-2*pi*12/sr)`).
   - **Optical Tremolo:** Exact SR-invariant LDR attack (12 ms) and release (24 ms) slew filters.
   - **BBD Chorus & 8-Line Walsh-Hadamard FDN Reverb:** Power-of-two ring buffers with unsigned bitmasking and 4-point **Cubic Hermite** fractional delay interpolation; FDN modulation depth fixed in time (`0.1474 ms * sr`); SR-invariant FDN damping (`1 - exp(-2*pi*fc/sr)`).
   - **Master Limiter:** Stereo-linked peak detector with exact $C^1$-continuous threshold (`0.78`, knee `0.21`, ceiling `0.99`) shaped by overflow-proof **ADAA1 `tanh`**.
   - Portable denormal flushing (`|x| < 1e-20f -> 0`) in all feedback loops.

## 4. Verification Gates (`Tests/dsp_audit_test.cpp`)
- **Clang 23 RTSan (`-fsanitize=realtime`):** Zero real-time violations across `noteOn`, `noteOff`, `setPatch`, `setPitchBend`, `setModWheel`, `setSustainPedal`, `allNotesOff`, `processBlock`, `MidiDemoPlayer::collectEventsForBlock`.
- **ASan + UBSan:** Zero memory or undefined-behavior errors.
- **Multi-SR Sweep:** 44.1 / 48 / 88.2 / 96 / 192 kHz + live SR switch, finite non-silent output.
- **Prime Block-Size Invariance:** Block sizes `{1, 3, 7, 13, 37, 113, 257, 512}` vs `4096` within `<= 1e-5`.
- **Reset Determinism:** Identical bit-exact output (`<= 1e-7`) after `reset()`.
- **Voice-Steal Slew & Stereo-Linked Limiter Regression:** Bounded slew across 25-voice steal; stereo ratio preserved under heavy limiting.
- **Silence + Chaos:** 5 s silence stays `<= 1e-7`, Dirac/extreme-velocity stress yields 0 NaN/Inf.
- **Tail Latency:** `B = 64` @ 48 kHz median / p99 / max well below `1333 µs`.
