#include "replacer/Scanner.hpp"

#include <algorithm>

namespace fs = std::filesystem;

namespace replacer {

ScanResult scanDirectory(const fs::path& root, const HeaderReader& reader, const std::atomic<bool>* cancel,
                         const std::function<void(std::size_t, std::size_t)>& progress)
{
    ScanResult r;
    r.nodes.emplace_back();
    r.nodes[0].path = root;

    auto cancelled = [&] { return cancel && cancel->load(); };
    std::size_t filesSeen = 0, dirsSeen = 0;
    auto report = [&] { if (progress) progress(filesSeen, dirsSeen); };

    // Iterative DFS; sorted so results are deterministic.
    std::vector<int> stack{0};
    while (!stack.empty()) {
        if (cancelled()) { r.cancelled = true; break; }
        const int id = stack.back();
        stack.pop_back();

        std::vector<fs::path> dirs, files;
        std::error_code ec;
        for (fs::directory_iterator it(r.nodes[id].path, fs::directory_options::skip_permission_denied, ec), end;
             !ec && it != end; it.increment(ec)) {
            std::error_code ec2;
            if (it->is_directory(ec2)) dirs.push_back(it->path());
            else if (it->is_regular_file(ec2)) files.push_back(it->path());
        }
        std::sort(dirs.begin(), dirs.end());
        std::sort(files.begin(), files.end());

        for (const auto& file : files) {
            if (cancelled()) { r.cancelled = true; break; }
            if (auto info = reader(file)) {
                r.nodes[id].ownFiles++;
                r.nodes[id].ownSeconds += info->seconds();
                if (++filesSeen % 16 == 0) report();
            } else if (isAudioFile(file)) {
                r.unreadable.push_back(file);
            }
        }
        dirsSeen += dirs.size() + (id == 0 ? 1 : 0);
        report();
        for (const auto& d : dirs) {
            DirNode n;
            n.path = d;
            n.parent = id;
            const int cid = static_cast<int>(r.nodes.size());
            r.nodes.push_back(std::move(n));
            r.nodes[id].children.push_back(cid);
        }
        // Push in reverse so the first child is visited first.
        for (auto it = r.nodes[id].children.rbegin(); it != r.nodes[id].children.rend(); ++it)
            stack.push_back(*it);
    }

    // Children always have larger ids than parents, so one reverse pass sums recursively.
    for (auto& n : r.nodes) { n.totalFiles = n.ownFiles; n.totalSeconds = n.ownSeconds; }
    for (int i = static_cast<int>(r.nodes.size()) - 1; i > 0; --i) {
        auto& p = r.nodes[r.nodes[i].parent];
        p.totalFiles += r.nodes[i].totalFiles;
        p.totalSeconds += r.nodes[i].totalSeconds;
    }
    return r;
}

}  // namespace replacer
