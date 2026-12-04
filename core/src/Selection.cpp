#include "replacer/Selection.hpp"

#include <algorithm>
#include <numeric>

namespace replacer {

Selection::Selection(const ScanResult& scan, Limits limits)
    : scan_(scan), limits_(limits), own_(scan.nodes.size(), 0)
{
}

bool Selection::fitsTotals(const Totals& t) const
{
    return t.seconds <= limits_.maxSeconds && t.files <= static_cast<long>(limits_.maxFiles) &&
           cacheBytesFor(t.seconds) <= limits_.maxCacheBytes;
}

bool Selection::overBudget() const
{
    if (scan_.nodes.empty()) return false;
    return !fitsTotals({scan_.nodes[0].totalSeconds, static_cast<long>(scan_.nodes[0].totalFiles)});
}

Selection::Totals Selection::totals() const
{
    Totals t;
    for (std::size_t i = 0; i < own_.size(); ++i)
        if (own_[i]) { t.seconds += scan_.nodes[i].ownSeconds; t.files += scan_.nodes[i].ownFiles; }
    return t;
}

void Selection::apply(int dir, bool recursive, bool value)
{
    own_[dir] = value;
    if (recursive)
        for (int c : scan_.nodes[dir].children) apply(c, true, value);
}

void Selection::select(int dir, bool recursive) { apply(dir, recursive, true); }
void Selection::deselect(int dir, bool recursive) { apply(dir, recursive, false); }
void Selection::selectAll() { select(0, true); }

bool Selection::fits(int dir, bool recursive) const
{
    Totals t = totals();
    std::vector<int> todo{dir};
    while (!todo.empty()) {
        const int d = todo.back();
        todo.pop_back();
        if (!own_[d]) { t.seconds += scan_.nodes[d].ownSeconds; t.files += scan_.nodes[d].ownFiles; }
        if (recursive) for (int c : scan_.nodes[d].children) todo.push_back(c);
    }
    return fitsTotals(t);
}

void Selection::autoFit()
{
    std::vector<int> order(scan_.nodes.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        return scan_.nodes[a].ownSeconds < scan_.nodes[b].ownSeconds;
    });
    std::fill(own_.begin(), own_.end(), 0);
    for (int d : order)
        if (scan_.nodes[d].ownFiles > 0 && fits(d, false)) own_[d] = 1;
}

Remaining Selection::remaining() const
{
    const Totals t = totals();
    return {limits_.maxSeconds - t.seconds, static_cast<long>(limits_.maxFiles) - t.files,
            static_cast<long long>(limits_.maxCacheBytes) - static_cast<long long>(cacheBytesFor(t.seconds))};
}

bool Selection::withinLimits() const { return fitsTotals(totals()); }

std::vector<int> Selection::selectedDirs() const
{
    std::vector<int> v;
    for (std::size_t i = 0; i < own_.size(); ++i)
        if (own_[i]) v.push_back(static_cast<int>(i));
    return v;
}

}  // namespace replacer
