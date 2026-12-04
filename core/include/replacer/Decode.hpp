#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <vector>

#include "replacer/Status.hpp"

namespace replacer {

struct AudioInfo {
    std::uint64_t frames = 0;
    double sampleRate = 0.0;
    double seconds() const { return sampleRate > 0 ? frames / sampleRate : 0.0; }
};

struct DecodedAudio {
    std::vector<float> samples;  // mono: channels are averaged
    double sampleRate = 0.0;
    std::uint64_t frames = 0;    // == samples.size()
};

// Built-in decoders cover WAV, FLAC and MP3 (via dr_libs). Other formats can be
// supported by injecting a Decoder/HeaderReader (e.g. JUCE's AudioFormatManager).
bool isAudioFile(const std::filesystem::path& file);

// Reads header metadata only. For MP3 without a length header the file is scanned.
std::optional<AudioInfo> readAudioHeader(const std::filesystem::path& file);

// Fails (without decoding everything) if the file is longer than maxSeconds.
Status decodeToMono(const std::filesystem::path& file, double maxSeconds, DecodedAudio& out);

using Decoder = std::function<Status(const std::filesystem::path&, double maxSeconds, DecodedAudio&)>;

}  // namespace replacer
