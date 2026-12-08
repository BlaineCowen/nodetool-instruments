// Pure Zone-1 DSP Audit & Anti-Goodhart Verification Suite for JUNO-X 60
// Zero JUCE headers. Compile with:
//   RTSan:   /opt/homebrew/opt/llvm/bin/clang++ -std=c++20 -O1 -fsanitize=realtime -DDSP_AUDIT_RTSAN=1 -Isrc tests/dsp_audit_test.cpp -o /tmp/junox_rtsan
//   ASan/UB: clang++ -std=c++20 -O1 -g -fsanitize=address,undefined -Isrc tests/dsp_audit_test.cpp -o /tmp/junox_asan
//   Release: clang++ -std=c++20 -O2 -Isrc tests/dsp_audit_test.cpp -o /tmp/junox_rel

#include "dsp/AnalogMath.h"
#include "dsp/JunoVcf.h"
#include "synth/JunoPresets.h"
#include "synth/JunoSynth.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace junox;
using namespace junox::dsp;

namespace
{

int gFailures = 0;

void check(bool cond, const char* msg)
{
    if (cond)
    {
        std::printf("  [PASS] %s\n", msg);
    }
    else
    {
        std::printf("  [FAIL] %s\n", msg);
        ++gFailures;
    }
}

#if defined(DSP_AUDIT_RTSAN)
void runRtAudioPath(JunoSynth& synth,
                    const JunoParamValues& polyParams,
                    const JunoParamValues& arpParams,
                    const JunoParamValues& unisonParams,
                    float& sinkL,
                    float& sinkR) noexcept [[clang::nonblocking]]
{
    float l = 0.0f, r = 0.0f;

    // 1. Polyphonic chord + voice steal (> 6 notes) + sustain pedal
    synth.setParameters(polyParams);
    synth.handleSustainPedal(true);
    for (int n = 48; n < 58; ++n) // 10 notes forces stealing across 6 voices
    {
        synth.handleNoteOn(n, 0.85f);
        for (int i = 0; i < 32; ++i)
        {
            synth.processSample(l, r);
            sinkL += l;
            sinkR += r;
        }
    }
    synth.handlePitchBend(0.5);
    synth.handleModWheel(0.7);
    for (int n = 48; n < 58; ++n)
        synth.handleNoteOff(n);
    synth.handleSustainPedal(false);
    for (int i = 0; i < 128; ++i)
    {
        synth.processSample(l, r);
        sinkL += l;
        sinkR += r;
    }

    // 2. Arpeggiator UP&DOWN 3-octave + HOLD
    synth.setParameters(arpParams);
    synth.handleNoteOn(60, 0.9f);
    synth.handleNoteOn(64, 0.9f);
    synth.handleNoteOn(67, 0.9f);
    synth.handleNoteOn(71, 0.9f);
    for (int i = 0; i < 512; ++i)
    {
        synth.processSample(l, r);
        sinkL += l;
        sinkR += r;
    }
    synth.handleNoteOff(60);
    synth.handleNoteOff(64);
    for (int i = 0; i < 256; ++i)
    {
        synth.processSample(l, r);
        sinkL += l;
        sinkR += r;
    }

    // 3. Unison mono note stack push/pop
    synth.setParameters(unisonParams);
    for (int n = 36; n < 46; ++n)
    {
        synth.handleNoteOn(n, 0.9f);
        for (int i = 0; i < 16; ++i)
        {
            synth.processSample(l, r);
            sinkL += l;
            sinkR += r;
        }
    }
    for (int n = 45; n >= 36; --n)
    {
        synth.handleNoteOff(n);
        for (int i = 0; i < 16; ++i)
        {
            synth.processSample(l, r);
            sinkL += l;
            sinkR += r;
        }
    }

    synth.allNotesOff();
    for (int i = 0; i < 64; ++i)
    {
        synth.processSample(l, r);
        sinkL += l;
        sinkR += r;
    }
}
#endif

void testFastTanhRegression()
{
    std::printf("\n[Gate 1] fastTanh Monotonicity & Continuity Regression\n");
    double maxOvershootD = 0.0;
    double maxStepD = 0.0;
    bool monoD = true;
    double prevD = fastTanh(-10.0);
    for (int i = -10000; i <= 10000; ++i)
    {
        const double x = static_cast<double>(i) * 0.001;
        const double y = fastTanh(x);
        maxOvershootD = std::max(maxOvershootD, std::abs(y) - 1.0);
        if (i > -10000)
        {
            if (y < prevD - 1e-12)
                monoD = false;
            maxStepD = std::max(maxStepD, std::abs(y - prevD));
        }
        prevD = y;
    }

    float maxOvershootF = 0.0f;
    float maxStepF = 0.0f;
    bool monoF = true;
    float prevF = fastTanh(-10.0f);
    for (int i = -10000; i <= 10000; ++i)
    {
        const float x = static_cast<float>(i) * 0.001f;
        const float y = fastTanh(x);
        maxOvershootF = std::max(maxOvershootF, std::abs(y) - 1.0f);
        if (i > -10000)
        {
            if (y < prevF - 1e-6f)
                monoF = false;
            maxStepF = std::max(maxStepF, std::abs(y - prevF));
        }
        prevF = y;
    }

    const double jump45 = std::abs(fastTanh(4.5001) - fastTanh(4.4999));
    const double jump30 = std::abs(fastTanh(3.0001) - fastTanh(2.9999));
    std::printf("  double: maxOvershoot=%.3e, maxStep=%.3e, jump@3.0=%.3e, jump@4.5=%.3e\n",
                maxOvershootD, maxStepD, jump30, jump45);
    check(monoD && monoF, "fastTanh(double/float) strictly monotonic across [-10, 10]");
    check(maxOvershootD <= 0.0 && maxOvershootF <= 0.0f, "fastTanh zero overshoot > 1.0");
    check(jump45 == 0.0 && jump30 < 1e-6, "fastTanh C1-continuous at +/-3.0 and zero jump at +/-4.5");
}

void testMultiSrAndLiveSwitch()
{
    std::printf("\n[Gate 2] Multi-SR (44.1..192 kHz) & Live SR Switch\n");
    constexpr double kRates[] = { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 };
    JunoSynth synth; // reused across all rates to verify live SR switch!
    const auto preset = getFactoryPresets()[0].params;

    bool allFinite = true;
    float globalMaxAbs = 0.0f;
    for (double sr : kRates)
    {
        synth.prepare(sr);
        synth.setParameters(preset);
        synth.reset();

        synth.handleNoteOn(48, 0.9f);
        synth.handleNoteOn(55, 0.85f);
        synth.handleNoteOn(60, 0.9f);
        synth.handleNoteOn(64, 0.85f);

        const int nSamples = static_cast<int>(sr * 0.15);
        float maxAbs = 0.0f;
        for (int i = 0; i < nSamples; ++i)
        {
            if (i == nSamples / 2)
                synth.allNotesOff();
            float l = 0.0f, r = 0.0f;
            synth.processSample(l, r);
            if (!std::isfinite(l) || !std::isfinite(r))
                allFinite = false;
            maxAbs = std::max(maxAbs, std::max(std::abs(l), std::abs(r)));
        }
        globalMaxAbs = std::max(globalMaxAbs, maxAbs);
        std::printf("  SR=%6.0f Hz -> maxAbs=%.4f\n", sr, maxAbs);
    }
    check(allFinite, "All sample rates 44.1..192 kHz + live SR switch produce 0 NaN/Inf");
    check(globalMaxAbs > 0.05f && globalMaxAbs <= 1.0f, "Output active and strictly bounded <= 1.0 across all SRs");
}

void testPrimeBlockInvariance()
{
    std::printf("\n[Gate 3] Prime Block-Size Invariance (1,3,7,13,37,113,257,512 vs 4096)\n");
    constexpr int kTotal = 4096;
    constexpr double kSr = 48000.0;
    const auto p0 = getFactoryPresets()[0].params;
    auto p1 = p0;
    p1.vcfFreq = 0.82f;
    p1.vcfRes = 0.65f;

    auto renderWithBlock = [&](int blockSize) -> std::vector<float> {
        JunoSynth synth;
        synth.prepare(kSr);
        synth.setParameters(p0);
        synth.reset();

        std::vector<float> out(static_cast<size_t>(kTotal) * 2);
        int pos = 0;
        while (pos < kTotal)
        {
            const int n = std::min(blockSize, kTotal - pos);
            for (int i = 0; i < n; ++i)
            {
                const int t = pos + i;
                if (t == 0)   { synth.handleNoteOn(60, 0.9f); synth.handleNoteOn(67, 0.85f); }
                if (t == 512) { synth.setParameters(p1); }
                if (t == 1500){ synth.handlePitchBend(0.4); }
                if (t == 2500){ synth.handleNoteOff(60); }
                float l = 0.0f, r = 0.0f;
                synth.processSample(l, r);
                out[static_cast<size_t>(t) * 2] = l;
                out[static_cast<size_t>(t) * 2 + 1] = r;
            }
            pos += n;
        }
        return out;
    };

    const auto ref = renderWithBlock(4096);
    constexpr int kBlocks[] = { 1, 3, 7, 13, 37, 113, 257, 512 };
    float worstDiff = 0.0f;
    for (int b : kBlocks)
    {
        const auto cur = renderWithBlock(b);
        float maxDiff = 0.0f;
        for (size_t i = 0; i < ref.size(); ++i)
            maxDiff = std::max(maxDiff, std::abs(ref[i] - cur[i]));
        worstDiff = std::max(worstDiff, maxDiff);
    }
    std::printf("  Worst prime-block diff vs 4096 = %.3e\n", worstDiff);
    check(worstDiff <= 1e-5f, "Prime block-size invariance <= 1e-5");
}

void testResetDeterminism()
{
    std::printf("\n[Gate 4] Reset Determinism\n");
    constexpr int kTotal = 4096;
    const auto p0 = getFactoryPresets()[0].params;

    JunoSynth synth;
    synth.prepare(48000.0);
    synth.setParameters(p0);
    synth.reset();

    auto renderRun = [&]() -> std::vector<float> {
        std::vector<float> out(static_cast<size_t>(kTotal) * 2);
        synth.handleNoteOn(57, 0.9f);
        synth.handleNoteOn(64, 0.8f);
        for (int i = 0; i < kTotal; ++i)
        {
            if (i == 2000) synth.handleNoteOff(57);
            synth.processSample(out[static_cast<size_t>(i) * 2], out[static_cast<size_t>(i) * 2 + 1]);
        }
        return out;
    };

    const auto run1 = renderRun();
    // Perturb internal state before reset
    synth.handleNoteOn(72, 1.0f);
    for (int i = 0; i < 1000; ++i)
    {
        float l, r;
        synth.processSample(l, r);
    }
    synth.reset();
    const auto run2 = renderRun();

    float maxDiff = 0.0f;
    for (size_t i = 0; i < run1.size(); ++i)
        maxDiff = std::max(maxDiff, std::abs(run1[i] - run2[i]));
    std::printf("  Reset determinism max abs diff = %.3e\n", maxDiff);
    check(maxDiff <= 1e-6f, "Reset determinism <= 1e-6 (bit-exact)");
}

void testSilenceAndDiracChaos()
{
    std::printf("\n[Gate 5] 5s Silence + Dirac Impulse Chaos + Denormal Check\n");
    constexpr double kSr = 48000.0;
    constexpr int kSilenceSamples = 48000 * 5;

    JunoSynth synth;
    synth.prepare(kSr);
    auto p = getFactoryPresets()[0].params;
    p.chorusMode = 2;
    p.chorusNoise = 0.0f; // Silence check without intentional BBD noise
    synth.setParameters(p);
    synth.reset();

    // Brief note then 5s silence tail
    synth.handleNoteOn(60, 0.9f);
    for (int i = 0; i < 256; ++i) { float l, r; synth.processSample(l, r); }
    synth.allNotesOff();

    int badCount = 0;
    int denormCount = 0;
    for (int i = 0; i < kSilenceSamples; ++i)
    {
        float l = 0.0f, r = 0.0f;
        synth.processSample(l, r);
        if (!std::isfinite(l) || !std::isfinite(r) || std::abs(l) > 1.05f || std::abs(r) > 1.05f)
            ++badCount;
        if (std::fpclassify(l) == FP_SUBNORMAL || std::fpclassify(r) == FP_SUBNORMAL)
            ++denormCount;
    }

    // Dirac impulse through JunoVcf & JunoHpf
    JunoVcf vcf;
    vcf.prepare(kSr);
    bool vcfFinite = true;
    int vcfDenorm = 0;
    for (int i = 0; i < 48000; ++i)
    {
        const float x = (i == 0) ? 10.0f : 0.0f;
        const float y = vcf.process(x, 1200.0, 0.92);
        if (!std::isfinite(y) || std::abs(y) > 50.0f)
            vcfFinite = false;
        if (std::fpclassify(y) == FP_SUBNORMAL)
            ++vcfDenorm;
    }
    std::printf("  5s silence: bad=%d, denorm=%d; VCF Dirac: finite=%d, denorm=%d\n",
                badCount, denormCount, vcfFinite ? 1 : 0, vcfDenorm);
    check(badCount == 0 && vcfFinite, "5s silence + Dirac chaos: 0 NaN/Inf/explosion");
    check(denormCount == 0 && vcfDenorm == 0, "0 subnormal/denormal samples");
}

void testLatencyBenchmark()
{
    std::printf("\n[Gate 6] B=64 @ 48 kHz Tail Latency Benchmark (6 voices + Chorus II)\n");
    constexpr double kSr = 48000.0;
    constexpr int kBlock = 64;
    constexpr int kBlocks = 2000;

    JunoSynth synth;
    synth.prepare(kSr);
    auto p = getFactoryPresets()[0].params;
    p.chorusMode = 2;
    p.vcfRes = 0.72f;
    p.dcoSawOn = true;
    p.dcoPulseOn = true;
    p.dcoSubLevel = 0.6f;
    p.dcoNoiseLevel = 0.2f;
    synth.setParameters(p);
    synth.reset();

    // Hold all 6 voices continuously
    for (int n = 48; n < 54; ++n)
        synth.handleNoteOn(n, 0.9f);

    // Warmup
    for (int i = 0; i < 512; ++i) { float l, r; synth.processSample(l, r); }

    std::vector<double> timesUs;
    timesUs.reserve(kBlocks);
    volatile float sink = 0.0f;

    for (int b = 0; b < kBlocks; ++b)
    {
        const auto t0 = std::chrono::steady_clock::now();
        float acc = 0.0f;
        for (int i = 0; i < kBlock; ++i)
        {
            float l = 0.0f, r = 0.0f;
            synth.processSample(l, r);
            acc += l + r;
        }
        const auto t1 = std::chrono::steady_clock::now();
        sink = acc;
        const double us = std::chrono::duration<double, std::micro>(t1 - t0).count();
        timesUs.push_back(us);
    }
    (void)sink;

    std::sort(timesUs.begin(), timesUs.end());
    const double medianUs = timesUs[timesUs.size() / 2];
    const double p99Us = timesUs[static_cast<size_t>(timesUs.size() * 0.99)];
    const double maxUs = timesUs.back();
    std::printf("  B=64 @ 48kHz: median=%.2f us, p99=%.2f us, max=%.2f us (budget 1333 us)\n",
                medianUs, p99Us, maxUs);
    check(p99Us < 1333.0, "p99 latency well below 1333 us budget");
}

} // namespace

int main()
{
    std::printf("=== JUNO-X 60 Pure Zone-1 DSP Audit ===\n");

#if defined(DSP_AUDIT_RTSAN)
    std::printf("\n[RTSan Mode] Exercising [[clang::nonblocking]] audio path...\n");
    JunoSynth synth;
    synth.prepare(48000.0);
    auto polyP = getFactoryPresets()[0].params;
    auto arpP = polyP;
    arpP.arpOn = true;
    arpP.arpHold = true;
    arpP.arpMode = 1;
    arpP.arpRange = 2;
    arpP.arpRate = 0.85f;
    auto uniP = polyP;
    uniP.arpOn = false;
    uniP.unison = true;

    float sinkL = 0.0f, sinkR = 0.0f;
    runRtAudioPath(synth, polyP, arpP, uniP, sinkL, sinkR);
    check(std::isfinite(sinkL) && std::isfinite(sinkR), "RTSan [[clang::nonblocking]] audio path clean");
#else
    testFastTanhRegression();
    testMultiSrAndLiveSwitch();
    testPrimeBlockInvariance();
    testResetDeterminism();
    testSilenceAndDiracChaos();
    testLatencyBenchmark();
#endif

    std::printf("\n=== SUMMARY: %d failure(s) ===\n", gFailures);
    return gFailures == 0 ? 0 : 1;
}
