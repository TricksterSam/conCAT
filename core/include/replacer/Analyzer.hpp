#pragma once
#include <atomic>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "replacer/Database.hpp"
#include "replacer/Decode.hpp"
#include "replacer/Limits.hpp"

namespace replacer {

struct AnalyzeOptions {
    unsigned threads = 0;  // 0 = hardware concurrency
    Limits limits;         // enforced on decoded totals, in file order; files beyond them are skipped
    double maxFileSeconds = 1800.0;
    Decoder decoder;       // empty = decodeToMono
    // Called after each file completes, from worker threads (calls are serialized).
    std::function<void(std::size_t done, std::size_t total)> progress;
    // Like `progress`, and also says how much audio has been analyzed so far (seconds of decoded audio, including
    // files that are later dropped by the limits). Serialized with `progress`.
    std::function<void(std::size_t done, std::size_t total, double audioSeconds)> detail;
    const std::atomic<bool>* cancel = nullptr;
};

struct SkippedFile {
    std::filesystem::path path;
    std::string reason;
};

struct AnalysisReport {
    std::size_t filesAnalyzed = 0;
    std::size_t units = 0;
    double audioSeconds = 0.0;
    std::vector<SkippedFile> skipped;
    bool cancelled = false;
};

// Files directly inside `dir`, sorted, with a supported audio extension.
std::vector<std::filesystem::path> audioFilesIn(const std::filesystem::path& dir);

// Analyzes `files` into a fresh bank, replacing the contents of `db` on success.
// Units are 2048-sample grains at 48 kHz. Within a file, grains are anchored at each
// detected onset (flagged kUnitOnset) and then follow every 512 samples until the next
// onset, so a unit's successor is simply the next unit unless that one is flagged.
// On failure or cancel `db` is left unchanged. The caller sets db.name and db.selectedDirs.
Status analyzeFiles(const std::vector<std::filesystem::path>& files, const std::filesystem::path& baseDir,
                    Database& db, const AnalyzeOptions& options = {}, AnalysisReport* report = nullptr);

}  // namespace replacer
