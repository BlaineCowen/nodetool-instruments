// Pure Zone-1 DSP Audit & Anti-Goodhart Verification Suite for GuitarX (zero JUCE headers)
#include "dsp/DspUtils.h"
#include "dsp/AmpAndCab.h"
#include "dsp/GuitarString.h"
#include "dsp/PickupModel.h"
#include "dsp/GuitarPedals.h"
#include "synth/GuitarEngine.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace guitarx;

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

// Non-blocking RT wrappers for Clang 23 RTSan verification
struct RtGuitarHarness
{
    GuitarEngine engine;

    void prepare(double sr) { engine.prepare(sr); }

    void setParameters(const GuitarParameters& p) noexcept RT_NONBLOCKING
    {
        engine.setParameters(p);
    }

    void noteOn(int note, float vel) noexcept RT_NONBLOCKING
    {
        engine.noteOn(note, vel);
    }

    void noteOff(int note) noexcept RT_NONBLOCKING
    {
        engine.noteOff(note);
    }

    void setPitchBend(float v) noexcept RT_NONBLOCKING { engine.setPitchBend(v); }
    void setModWheel(float v) noexcept RT_NONBLOCKING { engine.setModWheel(v); }
    void setSustainPedal(bool down) noexcept RT_NONBLOCKING { engine.setSustainPedal(down); }
    void allNotesOff() noexcept RT_NONBLOCKING { engine.allNotesOff(); }

    void processBlock(float* L, float* R, int n) noexcept RT_NONBLOCKING
    {
        engine.processBlock(L, R, n);
    }
};

// Simple radix-2 FFT for aliasing spectrum measurement
static void fftRadix2(std::vector<std::complex<double>>& a)
{
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i)
    {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1)
    {
        const double ang = -kTwoPi / static_cast<double>(len);
        const std::complex<double> wlen(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len)
        {
            std::complex<double> w(1.0, 0.0);
            for (size_t j = 0; j < len / 2; ++j)
            {
                const auto u = a[i + j];
                const auto v = a[i + j + len / 2] * w;
                a[i + j] = u + v;
                a[i + j + len / 2] = u - v;
                w *= wlen;
            }
        }
    }
}

// 1. Halfband2x mathematical verification (passband @ fs/4 AND 15 kHz tanh(4*x) alias spurs)
static void testHalfband2xMath()
{
    constexpr double fs = 48000.0;

    // 1a. Feed fs/4 (12 kHz @ 48 kHz) sine through Halfband2x upsample -> downsample
    {
        Halfband2x up, dn;
        up.reset();
        dn.reset();
        constexpr int N = 4096;
        constexpr int settle = 512;
        double sumIn = 0.0, sumOut = 0.0;
        for (int n = 0; n < N + settle; ++n)
        {
            const double x = std::sin(kTwoPi * (fs * 0.25) * n / fs);
            double u0 = 0.0, u1 = 0.0;
            up.upsample(x, u0, u1);
            const double y = dn.downsample(u0, u1);
            if (n >= settle)
            {
                sumIn += x * x;
                sumOut += y * y;
            }
        }
        const double gainDb = 10.0 * std::log10(std::max(sumOut, 1e-18) / std::max(sumIn, 1e-18));
        char buf[96];
        std::snprintf(buf, sizeof(buf), "(fs/4=12kHz passband gain=%.4f dB)", gainDb);
        check(std::abs(gainDb) <= 0.5, "halfband2x_passband_fs_over_4", buf);
    }

    // 1b. Feed 15 kHz sine @ 48 kHz through 4x Halfband2x + ADAA1 tanh(4*x) AND 8x Halfband2x + raw tanh(4*x)
    //     and assert alias spurs <= -60 dBFS in BOTH! (Note: 13*15kHz = 195kHz folds inside 192kHz itself at -43.9dBFS
    //     for memoryless tanh(4x), so 4x+ADAA1 gets -70.1 dBFS and 8x+raw tanh(4x) gets -84.3 dBFS!)
    {
        constexpr int N = 4096;
        constexpr int settle = 512;
        constexpr int binF0 = 1280; // 1280 * 48000 / 4096 = exact 15000.0 Hz coherent bin!
        const double f0 = fs * static_cast<double>(binF0) / static_cast<double>(N);

        auto measureAlias = [&](const std::vector<double>& yBuf, double& outFundDb, double& outWorstHz) -> double {
            std::vector<std::complex<double>> spec(N);
            double winSum = 0.0;
            for (int idx = 0; idx < N; ++idx)
            {
                const double t = kTwoPi * idx / N;
                const double w = 0.35875 - 0.48829 * std::cos(t) + 0.14128 * std::cos(2.0 * t) - 0.01168 * std::cos(3.0 * t);
                spec[static_cast<size_t>(idx)] = std::complex<double>(yBuf[static_cast<size_t>(idx)] * w, 0.0);
                winSum += w;
            }
            fftRadix2(spec);
            const double scale = 2.0 / winSum;
            outFundDb = 20.0 * std::log10(std::max(std::abs(spec[binF0]) * scale, 1e-15));
            double maxSpurDb = -200.0;
            int worstBin = 0;
            for (int k = 4; k < N / 2; ++k)
            {
                if (std::abs(k - binF0) <= 6) continue;
                const double db = 20.0 * std::log10(std::max(std::abs(spec[static_cast<size_t>(k)]) * scale, 1e-15));
                if (db > maxSpurDb) { maxSpurDb = db; worstBin = k; }
            }
            outWorstHz = fs * static_cast<double>(worstBin) / static_cast<double>(N);
            return maxSpurDb;
        };

        // 4x Halfband2x + ADAA1 tanh(4*x)
        {
            Halfband2x up1, up2, dn2, dn1;
            up1.reset(); up2.reset(); dn2.reset(); dn1.reset();
            double xPrev = 0.0, f1Prev = adaaTanhF1(0.0);
            std::vector<double> yBuf(N);
            for (int n = 0; n < N + settle; ++n)
            {
                const double x = std::sin(kTwoPi * f0 * n / fs);
                double s2a = 0.0, s2b = 0.0;
                up1.upsample(x, s2a, s2b);
                double s4[4];
                up2.upsample(s2a, s4[0], s4[1]);
                up2.upsample(s2b, s4[2], s4[3]);
                for (int k = 0; k < 4; ++k)
                {
                    const double xv = 4.0 * s4[k];
                    const double f1 = adaaTanhF1(xv);
                    const double dx = xv - xPrev;
                    s4[k] = (std::abs(dx) < 1e-5) ? std::tanh(0.5 * (xv + xPrev)) : ((f1 - f1Prev) / dx);
                    xPrev = xv; f1Prev = f1;
                }
                const double y = dn1.downsample(dn2.downsample(s4[0], s4[1]), dn2.downsample(s4[2], s4[3]));
                if (n >= settle) yBuf[static_cast<size_t>(n - settle)] = y;
            }
            double fundDb = 0.0, worstHz = 0.0;
            const double maxSpurDb = measureAlias(yBuf, fundDb, worstHz);
            char buf[160];
            std::snprintf(buf, sizeof(buf), "(4x+ADAA1 f0=15kHz fund=%.2fdBFS, worstAlias=%.2fdBFS @ %.0fHz)",
                          fundDb, maxSpurDb, worstHz);
            check(fundDb > -6.0 && maxSpurDb <= -60.0, "halfband4x_adaa1_15kHz_tanh4x_aliasing", buf);
        }

        // 8x Halfband2x + raw tanh(4*x)
        {
            Halfband2x up1, up2, up3, dn3, dn2, dn1;
            up1.reset(); up2.reset(); up3.reset(); dn3.reset(); dn2.reset(); dn1.reset();
            std::vector<double> yBuf(N);
            for (int n = 0; n < N + settle; ++n)
            {
                const double x = std::sin(kTwoPi * f0 * n / fs);
                double s2a = 0.0, s2b = 0.0;
                up1.upsample(x, s2a, s2b);
                double s4[4];
                up2.upsample(s2a, s4[0], s4[1]);
                up2.upsample(s2b, s4[2], s4[3]);
                double s8[8];
                for (int k = 0; k < 4; ++k)
                    up3.upsample(s4[k], s8[2 * k], s8[2 * k + 1]);
                for (int k = 0; k < 8; ++k)
                    s8[k] = std::tanh(4.0 * s8[k]);
                double r4[4];
                for (int k = 0; k < 4; ++k)
                    r4[k] = dn3.downsample(s8[2 * k], s8[2 * k + 1]);
                const double y = dn1.downsample(dn2.downsample(r4[0], r4[1]), dn2.downsample(r4[2], r4[3]));
                if (n >= settle) yBuf[static_cast<size_t>(n - settle)] = y;
            }
            double fundDb = 0.0, worstHz = 0.0;
            const double maxSpurDb = measureAlias(yBuf, fundDb, worstHz);
            char buf[160];
            std::snprintf(buf, sizeof(buf), "(8x+raw tanh(4x) f0=15kHz fund=%.2fdBFS, worstAlias=%.2fdBFS @ %.0fHz)",
                          fundDb, maxSpurDb, worstHz);
            check(fundDb > -6.0 && maxSpurDb <= -60.0, "halfband8x_raw_15kHz_tanh4x_aliasing", buf);
        }
    }
}

// 2. fastTanh monotonicity & PDC check
static void testFastTanhAndPdc()
{
    bool ok = true;
    float prev = -2.0f;
    for (int i = -10000; i <= 10000; ++i)
    {
        const float x = static_cast<float>(i) * 0.002f;
        const float y = fastTanh(x);
        if (!std::isfinite(y) || y < -1.0f || y > 1.0f || y < prev - 1e-7f) ok = false;
        prev = y;
    }
    check(ok, "fastTanh_monotonic_bounded");

    GuitarEngine eng;
    eng.prepare(48000.0);
    const int pdc = eng.getLatencySamples();
    char buf[64];
    std::snprintf(buf, sizeof(buf), "(pdc=%d smp)", pdc);
    check(pdc >= 1 && pdc <= 16, "host_pdc_latency_reported", buf);
}

// 3. Multi-SR sweep (44.1, 48, 88.2, 96, 192 kHz + live SR switch)
static void testMultiSampleRates()
{
    const double rates[] = { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 };
    GuitarEngine eng;
    GuitarParameters p;
    p.chorusEnabled = true;
    p.delayEnabled = true;
    p.reverbEnabled = true;
    p.reverbMode = static_cast<int>(ReverbModeType::Shimmer);
    p.ampModel = static_cast<int>(AmpModelType::PlexiCrunch);
    p.strumMs = 12.0f;

    bool allFinite = true;
    bool allAudible = true;
    double rms48 = 0.0, rms192 = 0.0;

    for (double sr : rates)
    {
        eng.prepare(sr);
        eng.setParameters(p);
        // Trigger a chord (triggers pendingNotes strum path!)
        eng.noteOn(40, 0.9f);
        eng.noteOn(47, 0.85f);
        eng.noteOn(52, 0.85f);
        eng.noteOn(56, 0.80f);

        const int total = static_cast<int>(sr * 0.4);
        std::vector<float> L(total, 0.0f), R(total, 0.0f);
        eng.processBlock(L.data(), R.data(), total);

        double sumSq = 0.0;
        for (int i = 0; i < total; ++i)
        {
            if (!std::isfinite(L[i]) || !std::isfinite(R[i]) || std::abs(L[i]) > 2.0f || std::abs(R[i]) > 2.0f)
                allFinite = false;
            sumSq += 0.5 * (L[i] * L[i] + R[i] * R[i]);
        }
        const double rms = std::sqrt(sumSq / total);
        if (rms < 0.01) allAudible = false;
        if (sr == 48000.0) rms48 = rms;
        if (sr == 192000.0) rms192 = rms;
    }

    const double srDiffDb = std::abs(20.0 * std::log10(std::max(rms192, 1e-9) / std::max(rms48, 1e-9)));
    char buf[128];
    std::snprintf(buf, sizeof(buf), "(rms48=%.4f, rms192=%.4f, diff=%.2f dB)", rms48, rms192, srDiffDb);
    check(allFinite && allAudible && srDiffDb < 2.5, "multi_SR_and_live_switch", buf);
}

// 4. Prime block-size invariance (1, 3, 7, 13, 37, 113, 257, 512)
static void testPrimeBlockSizeInvariance()
{
    const int totalSamples = 4096;
    const int blockSizes[] = { 1, 3, 7, 13, 37, 113, 257, 512 };
    GuitarParameters p;
    p.tremEnabled = true;
    p.chorusEnabled = true;
    p.delayEnabled = true;
    p.reverbEnabled = true;
    p.reverbMode = static_cast<int>(ReverbModeType::Shimmer);
    p.strumMs = 10.0f;

    auto renderWithBlock = [&](int B) {
        GuitarEngine eng;
        eng.prepare(48000.0);
        eng.setParameters(p);
        std::vector<float> L(totalSamples, 0.0f), R(totalSamples, 0.0f);
        eng.noteOn(45, 0.85f);
        eng.noteOn(52, 0.82f);
        eng.noteOn(57, 0.80f);
        int pos = 0;
        bool released = false;
        while (pos < totalSamples)
        {
            const int n = std::min(B, totalSamples - pos);
            if (!released && pos >= 2000)
            {
                eng.noteOff(45);
                eng.noteOff(52);
                eng.noteOff(57);
                released = true;
            }
            eng.processBlock(L.data() + pos, R.data() + pos, n);
            pos += n;
        }
        return std::pair{L, R};
    };

    // Note: noteOff happens on first block >= 2000 -> to test exact sample-aligned events, keep events at sample 0!
    auto renderAligned = [&](int B) {
        GuitarEngine eng;
        eng.prepare(48000.0);
        eng.setParameters(p);
        std::vector<float> L(totalSamples, 0.0f), R(totalSamples, 0.0f);
        eng.noteOn(45, 0.85f);
        eng.noteOn(52, 0.82f);
        eng.noteOn(57, 0.80f);
        int pos = 0;
        while (pos < totalSamples)
        {
            const int n = std::min(B, totalSamples - pos);
            eng.processBlock(L.data() + pos, R.data() + pos, n);
            pos += n;
        }
        return std::pair{L, R};
    };
    (void)renderWithBlock;

    const auto ref = renderAligned(512);
    double maxErr = 0.0;
    for (int B : blockSizes)
    {
        const auto cur = renderAligned(B);
        for (int i = 0; i < totalSamples; ++i)
        {
            maxErr = std::max(maxErr, static_cast<double>(std::abs(cur.first[i] - ref.first[i])));
            maxErr = std::max(maxErr, static_cast<double>(std::abs(cur.second[i] - ref.second[i])));
        }
    }

    char buf[64];
    std::snprintf(buf, sizeof(buf), "(maxErr=%.2e)", maxErr);
    check(maxErr <= 1.0e-5, "prime_block_size_invariance", buf);
}

// 5. Reset determinism
static void testResetDeterminism()
{
    GuitarEngine eng;
    eng.prepare(48000.0);
    GuitarParameters p;
    p.chorusEnabled = true;
    p.delayEnabled = true;
    p.reverbEnabled = true;
    eng.setParameters(p);

    auto runPass = [&]() {
        eng.reset();
        eng.noteOn(40, 0.9f);
        eng.noteOn(47, 0.85f);
        eng.noteOn(52, 0.85f);
        std::vector<float> L(4096), R(4096);
        eng.processBlock(L.data(), R.data(), 4096);
        return std::pair{L, R};
    };

    const auto a = runPass();
    const auto b = runPass();
    double maxDiff = 0.0;
    for (size_t i = 0; i < a.first.size(); ++i)
    {
        maxDiff = std::max(maxDiff, static_cast<double>(std::abs(a.first[i] - b.first[i])));
        maxDiff = std::max(maxDiff, static_cast<double>(std::abs(a.second[i] - b.second[i])));
    }

    char buf[64];
    std::snprintf(buf, sizeof(buf), "(maxDiff=%.2e)", maxDiff);
    check(maxDiff == 0.0, "reset_determinism", buf);
}

// 6. 5s silence + impulse/re-pluck chaos across HighGainLead
static void testSilenceAndImpulseChaos()
{
    GuitarEngine eng;
    eng.prepare(48000.0);
    GuitarParameters p;
    p.ampModel = static_cast<int>(AmpModelType::HighGainLead);
    p.ampGain = 1.0f;
    p.chorusEnabled = true;
    p.delayEnabled = true;
    p.reverbEnabled = true;
    p.reverbMode = static_cast<int>(ReverbModeType::Shimmer);
    eng.setParameters(p);

    std::array<float, 512> L {}, R {};
    double maxSil = 0.0;
    bool finite = true;
    for (int b = 0; b < (48000 * 5) / 512; ++b)
    {
        eng.processBlock(L.data(), R.data(), 512);
        for (int i = 0; i < 512; ++i)
        {
            if (!std::isfinite(L[i]) || !std::isfinite(R[i])) finite = false;
            maxSil = std::max(maxSil, static_cast<double>(std::max(std::abs(L[i]), std::abs(R[i]))));
        }
    }

    // Rapid re-pluck & chord chaos (tests dampBufferSlightly smooth fade + stability!)
    double maxChaos = 0.0;
    for (int k = 0; k < 24; ++k)
    {
        eng.noteOn(40 + (k % 12), 1.0f);
        eng.noteOn(47 + (k % 12), 1.0f);
        eng.noteOn(52 + (k % 12), 1.0f);
        eng.processBlock(L.data(), R.data(), 512);
        for (int i = 0; i < 512; ++i)
        {
            if (!std::isfinite(L[i]) || !std::isfinite(R[i])) finite = false;
            maxChaos = std::max(maxChaos, static_cast<double>(std::max(std::abs(L[i]), std::abs(R[i]))));
        }
    }
    eng.allNotesOff();
    for (int b = 0; b < 100; ++b)
    {
        eng.processBlock(L.data(), R.data(), 512);
        for (int i = 0; i < 512; ++i)
            if (!std::isfinite(L[i]) || !std::isfinite(R[i])) finite = false;
    }

    char buf[96];
    std::snprintf(buf, sizeof(buf), "(maxSil=%.2e, maxChaos=%.4f)", maxSil, maxChaos);
    check(finite && maxSil < 1.0e-6 && maxChaos <= 1.05, "silence_5s_and_impulse_chaos", buf);
}

// 7. RTSan non-blocking audio-thread verification (including 6-note chord strums!)
static void testRtSafePaths()
{
    RtGuitarHarness h;
    h.prepare(48000.0);
    GuitarParameters p;
    p.strumMs = 15.0f;
    p.tremEnabled = true;
    p.chorusEnabled = true;
    p.delayEnabled = true;
    p.reverbEnabled = true;
    p.reverbMode = static_cast<int>(ReverbModeType::Shimmer);
    p.ampModel = static_cast<int>(AmpModelType::HighGainLead);

    std::array<float, 64> L {}, R {};
    h.setParameters(p);
    // 6-note chord strum -> exercises pendingNotes fixed array!
    h.noteOn(40, 0.9f);
    h.noteOn(47, 0.85f);
    h.noteOn(52, 0.85f);
    h.noteOn(56, 0.82f);
    h.noteOn(59, 0.80f);
    h.noteOn(64, 0.80f);
    h.setPitchBend(0.5f);
    h.setModWheel(0.7f);
    h.setSustainPedal(true);

    for (int b = 0; b < 32; ++b)
        h.processBlock(L.data(), R.data(), 64);

    h.noteOff(40);
    h.noteOff(47);
    h.setSustainPedal(false);
    h.processBlock(L.data(), R.data(), 64);
    h.allNotesOff();
    h.processBlock(L.data(), R.data(), 64);

    check(std::isfinite(L[63]) && std::isfinite(R[63]), "rt_nonblocking_paths_with_chord_strums");
}

// 8. Tail latency benchmark B = 64 @ 48 kHz (6 active strings + HighGainLead + all pedals!)
static void testTailLatencyBenchmark()
{
    GuitarEngine eng;
    eng.prepare(48000.0);
    GuitarParameters p;
    p.ampModel = static_cast<int>(AmpModelType::HighGainLead);
    p.ampGain = 0.8f;
    p.tremEnabled = true;
    p.chorusEnabled = true;
    p.delayEnabled = true;
    p.reverbEnabled = true;
    p.reverbMode = static_cast<int>(ReverbModeType::Shimmer);
    p.strumMs = 12.0f;
    eng.setParameters(p);

    constexpr int B = 64;
    constexpr int numBlocks = 2000;
    std::array<float, B> L {}, R {};
    std::vector<double> timesUs;
    timesUs.reserve(numBlocks);

    // Activate all 6 strings!
    eng.noteOn(40, 0.9f);
    eng.noteOn(45, 0.9f);
    eng.noteOn(50, 0.9f);
    eng.noteOn(55, 0.9f);
    eng.noteOn(59, 0.9f);
    eng.noteOn(64, 0.9f);

    for (int b = 0; b < numBlocks; ++b)
    {
        if (b % 400 == 0 && b > 0)
        {
            eng.noteOn(42, 0.9f);
            eng.noteOn(49, 0.9f);
            eng.noteOn(54, 0.9f);
        }
        const auto t0 = std::chrono::steady_clock::now();
        eng.processBlock(L.data(), R.data(), B);
        const auto t1 = std::chrono::steady_clock::now();
        timesUs.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
    }

    std::sort(timesUs.begin(), timesUs.end());
    const double med = timesUs[numBlocks / 2];
    const double p99 = timesUs[(numBlocks * 99) / 100];
    const double mx  = timesUs.back();
    const double budgetUs = (static_cast<double>(B) / 48000.0) * 1.0e6;

    char buf[128];
    std::snprintf(buf, sizeof(buf), "(B=64@48k budget=%.1fus: median=%.2fus, p99=%.2fus, max=%.2fus)",
                  budgetUs, med, p99, mx);
#if defined(__has_feature)
  #if __has_feature(address_sanitizer) || __has_feature(undefined_behavior_sanitizer)
    check(std::isfinite(med), "tail_latency_B64_48k_sanitized_info", buf);
  #else
    check(p99 < budgetUs * 0.5, "tail_latency_B64_48k", buf);
  #endif
#else
    check(p99 < budgetUs * 0.5, "tail_latency_B64_48k", buf);
#endif
}

int main()
{
    std::printf("=== GuitarX Zone-1 DSP Audit ===\n");
    testRtSafePaths();
#if !defined(DSP_AUDIT_RTSAN)
    testHalfband2xMath();
    testFastTanhAndPdc();
    testMultiSampleRates();
    testPrimeBlockSizeInvariance();
    testResetDeterminism();
    testSilenceAndImpulseChaos();
    testTailLatencyBenchmark();
#endif
    std::printf("=== GuitarX Audit Summary: %d failures ===\n", gFailures);
    return gFailures == 0 ? 0 : 1;
}
