#include "DSP/SynthEngine.h"
#include "DSP/DX7Patch.h"
#include "DSP/DX7Tables.h"
#include "UI/MidiDemoPlayer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <numeric>
#include <vector>

#if defined(DSP_AUDIT_RTSAN) && DSP_AUDIT_RTSAN
#define RT_NONBLOCKING [[clang::nonblocking]]
#else
#define RT_NONBLOCKING
#endif

namespace {

int gFailures = 0;

void check(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        ++gFailures;
    }
}

void rtExercise(dxxx::SynthEngine& eng,
                dxxx::MidiDemoPlayer& demo,
                const dxxx::DXXXPatch& altPatch,
                float* outL, float* outR, int n, double sr) RT_NONBLOCKING {
    eng.setPatch(altPatch);
    eng.setSustainPedal(true);
    eng.setPitchBend(0.25f);
    eng.setModWheel(0.4f);
    eng.noteOn(60, 100);
    eng.noteOn(64, 95);
    eng.noteOn(67, 110);
    dxxx::MidiDemoPlayer::ScheduledEvent evs[16];
    int ne = demo.collectEventsForBlock(eng, n, sr, evs, 16);
    for (int i = 0; i < ne; ++i) dxxx::MidiDemoPlayer::applyEvent(eng, evs[i]);
    eng.processBlock(outL, outR, n);
    eng.noteOff(60);
    eng.setSustainPedal(false);
    eng.processBlock(outL, outR, n);
    eng.allNotesOff();
    eng.processBlock(outL, outR, n);
}

void testRtsan() {
    auto bank = dxxx::PatchLibrary::createFactoryBank();
    dxxx::SynthEngine eng;
    dxxx::MidiDemoPlayer demo;
    eng.prepare(48000.0, 256);
    eng.setPatch(bank[0]);
    demo.start(dxxx::MidiDemoPlayer::DemoSong::NeoSoulRhodes, 48000.0);

    std::vector<float> L(64, 0.0f), R(64, 0.0f);
    rtExercise(eng, demo, bank[2], L.data(), R.data(), 64, 48000.0);

    bool finite = true;
    for (int i = 0; i < 64; ++i) {
        if (!std::isfinite(L[i]) || !std::isfinite(R[i])) finite = false;
    }
    check(finite, "RTSan rtExercise produced non-finite output");
    std::cout << "[PASS] RTSan nonblocking audio-thread exercise\n";
}

void testMultiSampleRate() {
    const double rates[] = { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 };
    auto bank = dxxx::PatchLibrary::createFactoryBank();
    dxxx::SynthEngine eng;

    for (double sr : rates) {
        eng.prepare(sr, 512);
        auto p = bank[2]; // WARM FM TINE: exercises preamp, cab, tremolo, chorus, reverb
        p.fx.preampDrive = 0.45f;
        p.fx.cabSimEnabled = true;
        p.fx.vibDepth = 0.5f;
        p.fx.chorusMix = 0.4f;
        p.fx.reverbMix = 0.35f;
        eng.setPatch(p);

        const int total = static_cast<int>(0.25 * sr);
        std::vector<float> L(total), R(total);
        eng.noteOn(60, 110);
        eng.noteOn(67, 100);
        eng.processBlock(L.data(), R.data(), total);

        float peak = 0.0f;
        bool ok = true;
        for (int i = 0; i < total; ++i) {
            if (!std::isfinite(L[i]) || !std::isfinite(R[i])) { ok = false; break; }
            peak = std::max(peak, std::max(std::abs(L[i]), std::abs(R[i])));
        }
        check(ok && peak > 1e-3f && peak <= 1.0f, "Multi-SR finite/bounded/non-silent");
    }

    // Live SR switch mid-stream
    eng.prepare(48000.0, 256);
    eng.setPatch(bank[0]);
    std::vector<float> L(1024), R(1024);
    eng.noteOn(60, 100);
    eng.processBlock(L.data(), R.data(), 512);
    eng.prepare(192000.0, 256);
    eng.noteOn(64, 110);
    eng.processBlock(L.data(), R.data(), 1024);
    float peak = 0.0f;
    bool ok = true;
    for (int i = 0; i < 1024; ++i) {
        if (!std::isfinite(L[i]) || !std::isfinite(R[i])) ok = false;
        peak = std::max(peak, std::max(std::abs(L[i]), std::abs(R[i])));
    }
    check(ok && peak > 1e-3f, "Live SR switch 48k -> 192k");
    std::cout << "[PASS] Multi-SR (44.1..192 kHz + live SR switch)\n";
}

void testPrimeBlockInvariance() {
    auto bank = dxxx::PatchLibrary::createFactoryBank();
    constexpr double sr = 48000.0;
    constexpr int total = 4096;

    auto renderWithBlock = [&](int blk) {
        dxxx::SynthEngine eng;
        eng.prepare(sr, 4096);
        auto p = bank[2];
        p.fx.preampDrive = 0.35f;
        p.fx.cabSimEnabled = true;
        p.fx.vibDepth = 0.4f;
        p.fx.chorusMix = 0.35f;
        p.fx.reverbMix = 0.3f;
        eng.setPatch(p);
        eng.noteOn(60, 105);
        eng.noteOn(64, 98);
        eng.setPitchBend(0.3f);
        eng.setModWheel(0.5f);

        std::vector<float> L(total, 0.0f), R(total, 0.0f);
        for (int pos = 0; pos < total; pos += blk) {
            int n = std::min(blk, total - pos);
            eng.processBlock(L.data() + pos, R.data() + pos, n);
        }
        return std::pair{L, R};
    };

    auto [refL, refR] = renderWithBlock(4096);
    const int primes[] = { 1, 3, 7, 13, 37, 113, 257, 512 };
    float worstDiff = 0.0f;
    for (int b : primes) {
        auto [bL, bR] = renderWithBlock(b);
        for (int i = 0; i < total; ++i) {
            worstDiff = std::max(worstDiff, std::abs(bL[i] - refL[i]));
            worstDiff = std::max(worstDiff, std::abs(bR[i] - refR[i]));
        }
    }
    std::printf("[INFO] Prime block-size max diff = %.3e\n", worstDiff);
    check(worstDiff <= 1e-5f, "Prime block-size invariance <= 1e-5");
}

void testResetDeterminism() {
    auto bank = dxxx::PatchLibrary::createFactoryBank();
    dxxx::SynthEngine eng;
    eng.prepare(48000.0, 256);
    eng.setPatch(bank[2]);

    auto runOnce = [&]() {
        eng.reset();
        std::vector<float> L(2048), R(2048);
        eng.noteOn(60, 100);
        eng.noteOn(67, 110);
        eng.setPitchBend(0.2f);
        eng.processBlock(L.data(), R.data(), 1024);
        eng.noteOff(60);
        eng.processBlock(L.data() + 1024, R.data() + 1024, 1024);
        return std::pair{L, R};
    };

    auto [aL, aR] = runOnce();
    auto [bL, bR] = runOnce();
    float maxDiff = 0.0f;
    for (size_t i = 0; i < aL.size(); ++i) {
        maxDiff = std::max(maxDiff, std::max(std::abs(aL[i] - bL[i]), std::abs(aR[i] - bR[i])));
    }
    std::printf("[INFO] Reset determinism max diff = %.3e\n", maxDiff);
    check(maxDiff <= 1e-7f, "Reset determinism <= 1e-7");
}

void testVoiceStealAndLimiterRegressions() {
    auto bank = dxxx::PatchLibrary::createFactoryBank();
    // 1. Voice-steal slew bound (24 active held notes -> trigger 25th note)
    dxxx::SynthEngine eng;
    eng.prepare(48000.0, 256);
    auto p = bank[10]; // E.ORGAN 1: sustained high-energy tone (worst case for voice steal click!)
    p.fx.preampDrive = 0.0f;
    p.fx.cabSimEnabled = false;
    p.fx.vibDepth = 0.0f;
    p.fx.chorusMix = 0.0f;
    p.fx.reverbMix = 0.0f;
    p.fx.masterVolume = 0.7f;
    eng.setPatch(p);

    for (int i = 0; i < dxxx::SynthEngine::kMaxVoices; ++i) {
        eng.noteOn(40 + i, 115);
    }
    std::vector<float> L(512), R(512);
    eng.processBlock(L.data(), R.data(), 256);
    const float lastPreL = L[255];
    const float lastPreR = R[255];

    // Force steal of a sounding voice
    eng.noteOn(72, 120);
    eng.processBlock(L.data() + 256, R.data() + 256, 256);

    float baselineSlew = 0.0f;
    for (int i = 64; i < 256; ++i) {
        baselineSlew = std::max(baselineSlew, std::abs(L[i] - L[i - 1]));
        baselineSlew = std::max(baselineSlew, std::abs(R[i] - R[i - 1]));
    }
    float stealBoundarySlew = std::max(std::abs(L[256] - lastPreL), std::abs(R[256] - lastPreR));
    std::printf("[INFO] Voice-steal boundary slew = %.4f (baseline max slew = %.4f)\n",
                stealBoundarySlew, baselineSlew);
    check(stealBoundarySlew <= std::max(0.25f, baselineSlew * 2.5f),
          "Voice-steal slew bounded (no hard discontinuity click)");

    // 2. Stereo-linked ADAA1 limiter check (L != R driven above 0.78 keeps L/R ratio & bounds <= 0.99)
    dxxx::EffectsChain fx;
    fx.prepare(48000.0);
    dxxx::FxChainParams fp;
    fp.preampDrive = 0.0f;
    fp.preampBass = 0.0f;
    fp.preampTreble = 0.0f;
    fp.cabSimEnabled = false;
    fp.vibDepth = 0.0f;
    fp.chorusMix = 0.0f;
    fp.reverbMix = 0.0f;
    fp.masterVolume = 1.0f;

    float maxRatioErr = 0.0f;
    float maxLimPeak = 0.0f;
    for (int i = 0; i < 200; ++i) {
        float l = 2.0f;
        float r = 1.0f;
        fx.processStereoSample(fp, l, r);
        maxLimPeak = std::max(maxLimPeak, std::max(std::abs(l), std::abs(r)));
        if (i > 10 && std::abs(r) > 1e-4f) {
            maxRatioErr = std::max(maxRatioErr, std::abs((l / r) - 2.0f));
        }
    }
    std::printf("[INFO] Stereo-linked limiter peak = %.4f, L/R ratio err = %.3e\n", maxLimPeak, maxRatioErr);
    check(maxLimPeak <= 0.995f && maxRatioErr < 1e-4f, "Stereo-linked ADAA1 limiter ceiling & image preservation");
}

void testSilenceAndChaos() {
    auto bank = dxxx::PatchLibrary::createFactoryBank();
    dxxx::SynthEngine eng;
    eng.prepare(48000.0, 256);
    eng.setPatch(bank[2]);

    // 5 seconds of silence
    const int silSamples = 48000 * 5;
    std::vector<float> L(512), R(512);
    float silPeak = 0.0f;
    for (int done = 0; done < silSamples; done += 512) {
        int n = std::min(512, silSamples - done);
        eng.processBlock(L.data(), R.data(), n);
        for (int i = 0; i < n; ++i) {
            check(std::isfinite(L[i]) && std::isfinite(R[i]), "Silence finite");
            silPeak = std::max(silPeak, std::max(std::abs(L[i]), std::abs(R[i])));
        }
    }
    check(silPeak <= 1e-7f, "5s silence floor <= 1e-7");

    // Dirac impulse through EffectsChain + extreme note chaos
    dxxx::EffectsChain fx;
    fx.prepare(48000.0);
    dxxx::FxChainParams fp = bank[2].fx;
    fp.preampDrive = 1.0f;
    fp.cabSimEnabled = true;
    fp.vibDepth = 1.0f;
    fp.chorusMix = 1.0f;
    fp.reverbSize = 0.98f;
    fp.reverbMix = 1.0f;
    fp.masterVolume = 1.5f;
    bool fxFinite = true;
    for (int i = 0; i < 48000; ++i) {
        float l = (i == 0) ? 100.0f : 0.0f;
        float r = (i == 0) ? -100.0f : 0.0f;
        fx.processStereoSample(fp, l, r);
        if (!std::isfinite(l) || !std::isfinite(r) || std::abs(l) > 1.01f || std::abs(r) > 1.01f) {
            fxFinite = false;
            break;
        }
    }
    check(fxFinite, "Dirac +100/-100 chaos finite & bounded");

    // Rapid MIDI stress across all 128 notes + extremes
    for (int n = 0; n < 128; ++n) {
        eng.noteOn(n, 127);
        eng.setPitchBend((n & 1) ? 1.0f : -1.0f);
        eng.setModWheel((n & 1) ? 1.0f : 0.0f);
        eng.processBlock(L.data(), R.data(), 32);
        for (int i = 0; i < 32; ++i) {
            if (!std::isfinite(L[i]) || !std::isfinite(R[i])) {
                check(false, "Chaos MIDI finite");
                return;
            }
        }
    }
    std::cout << "[PASS] 5s silence + Dirac/MIDI chaos (0 NaN/Inf)\n";
}

void testTailLatency() {
    auto bank = dxxx::PatchLibrary::createFactoryBank();
    dxxx::SynthEngine eng;
    eng.prepare(48000.0, 64);
    auto p = bank[2];
    p.fx.preampDrive = 0.4f;
    p.fx.cabSimEnabled = true;
    p.fx.vibDepth = 0.5f;
    p.fx.chorusMix = 0.4f;
    p.fx.reverbMix = 0.35f;
    eng.setPatch(p);

    // 6-note jazz chord active simultaneously with full FX rack
    const int chord[6] = { 48, 55, 60, 64, 67, 71 };
    for (int n : chord) eng.noteOn(n, 110);

    std::vector<float> L(64), R(64);
    // Warmup
    for (int i = 0; i < 100; ++i) eng.processBlock(L.data(), R.data(), 64);

    constexpr int kIters = 1000;
    std::vector<double> timesUs;
    timesUs.reserve(kIters);
    for (int i = 0; i < kIters; ++i) {
        if (i % 150 == 0) {
            for (int n : chord) eng.noteOn(n, 110);
        }
        auto t0 = std::chrono::steady_clock::now();
        eng.processBlock(L.data(), R.data(), 64);
        auto t1 = std::chrono::steady_clock::now();
        timesUs.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
    }
    std::sort(timesUs.begin(), timesUs.end());
    double med = timesUs[kIters / 2];
    double p99 = timesUs[static_cast<size_t>(kIters * 0.99)];
    double mx  = timesUs.back();
    std::printf("[PERF] dxxx B=64 @ 48 kHz (6 voices + full FX): median=%.2f us, p99=%.2f us, max=%.2f us (budget 1333 us)\n",
                med, p99, mx);
    check(p99 < 1333.0, "Tail latency p99 < 1333 us");
}

} // namespace

int main() {
    testRtsan();
#if !(defined(DSP_AUDIT_RTSAN) && DSP_AUDIT_RTSAN)
    testMultiSampleRate();
    testPrimeBlockInvariance();
    testResetDeterminism();
    testVoiceStealAndLimiterRegressions();
    testSilenceAndChaos();
    testTailLatency();
#endif
    if (gFailures == 0) {
        std::cout << "=== DXXX DSP AUDIT: ALL GATES PASSED ===\n";
        return 0;
    }
    std::cerr << "=== DXXX DSP AUDIT: " << gFailures << " FAILURES ===\n";
    return 1;
}
