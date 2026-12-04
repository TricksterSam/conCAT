#pragma once
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "replacer/Bank.hpp"
#include "replacer/BankSet.hpp"
#include "replacer/Database.hpp"
#include "replacer/Engine.hpp"
#include "replacer/Scanner.hpp"
#include "replacer/Selection.hpp"

namespace replacer {

enum class Busy : int { Idle, Queued, Scanning, Picking, Analyzing, Loading, Relinking };

// Shared between the worker thread (waits) and the UI (the folder picker).
struct PickSession {
    enum State { Waiting, Submitted, Cancelled };
    ScanResult scan;
    Selection sel;
    std::mutex m;
    std::condition_variable cv;
    State state = Waiting;
    explicit PickSession(ScanResult s) : scan(std::move(s)), sel(scan) {}

    void submit()
    {
        std::lock_guard<std::mutex> l(m);
        state = sel.selectedDirs().empty() ? Cancelled : Submitted;
        cv.notify_all();
    }
    void cancel()
    {
        std::lock_guard<std::mutex> l(m);
        if (state == Waiting) state = Cancelled;
        cv.notify_all();
    }
};

// Something the worker needs the user to decide. Poll with BankManager::popRequest from the UI thread.
struct UiRequest {
    enum Kind { Missing, Pick } kind = Missing;
    int bank = 0;
    std::uint64_t gen = 0;
    std::size_t count = 0;  // Missing: number of files
    std::string name;       // Missing: bank name
    std::shared_ptr<PickSession> pick;
};

// Owns the eight banks of a plugin instance: the A/B slot logic, a background worker that
// analyzes, loads and relinks, and the hand-over of loaded banks to the Engine. Everything
// here is for non-audio threads; the audio thread only touches the Engine.
class BankManager {
public:
    struct View {
        Busy busy = Busy::Idle;
        bool loaded = false, hasPath = false;
        int slot = -1;  // 0 = A, 1 = B
        std::string name, message;
        std::size_t units = 0, done = 0, total = 0;
    };

    // What a host session must store to bring the banks back.
    struct State {
        std::array<std::string, kNumBanks> paths;
        int slotA = -1, slotB = -1, next = 0;
    };

    explicit BankManager(Engine& engine);
    ~BankManager();  // cancels work and joins the worker
    BankManager(const BankManager&) = delete;
    BankManager& operator=(const BankManager&) = delete;

    View view(int bank);
    std::uint64_t generation(int bank);
    int bankInSlot(int slot);

    void selectBank(int bank);
    // `source` is a folder (scanned recursively, with a picker if it is over budget) or one sound file.
    void analyze(int bank, const std::filesystem::path& source, const std::filesystem::path& rdb);
    // Several folders and/or sound files into one bank. They share the bank limits (a picker opens if over).
    void analyze(int bank, const std::vector<std::filesystem::path>& sources, const std::filesystem::path& rdb);
    void loadDatabaseFile(int bank, const std::filesystem::path& rdb);
    void recheck(int bank);
    void clear(int bank);
    void clearAll();

    // The answer to a Missing request: locate (folder given) or ignore (empty folder).
    void resolveMissing(const UiRequest& r, const std::filesystem::path& folder);
    bool popRequest(UiRequest& out);

    // True while any bank is busy. `fraction` is -1 when the progress is unknown.
    bool activity(float& fraction);
    // Two lines for slots A and B and one for the current activity or last message.
    std::array<std::string, 3> statusLines();

    State state();
    void restore(const State& s);

    static constexpr std::uint64_t kResidentBytes = 3ull * 1024 * 1024 * 1024;  // across all banks

private:
    struct Job {
        enum Kind { Load, Analyze, Relink, Ignore } kind = Load;
        int bank = 0;
        std::uint64_t gen = 0;
        std::shared_ptr<std::atomic<bool>> cancel;
        std::filesystem::path path;    // the .rdb
        std::filesystem::path folder;  // Relink: folder to search.
        std::vector<std::filesystem::path> sources;  // Analyze: folders and/or files
        bool askMissing = true;
    };

    struct Slot {
        std::filesystem::path rdb;
        std::string name;
        std::shared_ptr<const Bank> bank;
        std::size_t units = 0;
        std::string message;
        std::uint64_t gen = 0;
        std::uint64_t lastUsed = 0;
        std::shared_ptr<std::atomic<bool>> cancel = std::make_shared<std::atomic<bool>>(false);
        std::atomic<int> busy{static_cast<int>(Busy::Idle)};
        std::atomic<std::size_t> done{0}, total{0};
        // Progress details: folders found while scanning, audio analyzed and expected (milliseconds), and when
        // the phase began (milliseconds on the steady clock). Lets the status show a percentage and time left.
        std::atomic<std::size_t> aux{0};
        std::atomic<std::uint64_t> audioMs{0}, audioTotalMs{0}, startMs{0};
    };
    static float fractionOf(const Slot& s);

    void clearLocked(int i);
    Job beginJobLocked(int i, Job::Kind kind);
    void submitLocked(Job j);
    void submitLoadLocked(int i, bool askMissing);
    void publishLocked();
    void evictLocked();

    void setBusy(const Job& j, Busy b);
    void finish(const Job& j, const std::string& message);
    void post(UiRequest r);
    void workerMain();
    void runLoad(const Job& j);
    void runAnalyze(const Job& j);
    void runRelink(const Job& j);
    void runIgnore(const Job& j);

    Engine& engine_;
    std::mutex mtx_;  // guards everything below up to jobMtx_
    std::array<Slot, kNumBanks> banks_;
    BankSet set_;
    std::shared_ptr<const Bank> published_[2];
    std::deque<UiRequest> requests_;
    std::uint64_t tick_ = 0;

    std::mutex jobMtx_;  // taken after mtx_, never the other way round
    std::condition_variable jobCv_;
    std::deque<Job> jobs_;
    std::atomic<bool> quit_{false};
    std::thread worker_;
};

}  // namespace replacer
