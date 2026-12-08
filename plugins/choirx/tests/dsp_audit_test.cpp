#include "synth/ChoirPresets.h"
#include "synth/ChoirSynth.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <numeric>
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

void rtsanAudioCallback(choirx::ChoirSynth& synth,
                        const choirx::SynthParams& pA,
                        const choirx::SynthParams& pB,
                        float* outL,
                        float* outR,
                        int blockSize) noexcept AUDIT_NONBLOCKING
{
    synth.setParams(pA);
    synth.setSustainPedal(true);
    for (int n = 48; n < 64; ++n) // 16 notes -> forces voice stealing past 12 voices
        synth.noteOn(n, 0.85f);
    synth.processBlock(outL, outR, blockSize);

    // Release notes while sustain pedal is held (populates sustainedNotes array)
    for (int n = 48; n < 64; ++n)
        synth.noteOff(n);
    synth.setPitchBend(0.5f);
    synth.setModWheel(0.9f);
    synth.setExpression(0.8f);
    synth.processBlock(outL, outR, blockSize);

    // Release sustain pedal -> must drain sustainedNotes with ZERO heap allocation
    synth.setSustainPedal(false);
    synth.setParams(pB); // switch to legato -> triggers forceReleaseQuick()
    synth.noteOn(67, 0.9f);
    synth.processBlock(outL, outR, blockSize);

    synth.allNotesOff();
    synth.processBlock(outL, outR, blockSize);
}

void testRtsan()
{
    std::cout << "[1] RTSan / Non-Blocking Real-Time Hot Path...\n";
    choirx::ChoirSynth synth;
    synth.prepare(48000.0);

    const auto& presets = choirx::getFactoryPresets();
    auto pA = presets[0].params;
    auto pB = presets[0].params;
    pB.legato = true;
    pB.vowelX = 0.85f;
    pB.vowelY = 0.25f;
    pB.reverbMix = 0.5f;

    std::array<float, 64> bufL {};
    std::array<float, 64> bufR {};

    rtsanAudioCallback(synth, pA, pB, bufL.data(), bufR.data(), 64);

    bool finite = true;
    for (int i = 0; i < 64; ++i)
        if (!std::isfinite(bufL[static_cast<size_t>(i)]) || !std::isfinite(bufR[static_cast<size_t>(i)]))
            finite = false;

    check(finite, "Audio hot-path (16-note steal, CC64 on/off, legato quick-release, bend/CC1/CC11) non-blocking & finite");
}

void testMultiSampleRate()
{
    std::cout << "[2] Multi-SR Sweep (44.1, 48, 88.2, 96, 192 kHz) + Live SR Switch...\n";
    const std::array<double, 5> rates { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 };
    const auto& presets = choirx::getFactoryPresets();

    for (double sr : rates)
    {
        choirx::ChoirSynth synth;
        synth.prepare(sr);
        auto p = presets[0].params;
        p.attack = 0.03f;
        p.shimmer = 0.35f;
        synth.setParams(p);

        const int holdSamples = static_cast<int>(sr * 0.25);
        const int tailSamples = static_cast<int>(sr * 0.15);
        synth.noteOn(48, 0.85f);
        synth.noteOn(55, 0.85f);
        synth.noteOn(64, 0.85f);

        bool allFinite = true;
        float peak = 0.0f;
        double sumSq = 0.0;
        for (int i = 0; i < holdSamples + tailSamples; ++i)
        {
            if (i == holdSamples)
            {
                synth.noteOff(48);
                synth.noteOff(55);
                synth.noteOff(64);
            }
            float l = 0.0f, r = 0.0f;
            synth.processSample(l, r);
            if (!std::isfinite(l) || !std::isfinite(r)) allFinite = false;
            peak = std::max(peak, std::max(std::abs(l), std::abs(r)));
            sumSq += 0.5 * (static_cast<double>(l) * l + static_cast<double>(r) * r);
        }
        const double rms = std::sqrt(sumSq / std::max(1, holdSamples + tailSamples));
        check(allFinite && rms > 0.005 && peak <= 1.0f,
              "SR=" + std::to_string(static_cast<int>(sr)) + " Hz (rms=" + std::to_string(rms)
                  + ", peak=" + std::to_string(peak) + ")");
    }

    // Live SR switch on the same instance
    {
        choirx::ChoirSynth synth;
        auto p = presets[0].params;
        p.attack = 0.02f;
        bool ok = true;
        for (double sr : std::array<double, 3>{ 44100.0, 192000.0, 48000.0 })
        {
            synth.prepare(sr);
            synth.setParams(p);
            synth.noteOn(60, 0.9f);
            float peak = 0.0f;
            for (int i = 0; i < static_cast<int>(sr * 0.1); ++i)
            {
                float l = 0.0f, r = 0.0f;
                synth.processSample(l, r);
                if (!std::isfinite(l) || !std::isfinite(r)) ok = false;
                peak = std::max(peak, std::max(std::abs(l), std::abs(r)));
            }
            if (peak < 0.01f || peak > 1.0f) ok = false;
        }
        check(ok, "Live SR switch 44.1 -> 192 -> 48 kHz clean, finite, audible");
    }
}

void testPrimeBlockInvariance()
{
    std::cout << "[3] Prime Block-Size Invariance (1, 3, 7, 13, 37, 113, 257, 512 vs 4096)...\n";
    constexpr int kTotal = 4096;
    const auto& presets = choirx::getFactoryPresets();

    auto renderWithBlock = [&](int blockSize) {
        choirx::ChoirSynth synth;
        synth.prepare(48000.0);
        auto p = presets[0].params;
        p.attack = 0.02f;
        p.shimmer = 0.25f;
        synth.setParams(p);
        synth.noteOn(52, 0.85f);
        synth.noteOn(60, 0.85f);
        synth.noteOn(67, 0.85f);

        std::vector<float> outL(kTotal, 0.0f);
        std::vector<float> outR(kTotal, 0.0f);

        int pos = 0;
        while (pos < kTotal)
        {
            const int n = std::min(blockSize, kTotal - pos);
            synth.processBlock(outL.data() + pos, outR.data() + pos, n);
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
    choirx::ChoirSynth synth;
    synth.prepare(48000.0);
    auto p = choirx::getFactoryPresets()[0].params;
    p.attack = 0.02f;

    auto renderPass = [&]() {
        synth.reset();
        synth.setParams(p);
        synth.noteOn(57, 0.85f);
        synth.noteOn(64, 0.85f);
        std::vector<float> L(kN), R(kN);
        synth.processBlock(L.data(), R.data(), kN);
        return std::pair { L, R };
    };

    const auto [aL, aR] = renderPass();
    // Dirty state before second pass
    synth.setPitchBend(0.8f);
    synth.setModWheel(0.2f);
    synth.setSustainPedal(true);
    synth.noteOn(72, 1.0f);
    std::array<float, 256> dummyL {}, dummyR {};
    synth.processBlock(dummyL.data(), dummyR.data(), 256);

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
    std::cout << "[5] Targeted ChoirX Regressions (CC64, Quick Steal Release, Glottal Continuity)...\n";

    // 5a. Sustain pedal holds notes and releases cleanly on pedal up
    {
        choirx::ChoirSynth synth;
        synth.prepare(48000.0);
        auto p = choirx::getFactoryPresets()[0].params;
        p.attack = 0.01f;
        p.release = 0.05f;
        p.reverbMix = 0.0f;
        synth.setParams(p);

        synth.setSustainPedal(true);
        synth.noteOn(60, 0.9f);
        synth.noteOn(64, 0.9f);
        std::array<float, 1024> bL {}, bR {};
        synth.processBlock(bL.data(), bR.data(), 1024);

        // Key off while pedal is held -> must stay sustained
        synth.noteOff(60);
        synth.noteOff(64);
        for (int k = 0; k < 20; ++k)
            synth.processBlock(bL.data(), bR.data(), 1024);
        float sustainedRms = 0.0f;
        for (float v : bL) sustainedRms += v * v;
        sustainedRms = std::sqrt(sustainedRms / 1024.0f);

        // Release sustain pedal -> must decay to near zero within 0.35 s
        synth.setSustainPedal(false);
        for (int k = 0; k < 18; ++k)
            synth.processBlock(bL.data(), bR.data(), 1024);
        float releasedPeak = 0.0f;
        for (float v : bL) releasedPeak = std::max(releasedPeak, std::abs(v));

        check(sustainedRms > 0.02f && releasedPeak < 0.005f,
              "CC64 sustain holds (rms=" + std::to_string(sustainedRms)
                  + ") and releases cleanly on pedal up (peak=" + std::to_string(releasedPeak) + ")");
    }

    // 5b. forceReleaseQuick() decays rapidly (~5ms) even with 5.0s release param
    {
        choirx::ChoirVoice voice;
        voice.prepare(48000.0, 0);
        auto p = choirx::getFactoryPresets()[0].params;
        p.attack = 0.01f;
        p.release = 5.0f; // 5-second normal release!
        voice.noteOn(60, 0.9f, 1, false, p);

        float l = 0, r = 0, vx = 0.5f, vy = 0.5f;
        for (int i = 0; i < 2000; ++i)
            voice.processSample(p, 0.8f, 0.8f, 0.0f, 0.8f, 0.0f, 0.0f, l, r, vx, vy);
        const float envBefore = voice.getEnvValue();

        voice.forceReleaseQuick();
        // Advance 10 ms (480 samples) -> must drop below -40 dB (0.01) or go idle!
        for (int i = 0; i < 480; ++i)
            voice.processSample(p, 0.8f, 0.8f, 0.0f, 0.8f, 0.0f, 0.0f, l, r, vx, vy);
        const float envAfter10ms = voice.getEnvValue();

        check(envBefore > 0.5f && envAfter10ms < 0.01f,
              "forceReleaseQuick() decays in ~5ms despite 5s release (before=" + std::to_string(envBefore)
                  + ", after10ms=" + std::to_string(envAfter10ms) + ")");
    }

    // 5c. Voice-steal anti-click fade: 16 notes on 12 voices produces smooth transition
    {
        choirx::ChoirSynth synth;
        synth.prepare(48000.0);
        auto p = choirx::getFactoryPresets()[0].params;
        p.attack = 0.01f;
        p.reverbMix = 0.0f;
        p.ensembleSizeIdx = 1;
        synth.setParams(p);

        for (int n = 48; n < 60; ++n)
            synth.noteOn(n, 0.9f);
        float prevL = 0.0f, prevR = 0.0f;
        for (int i = 0; i < 4800; ++i)
            synth.processSample(prevL, prevR);

        // Steal 4 voices immediately and inspect maximum sample-to-sample jump over next 64 samples
        synth.noteOn(62, 0.9f);
        synth.noteOn(65, 0.9f);
        synth.noteOn(69, 0.9f);
        synth.noteOn(72, 0.9f);

        float maxDelta = 0.0f;
        bool allFinite = true;
        for (int i = 0; i < 256; ++i)
        {
            float l = 0.0f, r = 0.0f;
            synth.processSample(l, r);
            if (!std::isfinite(l) || !std::isfinite(r)) allFinite = false;
            maxDelta = std::max(maxDelta, std::max(std::abs(l - prevL), std::abs(r - prevR)));
            prevL = l;
            prevR = r;
        }
        check(allFinite && maxDelta < 0.35f,
              "Voice steal anti-click fade bounded (max sample delta=" + std::to_string(maxDelta) + ")");
    }
}

void testSilenceAndChaos()
{
    std::cout << "[6] 5s Silence + Impulse Chaos (0 NaN/Inf, Denormal-Free)...\n";
    choirx::ChoirSynth synth;
    synth.prepare(48000.0);
    auto p = choirx::getFactoryPresets()[0].params;
    p.ensembleSizeIdx = 3; // 8 singers
    p.spaceMode = choirx::SpaceMode::Abyss;
    p.reverbSize = 1.0f;
    p.shimmer = 1.0f;
    p.reverbMix = 1.0f;
    p.attack = 0.01f;
    p.release = 0.05f;
    synth.setParams(p);

    // Burst chaos: 12 voices + extreme parameter flips
    for (int n = 36; n < 48; ++n)
        synth.noteOn(n, 1.0f);

    bool allFinite = true;
    int nonZeroAfterSilence = 0;
    for (int i = 0; i < 4800; ++i)
    {
        if (i == 2400)
        {
            p.vowelX = 1.0f; p.vowelY = 0.0f; p.tractShift = 0.4f;
            synth.setParams(p);
        }
        float l = 0.0f, r = 0.0f;
        synth.processSample(l, r);
        if (!std::isfinite(l) || !std::isfinite(r)) allFinite = false;
    }

    synth.allNotesOff();
    // 5 seconds silence drain
    constexpr int k5s = 48000 * 5;
    float tailMax = 0.0f;
    for (int i = 0; i < k5s; ++i)
    {
        float l = 0.0f, r = 0.0f;
        synth.processSample(l, r);
        if (!std::isfinite(l) || !std::isfinite(r)) allFinite = false;
        if (i >= k5s - 1000)
        {
            tailMax = std::max(tailMax, std::max(std::abs(l), std::abs(r)));
            if ((l != 0.0f && std::abs(l) < 1.0e-30f) || (r != 0.0f && std::abs(r) < 1.0e-30f))
                ++nonZeroAfterSilence;
        }
    }
    check(allFinite && nonZeroAfterSilence == 0,
          "5s silence + Abyss/Shimmer chaos finite & denormal-free (endPeak=" + std::to_string(tailMax) + ")");
}

void testTailLatency()
{
    std::cout << "[7] B=64 @ 48 kHz Tail Latency Benchmark (1000 blocks, 4 voices x 4 singers + Cathedral)...\n";
    choirx::ChoirSynth synth;
    synth.prepare(48000.0);
    auto p = choirx::getFactoryPresets()[0].params;
    p.ensembleSizeIdx = 2; // Symphonic 4 singers
    p.shimmer = 0.2f;
    synth.setParams(p);
    synth.noteOn(48, 0.85f);
    synth.noteOn(55, 0.85f);
    synth.noteOn(60, 0.85f);
    synth.noteOn(64, 0.85f);

    std::array<float, 64> bL {}, bR {};
    // Warm up
    for (int i = 0; i < 50; ++i)
        synth.processBlock(bL.data(), bR.data(), 64);

    std::vector<double> timesUs;
    timesUs.reserve(1000);
    for (int i = 0; i < 1000; ++i)
    {
        const auto t0 = std::chrono::steady_clock::now();
        synth.processBlock(bL.data(), bR.data(), 64);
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
    std::cout << "=== CHOIRX Anti-Goodhart DSP Audit ===\n";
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
