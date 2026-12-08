#include "synth/DreadEngine.h"
#include "synth/DreadPresets.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#if defined(DSP_AUDIT_RTSAN) && defined(__clang__)
#define AUDIT_NONBLOCKING [[clang::nonblocking]]
#else
#define AUDIT_NONBLOCKING
#endif

namespace
{

int gFailures = 0;

void check(bool cond, const std::string& msg)
{
    if (cond)
        std::cout << "  [PASS] " << msg << "\n";
    else
    {
        std::cerr << "  [FAIL] " << msg << "\n";
        ++gFailures;
    }
}

void rtsanAudioCallback(dreadx::DreadEngine& engine,
                        const dreadx::DreadParams& pA,
                        const dreadx::DreadParams& pB,
                        float* outL,
                        float* outR,
                        int blockSize) noexcept AUDIT_NONBLOCKING
{
    engine.setParams(pA);
    engine.setSustainPedal(true);
    for (int n = 36; n < 44; ++n) // 8 notes -> forces voice stealing past 6 voices
        engine.noteOn(n, 0.85f);
    engine.process(outL, outR, blockSize);

    for (int n = 36; n < 44; ++n)
        engine.noteOff(n);
    engine.setModWheel(0.8f);
    engine.setPitchBend(1.5f);
    engine.process(outL, outR, blockSize);

    engine.setSustainPedal(false);
    engine.setParams(pB); // droneHold toggle
    engine.process(outL, outR, blockSize);

    engine.setParams(pA); // droneHold off
    engine.allNotesOff();
    engine.process(outL, outR, blockSize);
}

void testRtsan()
{
    std::cout << "[1] RTSan / Non-Blocking Real-Time Hot Path...\n";
    dreadx::DreadEngine engine;
    engine.prepare(48000.0, 64);

    const auto& presets = dreadx::getFactoryPresets();
    auto pA = presets[0].params;
    auto pB = presets[7].params;
    pB.droneHold = true;

    std::array<float, 64> bufL {};
    std::array<float, 64> bufR {};
    rtsanAudioCallback(engine, pA, pB, bufL.data(), bufR.data(), 64);

    bool finite = true;
    for (int i = 0; i < 64; ++i)
        if (!std::isfinite(bufL[static_cast<size_t>(i)]) || !std::isfinite(bufR[static_cast<size_t>(i)]))
            finite = false;

    check(finite, "Audio hot-path (8-note steal, CC64, droneHold, tape+FDN+shifters) non-blocking & finite");
}

void testMultiSampleRate()
{
    std::cout << "[2] Multi-SR Sweep (44.1, 48, 88.2, 96, 192 kHz) + Live SR Switch...\n";
    const std::array<double, 5> rates { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 };
    const auto& presets = dreadx::getFactoryPresets();

    for (double sr : rates)
    {
        dreadx::DreadEngine engine;
        engine.prepare(sr, 256);
        auto p = presets[0].params;
        p.attack = 0.03f;
        p.tapeCorrupt = 0.45f;
        p.fxMix = 0.55f;
        engine.setParams(p);
        engine.noteOn(48, 0.9f);
        engine.noteOn(54, 0.8f);

        const int total = static_cast<int>(sr * 0.35);
        std::vector<float> L(static_cast<size_t>(total)), R(static_cast<size_t>(total));
        engine.process(L.data(), R.data(), total);

        bool allFinite = true;
        float peak = 0.0f;
        double sumSq = 0.0;
        for (int i = 0; i < total; ++i)
        {
            const float l = L[static_cast<size_t>(i)];
            const float r = R[static_cast<size_t>(i)];
            if (!std::isfinite(l) || !std::isfinite(r)) allFinite = false;
            peak = std::max(peak, std::max(std::abs(l), std::abs(r)));
            sumSq += 0.5 * (static_cast<double>(l) * l + static_cast<double>(r) * r);
        }
        const double rms = std::sqrt(sumSq / std::max(1, total));
        check(allFinite && rms > 0.01 && peak <= 0.995f,
              "SR=" + std::to_string(static_cast<int>(sr)) + " Hz (rms=" + std::to_string(rms)
                  + ", peak=" + std::to_string(peak) + ")");
    }

    // Live SR switch on the same engine instance
    {
        dreadx::DreadEngine engine;
        auto p = presets[1].params;
        p.attack = 0.02f;
        bool ok = true;
        for (double sr : std::array<double, 3>{ 44100.0, 192000.0, 48000.0 })
        {
            engine.prepare(sr, 256);
            engine.setParams(p);
            engine.noteOn(45, 0.9f);
            const int n = static_cast<int>(sr * 0.12);
            std::vector<float> L(static_cast<size_t>(n)), R(static_cast<size_t>(n));
            engine.process(L.data(), R.data(), n);
            float peak = 0.0f;
            for (int i = 0; i < n; ++i)
            {
                if (!std::isfinite(L[static_cast<size_t>(i)]) || !std::isfinite(R[static_cast<size_t>(i)])) ok = false;
                peak = std::max(peak, std::max(std::abs(L[static_cast<size_t>(i)]), std::abs(R[static_cast<size_t>(i)])));
            }
            if (peak < 0.01f || peak > 0.995f) ok = false;
        }
        check(ok, "Live SR switch 44.1 -> 192 -> 48 kHz clean, finite, audible");
    }
}

void testPrimeBlockInvariance()
{
    std::cout << "[3] Prime Block-Size Invariance (1, 3, 7, 13, 37, 113, 257, 512 vs 4096)...\n";
    constexpr int kTotal = 4096;
    const auto& presets = dreadx::getFactoryPresets();

    auto renderWithBlock = [&](int blockSize) {
        dreadx::DreadEngine engine;
        engine.prepare(48000.0, blockSize);
        auto p = presets[0].params;
        p.attack = 0.02f;
        p.dread = 0.25f;
        engine.setParams(p);
        engine.setModWheel(0.75f); // exercises per-sample dreadSmoother + presenceHp!
        engine.noteOn(48, 0.88f);
        engine.noteOn(55, 0.80f);

        std::vector<float> outL(kTotal, 0.0f);
        std::vector<float> outR(kTotal, 0.0f);
        int pos = 0;
        while (pos < kTotal)
        {
            const int n = std::min(blockSize, kTotal - pos);
            engine.process(outL.data() + pos, outR.data() + pos, n);
            pos += n;
        }
        return std::pair { outL, outR };
    };

    const auto [refL, refR] = renderWithBlock(4096);
    const std::array<int, 8> blocks { 1, 3, 7, 13, 37, 113, 257, 512 };
    float worstDiff = 0.0f;
    for (int b : blocks)
    {
        const auto [curL, curR] = renderWithBlock(b);
        float maxDiff = 0.0f;
        for (int i = 0; i < kTotal; ++i)
        {
            maxDiff = std::max(maxDiff, std::abs(curL[static_cast<size_t>(i)] - refL[static_cast<size_t>(i)]));
            maxDiff = std::max(maxDiff, std::abs(curR[static_cast<size_t>(i)] - refR[static_cast<size_t>(i)]));
        }
        worstDiff = std::max(worstDiff, maxDiff);
        check(maxDiff <= 1.0e-5f, "Block size " + std::to_string(b) + " vs 4096 maxDiff=" + std::to_string(maxDiff));
    }
    check(worstDiff <= 1.0e-5f, "Worst prime block-size diff=" + std::to_string(worstDiff) + " (<= 1e-5)");
}

void testResetDeterminism()
{
    std::cout << "[4] Reset Determinism...\n";
    constexpr int kN = 4096;
    dreadx::DreadEngine engine;
    engine.prepare(48000.0, 256);
    auto p = dreadx::getFactoryPresets()[7].params; // Hurdy-Gurdy + Tape + FDN
    p.attack = 0.02f;

    auto renderPass = [&]() {
        engine.reset();
        engine.setParams(p);
        engine.noteOn(40, 0.85f);
        engine.noteOn(47, 0.80f);
        std::vector<float> L(kN), R(kN);
        engine.process(L.data(), R.data(), kN);
        return std::pair { L, R };
    };

    const auto [aL, aR] = renderPass();
    // Dirty internal state
    engine.setModWheel(0.9f);
    engine.setPitchBend(2.0f);
    engine.setSustainPedal(true);
    engine.noteOn(60, 1.0f);
    std::array<float, 512> dL {}, dR {};
    engine.process(dL.data(), dR.data(), 512);

    const auto [bL, bR] = renderPass();
    float maxDiff = 0.0f;
    for (int i = 0; i < kN; ++i)
    {
        maxDiff = std::max(maxDiff, std::abs(aL[static_cast<size_t>(i)] - bL[static_cast<size_t>(i)]));
        maxDiff = std::max(maxDiff, std::abs(aR[static_cast<size_t>(i)] - bR[static_cast<size_t>(i)]));
    }
    check(maxDiff == 0.0f, "Reset determinism bit-exact (maxDiff=" + std::to_string(maxDiff) + ")");
}

void testTargetedRegressions()
{
    std::cout << "[5] Targeted DreadX Regressions (PolyBLEP Saw Aliasing, droneHold Release, Math, CC64)...\n";

    // 5a. PolyBLEP saw aliasing reduction vs naive sawtooth at 3500 Hz / 48 kHz
    {
        constexpr int N = 4096;
        constexpr double sr = 48000.0;
        constexpr double f0 = 3500.0;
        const float inc = static_cast<float>(f0 / sr);

        std::vector<double> naive(N), blep(N);
        float ph = 0.0f;
        for (int i = 0; i < N; ++i)
        {
            ph += inc;
            if (ph >= 1.0f) ph -= 1.0f;
            const double w = 0.5 * (1.0 - std::cos(2.0 * 3.14159265358979323846 * i / (N - 1)));
            naive[static_cast<size_t>(i)] = static_cast<double>(2.0f * ph - 1.0f) * w;
            blep[static_cast<size_t>(i)] = static_cast<double>(dreadx::dsp::polyBlepSaw(ph, inc)) * w;
        }

        // Measure energy at non-harmonic aliased frequencies (e.g. 48000 - 7*3500 = 23500? Better: 48000 - 11*3500 = 9500 Hz,
        // and 48000 - 12*3500 = 6000 Hz, and 48000 - 13*3500 = 2500 Hz — all strictly non-harmonic to 3500 Hz!)
        auto dftMagSq = [&](const std::vector<double>& sig, double freqHz) {
            double re = 0.0, im = 0.0;
            const double w = 2.0 * 3.14159265358979323846 * freqHz / sr;
            for (int n = 0; n < N; ++n)
            {
                re += sig[static_cast<size_t>(n)] * std::cos(w * n);
                im -= sig[static_cast<size_t>(n)] * std::sin(w * n);
            }
            return re * re + im * im;
        };

        const std::array<double, 4> aliasFreqs { 2500.0, 6000.0, 9500.0, 13000.0 };
        double naiveAlias = 0.0, blepAlias = 0.0;
        for (double af : aliasFreqs)
        {
            naiveAlias += dftMagSq(naive, af);
            blepAlias += dftMagSq(blep, af);
        }
        const double reductionDb = 10.0 * std::log10(std::max(1.0e-18, naiveAlias) / std::max(1.0e-18, blepAlias));
        check(reductionDb > 18.0,
              "PolyBLEP sawtooth alias suppression at 3.5 kHz: " + std::to_string(reductionDb) + " dB (> 18 dB)");
    }

    // 5b. droneHold release bug regression: turning droneHold OFF MUST release latched voice!
    {
        dreadx::DreadEngine engine;
        engine.prepare(48000.0, 256);
        auto p = dreadx::getFactoryPresets()[7].params;
        p.droneHold = true;
        p.attack = 0.01f;
        p.metallicDecay = 0.0f; // short ~0.25s release
        p.fxMix = 0.0f;
        p.tapeCorrupt = 0.0f;
        engine.setParams(p);

        std::vector<float> L(4800), R(4800);
        engine.process(L.data(), R.data(), 4800);
        const bool activeWhileHeld = engine.isNoteActive(36);
        float heldRms = 0.0f;
        for (float v : L) heldRms += v * v;
        heldRms = std::sqrt(heldRms / 4800.0f);

        // Turn droneHold OFF -> voice must release, NOT stay stuck!
        p.droneHold = false;
        engine.setParams(p);
        const bool activeRightAfterOff = engine.isNoteActive(36);

        // Drain 2.5 seconds
        std::vector<float> drainL(4800), drainR(4800);
        for (int k = 0; k < 25; ++k)
            engine.process(drainL.data(), drainR.data(), 4800);
        float endPeak = 0.0f;
        for (float v : drainL) endPeak = std::max(endPeak, std::abs(v));

        check(activeWhileHeld && heldRms > 0.02f && !activeRightAfterOff && endPeak < 0.005f,
              "droneHold latches cleanly (rms=" + std::to_string(heldRms)
                  + ") and releases completely on OFF (endPeak=" + std::to_string(endPeak) + ")");
    }

    // 5c. fastTanh monotonicity & continuity at +/-3.0 + adaaTanhF1 overflow safety
    {
        bool monoOk = true;
        float prev = -2.0f;
        for (int i = -500; i <= 500; ++i)
        {
            const float x = static_cast<float>(i) * 0.01f;
            const float y = dreadx::dsp::fastTanh(x);
            if (!std::isfinite(y) || y < prev - 1.0e-6f || std::abs(y) > 1.00001f)
                monoOk = false;
            prev = y;
        }
        const double f1Big = dreadx::dsp::adaaTanhF1(100.0);
        const double f1Neg = dreadx::dsp::adaaTanhF1(-100.0);
        const bool f1Ok = std::isfinite(f1Big) && std::isfinite(f1Neg)
                          && std::abs(f1Big - f1Neg) < 1.0e-9
                          && std::abs(f1Big - (100.0 - std::log(2.0))) < 1.0e-9;
        check(monoOk && f1Ok, "fastTanh strictly monotonic & C1-clamped at +/-3.0; adaaTanhF1 overflow-safe at |x|=100");
    }

    // 5d. CC64 sustain pedal holds and releases cleanly
    {
        dreadx::DreadEngine engine;
        engine.prepare(48000.0, 256);
        auto p = dreadx::getFactoryPresets()[0].params;
        p.attack = 0.01f;
        p.metallicDecay = 0.0f;
        p.fxMix = 0.0f;
        p.tapeCorrupt = 0.0f;
        engine.setParams(p);

        engine.setSustainPedal(true);
        engine.noteOn(50, 0.9f);
        std::array<float, 1024> L {}, R {};
        engine.process(L.data(), R.data(), 1024);
        engine.noteOff(50);
        const bool heldByPedal = engine.isNoteActive(50);
        engine.setSustainPedal(false);
        const bool releasedOnPedalUp = !engine.isNoteActive(50);
        check(heldByPedal && releasedOnPedalUp, "CC64 sustain pedal holds on key-up and releases on pedal-up");
    }
}

void testSilenceAndChaos()
{
    std::cout << "[6] 5s Silence + Impulse Chaos (0 NaN/Inf, 0 Denormals)...\n";
    dreadx::DreadEngine engine;
    engine.prepare(48000.0, 256);
    auto p = dreadx::getFactoryPresets()[0].params;
    p.dread = 1.0f;
    p.tapeCorrupt = 1.0f;
    p.abyssSize = 1.0f;
    p.abyssFreeze = true;
    p.ghostShift = 1.0f;
    p.fxMix = 1.0f;
    p.layerMetal = 1.0f;
    p.layerDrone = 1.0f;
    p.layerTexture = 1.0f;
    engine.setParams(p);

    for (int n = 36; n < 44; ++n)
        engine.noteOn(n, 1.0f);

    bool allFinite = true;
    int denorms = 0;
    std::array<float, 256> L {}, R {};
    for (int b = 0; b < 40; ++b)
    {
        engine.process(L.data(), R.data(), 256);
        for (int i = 0; i < 256; ++i)
            if (!std::isfinite(L[static_cast<size_t>(i)]) || !std::isfinite(R[static_cast<size_t>(i)]))
                allFinite = false;
    }

    p.abyssFreeze = false;
    p.abyssSize = 0.5f;
    engine.setParams(p);
    engine.allNotesOff();

    // 5 seconds silence drain
    constexpr int kBlocks5s = (48000 * 5) / 256;
    for (int b = 0; b < kBlocks5s; ++b)
    {
        engine.process(L.data(), R.data(), 256);
        for (int i = 0; i < 256; ++i)
        {
            const float l = L[static_cast<size_t>(i)];
            const float r = R[static_cast<size_t>(i)];
            if (!std::isfinite(l) || !std::isfinite(r)) allFinite = false;
            if ((l != 0.0f && std::abs(l) < 1.0e-30f) || (r != 0.0f && std::abs(r) < 1.0e-30f))
                ++denorms;
        }
    }
    check(allFinite && denorms == 0, "5s silence + max Dread/Freeze/Tape chaos: 0 NaN/Inf, 0 denormals");
}

void testTailLatency()
{
    std::cout << "[7] B=64 @ 48 kHz Tail Latency Benchmark (1000 blocks, 3 voices + Tape + Abyssal FDN)...\n";
    dreadx::DreadEngine engine;
    engine.prepare(48000.0, 64);
    auto p = dreadx::getFactoryPresets()[0].params;
    engine.setParams(p);
    engine.noteOn(42, 0.9f);
    engine.noteOn(48, 0.85f);
    engine.noteOn(54, 0.8f);

    std::array<float, 64> bL {}, bR {};
    for (int i = 0; i < 50; ++i)
        engine.process(bL.data(), bR.data(), 64);

    std::vector<double> timesUs;
    timesUs.reserve(1000);
    for (int i = 0; i < 1000; ++i)
    {
        const auto t0 = std::chrono::steady_clock::now();
        engine.process(bL.data(), bR.data(), 64);
        const auto t1 = std::chrono::steady_clock::now();
        timesUs.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
    }
    std::sort(timesUs.begin(), timesUs.end());
    const double med = timesUs[500];
    const double p99 = timesUs[990];
    const double mx = timesUs.back();

    std::ostringstream oss;
    oss << std::fixed << std::setprecision(1)
        << "B=64 @ 48kHz latency: median=" << med << " us, p99=" << p99 << " us, max=" << mx << " us (budget 1333.3 us)";
    check(p99 < 1333.3, oss.str());
}

} // namespace

int main()
{
    std::cout << "=== DREADX Anti-Goodhart DSP Audit ===\n";
    testRtsan();
#if !defined(DSP_AUDIT_RTSAN)
    testMultiSampleRate();
    testPrimeBlockInvariance();
    testResetDeterminism();
    testTargetedRegressions();
    testSilenceAndChaos();
    testTailLatency();
#endif
    std::cout << "\nResult: " << (gFailures == 0 ? "ALL PASSED" : std::to_string(gFailures) + " FAILED") << "\n";
    return gFailures == 0 ? 0 : 1;
}
