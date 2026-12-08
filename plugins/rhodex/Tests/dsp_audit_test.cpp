#include "DSP/VintageEffects.h"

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

void rtExercise(rhodex::dsp::RhodexEngine& eng,
                const rhodex::RhodesParams& params,
                float* outL, float* outR, int n) RT_NONBLOCKING {
    eng.setSustainPedal(true, params);
    eng.setPitchBend(0.5f);
    eng.noteOn(60, 0.9f, params);
    eng.noteOn(64, 0.85f, params);
    eng.noteOn(67, 0.95f, params);
    eng.processBlock(params, outL, outR, n);
    eng.noteOff(60, params);
    eng.setSustainPedal(false, params);
    eng.processBlock(params, outL, outR, n);
    eng.allNotesOff(params);
    eng.processBlock(params, outL, outR, n);
}

void testRtsan() {
    rhodex::dsp::RhodexEngine eng;
    eng.prepare(48000.0);
    auto p = rhodex::getFactoryPresets()[0].params;
    p.phaserOn = true;
    p.chorusOn = true;
    p.tremoloOn = true;
    p.reverbOn = true;

    std::vector<float> L(64, 0.0f), R(64, 0.0f);
    rtExercise(eng, p, L.data(), R.data(), 64);

    bool ok = true;
    for (int i = 0; i < 64; ++i) {
        if (!std::isfinite(L[i]) || !std::isfinite(R[i])) ok = false;
    }
    check(ok, "RTSan rtExercise produced non-finite output");
    std::cout << "[PASS] RTSan nonblocking audio-thread exercise\n";
}

void testMultiSampleRateAndParity() {
    const double rates[] = { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 };
    rhodex::dsp::RhodexEngine eng;
    auto p = rhodex::getFactoryPresets()[0].params;
    p.phaserOn = true;
    p.chorusOn = true;
    p.reverbOn = true;

    for (double sr : rates) {
        eng.prepare(sr);
        check(eng.getLatencySamples() >= 9, "PDC reports OS + lookahead latency");
        const int total = static_cast<int>(0.20 * sr);
        std::vector<float> L(total), R(total);
        eng.noteOn(60, 0.9f, p);
        eng.noteOn(67, 0.85f, p);
        eng.processBlock(p, L.data(), R.data(), total);

        float peak = 0.0f;
        bool ok = true;
        for (int i = 0; i < total; ++i) {
            if (!std::isfinite(L[i]) || !std::isfinite(R[i])) { ok = false; break; }
            peak = std::max(peak, std::max(std::abs(L[i]), std::abs(R[i])));
        }
        check(ok && peak > 1e-3f && peak <= 1.0f, "Multi-SR finite/bounded/non-silent");
    }

    // 48 kHz vs 192 kHz sustain/decay parity check (pure DI note held 1.2 s)
    auto measureWindowRms = [](double sr, double tStart, double tEnd) {
        rhodex::dsp::RhodexEngine e;
        e.prepare(sr);
        auto dp = rhodex::getFactoryPresets()[9].params; // Raw Harp Direct DI
        dp.age = 0.0f;
        dp.mechNoise = 0.0f;
        dp.stereoWidth = 0.0f;
        e.noteOn(60, 0.85f, dp);
        const int total = static_cast<int>(tEnd * sr);
        const int iStart = static_cast<int>(tStart * sr);
        double sumSq = 0.0;
        int count = 0;
        for (int i = 0; i < total; ++i) {
            float l = 0.0f, r = 0.0f;
            e.processSample(dp, l, r);
            if (i >= iStart) {
                sumSq += 0.5 * (static_cast<double>(l) * l + static_cast<double>(r) * r);
                ++count;
            }
        }
        return std::sqrt(sumSq / std::max(1, count));
    };

    const double rms48_early = measureWindowRms(48000.0, 0.05, 0.25);
    const double rms48_late  = measureWindowRms(48000.0, 0.80, 1.00);
    const double rms192_early = measureWindowRms(192000.0, 0.05, 0.25);
    const double rms192_late  = measureWindowRms(192000.0, 0.80, 1.00);
    const double decayDb48  = 20.0 * std::log10(std::max(1e-9, rms48_late / std::max(1e-9, rms48_early)));
    const double decayDb192 = 20.0 * std::log10(std::max(1e-9, rms192_late / std::max(1e-9, rms192_early)));
    std::printf("[INFO] 48k vs 192k sustain decay (0.15s -> 0.90s): 48k=%.2f dB, 192k=%.2f dB (diff=%.2f dB)\n",
                decayDb48, decayDb192, std::abs(decayDb48 - decayDb192));
    check(std::abs(decayDb48 - decayDb192) < 1.5, "48k vs 192k sustain/decay parity within 1.5 dB");

    // Live SR switch
    eng.prepare(48000.0);
    std::vector<float> L(1024), R(1024);
    eng.noteOn(60, 0.9f, p);
    eng.processBlock(p, L.data(), R.data(), 512);
    eng.prepare(192000.0);
    eng.noteOn(64, 0.9f, p);
    eng.processBlock(p, L.data(), R.data(), 1024);
    float peak = 0.0f;
    bool ok = true;
    for (int i = 0; i < 1024; ++i) {
        if (!std::isfinite(L[i]) || !std::isfinite(R[i])) ok = false;
        peak = std::max(peak, std::max(std::abs(L[i]), std::abs(R[i])));
    }
    check(ok && peak > 1e-3f, "Live SR switch 48k -> 192k");
    std::cout << "[PASS] Multi-SR (44.1..192 kHz + 48k/192k sustain parity + live SR switch)\n";
}

void testPrimeBlockInvariance() {
    constexpr double sr = 48000.0;
    constexpr int total = 4096;
    auto p = rhodex::getFactoryPresets()[0].params;
    p.phaserOn = true;
    p.chorusOn = true;
    p.tremoloOn = true;
    p.reverbOn = true;

    auto renderWithBlock = [&](int blk) {
        rhodex::dsp::RhodexEngine eng;
        eng.prepare(sr);
        eng.noteOn(60, 0.9f, p);
        eng.noteOn(64, 0.85f, p);
        eng.noteOn(67, 0.92f, p);
        eng.setPitchBend(0.4f);

        std::vector<float> L(total, 0.0f), R(total, 0.0f);
        for (int pos = 0; pos < total; pos += blk) {
            int n = std::min(blk, total - pos);
            eng.beginBlock(p);
            eng.processBlock(p, L.data() + pos, R.data() + pos, n);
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
    rhodex::dsp::RhodexEngine eng;
    eng.prepare(48000.0);
    auto p = rhodex::getFactoryPresets()[0].params;
    p.phaserOn = true;
    p.chorusOn = true;

    auto runOnce = [&]() {
        eng.reset();
        std::vector<float> L(2048), R(2048);
        eng.noteOn(60, 0.9f, p);
        eng.noteOn(67, 0.85f, p);
        eng.processBlock(p, L.data(), R.data(), 1024);
        eng.noteOff(60, p);
        eng.processBlock(p, L.data() + 1024, R.data() + 1024, 1024);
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

void testVoiceStealAndCabSymmetry() {
    // 1. Voice-steal slew bound (fill all 32 voices loudly, then trigger 33rd note!)
    rhodex::dsp::RhodexEngine eng;
    eng.prepare(48000.0);
    auto p = rhodex::getFactoryPresets()[9].params; // Raw Direct DI, no FX masking clicks
    p.mechNoise = 0.0f;
    p.stereoWidth = 0.0f;
    p.volume = 0.4f;

    for (int i = 0; i < rhodex::dsp::RhodesHarp::kMaxVoices; ++i) {
        eng.noteOn(36 + i, 0.95f, p);
    }
    std::vector<float> L(600), R(600);
    eng.processBlock(p, L.data(), R.data(), 300);
    float baseSlew = 0.0f;
    for (int i = 100; i < 300; ++i) {
        baseSlew = std::max(baseSlew, std::abs(L[i] - L[i - 1]));
    }

    // Trigger 33rd voice -> steals active voice via stealPool + startSteal()!
    eng.noteOn(84, 0.95f, p);
    eng.processBlock(p, L.data() + 300, R.data() + 300, 300);

    // Check max slew across the steal window (accounting for PDC lookahead offset)
    const int lat = eng.getLatencySamples();
    float stealWindowSlew = 0.0f;
    for (int i = 300; i < std::min(600, 300 + lat + 64); ++i) {
        stealWindowSlew = std::max(stealWindowSlew, std::abs(L[i] - L[i - 1]));
    }
    std::printf("[INFO] Voice-steal window max slew = %.4f (baseline max slew = %.4f)\n",
                stealWindowSlew, baseSlew);
    check(stealWindowSlew <= std::max(0.20f, baseSlew * 2.5f),
          "Voice-steal slew bounded (no hard discontinuity click)");

    // 2. Symmetric L/R CabinetSimulator switch test (mono sine -> switch cab -> L == R exact!)
    rhodex::dsp::CabinetSimulator cab;
    cab.prepare(48000.0);
    float maxLrDiff = 0.0f;
    for (int i = 0; i < 1000; ++i) {
        float x = std::sin(2.0f * 3.14159265f * 220.0f * static_cast<float>(i) / 48000.0f);
        float l = x, r = x;
        auto ct = (i < 500) ? rhodex::CabType::Suitcase4x12 : rhodex::CabType::Twin2x12;
        cab.processSample(ct, l, r);
        maxLrDiff = std::max(maxLrDiff, std::abs(l - r));
    }
    std::printf("[INFO] Cab switch L/R symmetry max diff = %.3e\n", maxLrDiff);
    check(maxLrDiff <= 1e-6f, "CabinetSimulator symmetric L/R state preservation on cab switch");
}

void testSilenceAndChaos() {
    rhodex::dsp::RhodexEngine eng;
    eng.prepare(48000.0);
    auto p = rhodex::getFactoryPresets()[0].params;
    p.phaserOn = true;
    p.chorusOn = true;
    p.tremoloOn = true;
    p.reverbOn = true;

    // 5 seconds of silence
    const int silSamples = 48000 * 5;
    std::vector<float> L(512), R(512);
    float silPeak = 0.0f;
    for (int done = 0; done < silSamples; done += 512) {
        int n = std::min(512, silSamples - done);
        eng.processBlock(p, L.data(), R.data(), n);
        for (int i = 0; i < n; ++i) {
            check(std::isfinite(L[i]) && std::isfinite(R[i]), "Silence finite");
            silPeak = std::max(silPeak, std::max(std::abs(L[i]), std::abs(R[i])));
        }
    }
    check(silPeak <= 1e-7f, "5s silence floor <= 1e-7");

    // Extreme chord + full FX + max drive chaos + Dirac through FX
    p.tubeDrive = 1.0f;
    p.bark = 1.0f;
    p.volume = 1.0f;
    p.reverbMix = 1.0f;
    p.reverbSize = 1.0f;
    for (int n = 28; n <= 96; n += 2) {
        eng.noteOn(n, 1.0f, p);
        eng.processBlock(p, L.data(), R.data(), 64);
        for (int i = 0; i < 64; ++i) {
            if (!std::isfinite(L[i]) || !std::isfinite(R[i]) || std::abs(L[i]) > 1.0f || std::abs(R[i]) > 1.0f) {
                check(false, "Chaos extreme chord finite & bounded");
                return;
            }
        }
    }

    rhodex::dsp::VintageReverb rev;
    rev.prepare(192000.0);
    for (int i = 0; i < 20000; ++i) {
        float l = (i == 0) ? 50.0f : 0.0f;
        float r = (i == 0) ? -50.0f : 0.0f;
        rev.processSample(p, l, r);
        if (!std::isfinite(l) || !std::isfinite(r)) {
            check(false, "VintageReverb 192k Dirac finite");
            return;
        }
    }
    std::cout << "[PASS] 5s silence + Dirac/chaos (0 NaN/Inf)\n";
}

void testTailLatency() {
    rhodex::dsp::RhodexEngine eng;
    eng.prepare(48000.0);
    auto p = rhodex::getFactoryPresets()[0].params;
    p.phaserOn = true;
    p.chorusOn = true;
    p.tremoloOn = true;
    p.reverbOn = true;

    // 6-note sustained jazz chord + full FX chain
    const int chord[6] = { 48, 55, 60, 64, 67, 71 };
    for (int n : chord) eng.noteOn(n, 0.9f, p);

    std::vector<float> L(64), R(64);
    for (int i = 0; i < 100; ++i) eng.processBlock(p, L.data(), R.data(), 64);

    constexpr int kIters = 1000;
    std::vector<double> timesUs;
    timesUs.reserve(kIters);
    for (int i = 0; i < kIters; ++i) {
        if (i % 200 == 0) {
            for (int n : chord) eng.noteOn(n, 0.9f, p);
        }
        auto t0 = std::chrono::steady_clock::now();
        eng.processBlock(p, L.data(), R.data(), 64);
        auto t1 = std::chrono::steady_clock::now();
        timesUs.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
    }
    std::sort(timesUs.begin(), timesUs.end());
    double med = timesUs[kIters / 2];
    double p99 = timesUs[static_cast<size_t>(kIters * 0.99)];
    double mx  = timesUs.back();
    std::printf("[PERF] rhodex B=64 @ 48 kHz (6 voices + 4x OS + full FX + LA lim): median=%.2f us, p99=%.2f us, max=%.2f us (budget 1333 us)\n",
                med, p99, mx);
    check(p99 < 1333.0, "Tail latency p99 < 1333 us");
}

} // namespace

int main() {
    testRtsan();
#if !(defined(DSP_AUDIT_RTSAN) && DSP_AUDIT_RTSAN)
    testMultiSampleRateAndParity();
    testPrimeBlockInvariance();
    testResetDeterminism();
    testVoiceStealAndCabSymmetry();
    testSilenceAndChaos();
    testTailLatency();
#endif
    if (gFailures == 0) {
        std::cout << "=== RHODEX DSP AUDIT: ALL GATES PASSED ===\n";
        return 0;
    }
    std::cerr << "=== RHODEX DSP AUDIT: " << gFailures << " FAILURES ===\n";
    return 1;
}
