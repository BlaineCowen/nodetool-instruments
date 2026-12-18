#include "../brass/src/dsp/BrassSynth.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

using namespace physix_brass;

namespace
{

bool check(bool cond, const std::string& msg)
{
    if (!cond)
    {
        std::cerr << "[FAIL] " << msg << "\n";
        return false;
    }
    std::cout << "[PASS] " << msg << "\n";
    return true;
}

double estimatePitch(const std::vector<double>& x, double fs, double targetF0)
{
    const int minLag = std::max(4, static_cast<int>(std::floor(fs / (targetF0 * 1.4))));
    const int maxLag = std::min(static_cast<int>(x.size()) / 2 - 1,
                                static_cast<int>(std::ceil(fs / (targetF0 * 0.65))));
    const int start  = static_cast<int>(0.28 * fs);
    const int win    = std::min(static_cast<int>(x.size()) - start - maxLag - 1, static_cast<int>(0.18 * fs));
    if (win < 64 || maxLag <= minLag) return 0.0;

    int bestLag = minLag;
    double best = -1.0e30;
    for (int lag = minLag; lag <= maxLag; ++lag)
    {
        double c = 0.0;
        for (int i = 0; i < win; ++i)
            c += x[static_cast<size_t>(start + i)] * x[static_cast<size_t>(start + i + lag)];
        if (c > best)
        {
            best    = c;
            bestLag = lag;
        }
    }
    return fs / static_cast<double>(bestLag);
}

} // namespace

int main()
{
    bool ok = true;
    constexpr double fs = 48000.0;
    constexpr int numSamples = static_cast<int>(0.85 * fs);

    struct InstCase
    {
        WindInstrument inst;
        const char*    name;
        int            midi;
        double         pressure;
    };

    const InstCase cases[] = {
        { WindInstrument::BrassEnsemble, "BrassEnsemble (F4)", 65, 0.78 },
        { WindInstrument::FrenchHorn,    "FrenchHorn (C4)",    60, 0.74 },
        { WindInstrument::Trumpet,       "Trumpet (A4)",       69, 0.84 },
        { WindInstrument::Trombone,      "Trombone (F3)",      53, 0.80 },
        { WindInstrument::Clarinet,      "Clarinet (G4)",      67, 0.68 },
        { WindInstrument::Flute,         "Flute (C5)",         72, 0.72 }
    };

    for (const auto& c : cases)
    {
        BrassSynth synth;
        synth.prepare(fs);

        BrassParams p;
        p.instrument     = c.inst;
        p.breathPressure = c.pressure;
        p.lipTension     = 0.50;
        p.flareBright    = 0.66;
        p.ensembleSpread = (c.inst == WindInstrument::BrassEnsemble) ? 0.78 : 0.15;
        p.vibratoDepth   = 0.0;  // disable vibrato for precise pitch check
        p.slideGlideSec  = 0.0;
        p.roomMix        = 0.25; // keep hall light so autocorrelation tracks direct wave cleanly
        synth.setParameters(p);

        synth.noteOn(c.midi, 0.85);

        std::vector<double> mono(static_cast<size_t>(numSamples), 0.0);
        bool finite = true;
        double sumSq = 0.0;
        double peak  = 0.0;

        for (int i = 0; i < numSamples; ++i)
        {
            if (i == static_cast<int>(0.68 * fs))
                synth.noteOff(c.midi);

            float l = 0.0f, r = 0.0f;
            synth.renderSample(l, r);
            if (!std::isfinite(l) || !std::isfinite(r))
                finite = false;

            const double m = 0.5 * (static_cast<double>(l) + static_cast<double>(r));
            mono[static_cast<size_t>(i)] = m;
            sumSq += m * m;
            peak = std::max({ peak, static_cast<double>(std::abs(l)), static_cast<double>(std::abs(r)) });
        }

        const double rms      = std::sqrt(sumSq / static_cast<double>(numSamples));
        const double targetF0 = 440.0 * std::pow(2.0, (static_cast<double>(c.midi) - 69.0) / 12.0);
        const double estF0    = estimatePitch(mono, fs, targetF0);
        const double ratio    = estF0 / targetF0;

        ok &= check(finite && rms > 0.004 && peak <= 1.01,
                    std::string(c.name) + " self-sustained & finite (RMS=" + std::to_string(rms)
                        + ", peak=" + std::to_string(peak) + ")");
        ok &= check(ratio > 0.94 && ratio < 1.06,
                    std::string(c.name) + " pitch accuracy (est=" + std::to_string(estF0)
                        + " Hz vs target=" + std::to_string(targetF0) + " Hz, ratio=" + std::to_string(ratio) + ")");
    }

    // Test 4-note fortissimo brass chord Lyapunov stability (peak <= 1.01)
    {
        BrassSynth synth;
        synth.prepare(fs);

        BrassParams p;
        p.instrument     = WindInstrument::BrassEnsemble;
        p.breathPressure = 1.30; // Fortissimo cuivré blow
        p.flareBright    = 0.92;
        p.cuivreDrive    = 0.95;
        p.ensembleSpread = 0.88;
        p.roomMix        = 0.55;
        p.masterGain     = 1.10;
        synth.setParameters(p);

        for (int n : { 46, 53, 58, 62 }) // Heroic fortissimo Bb major chord
            synth.noteOn(n, 1.0);

        bool stable = true;
        double peak = 0.0;
        double sumSq = 0.0;
        constexpr int chordSamples = static_cast<int>(0.90 * fs);
        for (int i = 0; i < chordSamples; ++i)
        {
            float l = 0.0f, r = 0.0f;
            synth.renderSample(l, r);
            if (!std::isfinite(l) || !std::isfinite(r))
                stable = false;
            const double m = 0.5 * (static_cast<double>(l) + static_cast<double>(r));
            sumSq += m * m;
            peak = std::max({ peak, static_cast<double>(std::abs(l)), static_cast<double>(std::abs(r)) });
        }

        const double rms = std::sqrt(sumSq / static_cast<double>(chordSamples));
        ok &= check(stable && rms > 0.01 && peak <= 1.01,
                    "4-note fortissimo brass chord Lyapunov stability (RMS=" + std::to_string(rms)
                        + ", peak=" + std::to_string(peak) + ")");
    }

    // ------------------------------------------------------------------
    // Articulation continuum
    // ------------------------------------------------------------------
    auto soloTrumpet = []
    {
        BrassParams p;
        p.instrument     = WindInstrument::Trumpet;
        p.breathPressure = 0.84;
        p.lipTension     = 0.58;
        p.flareBright    = 0.82;
        p.ensembleSpread = 0.0;
        p.attackSec      = 0.042;
        p.releaseSec     = 0.16;
        p.vibratoDepth   = 0.0;
        p.slideGlideSec  = 0.015;
        p.cuivreDrive    = 0.68;
        p.roomMix        = 0.0;
        return p;
    };
    struct Ev { double t; int kind; int a; double b; }; // kind 0 on, 1 off, 2 cc, 3 bend
    auto renderEvents = [&](BrassParams p, const std::vector<Ev>& evs, double sec, std::vector<double>& mono, int block = 256)
    {
        BrassSynth synth;
        synth.prepare(fs);
        synth.setParameters(p);
        const int n = static_cast<int>(sec * fs);
        mono.assign(static_cast<size_t>(n), 0.0);
        size_t ei = 0;
        double peak = 0.0;
        bool finite = true;
        for (int i = 0; i < n; ++i)
        {
            if (i % block == 0) synth.setParameters(p);
            while (ei < evs.size() && evs[ei].t * fs <= i)
            {
                const auto& e = evs[ei++];
                if (e.kind == 0) synth.noteOn(e.a, e.b);
                else if (e.kind == 1) synth.noteOff(e.a);
                else if (e.kind == 2) synth.controller(e.a, static_cast<int>(e.b));
                else synth.pitchBend(e.b);
            }
            float l = 0.0f, r = 0.0f;
            synth.renderSample(l, r);
            finite = finite && std::isfinite(l) && std::isfinite(r);
            peak = std::max({ peak, static_cast<double>(std::abs(l)), static_cast<double>(std::abs(r)) });
            mono[static_cast<size_t>(i)] = 0.5 * (static_cast<double>(l) + static_cast<double>(r));
        }
        return finite && peak <= 1.01;
    };
    auto rmsDb = [&](const std::vector<double>& x, double a, double b)
    {
        double s = 0.0;
        const int i0 = static_cast<int>(a * fs), i1 = static_cast<int>(b * fs);
        for (int i = i0; i < i1; ++i) s += x[static_cast<size_t>(i)] * x[static_cast<size_t>(i)];
        return 10.0 * std::log10(s / std::max(1, i1 - i0) + 1.0e-20);
    };
    auto withArt = [&](int a)
    {
        auto p = soloTrumpet();
        p.artA = a; p.artB = a;
        return p;
    };
    const std::vector<Ev> phrase = {
        { 0.10, 0, 67, 0.8 }, { 0.70, 0, 72, 0.8 }, { 0.75, 1, 67, 0 }, { 1.30, 1, 72, 0 },
        { 1.36, 0, 72, 0.9 }, { 1.80, 1, 72, 0 }, { 1.90, 0, 76, 0.7 }, { 2.40, 1, 76, 0 }
    };

    // Every named articulation (and every mute) stays finite and bounded.
    {
        bool allOk = true;
        std::vector<double> x;
        for (int a = 0; a < kNumNamedArts; ++a)
            for (double mute : { 0.0, 1.0 / 3.0, 2.0 / 3.0, 1.0 })
            {
                auto p = withArt(a);
                p.muteMorph = mute;
                if (!renderEvents(p, phrase, 3.0, x)) { allOk = false; std::cerr << "  bad: art " << a << " mute " << mute << "\n"; }
            }
        ok &= check(allOk, "all 19 articulations x 4 mutes finite and bounded");
    }

    // Lip slur on one bore dips far less than a tongued re-attack.
    {
        std::vector<double> leg, ton;
        const std::vector<Ev> pair = { { 0.10, 0, 67, 0.8 }, { 0.70, 0, 72, 0.8 }, { 0.75, 1, 67, 0 }, { 1.2, 1, 72, 0 } };
        // a short tongued note (held 0.3 s): stopped by the tongue, no breath tail
        const std::vector<Ev> det  = { { 0.35, 0, 67, 0.8 }, { 0.65, 1, 67, 0 }, { 0.70, 0, 72, 0.8 }, { 1.2, 1, 72, 0 } };
        renderEvents(withArt(1), pair, 1.4, leg);   // Legato
        renderEvents(withArt(0), det, 1.4, ton);    // Sustain, detached
        auto minDip = [&](const std::vector<double>& x)
        {
            const double body = rmsDb(x, 0.50, 0.62);
            double mn = 1.0e9;
            for (double t = 0.64; t < 0.72; t += 0.002) mn = std::min(mn, rmsDb(x, t, t + 0.006));
            return mn - body;
        };
        const double dl = minDip(leg), dt = minDip(ton);
        ok &= check(dl > -8.0 && dt < -15.0,
                    "slur dip (" + std::to_string(dl) + " dB) shallow, tongued gap (" + std::to_string(dt) + " dB) deep");
    }

    // A tongue control at its default must be exactly "as played", also when the host hands it
    // back as about -2e-8 (a float parameter at its default) or CC28 sits at 64: any softness
    // at all once sent default notes down the same-bore "d" path.
    {
        // detached (30 ms gaps) and overlapping (keys held 40 ms into the next note)
        const std::vector<Ev> line = { { 0.10, 0, 67, 0.8 }, { 0.37, 1, 67, 0 }, { 0.40, 0, 69, 0.8 }, { 0.74, 0, 71, 0.8 },
                                       { 0.78, 1, 69, 0 }, { 1.04, 0, 72, 0.8 }, { 1.08, 1, 71, 0 }, { 1.5, 1, 72, 0 } };
        auto p = withArt(0);
        std::vector<double> ref, host, cc64;
        p.attackHardness = 0.0;                renderEvents(p, line, 1.8, ref);
        p.attackHardness = -2.235174179077148e-8; renderEvents(p, line, 1.8, host);
        p.attackHardness = 0.0;
        std::vector<Ev> withCc = line;
        withCc.insert(withCc.begin(), { 0.01, 2, 28, 64 });
        renderEvents(p, withCc, 1.8, cc64);
        double d1 = 0.0, d2 = 0.0;
        for (size_t i = 0; i < ref.size(); ++i) { d1 = std::max(d1, std::abs(ref[i] - host[i])); d2 = std::max(d2, std::abs(ref[i] - cc64[i])); }
        ok &= check(d1 == 0.0 && d2 == 0.0, "tongue at its default is exactly as played (host -2e-8: " + std::to_string(d1)
                    + ", CC28 64: " + std::to_string(d2) + ")");
    }

    // Staccato self-terminates while the key is still held.
    {
        std::vector<double> x;
        const std::vector<Ev> held = { { 0.10, 0, 69, 0.8 }, { 1.0, 1, 69, 0 } };
        renderEvents(withArt(9), held, 1.2, x);
        const double body = rmsDb(x, 0.13, 0.18), late = rmsDb(x, 0.5, 0.9);
        ok &= check(body - late > 40.0, "staccato stops on its own (" + std::to_string(body - late) + " dB down while held)");
    }

    // Keyswitches are swallowed and select the articulation.
    {
        auto p = withArt(0);
        std::vector<double> x;
        const std::vector<Ev> ks = { { 0.05, 0, 9, 1.0 }, { 0.06, 1, 9, 0 }, { 0.10, 0, 69, 0.8 }, { 1.0, 1, 69, 0 } };
        renderEvents(p, ks, 1.2, x);
        const double body = rmsDb(x, 0.13, 0.18), late = rmsDb(x, 0.5, 0.9);
        ok &= check(body - late > 40.0, "keyswitch A-1 selects Staccato and makes no sound itself");
    }

    // A -> B blend is continuous: tiny blend steps give tiny output changes.
    {
        std::vector<double> x0, x1;
        auto p = soloTrumpet();
        p.artA = 0; p.artB = 6; // Sustain -> Sforzando
        p.artBlend = 0.500; renderEvents(p, phrase, 2.6, x0);
        p.artBlend = 0.501; renderEvents(p, phrase, 2.6, x1);
        double num = 0.0, den = 0.0;
        for (size_t i = 0; i < x0.size(); ++i) { num += (x1[i] - x0[i]) * (x1[i] - x0[i]); den += x0[i] * x0[i]; }
        const double relDb = 10.0 * std::log10(num / den + 1.0e-30);
        ok &= check(relDb < -30.0, "blend step 0.001 changes output by " + std::to_string(relDb) + " dB (continuous)");
    }

    // Block-size invariance and deterministic replay with articulations, CCs and bends.
    {
        auto p = soloTrumpet();
        p.artA = 12; p.artB = 14; p.artBlend = 0.4; p.muteMorph = 0.5;
        std::vector<Ev> evs = phrase;
        evs.push_back({ 0.30, 2, 1, 90 });
        evs.push_back({ 0.40, 3, 0, 0.5 });
        evs.push_back({ 0.90, 2, 24, 80 });
        evs.push_back({ 1.10, 2, 22, 100 });
        std::sort(evs.begin(), evs.end(), [](const Ev& a, const Ev& b) { return a.t < b.t; });
        std::vector<double> a, b, c;
        renderEvents(p, evs, 2.6, a, 512);
        renderEvents(p, evs, 2.6, b, 37);
        renderEvents(p, evs, 2.6, c, 512);
        double maxDiff = 0.0, repDiff = 0.0;
        for (size_t i = 0; i < a.size(); ++i)
        {
            maxDiff = std::max(maxDiff, std::abs(a[i] - b[i]));
            repDiff = std::max(repDiff, std::abs(a[i] - c[i]));
        }
        ok &= check(maxDiff <= 1.0e-5 && repDiff == 0.0,
                    "articulated render block-size invariant (" + std::to_string(maxDiff) + ") and repeatable");
    }

    std::cout << (ok ? "\nALL PHYSIX BRASS TESTS PASSED.\n" : "\nSOME BRASS TESTS FAILED.\n");
    return ok ? 0 : 1;
}
