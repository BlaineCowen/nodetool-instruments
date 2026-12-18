#pragma once

// ============================================================================
// Articulation continuum for Physix Brass.
//
// Every articulation is a point in one continuous space of playing gestures
// (ArtVector). Named articulations (sustain, legato, staccato, sfz, fall ...)
// are just fixed points in that space, so any blend between any two of them
// is itself a valid articulation, and a "Custom" point exposes every axis.
//
// The vector is latched per note at note-on (like a player deciding how to
// start a note); only the live modulation axes (shake, flutter, growl,
// half-valve) also accept real-time MIDI CC offsets.
//
// The neutral vector (kNeutralArt) reproduces the engine's original behaviour
// sample for sample: each axis only changes the sound once it moves away from
// its neutral value.
// ============================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>

namespace physix_brass
{

enum ArtDim : int
{
    kArtTongue = 0, // attack consonant: 0 breath ("h") .. 0.5 normal .. 1 hard tongue ("t") that also stops the previous note
    kArtAccent,     // onset pressure overshoot: 0 none .. 1 sforzando
    kArtSustain,    // level the accent decays to: 1 full .. 0.25 fortepiano
    kArtSwell,      // crescendo from soft over ~1 s: 0 none .. 1 full swell
    kArtLength,     // 0 held as written .. 1 staccatissimo: shorter, tongue-stopped release; self-terminates above ~0.3
    kArtLegato,     // connection to a held previous note: 0 re-tongued voice .. 1 lip slur on the same bore
    kArtGlide,      // slur pitch path: 0 lip-slur jump (6 ms, overshoot) .. 1 smeared portamento
    kArtScoop,      // onset bend from below: 0 none .. 1 five-semitone scoop
    kArtBend,       // release gesture: -1 long fall .. 0 none .. +1 doit
    kArtShake,      // lip trill toward the next partial: 0 none .. 1 three-semitone shake
    kArtFlutter,    // flutter-tongue (rolled-r air interruption): 0 .. 1
    kArtGrowl,      // throat growl (audio-rate breath roughness): 0 .. 1
    kArtHalfValve,  // half-valve: lossy, airy, flat and choked: 0 .. 1
    kArtVibrato,    // vibrato depth multiplier: 0 straight tone .. 1 normal .. 2 wide
    kNumArtDims
};

using ArtVector = std::array<double, kNumArtDims>;

struct ArtDimInfo
{
    std::string_view id;    // parameter id suffix
    std::string_view name;  // display name
    double           minV;
    double           maxV;
    double           neutral;
};

inline constexpr std::array<ArtDimInfo, kNumArtDims> kArtDims = {{
    { "tongue",    "Tongue",       0.0, 1.0, 0.5 },
    { "accent",    "Accent",       0.0, 1.0, 0.0 },
    { "sustain",   "Sustain Lvl",  0.25, 1.0, 1.0 },
    { "swell",     "Swell",        0.0, 1.0, 0.0 },
    { "length",    "Shortness",    0.0, 1.0, 0.0 },
    { "legato",    "Legato",       0.0, 1.0, 0.0 },
    { "glide",     "Slur Glide",   0.0, 1.0, 0.0 },
    { "scoop",     "Scoop",        0.0, 1.0, 0.0 },
    { "bend",      "Fall/Doit",   -1.0, 1.0, 0.0 },
    { "shake",     "Shake",        0.0, 1.0, 0.0 },
    { "flutter",   "Flutter",      0.0, 1.0, 0.0 },
    { "growl",     "Growl",        0.0, 1.0, 0.0 },
    { "halfValve", "Half Valve",   0.0, 1.0, 0.0 },
    { "vibrato",   "Vibrato Amt",  0.0, 2.0, 1.0 },
}};

inline constexpr ArtVector kNeutralArt = [] {
    ArtVector v{};
    for (size_t i = 0; i < v.size(); ++i) v[i] = kArtDims[i].neutral;
    return v;
}();

struct NamedArticulation
{
    std::string_view name;
    ArtVector        v;
};

namespace detail
{
// Build a named point from the neutral vector plus a few overrides.
struct ArtOverride { ArtDim d; double value; };
template <size_t N>
constexpr ArtVector artPoint(const ArtOverride (&o)[N])
{
    ArtVector v = kNeutralArt;
    for (size_t i = 0; i < N; ++i) v[static_cast<size_t>(o[i].d)] = o[i].value;
    return v;
}
} // namespace detail

// Order matters: it is the keyswitch order (lowest key first) and the menu order.
// The last entry, Custom, takes its coordinates from the per-axis parameters.
inline constexpr int kNumNamedArts = 19;
inline constexpr int kArtCustom    = kNumNamedArts - 1;

inline constexpr std::array<NamedArticulation, kNumNamedArts> kNamedArts = {{
    { "Sustain",       detail::artPoint({ { kArtTongue, 0.75 }, { kArtAccent, 0.08 } }) },
    { "Legato",        detail::artPoint({ { kArtTongue, 0.35 }, { kArtLegato, 1.0 } }) },
    { "Portamento",    detail::artPoint({ { kArtTongue, 0.30 }, { kArtLegato, 1.0 }, { kArtGlide, 1.0 } }) },
    { "Soft Attack",   detail::artPoint({ { kArtTongue, 0.0 }, { kArtVibrato, 0.8 } }) },
    { "Detache",       detail::artPoint({ { kArtTongue, 0.70 }, { kArtLength, 0.22 } }) },
    { "Marcato",       detail::artPoint({ { kArtTongue, 0.95 }, { kArtAccent, 0.55 }, { kArtSustain, 0.82 }, { kArtLength, 0.10 } }) },
    { "Sforzando",     detail::artPoint({ { kArtTongue, 1.0 }, { kArtAccent, 1.0 }, { kArtSustain, 0.55 } }) },
    { "Fortepiano",    detail::artPoint({ { kArtTongue, 0.9 }, { kArtAccent, 0.75 }, { kArtSustain, 0.25 } }) },
    { "Swell",         detail::artPoint({ { kArtTongue, 0.15 }, { kArtSwell, 1.0 } }) },
    { "Staccato",      detail::artPoint({ { kArtTongue, 0.88 }, { kArtLength, 0.75 }, { kArtVibrato, 0.0 } }) },
    { "Staccatissimo", detail::artPoint({ { kArtTongue, 1.0 }, { kArtLength, 0.95 }, { kArtAccent, 0.2 }, { kArtVibrato, 0.0 } }) },
    { "Scoop",         detail::artPoint({ { kArtTongue, 0.75 }, { kArtScoop, 0.7 } }) },
    { "Fall",          detail::artPoint({ { kArtTongue, 0.62 }, { kArtBend, -0.8 } }) },
    { "Doit",          detail::artPoint({ { kArtTongue, 0.62 }, { kArtBend, 0.7 } }) },
    { "Shake",         detail::artPoint({ { kArtTongue, 0.62 }, { kArtShake, 0.85 }, { kArtVibrato, 0.0 } }) },
    { "Flutter",       detail::artPoint({ { kArtTongue, 0.62 }, { kArtFlutter, 1.0 }, { kArtVibrato, 0.0 } }) },
    { "Growl",         detail::artPoint({ { kArtTongue, 0.62 }, { kArtGrowl, 1.0 }, { kArtVibrato, 0.4 } }) },
    { "Half Valve",    detail::artPoint({ { kArtTongue, 0.30 }, { kArtHalfValve, 1.0 } }) },
    { "Custom",        kNeutralArt },
}};

inline ArtVector lerpArt(const ArtVector& a, const ArtVector& b, double t) noexcept
{
    if (t <= 0.0) return a;
    if (t >= 1.0) return b;
    ArtVector r{};
    for (size_t i = 0; i < r.size(); ++i)
        r[i] = a[i] + (b[i] - a[i]) * t;
    return r;
}

// Mute morph nodes: 0 open .. 1/3 straight .. 2/3 cup .. 1 harmon (stem out).
struct MuteNode
{
    double hpHz, hpQ;     // low cut
    double pkHz, pkDb, pkQ; // nasal / formant peak
    double lpHz, lpQ;     // high cut
    double gainDb;
};

inline constexpr std::array<MuteNode, 4> kMuteNodes = {{
    {   20.0, 0.707, 1000.0,  0.0, 1.0, 20000.0, 0.707,  0.0 }, // open
    {  700.0, 0.80,  1800.0,  9.0, 1.6, 12000.0, 0.70,  -5.0 }, // straight
    {  150.0, 0.70,   700.0,  4.0, 1.0,  1600.0, 0.80,  -7.0 }, // cup
    { 1100.0, 1.00,  1500.0, 14.0, 3.5,  4800.0, 1.00,  -6.0 }, // harmon
}};

inline MuteNode muteAt(double morph, double wah) noexcept
{
    const double x  = std::clamp(morph, 0.0, 1.0) * 3.0;
    const int    i0 = std::min(2, static_cast<int>(x));
    const double t  = x - static_cast<double>(i0);
    const auto&  a  = kMuteNodes[static_cast<size_t>(i0)];
    const auto&  b  = kMuteNodes[static_cast<size_t>(i0 + 1)];
    auto lg = [t](double u, double v) { return u * std::pow(v / u, t); };   // log-frequency interpolation
    auto ln = [t](double u, double v) { return u + (v - u) * t; };
    MuteNode m{ lg(a.hpHz, b.hpHz), ln(a.hpQ, b.hpQ), lg(a.pkHz, b.pkHz), ln(a.pkDb, b.pkDb),
                ln(a.pkQ, b.pkQ),  lg(a.lpHz, b.lpHz), ln(a.lpQ, b.lpQ),   ln(a.gainDb, b.gainDb) };

    // Wah (plunger / harmon stem hand): closing darkens and lowers the formant.
    const double w = std::clamp(wah, 0.0, 1.0);
    m.pkHz *= 0.55 + 0.45 * w;
    m.pkDb += 6.0 * (1.0 - w);
    m.lpHz  = std::min(m.lpHz, 600.0 * std::pow(m.lpHz / 600.0, w));
    m.gainDb -= 4.0 * (1.0 - w);
    return m;
}

} // namespace physix_brass
