#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "replacer/Database.hpp"
#include "replacer/Decode.hpp"
#include "replacer/Features.hpp"
#include "replacer/Limits.hpp"

namespace replacer {

// Everything the real-time engine needs from one database, immutable after loading:
// z-scored features for matching and the decoded audio for playback. Only units whose
// audio could be loaded are present, and unit indices are local to the bank.
struct Bank {
    static constexpr std::uint32_t kNone = 0xFFFFFFFFu;

    std::string name;
    std::size_t count = 0;
    std::vector<float> mean, stddev;           // kFeatureCount each: the bank's own z-score statistics
    std::vector<float> z;                      // count x kFeatureStride, zero padded
    std::vector<float> blockMin, blockMax;     // (count / kBankBlock, rounded up) x kFeatureStride
    std::vector<float> loudnessDb;             // raw loudness per unit (for level matching)
    std::vector<std::uint32_t> next;           // following unit in the same file, or kNone
    std::vector<std::uint32_t> audioStart;     // index into `audio` of each unit's first sample
    std::vector<std::uint32_t> audioEnd;       // end (in `audio`) of the file each unit belongs to; bounds long grains. May be empty.
    std::vector<std::int16_t> audio;           // mono 48 kHz playback cache

    // Fast-path matching for transients: units flagged as onsets, described by their first 5 ms.
    std::vector<std::uint32_t> onsetUnits;
    std::vector<float> onsetRaw;               // onsetUnits.size() x kAttackFeatureCount
    std::vector<float> onsetZ;                 // same shape, z-scored
    float onsetMean[kAttackFeatureCount] = {};
    float onsetStd[kAttackFeatureCount] = {};

    // Number of live users (engine slots and sounding voices). Lets the owner free a
    // bank only after the audio thread has let go of it.
    mutable std::atomic<int> refs{0};

    std::uint64_t cacheBytes() const { return audio.size() * sizeof(std::int16_t); }
};

// Units are searched in blocks of consecutive units; each block stores the per-feature
// minimum and maximum so whole blocks can be skipped when they cannot hold a better match.
constexpr int kBankBlock = 16;

void buildBlockBounds(Bank& bank);  // call after z and count are final

struct BankLoadOptions {
    unsigned threads = 0;  // 0 = hardware concurrency
    Limits limits;
    double maxFileSeconds = 1800.0;
    Decoder decoder;  // empty = decodeToMono
    std::function<void(std::size_t done, std::size_t total)> progress;  // serialized
    const std::atomic<bool>* cancel = nullptr;
};

struct BankLoadReport {
    std::vector<int> missing;     // active files that could not be found (indices into Database::files)
    std::vector<int> changed;     // found, but the size differs from the analyzed file
    std::vector<int> unreadable;  // found, but could not be decoded
    bool truncated = false;       // stopped early at the cache limit
    std::size_t unitsLoaded = 0;
    bool cancelled = false;
};

// Decodes the database's active files into a playback cache and builds a Bank. Units of
// files that are missing, changed or unreadable are left out and reported. Fails only if
// cancelled, the feature set is not the current one, or no unit could be loaded.
Status loadBank(const Database& db, const std::filesystem::path& baseDir, std::shared_ptr<const Bank>& out,
                const BankLoadOptions& options = {}, BankLoadReport* report = nullptr);

}  // namespace replacer
