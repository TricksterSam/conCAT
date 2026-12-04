#pragma once
#include <vector>

#include "replacer/Limits.hpp"
#include "replacer/Scanner.hpp"

namespace replacer {

struct Remaining {
    double seconds;
    long files;  // may go negative if over budget
    long long cacheBytes;
};

// Tracks which directories' own files are selected, against the per-bank Limits.
class Selection {
public:
    Selection(const ScanResult& scan, Limits limits = {});

    bool overBudget() const;  // whole tree exceeds limits: picker needed
    bool isSelected(int dir) const { return own_[dir]; }

    // Selects/deselects the directory's own files, optionally with all descendants.
    void select(int dir, bool recursive);
    void deselect(int dir, bool recursive);

    // True if selecting would still fit (own files only, or whole subtree).
    bool fits(int dir, bool recursive) const;

    // Greedy, smallest directories first, until nothing else fits.
    void autoFit();
    void selectAll();

    Remaining remaining() const;
    bool withinLimits() const;
    std::vector<int> selectedDirs() const;

private:
    void apply(int dir, bool recursive, bool value);
    struct Totals { double seconds = 0; long files = 0; };
    Totals totals() const;
    bool fitsTotals(const Totals& t) const;

    const ScanResult& scan_;
    Limits limits_;
    std::vector<char> own_;
};

}  // namespace replacer
