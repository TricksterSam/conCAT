#include <algorithm>
#include <map>
#include <set>
#include <unordered_map>

#include "replacer/Database.hpp"

namespace fs = std::filesystem;

namespace replacer {

namespace {

// Number of trailing path components shared by a and b.
int commonSuffix(const fs::path& a, const fs::path& b)
{
    std::vector<std::string> x, y;
    for (const auto& c : a) x.push_back(c.generic_string());
    for (const auto& c : b) y.push_back(c.generic_string());
    int n = 0;
    while (n < static_cast<int>(x.size()) && n < static_cast<int>(y.size()) &&
           x[x.size() - 1 - n] == y[y.size() - 1 - n])
        ++n;
    return n;
}

}  // namespace

RelinkResult relinkFromFolder(Database& db, const fs::path& baseDir, const fs::path& folder,
                              const std::atomic<bool>* cancel)
{
    RelinkResult result;
    auto cancelled = [&] { return cancel && cancel->load(); };

    const std::vector<int> missing = missingFiles(db, baseDir, true);
    std::set<std::uint64_t> neededSizes;
    for (int i : missing) neededSizes.insert(db.files[i].size);

    // Only files whose size matches a missing file can be candidates.
    std::map<std::uint64_t, std::vector<fs::path>> bySize;
    std::error_code ec;
    fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        if (cancelled()) { result.cancelled = true; break; }
        std::error_code e2;
        if (!it->is_regular_file(e2)) continue;
        const std::uint64_t size = it->file_size(e2);
        if (!e2 && neededSizes.count(size)) bySize[size].push_back(it->path());
    }
    for (auto& kv : bySize) std::sort(kv.second.begin(), kv.second.end());

    std::unordered_map<std::string, std::uint64_t> hashes;
    std::set<fs::path> used;
    const fs::path base = fs::absolute(baseDir, ec).lexically_normal();

    for (int i : missing) {
        if (result.cancelled || cancelled()) { result.cancelled = true; break; }
        FileEntry& e = db.files[i];
        const auto found = bySize.find(e.size);
        bool linked = false;
        if (found != bySize.end()) {
            const fs::path rel = fs::u8path(e.relPath), abs = fs::u8path(e.absPath);
            std::vector<std::pair<int, fs::path>> ranked;
            for (const fs::path& c : found->second) {
                if (used.count(c)) continue;
                ranked.emplace_back(std::max(commonSuffix(c, rel), commonSuffix(c, abs)), c);
            }
            std::stable_sort(ranked.begin(), ranked.end(),
                             [](const auto& a, const auto& b) { return a.first > b.first; });

            for (const auto& [score, cand] : ranked) {
                bool ok;
                if (e.hash == 0) {
                    ok = score >= 1;  // nothing to verify against: require the same file name
                } else {
                    const std::string key = cand.generic_string();
                    auto h = hashes.find(key);
                    if (h == hashes.end()) h = hashes.emplace(key, hashFile(cand)).first;
                    ok = h->second == e.hash;
                }
                if (!ok) continue;
                const fs::path abs2 = fs::absolute(cand, ec).lexically_normal();
                e.absPath = abs2.generic_u8string();
                const fs::path r = abs2.lexically_relative(base);
                e.relPath = (r.empty() ? abs2 : r).generic_u8string();
                e.active = true;
                used.insert(cand);
                linked = true;
                break;
            }
        }
        (linked ? result.relinked : result.remaining).push_back(i);
    }
    if (result.cancelled)
        for (int i : missing)
            if (std::find(result.relinked.begin(), result.relinked.end(), i) == result.relinked.end() &&
                std::find(result.remaining.begin(), result.remaining.end(), i) == result.remaining.end())
                result.remaining.push_back(i);
    return result;
}

}  // namespace replacer
