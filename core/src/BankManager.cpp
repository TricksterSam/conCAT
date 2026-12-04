#include "replacer/BankManager.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>

#include "replacer/Analyzer.hpp"

namespace fs = std::filesystem;

namespace replacer {

namespace {

template <class... A>
std::string fmt(const char* f, A... a)
{
    char buf[256];
    std::snprintf(buf, sizeof buf, f, a...);
    return buf;
}

std::uint64_t nowMs()
{
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

std::string duration(double seconds)
{
    const long s = static_cast<long>(seconds + 0.5);
    if (s >= 3600) return fmt("%ldh%02ldm", s / 3600, (s % 3600) / 60);
    if (s >= 60) return fmt("%ldm%02lds", s / 60, s % 60);
    return fmt("%lds", s);
}

}  // namespace

// Share of the current phase that is done, or -1 if unknown. Analysis is measured in audio time when the total is
// known (files differ a lot in length), otherwise in files.
float BankManager::fractionOf(const Slot& s)
{
    const Busy ph = static_cast<Busy>(s.busy.load());
    if (ph != Busy::Analyzing && ph != Busy::Loading) return -1.f;
    const std::uint64_t tms = s.audioTotalMs.load();
    if (ph == Busy::Analyzing && tms > 0) return std::min(1.f, float(double(s.audioMs.load()) / double(tms)));
    const std::size_t t = s.total.load();
    return t > 0 ? std::min(1.f, float(s.done.load()) / float(t)) : -1.f;
}

BankManager::BankManager(Engine& engine) : engine_(engine)
{
    worker_ = std::thread([this] { workerMain(); });
}

BankManager::~BankManager()
{
    quit_ = true;
    for (auto& b : banks_) b.cancel->store(true);
    {
        std::lock_guard<std::mutex> l(jobMtx_);
    }
    jobCv_.notify_all();
    worker_.join();
    for (auto& r : requests_)
        if (r.pick) r.pick->cancel();
}

// ---- queries ------------------------------------------------------------------------------

BankManager::View BankManager::view(int i)
{
    std::lock_guard<std::mutex> l(mtx_);
    View v;
    const Slot& b = banks_[i];
    v.busy = static_cast<Busy>(b.busy.load());
    v.loaded = static_cast<bool>(b.bank);
    v.hasPath = !b.rdb.empty();
    v.name = b.name.empty() ? b.rdb.stem().string() : b.name;
    v.message = b.message;
    v.units = b.units;
    v.done = b.done;
    v.total = b.total;
    if (set_.bankInSlot(BankSet::A) == i) v.slot = 0;
    else if (set_.bankInSlot(BankSet::B) == i) v.slot = 1;
    return v;
}

std::uint64_t BankManager::generation(int i)
{
    std::lock_guard<std::mutex> l(mtx_);
    return banks_[i].gen;
}

int BankManager::bankInSlot(int s)
{
    std::lock_guard<std::mutex> l(mtx_);
    return set_.bankInSlot(static_cast<BankSet::Slot>(s));
}

bool BankManager::activity(float& fraction)
{
    std::lock_guard<std::mutex> l(mtx_);
    for (auto& b : banks_) {
        const Busy ph = static_cast<Busy>(b.busy.load());
        if (ph == Busy::Idle) continue;
        fraction = fractionOf(b);
        return true;
    }
    return false;
}

std::array<std::string, 3> BankManager::statusLines()
{
    std::array<std::string, 3> t;
    std::lock_guard<std::mutex> l(mtx_);
    for (int s = 0; s < 2; ++s) {
        const int i = set_.bankInSlot(static_cast<BankSet::Slot>(s));
        std::string line = s == 0 ? "A " : "B ";
        if (i < 0) {
            line += "-";
        } else {
            const Slot& b = banks_[i];
            line += std::to_string(i + 1) + " " + (b.name.empty() ? b.rdb.stem().string() : b.name);
            if (b.bank) line += fmt("  %zu units", b.units);
            else if (b.busy.load() == static_cast<int>(Busy::Idle)) line += b.rdb.empty() ? "  empty" : "  not loaded";
        }
        t[s] = line;
    }
    for (int i = 0; i < kNumBanks; ++i) {
        const Slot& b = banks_[i];
        const Busy ph = static_cast<Busy>(b.busy.load());
        if (ph != Busy::Idle) {
            static const char* words[] = {"", "Queued", "Scanning", "Choose folders", "Analyzing", "Loading", "Searching"};
            t[2] = fmt("Bank %d: %s", i + 1, words[static_cast<int>(ph)]);
            if (ph == Busy::Scanning) {
                if (b.done.load() > 0) t[2] += fmt(" %zu files, %zu folders", b.done.load(), b.aux.load());
            } else if (b.total.load() > 0 && (ph == Busy::Analyzing || ph == Busy::Loading)) {
                t[2] += fmt(" %zu/%zu", b.done.load(), b.total.load());
                const float f = fractionOf(b);
                const double elapsed = double(nowMs() - b.startMs.load()) / 1000.0;
                if (f >= 0.f) t[2] += fmt(" %d%%", static_cast<int>(f * 100.f));
                // Too early to extrapolate from the first few files.
                if (f >= 0.03f && f < 1.f && elapsed >= 3.0) t[2] += " ~" + duration(elapsed * (1.0 - f) / f);
            }
            return t;
        }
    }
    for (int i = 0; i < kNumBanks; ++i)
        if (!banks_[i].message.empty()) {
            t[2] = fmt("Bank %d: %s", i + 1, banks_[i].message.c_str());
            break;
        }
    return t;
}

// ---- commands -----------------------------------------------------------------------------

void BankManager::selectBank(int i)
{
    std::lock_guard<std::mutex> l(mtx_);
    if (set_.select(i) < 0) return;
    Slot& b = banks_[i];
    b.lastUsed = ++tick_;
    if (!b.bank && !b.rdb.empty() && b.busy.load() == static_cast<int>(Busy::Idle)) submitLoadLocked(i, false);
    publishLocked();
    evictLocked();
}

void BankManager::analyze(int i, const fs::path& source, const fs::path& rdb)
{
    analyze(i, std::vector<fs::path>{source}, rdb);
}

void BankManager::analyze(int i, const std::vector<fs::path>& sources, const fs::path& rdb)
{
    std::lock_guard<std::mutex> l(mtx_);
    Job j = beginJobLocked(i, Job::Analyze);
    j.sources = sources;
    j.path = rdb;
    submitLocked(std::move(j));
}

void BankManager::loadDatabaseFile(int i, const fs::path& rdb)
{
    std::lock_guard<std::mutex> l(mtx_);
    banks_[i].rdb = rdb;
    banks_[i].lastUsed = ++tick_;
    submitLoadLocked(i, true);
}

void BankManager::recheck(int i)
{
    std::lock_guard<std::mutex> l(mtx_);
    if (!banks_[i].rdb.empty()) submitLoadLocked(i, true);
}

void BankManager::clear(int i)
{
    std::lock_guard<std::mutex> l(mtx_);
    clearLocked(i);
    publishLocked();
}

void BankManager::clearAll()
{
    std::lock_guard<std::mutex> l(mtx_);
    for (int i = 0; i < kNumBanks; ++i) clearLocked(i);
    set_.restore(-1, -1, BankSet::A);
    publishLocked();
    for (auto& r : requests_)
        if (r.pick) r.pick->cancel();
    requests_.clear();
}

void BankManager::resolveMissing(const UiRequest& r, const fs::path& folder)
{
    std::lock_guard<std::mutex> l(mtx_);
    if (banks_[r.bank].gen != r.gen) return;
    Job j = beginJobLocked(r.bank, folder.empty() ? Job::Ignore : Job::Relink);
    j.folder = folder;
    j.path = banks_[r.bank].rdb;
    j.askMissing = false;
    submitLocked(std::move(j));
}

bool BankManager::popRequest(UiRequest& out)
{
    std::lock_guard<std::mutex> l(mtx_);
    while (!requests_.empty()) {
        UiRequest r = std::move(requests_.front());
        requests_.pop_front();
        if (banks_[r.bank].gen != r.gen) {
            if (r.pick) r.pick->cancel();
            continue;
        }
        out = std::move(r);
        return true;
    }
    return false;
}

// ---- session state ------------------------------------------------------------------------

BankManager::State BankManager::state()
{
    std::lock_guard<std::mutex> l(mtx_);
    State s;
    for (int i = 0; i < kNumBanks; ++i) s.paths[i] = banks_[i].rdb.string();
    s.slotA = set_.bankInSlot(BankSet::A);
    s.slotB = set_.bankInSlot(BankSet::B);
    s.next = set_.nextSlot();
    return s;
}

void BankManager::restore(const State& st)
{
    std::lock_guard<std::mutex> l(mtx_);
    for (int i = 0; i < kNumBanks; ++i) clearLocked(i);
    for (int i = 0; i < kNumBanks; ++i) banks_[i].rdb = st.paths[i];
    set_.restore(st.slotA, st.slotB, st.next);

    // The banks in the crossfade slots load first.
    std::vector<int> order;
    for (int s = 0; s < 2; ++s)
        if (set_.bankInSlot(static_cast<BankSet::Slot>(s)) >= 0) order.push_back(set_.bankInSlot(static_cast<BankSet::Slot>(s)));
    for (int i = 0; i < kNumBanks; ++i)
        if (std::find(order.begin(), order.end(), i) == order.end()) order.push_back(i);
    for (int i : order) {
        banks_[i].lastUsed = ++tick_;
        if (!banks_[i].rdb.empty()) submitLoadLocked(i, true);
    }
    publishLocked();
}

// ---- bookkeeping (mtx_ held) --------------------------------------------------------------

void BankManager::clearLocked(int i)
{
    Slot& b = banks_[i];
    b.cancel->store(true);
    b.cancel = std::make_shared<std::atomic<bool>>(false);
    ++b.gen;
    b.rdb.clear();
    b.name.clear();
    b.bank.reset();
    b.units = 0;
    b.message.clear();
    b.busy = static_cast<int>(Busy::Idle);
    b.done = b.total = 0;
    const int a = set_.bankInSlot(BankSet::A) == i ? -1 : set_.bankInSlot(BankSet::A);
    const int c = set_.bankInSlot(BankSet::B) == i ? -1 : set_.bankInSlot(BankSet::B);
    set_.restore(a, c, set_.nextSlot());
}

// Supersedes any job in flight for the bank. The loaded bank (if any) keeps playing meanwhile.
BankManager::Job BankManager::beginJobLocked(int i, Job::Kind kind)
{
    Slot& b = banks_[i];
    b.cancel->store(true);
    b.cancel = std::make_shared<std::atomic<bool>>(false);
    ++b.gen;
    b.message.clear();
    b.busy = static_cast<int>(Busy::Queued);
    b.done = b.total = 0;
    Job j;
    j.kind = kind;
    j.bank = i;
    j.gen = b.gen;
    j.cancel = b.cancel;
    return j;
}

void BankManager::submitLocked(Job j)
{
    {
        std::lock_guard<std::mutex> l(jobMtx_);
        jobs_.push_back(std::move(j));
    }
    jobCv_.notify_one();
}

void BankManager::submitLoadLocked(int i, bool askMissing)
{
    Job j = beginJobLocked(i, Job::Load);
    j.path = banks_[i].rdb;
    j.askMissing = askMissing;
    submitLocked(std::move(j));
}

// Hands loaded banks in the crossfade slots to the engine. A slot whose bank is still
// loading keeps playing what it had.
void BankManager::publishLocked()
{
    for (int s = 0; s < 2; ++s) {
        const int i = set_.bankInSlot(static_cast<BankSet::Slot>(s));
        std::shared_ptr<const Bank> want;
        if (i >= 0) {
            if (!banks_[i].bank) continue;
            want = banks_[i].bank;
        }
        if (published_[s] != want) {
            engine_.publishBank(s, want);
            published_[s] = want;
        }
    }
}

// Keeps resident banks within the memory budget, dropping the least recently selected
// banks that are not in a crossfade slot.
void BankManager::evictLocked()
{
    for (;;) {
        std::uint64_t total = 0;
        for (auto& b : banks_)
            if (b.bank) total += b.bank->cacheBytes();
        if (total <= kResidentBytes) return;
        int victim = -1;
        for (int i = 0; i < kNumBanks; ++i) {
            if (!banks_[i].bank || set_.bankInSlot(BankSet::A) == i || set_.bankInSlot(BankSet::B) == i) continue;
            if (victim < 0 || banks_[i].lastUsed < banks_[victim].lastUsed) victim = i;
        }
        if (victim < 0) return;
        banks_[victim].bank.reset();
        banks_[victim].message = "unloaded to save memory; select it to reload";
    }
}

// ---- worker -------------------------------------------------------------------------------

void BankManager::setBusy(const Job& j, Busy b)
{
    std::lock_guard<std::mutex> l(mtx_);
    if (banks_[j.bank].gen != j.gen) return;
    banks_[j.bank].busy = static_cast<int>(b);
    banks_[j.bank].done = banks_[j.bank].total = banks_[j.bank].aux = 0;
    banks_[j.bank].audioMs = banks_[j.bank].audioTotalMs = 0;
    banks_[j.bank].startMs = nowMs();
}

void BankManager::finish(const Job& j, const std::string& message)
{
    std::lock_guard<std::mutex> l(mtx_);
    if (banks_[j.bank].gen != j.gen) return;
    banks_[j.bank].busy = static_cast<int>(Busy::Idle);
    banks_[j.bank].message = message;
}

void BankManager::post(UiRequest r)
{
    std::lock_guard<std::mutex> l(mtx_);
    requests_.push_back(std::move(r));
}

void BankManager::workerMain()
{
    for (;;) {
        Job j;
        {
            std::unique_lock<std::mutex> l(jobMtx_);
            jobCv_.wait_for(l, std::chrono::milliseconds(250), [&] { return quit_.load() || !jobs_.empty(); });
            if (quit_) return;
            if (jobs_.empty()) {
                l.unlock();
                std::lock_guard<std::mutex> g(mtx_);
                engine_.collectGarbage();
                continue;
            }
            j = std::move(jobs_.front());
            jobs_.pop_front();
        }
        if (j.cancel->load()) continue;
        switch (j.kind) {
            case Job::Load: runLoad(j); break;
            case Job::Analyze: runAnalyze(j); break;
            case Job::Relink: runRelink(j); break;
            case Job::Ignore: runIgnore(j); break;
        }
    }
}

void BankManager::runLoad(const Job& j)
{
    Database db;
    Status st = loadDatabase(j.path, db);
    if (!st) return finish(j, "cannot read database: " + st.message);
    const fs::path base = j.path.parent_path();
    if (j.askMissing) {
        const auto missing = missingFiles(db, base);
        if (!missing.empty()) {
            UiRequest r;
            r.kind = UiRequest::Missing;
            r.bank = j.bank;
            r.gen = j.gen;
            r.count = missing.size();
            r.name = db.name;
            post(std::move(r));
        }
    }
    setBusy(j, Busy::Loading);
    Slot& slot = banks_[j.bank];
    BankLoadOptions opt;
    opt.cancel = j.cancel.get();
    opt.progress = [&](std::size_t d, std::size_t t) {
        slot.done = d;
        slot.total = t;
    };
    std::shared_ptr<const Bank> bank;
    BankLoadReport rep;
    st = loadBank(db, base, bank, opt, &rep);
    if (j.cancel->load()) return;
    if (!st) return finish(j, st.message);

    std::string note;
    if (!rep.missing.empty()) note += fmt("%zu missing ", rep.missing.size());
    if (!rep.changed.empty()) note += fmt("%zu changed ", rep.changed.size());
    if (!rep.unreadable.empty()) note += fmt("%zu unreadable ", rep.unreadable.size());
    if (rep.truncated) note += "(cache limit reached) ";
    if (!note.empty()) note.pop_back();

    std::lock_guard<std::mutex> l(mtx_);
    if (slot.gen != j.gen) return;
    slot.bank = bank;
    slot.name = db.name;
    slot.units = rep.unitsLoaded;
    slot.message = note;
    slot.busy = static_cast<int>(Busy::Idle);
    publishLocked();
    evictLocked();
}

void BankManager::runAnalyze(const Job& j)
{
    Slot& slot = banks_[j.bank];
    setBusy(j, Busy::Scanning);
    std::vector<fs::path> files;
    double expectedSeconds = 0.0;  // audio in the selected folders, from the scan's headers
    std::error_code ec;
    std::vector<fs::path> dirs;
    for (const auto& src : j.sources) {
        if (fs::is_regular_file(src, ec)) {
            if (!isAudioFile(src)) return finish(j, "not a supported audio file");
            files.push_back(src);
        } else {
            dirs.push_back(src);
        }
    }
    if (!dirs.empty()) {
        // Scan each folder, then join the trees under one virtual root so a single budget and picker covers them all.
        ScanResult scan;
        std::size_t scannedFiles = 0, scannedDirs = 0;
        for (const auto& dir : dirs) {
            ScanResult one = scanDirectory(dir, readAudioHeader, j.cancel.get(), [&](std::size_t f, std::size_t d) {
                slot.done = scannedFiles + f;
                slot.aux = scannedDirs + d;
            });
            if (j.cancel->load()) return finish(j, "cancelled");
            if (one.nodes.empty()) continue;
            scannedFiles += one.nodes[0].totalFiles;
            scannedDirs += one.nodes.size();
            if (dirs.size() == 1) { scan = std::move(one); break; }
            if (scan.nodes.empty()) scan.nodes.emplace_back();  // virtual root: no path, no own files
            const int offset = static_cast<int>(scan.nodes.size());
            for (auto n : one.nodes) {
                n.parent = n.parent < 0 ? 0 : n.parent + offset;
                for (int& c : n.children) c += offset;
                scan.nodes.push_back(std::move(n));
            }
            scan.nodes[0].children.push_back(offset);
            scan.nodes[0].totalFiles += one.nodes[0].totalFiles;
            scan.nodes[0].totalSeconds += one.nodes[0].totalSeconds;
        }
        if (scan.nodes.empty() || scan.nodes[0].totalFiles == 0) {
            if (files.empty()) return finish(j, "no audio files found");
        } else {
            auto sess = std::make_shared<PickSession>(std::move(scan));
            if (sess->sel.overBudget()) {
                setBusy(j, Busy::Picking);
                UiRequest r;
                r.kind = UiRequest::Pick;
                r.bank = j.bank;
                r.gen = j.gen;
                r.pick = sess;
                post(std::move(r));
                bool submitted;
                {
                    std::unique_lock<std::mutex> l(sess->m);
                    while (sess->state == PickSession::Waiting && !j.cancel->load() && !quit_)
                        sess->cv.wait_for(l, std::chrono::milliseconds(100));
                    submitted = sess->state == PickSession::Submitted;
                }
                if (!submitted) return finish(j, "cancelled");
            } else {
                sess->sel.selectAll();
            }
            for (int d : sess->sel.selectedDirs()) {
                if (sess->scan.nodes[d].path.empty()) continue;  // the virtual root of several folders
                expectedSeconds += sess->scan.nodes[d].ownSeconds;
                for (auto& f : audioFilesIn(sess->scan.nodes[d].path)) files.push_back(f);
            }
        }
    }
    // Overlapping folders (one inside another) must not add a file twice.
    std::sort(files.begin(), files.end());
    files.erase(std::unique(files.begin(), files.end()), files.end());
    if (files.empty()) return finish(j, "no folders selected");

    setBusy(j, Busy::Analyzing);
    slot.total = files.size();  // visible before the first file finishes
    slot.audioTotalMs = static_cast<std::uint64_t>(expectedSeconds * 1000.0);
    AnalyzeOptions opt;
    opt.cancel = j.cancel.get();
    opt.detail = [&](std::size_t d, std::size_t t, double seconds) {
        slot.done = d;
        slot.total = t;
        slot.audioMs = static_cast<std::uint64_t>(seconds * 1000.0);
    };
    Database db;
    AnalysisReport rep;
    Status st = analyzeFiles(files, j.path.parent_path(), db, opt, &rep);
    if (j.cancel->load()) return finish(j, "cancelled");
    if (!st) return finish(j, "analysis failed: " + st.message);
    db.name = j.path.stem().string();
    for (const auto& src : j.sources)
        db.selectedDirs.push_back((fs::is_directory(src) ? src : src.parent_path()).string());
    st = saveDatabase(db, j.path);
    if (!st) return finish(j, "cannot save database: " + st.message);
    {
        std::lock_guard<std::mutex> l(mtx_);
        if (slot.gen != j.gen) return;
        slot.rdb = j.path;
    }
    Job load = j;
    load.kind = Job::Load;
    load.askMissing = false;
    runLoad(load);
}

void BankManager::runRelink(const Job& j)
{
    setBusy(j, Busy::Relinking);
    Database db;
    Status st = loadDatabase(j.path, db);
    if (!st) return finish(j, "cannot read database: " + st.message);
    const RelinkResult res = relinkFromFolder(db, j.path.parent_path(), j.folder, j.cancel.get());
    if (j.cancel->load()) return finish(j, "cancelled");
    setActive(db, res.remaining, false);  // anything still not found is ignored
    st = saveDatabase(db, j.path);
    if (!st) return finish(j, "cannot save database: " + st.message);
    Job load = j;
    load.kind = Job::Load;
    load.askMissing = false;
    runLoad(load);
}

void BankManager::runIgnore(const Job& j)
{
    Database db;
    Status st = loadDatabase(j.path, db);
    if (!st) return finish(j, "cannot read database: " + st.message);
    setActive(db, missingFiles(db, j.path.parent_path()), false);
    st = saveDatabase(db, j.path);
    if (!st) return finish(j, "cannot save database: " + st.message);
    Job load = j;
    load.kind = Job::Load;
    load.askMissing = false;
    runLoad(load);
}

}  // namespace replacer
