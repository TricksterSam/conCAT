#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "replacer/Status.hpp"

namespace replacer {

constexpr std::uint32_t kDbVersion = 1;
constexpr std::uint32_t kMaxFeatureCount = 4096;
constexpr std::uint32_t kUnitOnset = 1;  // Unit::flags bit: unit starts at a detected onset

// Which stored path is tried first when locating a file. Both are always stored.
enum class PathMode : std::uint32_t { ProjectRelative = 0, Absolute = 1 };

struct FileEntry {
    std::string relPath;  // UTF-8, '/' separators, relative to the database's folder
    std::string absPath;  // UTF-8, '/' separators
    std::uint64_t size = 0;
    std::int64_t mtime = 0;  // informational only; epoch differs between platforms
    std::uint64_t hash = 0;  // hashFile() at analysis time
    double sampleRate = 0.0;
    std::uint64_t frames = 0;
    bool active = true;  // false = ignored by the user; units are skipped but kept
};

struct Unit {
    std::uint32_t file = 0;    // index into Database::files
    std::uint32_t start = 0;   // samples at analysisRate
    std::uint32_t length = 0;  // samples at analysisRate
    std::uint32_t flags = 0;
};

// One bank. Features are stored row-major: units.size() x featureCount.
struct Database {
    std::string name;
    std::uint32_t featureCount = 0;
    std::uint32_t featureSet = 0;  // identifies the feature definitions; must match to compare against live input
    std::uint32_t analysisRate = 48000;
    PathMode pathMode = PathMode::ProjectRelative;
    std::vector<std::string> selectedDirs;  // directories chosen in the picker
    std::vector<FileEntry> files;
    std::vector<Unit> units;
    std::vector<float> features;
    std::vector<float> mean, stddev;  // z-score statistics, featureCount each

    const float* feature(std::size_t unit) const { return features.data() + unit * featureCount; }
    bool unitActive(std::size_t unit) const { return files[units[unit].file].active; }
    std::size_t activeUnitCount() const;
};

// Cheap content fingerprint: size plus the first and last 64 KiB. 0 if unreadable.
std::uint64_t hashFile(const std::filesystem::path& file);

// Builds a file entry (size, hash, mtime, paths) without touching a database.
FileEntry makeFileEntry(const std::filesystem::path& file, const std::filesystem::path& baseDir,
                        double sampleRate, std::uint64_t frames);

// Registers a file and returns its index.
int addFile(Database& db, const std::filesystem::path& file, const std::filesystem::path& baseDir,
            double sampleRate, std::uint64_t frames);

// ProjectRelative if every file lives under baseDir, otherwise Absolute.
void choosePathMode(Database& db, const std::filesystem::path& baseDir);

// Writes atomically (temp file, then rename). The body is checksummed.
Status saveDatabase(const Database& db, const std::filesystem::path& path);
// Validates everything and leaves `out` untouched on failure.
Status loadDatabase(const std::filesystem::path& path, Database& out);

// baseDir is the folder containing the database file.
std::vector<std::filesystem::path> candidatePaths(const FileEntry& f, PathMode mode,
                                                  const std::filesystem::path& baseDir);
std::optional<std::filesystem::path> locateFile(const FileEntry& f, PathMode mode,
                                                const std::filesystem::path& baseDir);

enum class FileStatus { Ok, Missing, Changed };  // Changed = found, but size differs

std::vector<FileStatus> checkFiles(const Database& db, const std::filesystem::path& baseDir);

// Indices of missing files. Ignored (inactive) files are skipped unless includeInactive.
std::vector<int> missingFiles(const Database& db, const std::filesystem::path& baseDir,
                              bool includeInactive = false);

void setActive(Database& db, const std::vector<int>& fileIndices, bool active);

struct RelinkResult {
    std::vector<int> relinked;   // found and updated (and reactivated)
    std::vector<int> remaining;  // still missing
    bool cancelled = false;
};

// Searches `folder` recursively for every missing file, active or ignored. A candidate
// must have the same size and hash; the best match is the one whose path shares the most
// trailing components with the original. Files that were renamed are still found.
RelinkResult relinkFromFolder(Database& db, const std::filesystem::path& baseDir,
                              const std::filesystem::path& folder,
                              const std::atomic<bool>* cancel = nullptr);

}  // namespace replacer
