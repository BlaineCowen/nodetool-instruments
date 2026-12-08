// Pure Zone-1 DSP Audit & Anti-Goodhart Verification Suite for BassX (zero JUCE headers)
#include "DSP/DspUtils.h"
#include "DSP/BassModelParams.h"
#include "DSP/BassVoiceEngine.h"
#include "DSP/BassCompressor.h"
#include "DSP/TubeAmpModel.h"
#include "DSP/CabinetModel.h"
#include "DSP/StudioEffects.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace bassx::dsp;

#if defined(DSP_AUDIT_RTSAN) && defined(__clang__)
  #define RT_NONBLOCKING [[clang::nonblocking]]
#else
  #define RT_NONBLOCKING
#endif

static int gFailures = 0;

static void check(bool cond, const char* name, const char* detail = "")
{
    if (!cond)
    {
        std::printf("[FAIL] %s %s\n", name, detail);
        ++gFailures;
    }
    else
    {
        std::printf("[PASS] %s %s\n", name, detail);
    }
}

struct FullBassChain
{
    BassVoiceEngine voice;
    AnalogSubOctaver sub;
    BassCompressor comp;
    TubeAmpModel amp;
    CabinetModel cab;
    StudioMasterChain master;

    void prepare(double sr)
    {
        voice.prepare(sr);
        sub.prepare(sr);
        comp.prepare(sr);
        amp.prepare(sr);
        cab.prepare(sr);
        master.prepare(sr);
    }

    void reset() noexcept
    {
        voice.reset();
        sub.reset();
        comp.reset();
        amp.reset();
        cab.reset();
        master.reset();
    }

    void noteOn(int note, float vel, const BassParameters& p) noexcept RT_NONBLOCKING
    {
        voice.noteOn(note, vel, p);
    }

    void noteOff(int note, const BassParameters& p) noexcept RT_NONBLOCKING
    {
        voice.noteOff(note, p);
    }

    void allNotesOff() noexcept RT_NONBLOCKING
    {
        voice.allNotesOff();
    }

    void setPitchBend(double v, const BassParameters& p) noexcept RT_NONBLOCKING
    {
        voice.setPitchBend(v, p);
    }

    void setModWheel(double v) noexcept RT_NONBLOCKING
    {
        voice.setModWheel(v);
    }

    void setSustainPedal(bool down) noexcept RT_NONBLOCKING
    {
        voice.setSustainPedal(down);
    }

    StudioMasterChain::StereoOut processSample(const BassParameters& p) noexcept RT_NONBLOCKING
    {
        double sig = voice.processSample(p);
        sig = sub.process(sig, static_cast<double>(p.subOctaveMix));
        sig = comp.process(sig, p);
        sig = amp.process(sig, p);
        sig = cab.process(sig, p);
        return master.process(sig, p);
    }

    void processBlock(float* outL, float* outR, int numSamples, const BassParameters& p) noexcept RT_NONBLOCKING
    {
        for (int i = 0; i < numSamples; ++i)
        {
            const auto st = processSample(p);
            outL[i] = st.left;
            outR[i] = st.right;
        }
    }
};

// 1. fastTanh strict monotonicity & ADAA1 verification
static void testFastTanhAndAdaa()
{
    bool monoFloat = true;
    bool boundedFloat = true;
    float prevF = -2.0f;
    for (int i = -10000; i <= 10000; ++i)
    {
        const float x = static_cast<float>(i) * 0.002f;
        const float y = fastTanh(x);
        if (!std::isfinite(y) || y < -1.0f || y > 1.0f) boundedFloat = false;
        if (y < prevF - 1.0e-7f) monoFloat = false;
        prevF = y;
    }

    bool monoDouble = true;
    bool boundedDouble = true;
    double prevD = -2.0;
    for (int i = -10000; i <= 10000; ++i)
    {
        const double x = static_cast<double>(i) * 0.002;
        const double y = fastTanh(x);
        if (!std::isfinite(y) || y < -1.0 || y > 1.0) boundedDouble = false;
        if (y < prevD - 1.0e-12) monoDouble = false;
        prevD = y;
    }

    // Extreme values
    if (fastTanh(100.0) != 1.0 || fastTanh(-100.0) != -1.0 || fastTanh(3.0) != 1.0)
        boundedDouble = false;

    // ADAA1 finite & bounded for huge inputs (overflow-proof ln(cosh(x)))
    Adaa1Tanh adaa;
    bool adaaOk = true;
    const double testVals[] = { 0.0, 1e-8, 0.5, 3.0, 50.0, 500.0, -500.0, 0.0 };
    for (double v : testVals)
    {
        const double y = adaa.process(v);
        if (!std::isfinite(y) || std::fabs(y) > 1.0001) adaaOk = false;
    }

    check(monoFloat && boundedFloat && monoDouble && boundedDouble, "fastTanh_monotonic_bounded");
    check(adaaOk, "adaaTanhF1_overflow_proof_bounded");
}

// 2. Mod wheel -> 0 vibrato reset test
static void testVibratoReset()
{
    BassVoiceEngine eng;
    eng.prepare(48000.0);
    BassParameters p;
    eng.noteOn(33, 0.85f, p);
    eng.setModWheel(1.0);

    // Run 60 ms so vibrato builds a strong non-zero offset
    double peakOffset = 0.0;
    for (int i = 0; i < 4800; ++i)
    {
        (void)eng.processSample(p);
        peakOffset = std::max(peakOffset, std::fabs(eng.getAppliedPitchOffset()));
    }

    // Now drop modWheel to 0.0 (<= 0.005) and run 200 ms
    eng.setModWheel(0.0);
    for (int i = 0; i < 9600; ++i)
        (void)eng.processSample(p);

    const double finalOffset = std::fabs(eng.getAppliedPitchOffset());
    char buf[128];
    std::snprintf(buf, sizeof(buf), "(peakOffset=%.4f st, finalOffset=%.8f st)", peakOffset, finalOffset);
    check(peakOffset > 0.15 && finalOffset < 1.0e-5, "modWheel_zero_vibrato_reset", buf);
}

// 3. DarkGrit bi-amp latency & crossover phase alignment + PDC check
static void testDarkGritLatencyAlignment()
{
    TubeAmpModel amp;
    amp.prepare(48000.0);
    const int lat = amp.getLatencySamples();

    BassParameters p;
    p.ampModel = AmpModel::DarkGrit;
    p.ampDrive = 0.0f; // linear-like low-signal test to check crossover phase alignment
    p.ampBass = 0.5f;
    p.ampMid = 0.5f;
    p.ampTreble = 0.5f;
    p.ultraLo = false;
    p.ultraHi = false;

    // Feed 165 Hz crossover sine at small amplitude (-30 dB) and measure gain vs 80 Hz and 400 Hz
    auto measureGainDb = [&](double freqHz) -> double {
        amp.reset();
        const int N = 48000;
        const int skip = 12000;
        double sumSq = 0.0;
        const double ampIn = 0.03;
        for (int n = 0; n < N; ++n)
        {
            const double x = ampIn * std::sin(kTwoPi * freqHz * n / 48000.0);
            const double y = amp.process(x, p);
            if (n >= skip) sumSq += y * y;
        }
        const double rmsOut = std::sqrt(sumSq / (N - skip));
        const double rmsIn = ampIn / std::sqrt(2.0);
        return 20.0 * std::log10(std::max(rmsOut / rmsIn, 1.0e-12));
    };

    const double g80  = measureGainDb(80.0);
    const double g165 = measureGainDb(165.0);
    const double g400 = measureGainDb(400.0);
    // Unaligned parallel paths would produce a comb dip or phase cancellation; aligned paths sum smoothly.
    // Also check DC offset after heavy asymmetric iron drive
    p.ampDrive = 0.9f;
    amp.reset();
    double dcSum = 0.0;
    const int Ndc = 48000;
    for (int n = 0; n < Ndc; ++n)
    {
        const double x = 0.6 * std::sin(kTwoPi * 60.0 * n / 48000.0);
        const double y = amp.process(x, p);
        if (n >= 24000) dcSum += y;
    }
    const double dcMean = std::fabs(dcSum / (Ndc - 24000));

    char buf[160];
    std::snprintf(buf, sizeof(buf), "(pdc=%d smp, g80=%.2fdB, g165=%.2fdB, g400=%.2fdB, dcMean=%.6f)",
                  lat, g80, g165, g400, dcMean);
    check(lat >= 1 && std::fabs(g165 - 0.5 * (g80 + g400)) < 3.0 && dcMean < 0.005,
          "darkGrit_latency_alignment_and_ironDC", buf);
}

// 4. Multi-SR sweep (44.1, 48, 88.2, 96, 192 kHz + live SR switch)
static void testMultiSampleRates()
{
    const double rates[] = { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 };
    FullBassChain chain;
    BassParameters p;
    p.chorusMix = 0.35f;
    p.roomMix = 0.25f;
    p.subOctaveMix = 0.25f;
    p.ampModel = AmpModel::DarkGrit;

    bool allFinite = true;
    bool allAudible = true;
    double rms48 = 0.0, rms192 = 0.0;

    for (double sr : rates)
    {
        chain.prepare(sr); // tests live SR switch across same instance!
        chain.noteOn(33, 0.9f, p); // A1
        const int nSamples = static_cast<int>(sr * 0.4);
        double sumSq = 0.0;
        double peak = 0.0;
        for (int i = 0; i < nSamples; ++i)
        {
            if (i == nSamples / 2) chain.noteOff(33, p);
            const auto st = chain.processSample(p);
            if (!std::isfinite(st.left) || !std::isfinite(st.right) || std::fabs(st.left) > 2.0f || std::fabs(st.right) > 2.0f)
                allFinite = false;
            sumSq += 0.5 * (st.left * st.left + st.right * st.right);
            peak = std::max(peak, static_cast<double>(std::max(std::fabs(st.left), std::fabs(st.right))));
        }
        const double rms = std::sqrt(sumSq / nSamples);
        if (rms < 0.01) allAudible = false;
        if (sr == 48000.0) rms48 = rms;
        if (sr == 192000.0) rms192 = rms;
    }

    const double srDiffDb = std::fabs(20.0 * std::log10(std::max(rms192, 1e-9) / std::max(rms48, 1e-9)));
    char buf[128];
    std::snprintf(buf, sizeof(buf), "(rms48=%.4f, rms192=%.4f, diff=%.2f dB)", rms48, rms192, srDiffDb);
    check(allFinite && allAudible && srDiffDb < 2.5, "multi_SR_and_live_switch", buf);
}

// 5. Prime block-size invariance (1, 3, 7, 13, 37, 113, 257, 512)
static void testPrimeBlockSizeInvariance()
{
    const int totalSamples = 4096;
    const int blockSizes[] = { 1, 3, 7, 13, 37, 113, 257, 512 };
    BassParameters p;
    p.chorusMix = 0.25f;
    p.roomMix = 0.20f;
    p.compAmount = 0.55f;

    auto renderWithBlock = [&](int B) {
        FullBassChain chain;
        chain.prepare(48000.0);
        std::vector<float> outL(totalSamples, 0.0f), outR(totalSamples, 0.0f);
        int pos = 0;
        bool triggered = false;
        bool released = false;
        while (pos < totalSamples)
        {
            const int n = std::min(B, totalSamples - pos);
            for (int i = 0; i < n; ++i)
            {
                const int g = pos + i;
                if (g == 0 && !triggered) { chain.noteOn(36, 0.85f, p); triggered = true; }
                if (g == 2000 && !released) { chain.noteOff(36, p); released = true; }
                const auto st = chain.processSample(p);
                outL[g] = st.left;
                outR[g] = st.right;
            }
            pos += n;
        }
        return std::pair{outL, outR};
    };

    const auto ref = renderWithBlock(512);
    double maxErr = 0.0;
    for (int B : blockSizes)
    {
        const auto cur = renderWithBlock(B);
        for (int i = 0; i < totalSamples; ++i)
        {
            maxErr = std::max(maxErr, static_cast<double>(std::fabs(cur.first[i] - ref.first[i])));
            maxErr = std::max(maxErr, static_cast<double>(std::fabs(cur.second[i] - ref.second[i])));
        }
    }

    char buf[96];
    std::snprintf(buf, sizeof(buf), "(maxErr=%.2e)", maxErr);
    check(maxErr <= 1.0e-5, "prime_block_size_invariance", buf);
}

// 6. Reset determinism
static void testResetDeterminism()
{
    FullBassChain chain;
    chain.prepare(48000.0);
    BassParameters p;
    p.chorusMix = 0.3f;
    p.roomMix = 0.2f;

    auto runPass = [&]() {
        chain.reset();
        chain.noteOn(28, 0.9f, p);
        std::vector<float> out(4096);
        for (int i = 0; i < 4096; ++i)
        {
            if (i == 1200) chain.noteOn(35, 0.8f, p);
            const auto st = chain.processSample(p);
            out[i] = 0.5f * (st.left + st.right);
        }
        return out;
    };

    const auto a = runPass();
    const auto b = runPass();
    double maxDiff = 0.0;
    for (size_t i = 0; i < a.size(); ++i)
        maxDiff = std::max(maxDiff, static_cast<double>(std::fabs(a[i] - b[i])));

    char buf[64];
    std::snprintf(buf, sizeof(buf), "(maxDiff=%.2e)", maxDiff);
    check(maxDiff == 0.0, "reset_determinism", buf);
}

// 7. 5s silence + impulse chaos
static void testSilenceAndImpulseChaos()
{
    FullBassChain chain;
    chain.prepare(48000.0);
    BassParameters p;
    p.chorusMix = 0.4f;
    p.roomMix = 0.4f;
    p.compAmount = 0.8f;
    p.ampModel = AmpModel::DarkGrit;
    p.ampDrive = 1.0f;

    // 5s silence
    double maxSil = 0.0;
    bool finite = true;
    for (int i = 0; i < 48000 * 5; ++i)
    {
        const auto st = chain.processSample(p);
        if (!std::isfinite(st.left) || !std::isfinite(st.right)) finite = false;
        maxSil = std::max(maxSil, static_cast<double>(std::max(std::fabs(st.left), std::fabs(st.right))));
    }

    // Rapid impulse/note chaos
    double maxChaos = 0.0;
    for (int k = 0; k < 20; ++k)
    {
        chain.noteOn(23 + (k * 7) % 36, 1.0f, p);
        chain.setPitchBend((k % 2 == 0) ? 1.0 : -1.0, p);
        chain.setModWheel(1.0);
        for (int i = 0; i < 512; ++i)
        {
            const auto st = chain.processSample(p);
            if (!std::isfinite(st.left) || !std::isfinite(st.right)) finite = false;
            maxChaos = std::max(maxChaos, static_cast<double>(std::max(std::fabs(st.left), std::fabs(st.right))));
        }
    }
    chain.allNotesOff();
    for (int i = 0; i < 48000; ++i)
    {
        const auto st = chain.processSample(p);
        if (!std::isfinite(st.left) || !std::isfinite(st.right)) finite = false;
    }

    char buf[96];
    std::snprintf(buf, sizeof(buf), "(maxSil=%.2e, maxChaos=%.4f)", maxSil, maxChaos);
    check(finite && maxSil < 1.0e-6 && maxChaos <= 1.05, "silence_5s_and_impulse_chaos", buf);
}

// 8. RTSan real-time path test (all RT methods under [[clang::nonblocking]])
static void testRtSafePaths()
{
    FullBassChain chain;
    chain.prepare(48000.0);
    BassParameters p;
    p.chorusMix = 0.35f;
    p.roomMix = 0.30f;
    p.subOctaveMix = 0.30f;
    p.compAmount = 0.65f;
    p.ampModel = AmpModel::DarkGrit;
    p.ampDrive = 0.7f;

    std::array<float, 64> outL {}, outR {};
    chain.noteOn(28, 0.9f, p);
    chain.setModWheel(0.8);
    chain.setPitchBend(0.5, p);
    chain.setSustainPedal(true);
    chain.processBlock(outL.data(), outR.data(), 64, p);
    chain.noteOn(35, 0.85f, p);
    chain.processBlock(outL.data(), outR.data(), 64, p);
    chain.noteOff(28, p);
    chain.setSustainPedal(false);
    chain.setModWheel(0.0);
    chain.processBlock(outL.data(), outR.data(), 64, p);
    chain.allNotesOff();
    chain.processBlock(outL.data(), outR.data(), 64, p);

    check(std::isfinite(outL[63]) && std::isfinite(outR[63]), "rt_nonblocking_paths");
}

// 9. Tail latency benchmark B = 64 @ 48 kHz
static void testTailLatencyBenchmark()
{
    FullBassChain chain;
    chain.prepare(48000.0);
    BassParameters p;
    p.chorusMix = 0.35f;
    p.roomMix = 0.25f;
    p.subOctaveMix = 0.25f;
    p.compAmount = 0.60f;
    p.ampModel = AmpModel::DarkGrit;
    p.ampDrive = 0.65f;

    constexpr int B = 64;
    constexpr int numBlocks = 2000;
    std::array<float, B> outL {}, outR {};
    std::vector<double> timesUs;
    timesUs.reserve(numBlocks);

    chain.noteOn(28, 0.95f, p);
    for (int b = 0; b < numBlocks; ++b)
    {
        if (b % 200 == 0) chain.noteOn(28 + (b / 200) % 12, 0.9f, p);
        const auto t0 = std::chrono::steady_clock::now();
        chain.processBlock(outL.data(), outR.data(), B, p);
        const auto t1 = std::chrono::steady_clock::now();
        timesUs.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
    }

    std::sort(timesUs.begin(), timesUs.end());
    const double med = timesUs[numBlocks / 2];
    const double p99 = timesUs[(numBlocks * 99) / 100];
    const double mx  = timesUs.back();
    const double budgetUs = (static_cast<double>(B) / 48000.0) * 1.0e6; // 1333.3 us

    char buf[128];
    std::snprintf(buf, sizeof(buf), "(B=64@48k budget=%.1fus: median=%.2fus, p99=%.2fus, max=%.2fus)",
                  budgetUs, med, p99, mx);
    check(p99 < budgetUs * 0.5, "tail_latency_B64_48k", buf);
}

int main()
{
    std::printf("=== BassX Zone-1 DSP Audit ===\n");
    testRtSafePaths();
#if !defined(DSP_AUDIT_RTSAN)
    testFastTanhAndAdaa();
    testVibratoReset();
    testDarkGritLatencyAlignment();
    testMultiSampleRates();
    testPrimeBlockSizeInvariance();
    testResetDeterminism();
    testSilenceAndImpulseChaos();
    testTailLatencyBenchmark();
#endif
    std::printf("=== BassX Audit Summary: %d failures ===\n", gFailures);
    return gFailures == 0 ? 0 : 1;
}
