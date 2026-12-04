#include <cstdio>
#include <chrono>
#include <cstring>
#include <cstdlib>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <vector>

#include "replacer/Analyzer.hpp"
#include "replacer/Bank.hpp"
#include "replacer/Engine.hpp"
#include "replacer/Resample.hpp"
#include "replacer/Database.hpp"
#include "replacer/Selection.hpp"

namespace fs = std::filesystem;
using namespace replacer;

static int usage()
{
    std::fprintf(stderr,
                 "usage:\n"
                 "  replacer_cli scan <directory>          per-folder totals and budget check\n"
                 "  replacer_cli analyze <folder> <out.rdb> [--threads N]   build a bank\n"
                 "  replacer_cli render <bank.rdb> <input> <out.wav> [options]   run the real-time engine offline\n"
                 "      options: --bank-b <b.rdb> --crossfade 0..1 --seed N --tone/--loudness/--brightness/--attack/\n"
                 "               --smoothness/--variety <value>\n"
                 "  replacer_cli bench <bank.rdb> <copies> <query audio>   time the match search on a bank enlarged N times\n"
                 "  replacer_cli check <db>                list missing/changed files\n"
                 "  replacer_cli ignore <db>               mark missing files as ignored\n"
                 "  replacer_cli relink <db> <folder>      search a folder for missing files\n");
    return 1;
}

static int scan(const char* dir)
{
    const ScanResult s = scanDirectory(dir);
    const DirNode& root = s.nodes[0];
    Selection sel(s);
    std::printf("%u files, %.2f h, over budget: %s\n", root.totalFiles, root.totalSeconds / 3600.0,
                sel.overBudget() ? "yes" : "no");
    for (std::size_t i = 0; i < s.nodes.size(); ++i)
        std::printf("[%zu] %s  %u files  %.2f h (recursive %u / %.2f h)\n", i, s.nodes[i].path.c_str(),
                    s.nodes[i].ownFiles, s.nodes[i].ownSeconds / 3600.0, s.nodes[i].totalFiles,
                    s.nodes[i].totalSeconds / 3600.0);
    for (const auto& p : s.unreadable) std::printf("unreadable: %s\n", p.c_str());
    return 0;
}

static int analyze(int argc, char** argv)
{
    AnalyzeOptions opt;
    for (int i = 4; i + 1 < argc; i += 2)
        if (!std::strcmp(argv[i], "--threads")) opt.threads = unsigned(std::atoi(argv[i + 1]));
    const fs::path root = fs::absolute(argv[2]);
    const ScanResult s = scanDirectory(root);
    Selection sel(s);
    if (sel.overBudget()) {
        std::printf("over budget; auto-selecting the smallest folders that fit\n");
        sel.autoFit();
    } else {
        sel.selectAll();
    }
    std::vector<fs::path> files;
    for (int d : sel.selectedDirs())
        for (auto& f : audioFilesIn(s.nodes[d].path)) files.push_back(f);

    const fs::path out = fs::absolute(argv[3]);
    opt.progress = [](std::size_t done, std::size_t total) {
        std::fprintf(stderr, "\r%zu/%zu files", done, total);
    };
    Database db;
    AnalysisReport rep;
    const auto t0 = std::chrono::steady_clock::now();
    Status st = analyzeFiles(files, out.parent_path(), db, opt, &rep);
    std::fprintf(stderr, "\n");
    if (!st) { std::fprintf(stderr, "error: %s\n", st.message.c_str()); return 1; }
    db.name = out.stem().string();
    db.selectedDirs.push_back(root.string());
    st = saveDatabase(db, out);
    if (!st) { std::fprintf(stderr, "error: %s\n", st.message.c_str()); return 1; }
    const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("%zu files, %zu units, %.1f s of audio in %.2f s (%.0fx real time)\n", rep.filesAnalyzed, rep.units,
                rep.audioSeconds, wall, rep.audioSeconds / wall);
    for (auto& k : rep.skipped) std::printf("skipped %s: %s\n", k.path.c_str(), k.reason.c_str());
    return 0;
}

static bool writeWav24(const fs::path& path, const std::vector<float>& x, int rate)
{
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    auto w32 = [&](std::uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    auto w16 = [&](std::uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    const std::uint32_t bytes = std::uint32_t(x.size() * 3);
    f.write("RIFF", 4); w32(36 + bytes); f.write("WAVEfmt ", 8);
    w32(16); w16(1); w16(1); w32(rate); w32(rate * 3); w16(3); w16(24);
    f.write("data", 4); w32(bytes);
    for (float v : x) {
        const long s = std::lround(std::max(-1.f, std::min(1.f, v)) * 8388607.f);
        const char b[3] = {char(s & 255), char((s >> 8) & 255), char((s >> 16) & 255)};
        f.write(b, 3);
    }
    return bool(f);
}

static bool loadBankFile(const char* path, std::shared_ptr<const Bank>& bank)
{
    Database db;
    Status st = loadDatabase(path, db);
    if (!st) { std::fprintf(stderr, "error: %s: %s\n", path, st.message.c_str()); return false; }
    BankLoadReport rep;
    st = loadBank(db, fs::absolute(path).parent_path(), bank, {}, &rep);
    if (!st) { std::fprintf(stderr, "error: %s: %s\n", path, st.message.c_str()); return false; }
    std::printf("%s: %zu units, %zu onset units, %.0f MB cache", path, bank->count, bank->onsetUnits.size(),
                bank->cacheBytes() / 1e6);
    if (!rep.missing.empty() || !rep.changed.empty() || !rep.unreadable.empty())
        std::printf("  (%zu missing, %zu changed, %zu unreadable files left out)", rep.missing.size(),
                    rep.changed.size(), rep.unreadable.size());
    std::printf("\n");
    return true;
}

static int render(int argc, char** argv)
{
    Engine engine;
    std::shared_ptr<const Bank> a, b;
    if (!loadBankFile(argv[2], a)) return 1;
    for (int i = 5; i + 1 < argc; i += 2) {
        const std::string key = argv[i];
        const float v = float(std::atof(argv[i + 1]));
        if (key == "--bank-b") { if (!loadBankFile(argv[i + 1], b)) return 1; }
        else if (key == "--crossfade") engine.setCrossfade(v);
        else if (key == "--seed") engine.setSeed(std::uint32_t(std::atoll(argv[i + 1])));
        else {
            bool found = false;
            for (int c = 0; c < kNumControls; ++c)
                if (key == std::string("--") + kControls[c].id) { engine.setControl(Control(c), v); found = true; }
            if (!found) { std::fprintf(stderr, "unknown option %s\n", key.c_str()); return 1; }
        }
    }
    engine.publishBank(Engine::A, a);
    if (b) engine.publishBank(Engine::B, b);

    DecodedAudio in;
    const Status st = decodeToMono(argv[3], 3600.0, in);
    if (!st) { std::fprintf(stderr, "error: %s\n", st.message.c_str()); return 1; }
    std::vector<float> x = resample(in.samples.data(), in.samples.size(), in.sampleRate, 48000);
    x.resize(x.size() + 4096, 0.f);  // let the last grains ring out

    std::vector<float> y(x.size());
    constexpr int block = 256;
    double worst = 0, total = 0;
    for (std::size_t i = 0; i < x.size(); i += block) {
        const int n = int(std::min<std::size_t>(block, x.size() - i));
        const auto t0 = std::chrono::steady_clock::now();
        engine.process(&x[i], &y[i], n);
        const double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        worst = std::max(worst, dt / (double(n) / 48000.0));
        total += dt;
    }
    float peak = 0;
    for (float v : y) peak = std::max(peak, std::fabs(v));
    if (!writeWav24(argv[4], y, 48000)) { std::fprintf(stderr, "error: cannot write %s\n", argv[4]); return 1; }
    std::printf("rendered %.1f s in %.2f s (%.0fx real time); worst block used %.1f%% of its time; peak %.2f\n",
                x.size() / 48000.0, total, x.size() / 48000.0 / total, worst * 100.0, peak);
    return 0;
}

static int bench(char** argv)
{
    std::shared_ptr<const Bank> src;
    if (!loadBankFile(argv[2], src)) return 1;
    const int copies = std::max(1, std::atoi(argv[3]));

    // Enlarge the bank with jittered copies so the pruning is not flattered by exact duplicates.
    auto big = std::make_shared<Bank>();
    big->mean = src->mean;
    big->stddev = src->stddev;
    big->count = src->count * std::size_t(copies);
    big->z.resize(big->count * kFeatureStride);
    std::uint32_t seed = 12345;
    for (int c = 0; c < copies; ++c)
        for (std::size_t i = 0; i < src->count * kFeatureStride; ++i) {
            seed = seed * 1664525u + 1013904223u;
            const float jitter = c == 0 ? 0.f : (float(seed >> 8) / 8388608.f - 1.f) * 0.5f;
            const bool pad = i % kFeatureStride >= kFeatureCount;
            big->z[std::size_t(c) * src->count * kFeatureStride + i] = src->z[i] + (pad ? 0.f : jitter);
        }
    buildBlockBounds(*big);

    Database qdb;
    AnalyzeOptions ao;
    if (!analyzeFiles({fs::path(argv[4])}, fs::absolute(argv[4]).parent_path(), qdb, ao)) {
        std::fprintf(stderr, "error: cannot analyze %s\n", argv[4]);
        return 1;
    }
    MatchParams p;
    float w[kFeatureCount];
    featureWeights(p, w);
    float w2[kFeatureStride] = {};
    for (int i = 0; i < kFeatureCount; ++i) w2[i] = w[i] * w[i];

    std::vector<double> times;
    for (std::size_t u = 0; u < qdb.units.size(); ++u) {
        float zq[kFeatureStride] = {};
        for (int i = 0; i < kFeatureCount; ++i) zq[i] = (qdb.feature(u)[i] - src->mean[i]) / src->stddev[i];
        Engine::Cand top[24];
        const auto t0 = std::chrono::steady_clock::now();
        Engine::search(*big, zq, w2, top, 24);
        times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    }
    std::sort(times.begin(), times.end());
    double sum = 0;
    for (double t : times) sum += t;
    std::printf("%zu units, %zu queries: mean %.3f ms, median %.3f ms, 99%% %.3f ms, worst %.3f ms (hop budget 10.7 ms)\n",
                big->count, times.size(), sum / times.size(), times[times.size() / 2],
                times[size_t(times.size() * 0.99)], times.back());
    return 0;
}

static bool open(const char* path, Database& db, fs::path& base)
{
    const Status st = loadDatabase(path, db);
    if (!st) std::fprintf(stderr, "error: %s\n", st.message.c_str());
    base = fs::absolute(path).parent_path();
    return st.ok;
}

int main(int argc, char** argv)
{
    if (argc < 2) return usage();
    const std::string cmd = argv[1];

    if (cmd == "bench" && argc == 5) return bench(argv);
    if (cmd == "render" && argc >= 5) return render(argc, argv);
    if (cmd == "analyze" && argc >= 4) return analyze(argc, argv);
    if (cmd == "scan" && argc == 3) return scan(argv[2]);
    if (fs::is_directory(cmd) && argc == 2) return scan(argv[1]);  // legacy form

    Database db;
    fs::path base;
    if (cmd == "check" && argc == 3) {
        if (!open(argv[2], db, base)) return 1;
        const auto st = checkFiles(db, base);
        int bad = 0;
        for (std::size_t i = 0; i < st.size(); ++i) {
            if (st[i] == FileStatus::Ok) continue;
            ++bad;
            std::printf("%s%s: %s\n", st[i] == FileStatus::Missing ? "missing" : "changed",
                        db.files[i].active ? "" : " (ignored)", db.files[i].absPath.c_str());
        }
        std::printf("%zu files, %d need attention, %zu of %zu units active\n", st.size(), bad,
                    db.activeUnitCount(), db.units.size());
        return 0;
    }
    if (cmd == "ignore" && argc == 3) {
        if (!open(argv[2], db, base)) return 1;
        const auto missing = missingFiles(db, base);
        setActive(db, missing, false);
        const Status s = saveDatabase(db, argv[2]);
        if (!s) { std::fprintf(stderr, "error: %s\n", s.message.c_str()); return 1; }
        std::printf("ignored %zu missing files\n", missing.size());
        return 0;
    }
    if (cmd == "relink" && argc == 4) {
        if (!open(argv[2], db, base)) return 1;
        const RelinkResult r = relinkFromFolder(db, base, argv[3]);
        const Status s = saveDatabase(db, argv[2]);
        if (!s) { std::fprintf(stderr, "error: %s\n", s.message.c_str()); return 1; }
        std::printf("relinked %zu, still missing %zu\n", r.relinked.size(), r.remaining.size());
        for (int i : r.remaining) std::printf("  %s\n", db.files[i].absPath.c_str());
        return 0;
    }
    return usage();
}
