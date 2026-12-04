#pragma once
#include <array>
#include <cstddef>

namespace replacer {

// Matching controls shared by every wrapper (VST3/CLAP, Pd, Rack) and mirrored
// in prototype/mosaic.py. Defaults are the values tuned by ear.
struct ControlInfo {
    const char* id;     // stable key for presets and Pd messages
    const char* label;  // text shown to the user
    const char* hint;
    float min, max, def;
    float step = 0.f;          // 0 = continuous; otherwise the control moves in whole steps of this size
    float displayScale = 1.f;  // what front ends multiply the value by for display...
    const char* unit = "";    // ...and the unit they show it in
};

enum Control { Tone, Loudness, Brightness, Attack, Smoothness, Variety, Freshness, Length, Adapt, Pulse, kNumControls };

inline constexpr std::array<ControlInfo, kNumControls> kControls{{
    {"tone", "Tone", "How closely the timbre (spectral shape) must match", 0.f, 3.f, 1.f},
    {"loudness", "Loudness", "How closely the level must match", 0.f, 3.f, 1.f},
    {"brightness", "Brightness", "How closely high-frequency content and noisiness must match", 0.f, 3.f, 1.f},
    {"attack", "Attack", "How closely the start of a sound (transient sharpness) must match", 0.f, 3.f, 1.f},
    {"smoothness", "Smoothness", "Higher keeps playing the same source longer; lower follows the input exactly", 0.f, 2.f, 0.5f},
    {"variety", "Variety", "Higher picks randomly among more of the closest matches", 0.f, 1.f, 0.3f},
    {"freshness", "Freshness", "Higher nudges the match away from sounds used a moment ago; 0 allows repeats", 0.f, 3.f, 1.f},
    {"length", "Length", "Length of each replacement grain. Longer grains fade in and out more slowly and blend sustained music more smoothly; "
               "sudden onsets still cut in with a fast attack", 1.f, 8.f, 1.f, 1.f, 1000.f * 2048.f / 48000.f, " ms"},
    {"adapt", "Adapt", "How far Length follows the input. 0: every grain is exactly Length. 100 %: Length is the maximum, reached on steady "
               "sounds, while changing sounds and onsets get short grains", 0.f, 1.f, 1.f, 0.f, 100.f, " %"},
    {"pulse", "Pulse", "How strongly the engine follows a steady beat or subdivision in the input. Once the pulse is clear it locks, "
               "listens harder on the beat, ends grains at the beat and refreshes the sound there; when the pulse fades it lets go. 0: off",
     0.f, 1.f, 0.5f, 0.f, 100.f, " %"},
}};

struct MatchParams {
    std::array<float, kNumControls> v = defaults();

    static constexpr std::array<float, kNumControls> defaults()
    {
        std::array<float, kNumControls> d{};
        for (std::size_t i = 0; i < kNumControls; ++i) d[i] = kControls[i].def;
        return d;
    }

    void set(Control c, float x)
    {
        const auto& i = kControls[c];
        v[c] = x < i.min ? i.min : (x > i.max ? i.max : x);
    }
    float get(Control c) const { return v[c]; }

    // Number of nearest candidates to choose among: 1 (always the best) to 8.
    // Grain length in units of the base grain (1 to 8).
    int lengthSteps() const { return static_cast<int>(v[Length] + 0.5f); }

    int candidates() const { return 1 + static_cast<int>(v[Variety] * 7.0f + 0.5f); }
};

}  // namespace replacer
