#include "dsp/HammondEngine.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <iostream>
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

void rtExercise(hammondx::HammondEngine& eng,
                const hammondx::HammondEngineParams& params,
                float* outL, float* outR, int n) RT_NONBLOCKING {
    eng.setParams(params);
    eng.handleMidiNoteOn(1, 60, 0.9f);
    eng.handleMidiNoteOn(1, 64, 0.85f);
    eng.handleMidiNoteOn(1, 67, 0.95f);
    eng.handleMidiNoteOn(3, 36, 0.9f);
    eng.processBlock(outL, outR, n);
    eng.handleMidiNoteOff(1, 60);
    eng.handleMidiNoteOn(1, 64, 0.0f); // vel-0 -> noteOff
    eng.processBlock(outL, outR, n);
    eng.allNotesOff();
    eng.processBlock(outL, outR, n);
}

void testRtsan() {
    hammondx::HammondEngine eng;
    eng.prepare(48000.0);
    hammondx::HammondEngineParams p;
    p.tonewheel.upperDrawbars = {8, 8, 8, 6, 4, 4, 2, 2, 8};
    p.drive = 0.65f;
    p.leslie.speed = hammondx::LeslieSpeed::Fast;
    p.reverbMix = 0.3f;

    std::vector<float> L(64, 0.0f), R(64, 0.0f);
    rtExercise(eng, p, L.data(), R.data(), 64);

    bool ok = true;
    for (int i = 0; i < 64; ++i) {
        if (!std::isfinite(L[i]) || !std::isfinite(R[i])) ok = false;
    }
    check(ok, "RTSan rtExercise produced non-finite output");
    std::cout << "[PASS] RTSan nonblocking audio-thread exercise\n";
}

void testMultiSampleRateAndLeslie192k() {
    const double rates[] = { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 };
    hammondx::HammondEngine eng;

    for (double sr : rates) {
        eng.prepare(sr);
        if (sr >= 191999.0) {
            const int maxTap = eng.getLeslieMaxCabinetTapSamples();
            std::printf("[INFO] Leslie 192 kHz max cabinet tap = %d samples (capacity %d)\n",
                        maxTap, hammondx::LeslieSimulator::getCabinetDelayCapacity());
            check(maxTap >= 1290 && maxTap < hammondx::LeslieSimulator::getCabinetDelayCapacity(),
                  "Leslie 192 kHz 6.73ms cabinet tap fits unclamped");
        }

        hammondx::HammondEngineParams p;
        p.tonewheel.upperDrawbars = {8, 8, 8, 4, 0, 0, 0, 0, 4};
        p.drive = 0.55f;
        p.leslie.speed = hammondx::LeslieSpeed::Fast;
        p.reverbMix = 0.25f;
        eng.setParams(p);

        const int total = static_cast<int>(0.20 * sr);
        std::vector<float> L(total), R(total);
        eng.handleMidiNoteOn(1, 60, 0.9f);
        eng.handleMidiNoteOn(1, 67, 0.9f);
        eng.processBlock(L.data(), R.data(), total);

        float peak = 0.0f;
        bool ok = true;
        for (int i = 0; i < total; ++i) {
            if (!std::isfinite(L[i]) || !std::isfinite(R[i])) { ok = false; break; }
            peak = std::max(peak, std::max(std::abs(L[i]), std::abs(R[i])));
        }
        check(ok && peak > 1e-3f && peak <= 1.001f, "Multi-SR finite/bounded/non-silent");
    }

    // Live SR switch
    eng.prepare(48000.0);
    std::vector<float> L(1024), R(1024);
    eng.handleMidiNoteOn(1, 60, 0.9f);
    eng.processBlock(L.data(), R.data(), 512);
    eng.prepare(192000.0);
    eng.handleMidiNoteOn(1, 64, 0.9f);
    eng.processBlock(L.data(), R.data(), 1024);
    float peak = 0.0f;
    bool ok = true;
    for (int i = 0; i < 1024; ++i) {
        if (!std::isfinite(L[i]) || !std::isfinite(R[i])) ok = false;
        peak = std::max(peak, std::max(std::abs(L[i]), std::abs(R[i])));
    }
    check(ok && peak > 1e-3f, "Live SR switch 48k -> 192k");
    std::cout << "[PASS] Multi-SR (44.1..192 kHz + Leslie 192k + live SR switch)\n";
}

void testPrimeBlockInvariance() {
    constexpr double sr = 48000.0;
    constexpr int total = 4096;

    auto renderWithBlock = [&](int blk) {
        hammondx::HammondEngine eng;
        eng.prepare(sr);
        hammondx::HammondEngineParams p;
        p.tonewheel.upperDrawbars = {8, 8, 8, 5, 0, 0, 0, 0, 6};
        p.drive = 0.6f;
        p.leslie.speed = hammondx::LeslieSpeed::Fast;
        p.reverbMix = 0.25f;
        eng.setParams(p);
        eng.handleMidiNoteOn(1, 60, 0.9f);
        eng.handleMidiNoteOn(1, 64, 0.85f);
        eng.handleMidiNoteOn(1, 67, 0.95f);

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
    hammondx::HammondEngine eng;
    eng.prepare(48000.0);
    hammondx::HammondEngineParams p;
    p.drive = 0.5f;
    p.leslie.speed = hammondx::LeslieSpeed::Fast;
    p.reverbMix = 0.22f;
    eng.setParams(p);

    auto runOnce = [&]() {
        eng.reset();
        std::vector<float> L(2048), R(2048);
        eng.handleMidiNoteOn(1, 60, 0.9f);
        eng.handleMidiNoteOn(1, 67, 0.85f);
        eng.processBlock(L.data(), R.data(), 1024);
        eng.handleMidiNoteOff(1, 60);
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

void testMathAndMidiRegressions() {
    // 1. Exact C1 slope continuity of softCeilingCurve at +0.92 and -0.92
    const float eps = 1e-4f;
    const float slopePosL = (hammondx::HammondEngine::softCeilingCurve(0.92f)
                           - hammondx::HammondEngine::softCeilingCurve(0.92f - eps)) / eps;
    const float slopePosR = (hammondx::HammondEngine::softCeilingCurve(0.92f + eps)
                           - hammondx::HammondEngine::softCeilingCurve(0.92f)) / eps;
    const float slopeNegL = (hammondx::HammondEngine::softCeilingCurve(-0.92f)
                           - hammondx::HammondEngine::softCeilingCurve(-0.92f - eps)) / eps;
    const float slopeNegR = (hammondx::HammondEngine::softCeilingCurve(-0.92f + eps)
                           - hammondx::HammondEngine::softCeilingCurve(-0.92f)) / eps;
    std::printf("[INFO] softCeiling C1 slopes @ +0.92: left=%.5f right=%.5f | @ -0.92: left=%.5f right=%.5f\n",
                slopePosL, slopePosR, slopeNegL, slopeNegR);
    check(std::abs(slopePosL - slopePosR) < 2e-3f && std::abs(slopeNegL - slopeNegR) < 2e-3f,
          "softCeiling C1 slope continuity at +/- 0.92");
    check(hammondx::HammondEngine::softCeilingCurve(50.0f) <= 1.0f &&
          hammondx::HammondEngine::softCeilingCurve(-50.0f) >= -1.0f,
          "softCeiling bounded in [-1, 1]");

    // 2. Zone-1 noteOn velocity 0 -> noteOff
    hammondx::HammondEngine eng;
    eng.prepare(48000.0);
    eng.handleMidiNoteOn(1, 60, 0.9f);
    check(eng.getActiveKeyCount() == 1, "noteOn increments active keys");
    eng.handleMidiNoteOn(1, 60, 0.0f);
    check(eng.getActiveKeyCount() == 0, "noteOn vel=0 triggers noteOff");

    // 3. Smooth allNotesOff() slew bound (no instant jump to zero!)
    hammondx::HammondEngineParams p;
    p.tonewheel.upperDrawbars = {8, 8, 8, 8, 8, 8, 8, 8, 8};
    p.leslie.bypass = true;
    p.reverbMix = 0.0f;
    p.drive = 0.2f;
    eng.setParams(p);
    eng.handleMidiNoteOn(1, 48, 1.0f);
    eng.handleMidiNoteOn(1, 55, 1.0f);
    eng.handleMidiNoteOn(1, 60, 1.0f);
    eng.handleMidiNoteOn(1, 64, 1.0f);
    std::vector<float> L(512), R(512);
    eng.processBlock(L.data(), R.data(), 256);
    float baseSlew = 0.0f;
    for (int i = 64; i < 256; ++i) {
        baseSlew = std::max(baseSlew, std::abs(L[i] - L[i - 1]));
    }
    eng.allNotesOff();
    eng.processBlock(L.data() + 256, R.data() + 256, 256);
    float offSlew = std::abs(L[256] - L[255]);
    std::printf("[INFO] allNotesOff boundary slew = %.4f (baseline max slew = %.4f)\n", offSlew, baseSlew);
    check(offSlew <= std::max(0.20f, baseSlew * 2.5f), "Smooth allNotesOff slew bounded");
}

void testSilenceAndChaos() {
    hammondx::HammondEngine eng;
    eng.prepare(48000.0);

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

    // Dirac impulse through TubePreamp + Leslie + SpringReverb + extreme MIDI chord chaos
    hammondx::HammondEngineParams p;
    p.tonewheel.upperDrawbars = {8, 8, 8, 8, 8, 8, 8, 8, 8};
    p.tonewheel.lowerDrawbars = {8, 8, 8, 8, 8, 8, 8, 8, 8};
    p.tonewheel.pedalDrawbars = {8, 8};
    p.drive = 1.0f;
    p.swell = 1.0f;
    p.masterGain = 1.2f;
    p.leslie.speed = hammondx::LeslieSpeed::Fast;
    p.reverbMix = 1.0f;
    p.reverbDecay = 1.0f;
    eng.setParams(p);

    for (int n = 36; n <= 96; n += 3) eng.handleMidiNoteOn(1, n, 1.0f);
    for (int n = 24; n <= 48; n += 4) eng.handleMidiNoteOn(3, n, 1.0f);
    for (int blk = 0; blk < 60; ++blk) {
        eng.processBlock(L.data(), R.data(), 512);
        for (int i = 0; i < 512; ++i) {
            if (!std::isfinite(L[i]) || !std::isfinite(R[i]) || std::abs(L[i]) > 1.01f || std::abs(R[i]) > 1.01f) {
                check(false, "Chaos extreme chord finite & bounded");
                return;
            }
        }
    }

    // Dirac impulse through Leslie + Spring
    hammondx::LeslieSimulator les;
    les.prepare(192000.0);
    hammondx::SpringReverb spr;
    spr.prepare(192000.0);
    spr.setMix(1.0f);
    spr.setDecay(1.0f);
    for (int i = 0; i < 20000; ++i) {
        float x = (i == 0) ? 50.0f : 0.0f;
        auto s = spr.processSample(les.processSample(x));
        if (!std::isfinite(s.left) || !std::isfinite(s.right)) {
            check(false, "Dirac 192k finite");
            return;
        }
    }
    std::cout << "[PASS] 5s silence + Dirac/chaos (0 NaN/Inf)\n";
}

void testTailLatency() {
    hammondx::HammondEngine eng;
    eng.prepare(48000.0);
    hammondx::HammondEngineParams p;
    p.tonewheel.upperDrawbars = {8, 8, 8, 4, 4, 4, 2, 2, 8};
    p.drive = 0.6f;
    p.leslie.speed = hammondx::LeslieSpeed::Fast;
    p.reverbMix = 0.25f;
    eng.setParams(p);

    const int chord[6] = { 48, 55, 60, 64, 67, 71 };
    for (int n : chord) eng.handleMidiNoteOn(1, n, 0.9f);
    eng.handleMidiNoteOn(3, 36, 0.9f);

    std::vector<float> L(64), R(64);
    for (int i = 0; i < 100; ++i) eng.processBlock(L.data(), R.data(), 64);

    constexpr int kIters = 1000;
    std::vector<double> timesUs;
    timesUs.reserve(kIters);
    for (int i = 0; i < kIters; ++i) {
        auto t0 = std::chrono::steady_clock::now();
        eng.processBlock(L.data(), R.data(), 64);
        auto t1 = std::chrono::steady_clock::now();
        timesUs.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
    }
    std::sort(timesUs.begin(), timesUs.end());
    double med = timesUs[kIters / 2];
    double p99 = timesUs[static_cast<size_t>(kIters * 0.99)];
    double mx  = timesUs.back();
    std::printf("[PERF] hammondx B=64 @ 48 kHz (7 keys + 4x Tube + Leslie + Spring): median=%.2f us, p99=%.2f us, max=%.2f us (budget 1333 us)\n",
                med, p99, mx);
    check(p99 < 1333.0, "Tail latency p99 < 1333 us");
}

} // namespace

int main() {
    testRtsan();
#if !(defined(DSP_AUDIT_RTSAN) && DSP_AUDIT_RTSAN)
    testMultiSampleRateAndLeslie192k();
    testPrimeBlockInvariance();
    testResetDeterminism();
    testMathAndMidiRegressions();
    testSilenceAndChaos();
    testTailLatency();
#endif
    if (gFailures == 0) {
        std::cout << "=== HAMMONDX DSP AUDIT: ALL GATES PASSED ===\n";
        return 0;
    }
    std::cerr << "=== HAMMONDX DSP AUDIT: " << gFailures << " FAILURES ===\n";
    return 1;
}
