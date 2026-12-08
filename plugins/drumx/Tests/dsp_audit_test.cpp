#include "DSP/DrumEngine.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <vector>

#if defined(DSP_AUDIT_RTSAN)
#define RTSAN_NONBLOCKING [[clang::nonblocking]]
#else
#define RTSAN_NONBLOCKING
#endif

static int gFailures = 0;

static void check(bool cond, const char* name) {
    if (!cond) {
        std::cerr << "[FAIL] " << name << "\n";
        ++gFailures;
    } else {
        std::cout << "[PASS] " << name << "\n";
    }
}

static void rtExerciseBlock(drumx::DrumEngine& engine,
                            float* outL,
                            float* outR,
                            int numSamples,
                            bool triggerAll,
                            int stepToggle) noexcept RTSAN_NONBLOCKING {
    if (triggerAll) {
        for (int v = 0; v < drumx::NumVoices; ++v) {
            engine.triggerVoice(v, 0.85f);
        }
        engine.triggerVoiceWithFlam(drumx::Snare, 0.92f, true);
    }
    if (stepToggle >= 0) {
        drumx::StepCell c{ true, 0.9f, (stepToggle & 1) != 0 };
        engine.setStepCell(drumx::Kick, stepToggle & 15, c);
    }
    engine.processBlock(outL, outR, numSamples);
}

static void testRtsanAndSanitizerPath() {
    drumx::DrumEngine engine;
    engine.prepare(48000.0f);
    engine.loadKitPreset(1);
    engine.loadPatternPreset(3);
    engine.setSequencerPlaying(true);

    std::vector<float> bufL(256, 0.0f);
    std::vector<float> bufR(256, 0.0f);

    bool finite = true;
    for (int b = 0; b < 40; ++b) {
        engine.roomParams.size = 0.25f + 0.5f * (static_cast<float>(b) / 40.0f);
        engine.masterParams.tapeDrive = 0.6f;
        engine.masterParams.glueComp = 0.5f;
        rtExerciseBlock(engine, bufL.data(), bufR.data(), 256, (b % 8 == 0), b);
        for (int i = 0; i < 256; ++i) {
            if (!std::isfinite(bufL[static_cast<size_t>(i)]) || !std::isfinite(bufR[static_cast<size_t>(i)])) {
                finite = false;
            }
        }
    }
    check(finite, "RT-safe path execution (all 8 voices, flams, sequencer, room, master)");
}

static void testMultiSampleRateAndLiveSwitch() {
    const float rates[] = { 44100.0f, 48000.0f, 88200.0f, 96000.0f, 192000.0f };
    drumx::DrumEngine engine;
    bool allFinite = true;
    bool latencyOk = true;
    bool peakOk = true;
    bool dcOk = true;

    for (float sr : rates) {
        engine.prepare(sr);
        engine.loadKitPreset(0);
        engine.setSequencerPlaying(false);

        const int expectedLat = static_cast<int>(std::lround(0.0015f * sr));
        const int actualLat = engine.getLatencySamples();
        if (actualLat != expectedLat || actualLat < 8 || actualLat >= 512) {
            std::cerr << "  SR " << sr << " latency mismatch: got " << actualLat << " expected " << expectedLat << "\n";
            latencyOk = false;
        }

        const int n = static_cast<int>(sr * 0.5f);
        double sumL = 0.0, sumR = 0.0;
        float peak = 0.0f;

        for (int v = 0; v < drumx::NumVoices; ++v) {
            engine.triggerVoice(v, 0.9f);
        }
        for (int i = 0; i < n; ++i) {
            float l = 0.0f, r = 0.0f;
            engine.processSample(l, r);
            if (!std::isfinite(l) || !std::isfinite(r)) allFinite = false;
            peak = std::max(peak, std::max(std::fabs(l), std::fabs(r)));
            sumL += l;
            sumR += r;
        }
        const double dc = std::max(std::abs(sumL / n), std::abs(sumR / n));
        if (peak < 0.10f || peak > 1.05f) {
            std::cerr << "  SR " << sr << " peak out of range: " << peak << "\n";
            peakOk = false;
        }
        if (dc > 5.0e-3) {
            std::cerr << "  SR " << sr << " DC too high: " << dc << "\n";
            dcOk = false;
        }
        std::cout << "  [SR " << static_cast<int>(sr) << "] lat=" << actualLat
                  << " peak=" << std::fixed << std::setprecision(4) << peak
                  << " dc=" << std::scientific << std::setprecision(2) << dc << std::fixed << "\n";
    }

    // Live SR switch 48k -> 192k -> 44.1k without recreating engine
    const float switchSeq[] = { 48000.0f, 192000.0f, 44100.0f };
    for (float sr : switchSeq) {
        engine.prepare(sr);
        engine.triggerVoice(drumx::Kick, 1.0f);
        engine.triggerVoice(drumx::Snare, 0.95f);
        engine.triggerVoice(drumx::Cymbal, 0.85f);
        for (int i = 0; i < 4096; ++i) {
            float l = 0.0f, r = 0.0f;
            engine.processSample(l, r);
            if (!std::isfinite(l) || !std::isfinite(r)) allFinite = false;
        }
    }

    check(allFinite, "Multi-SR + live SR switch: 0 NaN/Inf");
    check(latencyOk, "Multi-SR: lookahead PDC scales cleanly to 192 kHz (<512)");
    check(peakOk, "Multi-SR: output peak bounded across 44.1..192 kHz");
    check(dcOk, "Multi-SR: DC offset < 5e-3 across 44.1..192 kHz");
}

static void renderWithBlockSize(int blockSize, std::vector<float>& outL, std::vector<float>& outR) {
    constexpr int kTotal = 8192;
    outL.assign(kTotal, 0.0f);
    outR.assign(kTotal, 0.0f);

    drumx::DrumEngine engine;
    engine.prepare(48000.0f);
    engine.loadKitPreset(1);
    engine.setSequencerPlaying(false);

    int pos = 0;
    while (pos < kTotal) {
        const int n = std::min(blockSize, kTotal - pos);
        for (int i = 0; i < n; ++i) {
            const int g = pos + i;
            if (g == 0)   engine.triggerVoice(drumx::Kick, 0.96f);
            if (g == 317) engine.triggerVoice(drumx::Snare, 0.92f);
            if (g == 733) engine.triggerVoice(drumx::Clap, 0.88f);
            if (g == 1103) engine.triggerVoice(drumx::OpenHat, 0.90f);
            if (g == 2029) engine.triggerVoice(drumx::ClosedHat, 0.85f);
            if (g == 3001) engine.triggerVoice(drumx::LowTom, 0.90f);
            if (g == 4099) engine.triggerVoice(drumx::HighTom, 0.86f);
            if (g == 5101) engine.triggerVoice(drumx::Cymbal, 0.84f);

            // Sample-accurate parameter automation independent of block size
            const float t = static_cast<float>(g) / static_cast<float>(kTotal);
            engine.roomParams.size = 0.25f + 0.55f * t;
            engine.roomParams.mix = 0.20f + 0.30f * t;
            engine.roomParams.damping = 0.30f + 0.40f * t;
            engine.masterParams.tapeDrive = 0.15f + 0.45f * t;
            engine.masterParams.glueComp = 0.25f + 0.35f * t;
            engine.masterParams.outputGain = 0.85f + 0.10f * t;

            engine.processSample(outL[static_cast<size_t>(g)], outR[static_cast<size_t>(g)]);
        }
        pos += n;
    }
}

static void testPrimeBlockSizeInvariance() {
    std::vector<float> refL, refR;
    renderWithBlockSize(4096, refL, refR);

    const int primes[] = { 1, 3, 7, 13, 37, 113, 257, 512 };
    float worstDiff = 0.0f;
    for (int bs : primes) {
        std::vector<float> curL, curR;
        renderWithBlockSize(bs, curL, curR);
        float maxDiff = 0.0f;
        for (size_t i = 0; i < refL.size(); ++i) {
            maxDiff = std::max(maxDiff, std::fabs(refL[i] - curL[i]));
            maxDiff = std::max(maxDiff, std::fabs(refR[i] - curR[i]));
        }
        worstDiff = std::max(worstDiff, maxDiff);
    }
    std::cout << "  [BlockInvariance] maxAbsDiff across {1,3,7,13,37,113,257,512} vs 4096 = "
              << std::scientific << worstDiff << std::fixed << "\n";
    check(worstDiff <= 1.0e-5f, "Prime block-size invariance <= 1e-5");
}

static void testResetDeterminism() {
    drumx::DrumEngine engine;
    engine.prepare(48000.0f);
    engine.loadKitPreset(4);
    engine.loadPatternPreset(0);

    auto runOnce = [&](std::vector<float>& L, std::vector<float>& R) {
        constexpr int kN = 12000;
        L.resize(kN);
        R.resize(kN);
        engine.reset();
        engine.setSequencerPlaying(true);
        for (int i = 0; i < kN; ++i) {
            if (i == 500) engine.triggerVoice(drumx::Snare, 0.95f);
            if (i == 2500) engine.triggerVoice(drumx::Cymbal, 0.85f);
            engine.processSample(L[static_cast<size_t>(i)], R[static_cast<size_t>(i)]);
        }
        engine.setSequencerPlaying(false);
    };

    std::vector<float> aL, aR, bL, bR;
    runOnce(aL, aR);
    runOnce(bL, bR);

    float maxDiff = 0.0f;
    for (size_t i = 0; i < aL.size(); ++i) {
        maxDiff = std::max(maxDiff, std::fabs(aL[i] - bL[i]));
        maxDiff = std::max(maxDiff, std::fabs(aR[i] - bR[i]));
    }
    std::cout << "  [ResetDeterminism] maxAbsDiff = " << std::scientific << maxDiff << std::fixed << "\n";
    check(maxDiff <= 1.0e-7f, "Reset determinism (bit-exact)");
}

static void testTargetedRegressions() {
    // 1. MasterBus transient peak limiting + tape DC offset
    {
        drumx::MasterBus bus;
        bus.prepare(48000.0f);
        drumx::MasterBus::Params p;
        p.punch = 0.5f;
        p.glueComp = 0.6f;
        p.compMix = 0.8f;
        p.tapeDrive = 1.0f;
        p.subWeight = 0.5f;
        p.outputGain = 1.25f;

        constexpr int kN = 48000;
        float maxPeak = 0.0f;
        double sumL = 0.0, sumR = 0.0;
        for (int i = 0; i < kN; ++i) {
            float s = 0.0f;
            // Periodic hot 4.0x transient bursts + 180 Hz tone
            if ((i % 4800) < 240) {
                s = 3.5f * std::sin(drumx::kTwoPi * 180.0f * static_cast<float>(i) / 48000.0f);
            } else {
                s = 0.6f * std::sin(drumx::kTwoPi * 180.0f * static_cast<float>(i) / 48000.0f);
            }
            float l = s, r = s * 0.9f;
            bus.processSample(l, r, p);
            maxPeak = std::max(maxPeak, std::max(std::fabs(l), std::fabs(r)));
            if (i >= 4800) { // after initial DC blocker settle
                sumL += l;
                sumR += r;
            }
        }
        const double dc = std::max(std::abs(sumL / (kN - 4800)), std::abs(sumR / (kN - 4800)));
        std::cout << "  [MasterBus] transientPeak=" << std::fixed << std::setprecision(4) << maxPeak
                  << " tapeDC=" << std::scientific << std::setprecision(2) << dc << std::fixed << "\n";
        check(maxPeak <= 0.96f, "MasterBus lookahead peak limiting <= 0.96");
        check(dc < 1.0e-3, "MasterBus DC offset < 1e-3 under full tapeDrive");
    }

    // 2. RoomReverb smooth size sweep (no nearest-neighbor step clicks)
    {
        drumx::RoomReverb room;
        room.prepare(48000.0f);
        drumx::RoomReverb::Params p{ 0.8f, 0.1f, 0.45f };
        float prevL = 0.0f, maxDelta = 0.0f;
        bool finite = true;
        for (int i = 0; i < 24000; ++i) {
            float in = (i < 480) ? 0.5f * std::sin(drumx::kTwoPi * 220.0f * static_cast<float>(i) / 48000.0f) : 0.0f;
            p.size = 0.1f + 0.85f * (static_cast<float>(i) / 24000.0f);
            float l = 0.0f, r = 0.0f;
            room.processSample(in, in, p, l, r);
            if (!std::isfinite(l) || !std::isfinite(r)) finite = false;
            if (i > 1000) maxDelta = std::max(maxDelta, std::fabs(l - prevL));
            prevL = l;
        }
        std::cout << "  [RoomReverb] live size sweep maxSampleDelta=" << std::fixed << std::setprecision(4) << maxDelta << "\n";
        check(finite && maxDelta < 0.25f, "RoomReverb Hermite smooth size sweep");
    }
}

static void testSilenceAndImpulseChaos() {
    drumx::DrumEngine engine;
    engine.prepare(48000.0f);
    engine.loadKitPreset(5);
    engine.setSequencerPlaying(false);

    // 5 seconds silence
    bool finite = true;
    float silencePeak = 0.0f;
    for (int i = 0; i < 48000 * 5; ++i) {
        float l = 0.0f, r = 0.0f;
        engine.processSample(l, r);
        if (!std::isfinite(l) || !std::isfinite(r)) finite = false;
        silencePeak = std::max(silencePeak, std::max(std::fabs(l), std::fabs(r)));
    }

    // Impulse chaos: rapid triggers, extreme params, kit presets, chokes, flams
    uint32_t rng = 0x13579BDFu;
    auto nextF = [&]() -> float {
        rng = rng * 1664525u + 1013904223u;
        return static_cast<float>(rng >> 8) * (1.0f / 16777216.0f);
    };
    for (int i = 0; i < 48000 * 2; ++i) {
        if ((i % 97) == 0) {
            int v = static_cast<int>(rng % drumx::NumVoices);
            engine.voiceParams[static_cast<size_t>(v)].tune = -12.0f + 24.0f * nextF();
            engine.voiceParams[static_cast<size_t>(v)].decay = nextF();
            engine.voiceParams[static_cast<size_t>(v)].tone = nextF();
            engine.voiceParams[static_cast<size_t>(v)].body = nextF();
            engine.voiceParams[static_cast<size_t>(v)].snap = nextF();
            engine.voiceParams[static_cast<size_t>(v)].pitchEnv = nextF();
            engine.voiceParams[static_cast<size_t>(v)].drive = nextF();
            engine.voiceParams[static_cast<size_t>(v)].pan = -1.0f + 2.0f * nextF();
            engine.voiceParams[static_cast<size_t>(v)].level = 1.25f * nextF();
            engine.roomParams.mix = nextF();
            engine.roomParams.size = nextF();
            engine.roomParams.damping = nextF();
            engine.masterParams.punch = nextF();
            engine.masterParams.glueComp = nextF();
            engine.masterParams.tapeDrive = nextF();
            engine.masterParams.subWeight = nextF();
            engine.masterParams.outputGain = 1.4f * nextF();
            engine.triggerVoiceWithFlam(v, 0.2f + 0.8f * nextF(), (rng & 3u) == 0u);
        }
        float l = 0.0f, r = 0.0f;
        engine.processSample(l, r);
        if (!std::isfinite(l) || !std::isfinite(r)) finite = false;
    }

    check(finite && silencePeak < 1.0e-6f, "5s silence + impulse chaos: 0 NaN/Inf, clean silence");
}

static void benchmarkTailLatency(float sr) {
    drumx::DrumEngine engine;
    engine.prepare(sr);
    engine.loadKitPreset(1);
    engine.loadPatternPreset(3);
    engine.setSequencerPlaying(true);

    constexpr int kBlock = 64;
    constexpr int kWarmup = 200;
    constexpr int kIters = 2000;
    float outL[kBlock];
    float outR[kBlock];

    for (int i = 0; i < kWarmup; ++i) {
        if ((i % 25) == 0) {
            for (int v = 0; v < drumx::NumVoices; ++v) engine.triggerVoice(v, 0.9f);
        }
        engine.processBlock(outL, outR, kBlock);
    }

    std::vector<double> timesUs;
    timesUs.reserve(kIters);
    volatile float sink = 0.0f;

    for (int i = 0; i < kIters; ++i) {
        if ((i % 40) == 0) {
            for (int v = 0; v < drumx::NumVoices; ++v) engine.triggerVoice(v, 0.9f);
        }
        const auto t0 = std::chrono::steady_clock::now();
        engine.processBlock(outL, outR, kBlock);
        const auto t1 = std::chrono::steady_clock::now();
        sink = sink + outL[0] + outR[kBlock - 1];
        timesUs.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
    }
    (void)sink;

    std::sort(timesUs.begin(), timesUs.end());
    const double med = timesUs[kIters / 2];
    const double p99 = timesUs[static_cast<size_t>(kIters * 0.99)];
    const double mx  = timesUs.back();
    const double budgetUs = (static_cast<double>(kBlock) / static_cast<double>(sr)) * 1.0e6;

    std::cout << "  [Perf B=64 @ " << static_cast<int>(sr) << " Hz] median=" << std::fixed << std::setprecision(2)
              << med << " us | p99=" << p99 << " us | max=" << mx << " us | budget=" << budgetUs << " us\n";
}

int main() {
    std::cout << "=== DRUMX Zone-1 DSP Audit Suite ===\n";
    testRtsanAndSanitizerPath();
#if !defined(DSP_AUDIT_RTSAN)
    testMultiSampleRateAndLiveSwitch();
    testPrimeBlockSizeInvariance();
    testResetDeterminism();
    testTargetedRegressions();
    testSilenceAndImpulseChaos();
#if defined(NDEBUG) || defined(__OPTIMIZE__)
    benchmarkTailLatency(48000.0f);
    benchmarkTailLatency(96000.0f);
#endif
#endif
    std::cout << "=== DRUMX Audit Result: " << (gFailures == 0 ? "PASS" : "FAIL")
              << " (" << gFailures << " failures) ===\n";
    return gFailures == 0 ? 0 : 1;
}
