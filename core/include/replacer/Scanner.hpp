#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "replacer/Decode.hpp"

namespace replacer {

// Reads only header metadata (see readAudioHeader for the supported formats).
using HeaderReader = std::function<std::optional<AudioInfo>(const std::filesystem::path&)>;

struct DirNode {
    std::filesystem::path path;
    int parent = -1;
    std::vector<int> children;
    std::uint32_t ownFiles = 0;
    double ownSeconds = 0.0;
    std::uint32_t totalFiles = 0;  // recursive
    double totalSeconds = 0.0;     // recursive
};

struct ScanResult {
    std::vector<DirNode> nodes;  // nodes[0] is the root
    std::vector<std::filesystem::path> unreadable;
    bool cancelled = false;
};

// Walks root recursively. Safe to run on a worker thread; set `cancel` to stop.
// `progress` (optional) is called now and then with the audio files and folders found so far.
ScanResult scanDirectory(const std::filesystem::path& root,
                         const HeaderReader& reader = readAudioHeader,
                         const std::atomic<bool>* cancel = nullptr,
                         const std::function<void(std::size_t files, std::size_t dirs)>& progress = {});

}  // namespace replacer
