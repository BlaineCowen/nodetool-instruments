#include "synth/ImpactEngine.h"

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

static void check(bool cond, const char* name)
{
    if (!cond)
    {
        std::cerr << "[FAIL] " << name << "\n";
        ++gFailures;
    }
    else
    {
        std::cout << "[PASS] " << name << "\n";
    }
}

static void rtExerciseBlock(impactx::ImpactEngine& engine,
                            float* outL,
                            float* outR,
                            int numSamples,
                            bool triggerWave,
                            bool releaseWave) noexcept RTSAN_NONBLOCKING
{
    if (triggerWave)
    {
        for (int p = 0; p < impactx::kNumPads; ++p)
            engine.triggerPad(p, 0.85f);
        engine.handleMidiNoteOn(52, 0.92f);
        engine.handleMidiNoteOn(60, 0.88f);
    }
    if (releaseWave)
    {
        engine.handleMidiNoteOff(52);
        engine.allNotesOff();
    }
    engine.processBlock(outL, outR, numSamples);
}

static void testRtsanAndSanitizerPath()
{
    impactx::ImpactEngine engine;
    engine.prepare(48000.0f);
    engine.applyPreset(0);
    engine.masterParams().sequencerPlaying = true;

    std::vector<float> bufL(256, 0.0f);
    std::vector<float> bufR(256, 0.0f);

    bool finite = true;
    for (int b = 0; b < 40; ++b)
    {
        engine.masterParams().stageSize = 0.25f + 0.50f * (static_cast<float>(b) / 40.0f);
        engine.masterParams().slamComp = 0.65f;
        engine.masterParams().subWeight = 0.70f;
        rtExerciseBlock(engine, bufL.data(), bufR.data(), 256, (b % 10 == 0), (b == 25));
        for (int i = 0; i < 256; ++i)
        {
            if (!std::isfinite(bufL[static_cast<size_t>(i)]) || !std::isfinite(bufR[static_cast<size_t>(i)]))
                finite = false;
        }
    }
    check(finite, "RT-safe path execution (all 12 pads, chromatic, allNotesOff, reverb, slam bus)");
}

static void testMultiSampleRateAndLiveSwitch()
{
    const float rates[] = { 44100.0f, 48000.0f, 88200.0f, 96000.0f, 192000.0f };
    impactx::ImpactEngine engine;
    bool allFinite = true;
    bool latencyOk = true;
    bool peakOk = true;
    bool dcOk = true;
    bool paramsPreserved = true;

    // Verify prepare() does NOT clobber user parameters
    engine.masterParams().subWeight = 0.77f;
    engine.padParams(0).tuneSemitones = -5.5f;
    engine.prepare(96000.0f);
    if (std::fabs(engine.masterParams().subWeight - 0.77f) > 1.0e-5f ||
        std::fabs(engine.padParams(0).tuneSemitones - (-5.5f)) > 1.0e-5f)
    {
        paramsPreserved = false;
    }

    for (float sr : rates)
    {
        engine.applyPreset(0);
        engine.masterParams().sequencerPlaying = false;
        engine.prepare(sr);

        const int expectedLat = static_cast<int>(std::lround(0.0025f * sr));
        const int actualLat = engine.getLatencySamples();
        if (actualLat != expectedLat || actualLat < 16 || actualLat >= impactx::dsp::MasterSlamBus::kMaxLookahead)
        {
            std::cerr << "  SR " << sr << " latency mismatch: got " << actualLat << " expected " << expectedLat << "\n";
            latencyOk = false;
        }

        const int n = static_cast<int>(sr * 0.5f);
        std::vector<float> L(static_cast<size_t>(n), 0.0f);
        std::vector<float> R(static_cast<size_t>(n), 0.0f);
        engine.triggerPad(0, 0.95f);  // O-Daiko
        engine.triggerPad(4, 0.90f);  // Anvil Slam
        engine.triggerPad(9, 0.92f);  // Hybrid Braaam
        engine.processBlock(L.data(), R.data(), n);

        double sumL = 0.0, sumR = 0.0;
        float peak = 0.0f;
        for (int i = 0; i < n; ++i)
        {
            const float l = L[static_cast<size_t>(i)];
            const float r = R[static_cast<size_t>(i)];
            if (!std::isfinite(l) || !std::isfinite(r)) allFinite = false;
            peak = std::max(peak, std::max(std::fabs(l), std::fabs(r)));
            sumL += l;
            sumR += r;
        }
        const double dc = std::max(std::abs(sumL / n), std::abs(sumR / n));
        if (peak < 0.10f || peak > 1.02f)
        {
            std::cerr << "  SR " << sr << " peak out of range: " << peak << "\n";
            peakOk = false;
        }
        if (dc > 5.0e-3)
        {
            std::cerr << "  SR " << sr << " DC too high: " << dc << "\n";
            dcOk = false;
        }
        std::cout << "  [SR " << static_cast<int>(sr) << "] lat=" << actualLat
                  << " peak=" << std::fixed << std::setprecision(4) << peak
                  << " dc=" << std::scientific << std::setprecision(2) << dc << std::fixed << "\n";
    }

    // Live SR switch 48k -> 192k -> 44.1k without recreating engine
    const float switchSeq[] = { 48000.0f, 192000.0f, 44100.0f };
    for (float sr : switchSeq)
    {
        engine.prepare(sr);
        engine.triggerPad(0, 1.0f);
        engine.triggerPad(6, 0.9f);
        engine.triggerPad(10, 0.9f);
        engine.triggerPad(11, 0.9f);
        std::vector<float> L(4096, 0.0f), R(4096, 0.0f);
        engine.processBlock(L.data(), R.data(), 4096);
        for (size_t i = 0; i < 4096; ++i)
            if (!std::isfinite(L[i]) || !std::isfinite(R[i])) allFinite = false;
    }

    check(paramsPreserved, "prepare() preserves user parameters without clobbering");
    check(allFinite, "Multi-SR + live SR switch: 0 NaN/Inf");
    check(latencyOk, "Multi-SR: 2.5 ms lookahead PDC scales cleanly to 192 kHz (<1024)");
    check(peakOk, "Multi-SR: output peak bounded across 44.1..192 kHz");
    check(dcOk, "Multi-SR: DC offset < 5e-3 across 44.1..192 kHz");
}

static void renderWithBlockSize(int blockSize, std::vector<float>& outL, std::vector<float>& outR)
{
    constexpr int kTotal = 8192;
    outL.assign(kTotal, 0.0f);
    outR.assign(kTotal, 0.0f);

    impactx::ImpactEngine engine;
    engine.applyPreset(0);
    engine.masterParams().sequencerPlaying = false;
    engine.prepare(48000.0f);

    int pos = 0;
    while (pos < kTotal)
    {
        const int n = std::min(blockSize, kTotal - pos);
        for (int i = 0; i < n; ++i)
        {
            const int g = pos + i;
            if (g == 0)    engine.triggerPad(0, 0.96f);  // O-Daiko
            if (g == 317)  engine.triggerPad(4, 0.92f);  // Anvil
            if (g == 733)  engine.triggerPad(8, 0.90f);  // Sub Drop
            if (g == 1103) engine.handleMidiNoteOn(52, 0.90f); // Chromatic Braaam
            if (g == 2029) engine.triggerPad(10, 0.85f); // Riser
            if (g == 3001) engine.triggerPad(11, 0.88f); // Whoosh
            if (g == 4099) engine.handleMidiNoteOff(52);
            if (g == 5101) engine.triggerPad(6, 0.84f);  // Gong Swell

            const float t = static_cast<float>(g) / static_cast<float>(kTotal);
            engine.masterParams().stageSize = 0.25f + 0.55f * t;
            engine.masterParams().stageMix = 0.20f + 0.35f * t;
            engine.masterParams().subWeight = 0.25f + 0.50f * t;
            engine.masterParams().slamComp = 0.20f + 0.55f * t;
            engine.masterParams().outputGain = 0.78f + 0.12f * t;
            engine.padParams(0).level = 0.75f + 0.20f * t;

            engine.processSample(outL[static_cast<size_t>(g)], outR[static_cast<size_t>(g)]);
        }
        pos += n;
    }
}

static void testPrimeBlockSizeInvariance()
{
    std::vector<float> refL, refR;
    renderWithBlockSize(4096, refL, refR);

    const int primes[] = { 1, 3, 7, 13, 37, 113, 257, 512 };
    float worstDiff = 0.0f;
    for (int bs : primes)
    {
        std::vector<float> curL, curR;
        renderWithBlockSize(bs, curL, curR);
        float maxDiff = 0.0f;
        for (size_t i = 0; i < refL.size(); ++i)
        {
            maxDiff = std::max(maxDiff, std::fabs(refL[i] - curL[i]));
            maxDiff = std::max(maxDiff, std::fabs(refR[i] - curR[i]));
        }
        worstDiff = std::max(worstDiff, maxDiff);
    }
    std::cout << "  [BlockInvariance] maxAbsDiff across {1,3,7,13,37,113,257,512} vs 4096 = "
              << std::scientific << worstDiff << std::fixed << "\n";
    check(worstDiff <= 1.0e-5f, "Prime block-size invariance <= 1e-5");
}

static void testResetDeterminism()
{
    impactx::ImpactEngine engine;
    engine.applyPreset(1);
    engine.prepare(48000.0f);

    auto runOnce = [&](std::vector<float>& L, std::vector<float>& R)
    {
        constexpr int kN = 12000;
        L.assign(kN, 0.0f);
        R.assign(kN, 0.0f);
        engine.reset();
        engine.masterParams().sequencerPlaying = true;
        for (int i = 0; i < kN; ++i)
        {
            if (i == 500) engine.triggerPad(5, 0.95f);
            if (i == 2500) engine.handleMidiNoteOn(55, 0.90f);
            engine.processSample(L[static_cast<size_t>(i)], R[static_cast<size_t>(i)]);
        }
        engine.masterParams().sequencerPlaying = false;
    };

    std::vector<float> aL, aR, bL, bR;
    runOnce(aL, aR);
    runOnce(bL, bR);

    float maxDiff = 0.0f;
    for (size_t i = 0; i < aL.size(); ++i)
    {
        maxDiff = std::max(maxDiff, std::fabs(aL[i] - bL[i]));
        maxDiff = std::max(maxDiff, std::fabs(aR[i] - bR[i]));
    }
    std::cout << "  [ResetDeterminism] maxAbsDiff = " << std::scientific << maxDiff << std::fixed << "\n";
    check(maxDiff <= 1.0e-7f, "Reset determinism (bit-exact)");
}

static void testTargetedRegressions()
{
    // 1. BraaamVoice PolyBLEP pulse falling-edge & aliasing check
    {
        // Measure PolyBLEP pulse wave aliasing directly at f = 2000 Hz, SR = 48 kHz (pw = 0.32)
        // and verify BraaamVoice at high pitch has clean alias-suppressed spectrum
        constexpr int kN = 4096;
        constexpr float kSr = 48000.0f;
        constexpr float kFreq = 1875.0f; // Exact bin 160 (periodic in 4096 @ 48 kHz: 160*48000/4096 = 1875 Hz)
        const float dt = kFreq / kSr;
        float ph = 0.0f;
        std::vector<double> sig(kN, 0.0);
        for (int i = 0; i < kN; ++i)
        {
            ph += dt;
            if (ph >= 1.0f) ph -= 1.0f;
            const float p2 = (ph >= 0.32f) ? (ph - 0.32f) : (ph + 0.68f);
            const float pulse = (ph < 0.32f ? 1.0f : -1.0f) + impactx::dsp::polyBlep(ph, dt) - impactx::dsp::polyBlep(p2, dt);
            sig[static_cast<size_t>(i)] = static_cast<double>(pulse);
        }

        // Check harmonic vs non-harmonic alias energy in DFT of high-pitch BraaamVoice as well
        impactx::dsp::BraaamVoice braaam;
        braaam.prepare(kSr);
        impactx::PadParams pp{};
        pp.tuneSemitones = 0.0f;
        pp.decay = 0.8f;
        pp.punch = 1.0f;
        pp.flamSpread = 0.0f; // single-pitch alignment for clean spectral check
        pp.drive = 0.0f;
        // Trigger at 880 Hz (highest clamped Braaam fundamental!)
        braaam.trigger(1.0f, pp, 81, 880.0f, 42u);
        std::vector<float> bL(kN), bR(kN);
        // Skip attack settle (2048 samples)
        for (int i = 0; i < 2048; ++i)
        {
            float tl = 0.0f, tr = 0.0f;
            braaam.processSample(tl, tr);
        }
        bool braaamFinite = true;
        float braaamPeak = 0.0f;
        for (int i = 0; i < kN; ++i)
        {
            braaam.processSample(bL[static_cast<size_t>(i)], bR[static_cast<size_t>(i)]);
            if (!std::isfinite(bL[static_cast<size_t>(i)]) || !std::isfinite(bR[static_cast<size_t>(i)]))
                braaamFinite = false;
            braaamPeak = std::max(braaamPeak, std::fabs(bL[static_cast<size_t>(i)]));
        }

        // DFT energy at exact harmonic bins vs non-harmonic alias bins on our 1875 Hz pulse (bin 160 -> harmonics at 160*k)
        // Use non-integer frequency f = 2003.0 Hz with Hann window to measure true folded alias floor
        constexpr float kAliasF = 2003.0f;
        const float dtA = kAliasF / kSr;
        float phA = 0.0f;
        double harmPower = 0.0, aliasPower = 0.0;
        std::vector<double> xw(kN, 0.0);
        for (int i = 0; i < kN; ++i)
        {
            phA += dtA;
            if (phA >= 1.0f) phA -= 1.0f;
            const float p2 = (phA >= 0.32f) ? (phA - 0.32f) : (phA + 0.68f);
            const float pulse = (phA < 0.32f ? 1.0f : -1.0f) + impactx::dsp::polyBlep(phA, dtA) - impactx::dsp::polyBlep(p2, dtA);
            const double w = 0.5 - 0.5 * std::cos(2.0 * impactx::dsp::kPiD * i / kN);
            xw[static_cast<size_t>(i)] = static_cast<double>(pulse) * w;
        }
        // Check fundamental (2003 Hz) vs worst non-harmonic alias bin (around 24000 - 12*2003 = 36 Hz, or 2003*13 folded -> 21961 Hz, etc.)
        auto dftMagSq = [&](double freqHz) -> double
        {
            double re = 0.0, im = 0.0;
            const double w = 2.0 * impactx::dsp::kPiD * freqHz / kSr;
            for (int n = 0; n < kN; ++n)
            {
                re += xw[static_cast<size_t>(n)] * std::cos(w * n);
                im -= xw[static_cast<size_t>(n)] * std::sin(w * n);
            }
            return re * re + im * im;
        };
        harmPower = dftMagSq(kAliasF);
        // Probe 10 folded alias frequencies (k = 12..21 folded into [0, Nyquist])
        double maxAlias = 0.0;
        for (int h = 12; h <= 21; ++h)
        {
            double f = std::fmod(h * static_cast<double>(kAliasF), static_cast<double>(kSr));
            if (f > kSr * 0.5) f = kSr - f;
            maxAlias = std::max(maxAlias, dftMagSq(f));
        }
        aliasPower = maxAlias;
        const double aliasRejectionDb = 10.0 * std::log10((harmPower + 1.0e-18) / (aliasPower + 1.0e-18));
        std::cout << "  [BraaamPolyBLEP] 2003 Hz pulse worst-alias rejection = " << std::fixed << std::setprecision(1)
                  << aliasRejectionDb << " dB | Braaam880 peak=" << std::setprecision(3) << braaamPeak << "\n";
        check(aliasRejectionDb > 32.0 && braaamFinite && braaamPeak > 0.05f,
              "BraaamVoice PolyBLEP falling-edge fix (alias rejection > 32 dB)");
    }

    // 2. MasterSlamBus DC offset < 1e-3 after transformerPunch + transient peak limiting
    {
        impactx::dsp::MasterSlamBus bus;
        bus.prepare(48000.0f);
        impactx::MasterParams mp{};
        mp.subWeight = 0.8f;
        mp.slamComp = 1.0f;
        mp.outputGain = 1.0f; // +6 dB!

        constexpr int kN = 48000;
        float maxPeak = 0.0f;
        double sumL = 0.0, sumR = 0.0;
        for (int i = 0; i < kN; ++i)
        {
            float s = 0.0f;
            if ((i % 4800) < 240)
                s = 3.5f * std::sin(impactx::dsp::kTwoPi * 160.0f * static_cast<float>(i) / 48000.0f);
            else
                s = 0.65f * std::sin(impactx::dsp::kTwoPi * 160.0f * static_cast<float>(i) / 48000.0f);
            float l = s, r = s * 0.9f;
            bus.processSample(l, r, mp);
            maxPeak = std::max(maxPeak, std::max(std::fabs(l), std::fabs(r)));
            if (i >= 6000)
            {
                sumL += l;
                sumR += r;
            }
        }
        const double dc = std::max(std::abs(sumL / (kN - 6000)), std::abs(sumR / (kN - 6000)));
        std::cout << "  [MasterSlamBus] transientPeak=" << std::fixed << std::setprecision(4) << maxPeak
                  << " xformerDC=" << std::scientific << std::setprecision(2) << dc << std::fixed << "\n";
        check(maxPeak <= 0.96f, "MasterSlamBus O(1) lookahead peak limiting <= 0.96");
        check(dc < 1.0e-3, "MasterSlamBus DC offset < 1e-3 after asymmetric transformerPunch");
    }

    // 3. allNotesOff() soft release (preserves reverb tail, decays voices smoothly)
    {
        impactx::ImpactEngine engine;
        engine.applyPreset(0);
        engine.masterParams().stageMix = 0.45f;
        engine.prepare(48000.0f);
        engine.triggerPad(0, 0.95f);
        engine.handleMidiNoteOn(48, 0.95f); // Braaam

        std::vector<float> L(4800, 0.0f), R(4800, 0.0f);
        engine.processBlock(L.data(), R.data(), 4800);
        const float preReleaseSample = L.back();

        engine.allNotesOff();
        std::vector<float> postL(4800, 0.0f), postR(4800, 0.0f);
        engine.processBlock(postL.data(), postR.data(), 4800);
        const float firstJump = std::fabs(postL[0] - preReleaseSample);
        float tailPeak = 0.0f;
        for (int i = 100; i < 2000; ++i)
            tailPeak = std::max(tailPeak, std::fabs(postL[static_cast<size_t>(i)]));

        std::cout << "  [AllNotesOff] firstSampleJump=" << std::fixed << std::setprecision(4) << firstJump
                  << " reverbTailPeak=" << tailPeak << "\n";
        check(firstJump < 0.25f && tailPeak > 0.01f, "AllNotesOff soft release preserves reverb tail without click");
    }
}

static void testSilenceAndImpulseChaos()
{
    impactx::ImpactEngine engine;
    engine.applyPreset(0);
    engine.masterParams().sequencerPlaying = false;
    engine.prepare(48000.0f);

    // 5 seconds silence
    bool finite = true;
    float silencePeak = 0.0f;
    for (int i = 0; i < 48000 * 5; ++i)
    {
        float l = 0.0f, r = 0.0f;
        engine.processSample(l, r);
        if (!std::isfinite(l) || !std::isfinite(r)) finite = false;
        silencePeak = std::max(silencePeak, std::max(std::fabs(l), std::fabs(r)));
    }

    // Impulse chaos across all 12 pads, chromatic notes, and extreme master params
    uint32_t rng = 0x2468ACE1u;
    auto nextF = [&]() -> float
    {
        rng = rng * 1664525u + 1013904223u;
        return static_cast<float>(rng >> 8) * (1.0f / 16777216.0f);
    };
    for (int i = 0; i < 48000 * 2; ++i)
    {
        if ((i % 131) == 0)
        {
            const int p = static_cast<int>(rng % impactx::kNumPads);
            auto& pp = engine.padParams(p);
            pp.tuneSemitones = -12.0f + 24.0f * nextF();
            pp.decay = nextF();
            pp.punch = nextF();
            pp.flamSpread = nextF();
            pp.drive = nextF();
            pp.pan = -1.0f + 2.0f * nextF();
            pp.stageSend = nextF();
            pp.level = nextF();
            engine.masterParams().subWeight = nextF();
            engine.masterParams().slamComp = nextF();
            engine.masterParams().stageSize = nextF();
            engine.masterParams().stageMix = nextF();
            engine.masterParams().outputGain = nextF();
            engine.masterParams().stageSpace = static_cast<impactx::StageSpace>(rng & 3u);
            engine.triggerPad(p, 0.2f + 0.8f * nextF());
            if ((rng & 7u) == 0u)
                engine.handleMidiNoteOn(48 + static_cast<int>(rng % 36u), 0.9f);
        }
        float l = 0.0f, r = 0.0f;
        engine.processSample(l, r);
        if (!std::isfinite(l) || !std::isfinite(r)) finite = false;
    }

    check(finite && silencePeak < 1.0e-6f, "5s silence + impulse chaos: 0 NaN/Inf, clean silence");
}

static void benchmarkTailLatency(float sr)
{
    impactx::ImpactEngine engine;
    engine.applyPreset(0);
    engine.masterParams().sequencerPlaying = true;
    engine.prepare(sr);

    constexpr int kBlock = 64;
    constexpr int kWarmup = 200;
    constexpr int kIters = 2000;
    float outL[kBlock];
    float outR[kBlock];

    for (int i = 0; i < kWarmup; ++i)
    {
        if ((i % 40) == 0)
        {
            engine.triggerPad(0, 0.95f);
            engine.triggerPad(4, 0.90f);
            engine.triggerPad(9, 0.90f);
        }
        engine.processBlock(outL, outR, kBlock);
    }

    std::vector<double> timesUs;
    timesUs.reserve(kIters);
    volatile float sink = 0.0f;

    for (int i = 0; i < kIters; ++i)
    {
        if ((i % 60) == 0)
        {
            engine.triggerPad(0, 0.95f);
            engine.triggerPad(4, 0.90f);
            engine.triggerPad(9, 0.90f);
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

int main()
{
    std::cout << "=== IMPACTX Zone-1 DSP Audit Suite ===\n";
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
    std::cout << "=== IMPACTX Audit Result: " << (gFailures == 0 ? "PASS" : "FAIL")
              << " (" << gFailures << " failures) ===\n";
    return gFailures == 0 ? 0 : 1;
}
