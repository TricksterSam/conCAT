#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <fstream>

#include <atomic>
#include <cmath>
#include <new>
#include <cstdint>
#include <filesystem>
#include <vector>
#include <algorithm>

#include "replacer/Analyzer.hpp"
#include "replacer/Bank.hpp"
#include "replacer/Engine.hpp"
#include "replacer/BankSet.hpp"
#include "replacer/Features.hpp"
#include "replacer/Onsets.hpp"
#include "replacer/Pulse.hpp"
#include "replacer/Resample.hpp"
#include "replacer/Database.hpp"
#include "replacer/MatchParams.hpp"
#include "replacer/Selection.hpp"

namespace fs = std::filesystem;
using namespace replacer;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

static void makeFile(const fs::path& p, std::size_t bytes)
{
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << std::string(bytes, 'x');
}

// Fake reader: file size in bytes == duration in seconds at 1 Hz.
static std::optional<AudioInfo> sizeReader(const fs::path& p)
{
    if (p.extension() != ".wav") return std::nullopt;
    return AudioInfo{fs::file_size(p), 1.0};
}

// Allocation trap: counts heap allocations while armed, to prove process() never allocates.
static std::atomic<bool> g_trap{false};
static std::atomic<long> g_allocs{0};
void* operator new(std::size_t n)
{
    if (g_trap.load()) ++g_allocs;
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

static void testScanAndSelection()
{
    const fs::path root = fs::temp_directory_path() / "replacer_test_tree";
    fs::remove_all(root);
    makeFile(root / "a/one.wav", 100);
    makeFile(root / "a/two.wav", 100);
    makeFile(root / "b/big.wav", 500);
    makeFile(root / "b/sub/s.wav", 50);
    makeFile(root / "notes.txt", 10);

    std::size_t lastFiles = 0, lastDirs = 0, calls = 0;
    bool monotone = true;
    const ScanResult scan = scanDirectory(root, sizeReader, nullptr, [&](std::size_t f, std::size_t d) {
        monotone &= f >= lastFiles && d >= lastDirs;
        lastFiles = f;
        lastDirs = d;
        ++calls;
    });
    CHECK(monotone && calls > 0);
    CHECK(lastDirs == 4);  // the root plus a, b and b/sub
    CHECK(scan.nodes.size() == 4);
    CHECK(scan.nodes[0].totalFiles == 4);
    CHECK(scan.nodes[0].totalSeconds == 750.0);
    CHECK(scan.nodes[0].ownFiles == 0);

    int a = -1, b = -1, sub = -1;
    for (std::size_t i = 0; i < scan.nodes.size(); ++i) {
        const auto name = scan.nodes[i].path.filename();
        if (name == "a") a = int(i);
        if (name == "b") b = int(i);
        if (name == "sub") sub = int(i);
    }
    CHECK(a > 0 && b > 0 && sub > 0);
    CHECK(scan.nodes[b].totalSeconds == 550.0);

    Limits lim;
    lim.maxSeconds = 300;
    lim.maxFiles = 10;
    Selection sel(scan, lim);
    CHECK(sel.overBudget());
    CHECK(sel.fits(a, true));
    CHECK(!sel.fits(b, true));   // 550 s
    CHECK(sel.fits(sub, false)); // 50 s

    sel.select(a, true);
    CHECK(sel.remaining().seconds == 100.0);
    CHECK(sel.remaining().files == 8);
    CHECK(sel.fits(sub, false));
    CHECK(!sel.fits(b, false));  // own 500 s
    sel.select(sub, false);
    CHECK(sel.withinLimits());
    sel.deselect(a, true);
    CHECK(sel.remaining().seconds == 250.0);

    sel.autoFit();
    CHECK(sel.withinLimits());
    CHECK(sel.isSelected(a) && sel.isSelected(sub) && !sel.isSelected(b));

    Limits fileCap;
    fileCap.maxFiles = 2;
    Selection byFiles(scan, fileCap);
    CHECK(byFiles.overBudget());

    Selection roomy(scan, Limits{});
    CHECK(!roomy.overBudget());

    std::atomic<bool> stop{true};
    CHECK(scanDirectory(root, sizeReader, &stop).cancelled);
    fs::remove_all(root);
}


// Writes a minimal AIFF/AIFC file. `kind`: "NONE" (big endian int), "sowt" (little endian int), "fl32".
static void writeAiff(const std::filesystem::path& p, const std::vector<float>& frames, unsigned channels, unsigned bits,
                      const char* kind, bool aifc, unsigned rate = 48000)
{
    std::vector<std::uint8_t> d;
    const bool le = std::string(kind) == "sowt", fl = std::string(kind) == "fl32";
    for (float v : frames) {
        if (fl) {
            std::uint32_t u;
            std::memcpy(&u, &v, 4);
            for (int k = 3; k >= 0; --k) d.push_back(std::uint8_t(u >> (8 * k)));
            continue;
        }
        const std::int64_t q = std::llround(double(v) * double((std::int64_t(1) << (bits - 1)) - 1));
        const unsigned n = bits / 8;
        for (unsigned k = 0; k < n; ++k) d.push_back(std::uint8_t(q >> (8 * (le ? k : n - 1 - k))));
    }
    std::vector<std::uint8_t> o;
    auto b32 = [&](std::uint32_t v) { for (int k = 3; k >= 0; --k) o.push_back(std::uint8_t(v >> (8 * k))); };
    auto tag = [&](const char* t) { for (int k = 0; k < 4; ++k) o.push_back(std::uint8_t(t[k])); };
    const std::uint32_t commSize = aifc ? 24 : 18;
    tag("FORM"); b32(0); tag(aifc ? "AIFC" : "AIFF");
    tag("COMM"); b32(commSize);
    o.push_back(0); o.push_back(std::uint8_t(channels));
    b32(std::uint32_t(frames.size() / channels));
    o.push_back(0); o.push_back(std::uint8_t(bits));
    // 80-bit extended sample rate
    int e = 0;
    std::uint64_t m = rate;
    while (!(m >> 63)) { m <<= 1; ++e; }
    const int exp = 16383 + 63 - e;
    o.push_back(std::uint8_t(exp >> 8)); o.push_back(std::uint8_t(exp));
    for (int k = 7; k >= 0; --k) o.push_back(std::uint8_t(m >> (8 * k)));
    if (aifc) { tag(kind); o.push_back(0); o.push_back(0); }
    tag("FLLR"); b32(3); o.push_back(0); o.push_back(0); o.push_back(0); o.push_back(0);  // odd chunk + pad byte
    tag("SSND"); b32(std::uint32_t(8 + d.size())); b32(0); b32(0);
    o.insert(o.end(), d.begin(), d.end());
    std::ofstream f(p, std::ios::binary);
    f.write(reinterpret_cast<const char*>(o.data()), std::streamsize(o.size()));
}

static void testAiff()
{
    const auto dir = std::filesystem::temp_directory_path() / "replacer_aiff_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    std::vector<float> st;  // stereo: left = ramp, right = -ramp, so the mono mix is silence
    std::vector<float> mono;
    for (int i = 0; i < 4800; ++i) {
        const float v = 0.5f * std::sin(0.05f * float(i));
        st.push_back(v); st.push_back(-v);
        mono.push_back(v);
    }
    struct Case { const char* name; unsigned bits; const char* kind; bool aifc; double tol; };
    const Case cases[] = {{"a16.aif", 16, "NONE", false, 1e-3}, {"a24.aiff", 24, "NONE", false, 1e-5}, {"a32.aif", 32, "NONE", false, 1e-6},
                          {"c16.aifc", 16, "sowt", true, 1e-3}, {"cf.aifc", 32, "fl32", true, 1e-6}};
    for (const auto& c : cases) {
        const auto path = dir / c.name;
        writeAiff(path, mono, 1, c.bits, c.kind, c.aifc, 44100);
        CHECK(isAudioFile(path));
        const auto info = readAudioHeader(path);
        CHECK(info && info->frames == mono.size() && info->sampleRate == 44100.0);
        DecodedAudio out;
        CHECK(decodeToMono(path, 60.0, out));
        CHECK(out.samples.size() == mono.size());
        double err = 0;
        for (std::size_t i = 0; i < out.samples.size() && i < mono.size(); ++i) err = std::max(err, double(std::fabs(out.samples[i] - mono[i])));
        CHECK(err < c.tol);
    }
    writeAiff(dir / "st.aif", st, 2, 16, "NONE", false);
    DecodedAudio out;
    CHECK(decodeToMono(dir / "st.aif", 60.0, out) && out.samples.size() == 4800);
    double peak = 0;
    for (float v : out.samples) peak = std::max(peak, double(std::fabs(v)));
    CHECK(peak < 1e-3);  // channels cancel when averaged
    {
        std::ofstream bad(dir / "bad.aif", std::ios::binary);
        bad << "FORM....AIFFjunk";
    }
    CHECK(!decodeToMono(dir / "bad.aif", 60.0, out));
    CHECK(!readAudioHeader(dir / "bad.aif"));
    std::filesystem::remove_all(dir);
}

static void testBankSet()
{
    BankSet bs;
    CHECK(bs.select(3) == BankSet::A);
    CHECK(bs.select(5) == BankSet::B);
    CHECK(bs.select(5) == BankSet::B);  // no change
    CHECK(bs.select(1) == BankSet::A);  // alternates, replaces A
    CHECK(bs.bankInSlot(BankSet::A) == 1 && bs.bankInSlot(BankSet::B) == 5);
    CHECK(bs.select(7) == BankSet::B);
    CHECK(bs.select(8) == -1);
    BankSet rs;
    rs.restore(2, 6, BankSet::B);
    CHECK(rs.bankInSlot(BankSet::A) == 2 && rs.bankInSlot(BankSet::B) == 6 && rs.nextSlot() == BankSet::B);
    CHECK(rs.select(4) == BankSet::B);
    rs.restore(9, -1, 7);
    CHECK(rs.bankInSlot(BankSet::A) == BankSet::kEmpty && rs.nextSlot() == BankSet::A);

    BankSet single;
    single.select(0);
    CHECK(single.pick(1.0f, 0.0f) == BankSet::A);  // empty B falls back to A
    CHECK(bs.pick(0.0f, 0.0f) == BankSet::A);      // 0% is always A
    CHECK(bs.pick(1.0f, 0.999f) == BankSet::B);    // 100% is always B
    CHECK(bs.pick(0.5f, 0.25f) == BankSet::B);
    CHECK(bs.pick(0.5f, 0.75f) == BankSet::A);
}

static void writeFile(const fs::path& p, const std::string& s)
{
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << s;
}

static Database sampleDb(const fs::path& base, const std::vector<fs::path>& files)
{
    Database db;
    db.name = "test bank";
    db.featureCount = 4;
    db.mean = {0, 1, 2, 3};
    db.stddev = {1, 1, 2, 2};
    db.selectedDirs = {"audio"};
    for (std::size_t i = 0; i < files.size(); ++i) {
        const int f = addFile(db, files[i], base, 44100.0, 1000 * (i + 1));
        for (std::uint32_t u = 0; u < 3; ++u) {
            db.units.push_back({std::uint32_t(f), u * 100, 200, u == 0 ? kUnitOnset : 0u});
            for (int k = 0; k < 4; ++k) db.features.push_back(float(i * 10 + u) + 0.5f * k);
        }
    }
    choosePathMode(db, base);
    return db;
}

static std::string content(char c, std::size_t n) { return std::string(n, c); }

static void testDatabase()
{
    const fs::path root = fs::temp_directory_path() / "replacer_db_test";
    fs::remove_all(root);
    const fs::path proj = root / "proj";
    const fs::path a = proj / "audio/a.wav", b = proj / "audio/sub/b.wav", c = root / "outside/c.wav";
    writeFile(a, content('a', 300));
    writeFile(b, content('b', 400));
    writeFile(c, content('c', 500));

    Database db = sampleDb(proj, {a, b, c});
    CHECK(db.pathMode == PathMode::Absolute);  // c lives outside the project
    CHECK(db.files[0].relPath == "audio/a.wav");

    const fs::path dbPath = proj / "test.rdb";
    CHECK(saveDatabase(db, dbPath).ok);
    CHECK(!fs::exists(dbPath.string() + ".tmp"));

    Database back;
    const Status st = loadDatabase(dbPath, back);
    CHECK(st.ok);
    CHECK(back.name == db.name && back.featureCount == 4 && back.analysisRate == 48000);
    CHECK(back.pathMode == PathMode::Absolute);
    CHECK(back.selectedDirs == db.selectedDirs);
    CHECK(back.files.size() == 3 && back.units.size() == 9);
    CHECK(back.features == db.features && back.mean == db.mean && back.stddev == db.stddev);
    CHECK(back.files[1].hash == db.files[1].hash && back.files[1].hash != 0);
    CHECK(back.files[2].absPath == db.files[2].absPath && back.files[2].sampleRate == 44100.0);
    CHECK(back.units[3].flags == kUnitOnset && back.units[4].start == 100);
    CHECK(back.feature(1)[2] == db.feature(1)[2]);

    // Corruption and incompatibility are rejected and leave the target untouched.
    std::vector<char> bytes;
    {
        std::ifstream f(dbPath, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(f), {});
    }
    auto tryLoad = [&](std::vector<char> v) {
        const fs::path p = root / "bad.rdb";
        std::ofstream(p, std::ios::binary).write(v.data(), std::streamsize(v.size()));
        Database d;
        d.name = "untouched";
        const Status s = loadDatabase(p, d);
        return std::make_pair(s, d.name);
    };
    auto flipped = bytes;
    flipped[bytes.size() / 2] ^= 0x55;
    CHECK(!tryLoad(flipped).first.ok && tryLoad(flipped).second == "untouched");
    auto cut = bytes;
    cut.resize(cut.size() - 5);
    CHECK(!tryLoad(cut).first.ok);
    auto badMagic = bytes;
    badMagic[0] = 'X';
    CHECK(!tryLoad(badMagic).first.ok);
    auto newer = bytes;
    newer[4] = 99;
    const Status ns = tryLoad(newer).first;
    CHECK(!ns.ok && ns.message.find("version") != std::string::npos);
    CHECK(!tryLoad({}).first.ok);
    CHECK(!loadDatabase(root / "nope.rdb", back).ok);

    // Changed file: same path, different size.
    writeFile(c, content('c', 600));
    const auto status = checkFiles(back, proj);
    CHECK(status[0] == FileStatus::Ok && status[2] == FileStatus::Changed);
    writeFile(c, content('c', 500));

    // Moving the whole project folder still resolves relative-mode files.
    Database rel = sampleDb(proj, {a, b});
    CHECK(rel.pathMode == PathMode::ProjectRelative);
    CHECK(saveDatabase(rel, proj / "rel.rdb").ok);
    fs::rename(proj, root / "moved");
    Database moved;
    CHECK(loadDatabase(root / "moved/rel.rdb", moved).ok);
    CHECK(missingFiles(moved, root / "moved").empty());
    CHECK(fs::equivalent(*locateFile(moved.files[1], moved.pathMode, root / "moved"), root / "moved/audio/sub/b.wav"));
    // Absolute-mode data tries the old location first, then falls back to the relative path.
    CHECK(missingFiles(back, root / "moved").empty());

    fs::remove_all(root);
}

static void testMissingAndRelink()
{
    const fs::path root = fs::temp_directory_path() / "replacer_relink_test";
    fs::remove_all(root);
    const fs::path a = root / "lib/drums/a.wav", b = root / "lib/synth/b.wav", c = root / "lib/c.wav";
    writeFile(a, content('a', 300));
    writeFile(b, content('b', 300));  // same size as a, different content
    writeFile(c, content('c', 700));

    Database db = sampleDb(root / "proj", {a, b, c});
    CHECK(missingFiles(db, root / "proj").empty());
    const std::size_t total = db.units.size();

    // Move everything: a is renamed, b gets a decoy of the same size and name, c stays put.
    fs::create_directories(root / "new/deep");
    fs::rename(a, root / "new/renamed_a.wav");
    fs::rename(b, root / "new/deep/b.wav");
    writeFile(root / "new/decoy/b.wav", content('z', 300));
    writeFile(root / "new/decoy/a.wav", content('y', 300));

    CHECK(missingFiles(db, root / "proj") == std::vector<int>({0, 1}));

    // Ignore: units are skipped but kept, and the file is no longer reported.
    setActive(db, {0}, false);
    CHECK(db.activeUnitCount() == total - 3 && db.units.size() == total);
    CHECK(missingFiles(db, root / "proj") == std::vector<int>({1}));
    CHECK(missingFiles(db, root / "proj", true) == std::vector<int>({0, 1}));

    std::atomic<bool> stop{true};
    CHECK(relinkFromFolder(db, root / "proj", root / "new", &stop).cancelled);

    const RelinkResult r = relinkFromFolder(db, root / "proj", root / "new");
    CHECK(r.relinked == std::vector<int>({0, 1}) && r.remaining.empty() && !r.cancelled);
    CHECK(fs::equivalent(*locateFile(db.files[0], db.pathMode, root / "proj"), root / "new/renamed_a.wav"));
    CHECK(fs::equivalent(*locateFile(db.files[1], db.pathMode, root / "proj"), root / "new/deep/b.wav"));
    CHECK(db.files[0].active);  // relinking reactivates an ignored file
    CHECK(db.activeUnitCount() == total);

    // Files that cannot be found stay missing and are reported as remaining.
    fs::remove(root / "new/deep/b.wav");
    const RelinkResult r2 = relinkFromFolder(db, root / "proj", root / "new");
    CHECK(r2.relinked.empty() && r2.remaining == std::vector<int>({1}));

    fs::remove_all(root);
}

static void testMatchParams()
{
    MatchParams p;
    CHECK(p.get(Tone) == 1.f && p.get(Smoothness) == 0.5f);
    CHECK(p.candidates() == 3);  // default variety matches the prototype's k=3
    p.set(Tone, 99.f);
    CHECK(p.get(Tone) == 3.f);   // clamped to range
    p.set(Variety, 0.f);
    CHECK(p.candidates() == 1);
    p.set(Variety, 1.f);
    CHECK(p.candidates() == 8);
    CHECK(p.get(Freshness) == 1.f);
    p.set(Freshness, 9.f);
    CHECK(p.get(Freshness) == 3.f);
}

static void writeWav(const std::filesystem::path& p, const std::vector<float>& x, int rate)
{
    std::ofstream f(p, std::ios::binary);
    auto w32 = [&](std::uint32_t v) { f.write(reinterpret_cast<char*>(&v), 4); };
    auto w16 = [&](std::uint16_t v) { f.write(reinterpret_cast<char*>(&v), 2); };
    const std::uint32_t bytes = std::uint32_t(x.size() * 2);
    f.write("RIFF", 4); w32(36 + bytes); f.write("WAVEfmt ", 8);
    w32(16); w16(1); w16(1); w32(rate); w32(rate * 2); w16(2); w16(16);
    f.write("data", 4); w32(bytes);
    for (float v : x) w16(std::uint16_t(std::int16_t(std::lround(v * 32767.f))));
}

static std::vector<float> synth(int n, int burstAt)
{
    std::vector<float> x(n, 0.f);
    std::uint32_t seed = 1;
    for (int i = 0; i < n; ++i) {
        seed = seed * 1664525u + 1013904223u;
        const float noise = float(seed >> 8) / 8388608.f - 1.f;
        x[i] = 0.0005f * noise;
        if (i >= burstAt) x[i] += 0.6f * noise * std::exp(-(i - burstAt) / 4000.f);
    }
    return x;
}

static void testAnalyzer()
{
    // fastLog2 accuracy
    float worst = 0;
    for (float v = 1e-6f; v < 1e4f; v *= 1.07f) worst = std::max(worst, std::fabs(fastLog2(v) - std::log2(v)));
    CHECK(worst < 5e-4f);

    // resampling keeps a 1 kHz sine intact and removes a 30 kHz tone from 96k input
    std::vector<float> sine(44100), hi(96000);
    for (std::size_t i = 0; i < sine.size(); ++i) sine[i] = 0.5f * std::sin(2 * 3.14159265358979 * 1000 * i / 44100.0);
    for (std::size_t i = 0; i < hi.size(); ++i) hi[i] = 0.5f * std::sin(2 * 3.14159265358979 * 30000 * i / 96000.0);
    auto r = resample(sine.data(), sine.size(), 44100, 48000);
    CHECK(r.size() == 48000);
    double err = 0;
    for (int i = 4000; i < 44000; ++i) err = std::max(err, double(std::fabs(r[i] - 0.5f * std::sin(2 * 3.14159265358979 * 1000 * i / 48000.0))));
    CHECK(err < 1e-3);
    auto h = resample(hi.data(), hi.size(), 96000, 48000);
    float peak = 0;
    for (std::size_t i = 2000; i + 2000 < h.size(); ++i) peak = std::max(peak, std::fabs(h[i]));
    CHECK(peak < 1e-2f);

    // onset detection and beginsWithAttack
    const auto x = synth(48000 * 2, 48000);
    OnsetDetector det;
    const auto on = det.detect(x.data(), x.size());
    CHECK(on.size() == 1 && std::llabs(static_cast<long long>(on[0]) - 48000) < 300);
    CHECK(!beginsWithAttack(x.data(), x.size()));
    CHECK(beginsWithAttack(synth(48000, 0).data(), 48000));

    // end to end, thread-count independent, with limits and a bad file
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "replacer_an_test";
    fs::remove_all(dir);
    fs::create_directories(dir);
    writeWav(dir / "a.wav", synth(44100 * 2, 20000), 44100);
    writeWav(dir / "b.wav", synth(48000 * 3, 0), 48000);
    writeWav(dir / "short.wav", std::vector<float>(100, 0.1f), 48000);
    std::ofstream(dir / "junk.wav") << "not audio";
    const auto files = audioFilesIn(dir);
    CHECK(files.size() == 4);

    Database d1, d4;
    AnalysisReport rep;
    AnalyzeOptions o1; o1.threads = 1;
    AnalyzeOptions o4; o4.threads = 4;
    CHECK(analyzeFiles(files, dir, d1, o1, &rep).ok);
    CHECK(rep.filesAnalyzed == 2 && rep.skipped.size() == 2);
    {   // detailed progress: counts and analyzed audio only ever grow, and end at the full amount
        std::size_t lastDone = 0, lastTotal = 0;
        double lastSec = 0;
        bool ok = true;
        AnalyzeOptions op; op.threads = 4;
        op.detail = [&](std::size_t d, std::size_t t, double sec) {
            ok &= d == lastDone + 1 && sec >= lastSec;
            lastDone = d; lastTotal = t; lastSec = sec;
        };
        Database dp;
        CHECK(analyzeFiles(files, dir, dp, op).ok);
        CHECK(ok && lastDone == files.size() && lastTotal == files.size());
        CHECK(std::fabs(lastSec - (2.0 + 3.0 + 100.0 / 48000.0)) < 0.01);  // a.wav, b.wav and short.wav; junk.wav has none
    }
    CHECK(analyzeFiles(files, dir, d4, o4).ok);
    CHECK(d1.units.size() == d4.units.size() && d1.features == d4.features && d1.mean == d4.mean);
    CHECK(d1.featureCount == kFeatureCount && d1.featureSet == kFeatureSetVersion);
    bool bStartsOnset = false;
    for (const Unit& u : d1.units)
        if (u.file == 1 && u.start == 0) bStartsOnset = (u.flags & kUnitOnset) != 0;
    CHECK(bStartsOnset);  // b.wav begins with its attack
    CHECK(saveDatabase(d1, dir / "x.rdb").ok);
    Database back;
    CHECK(loadDatabase(dir / "x.rdb", back).ok && back.features == d1.features);

    AnalyzeOptions lim; lim.threads = 1; lim.limits.maxFiles = 1;
    Database d5;
    analyzeFiles(files, dir, d5, lim, &rep);
    CHECK(d5.files.size() == 1);

    std::atomic<bool> stop{true};
    AnalyzeOptions c; c.cancel = &stop;
    Database d6;
    CHECK(!analyzeFiles(files, dir, d6, c, &rep).ok && rep.cancelled && d6.units.empty());
    fs::remove_all(dir);
}

static std::shared_ptr<Bank> fakeBank(std::size_t count, std::int16_t level, std::uint32_t seed)
{
    auto b = std::make_shared<Bank>();
    b->count = count;
    b->mean.assign(kFeatureCount, 0.f);
    b->stddev.assign(kFeatureCount, 1.f);
    b->z.assign(count * kFeatureStride, 0.f);
    for (std::size_t u = 0; u < count; ++u)
        for (int f = 0; f < kFeatureCount; ++f) {
            seed = seed * 1664525u + 1013904223u;
            b->z[u * kFeatureStride + f] = float(seed >> 8) / 4194304.f - 2.f;
        }
    b->loudnessDb.assign(count, -20.f);
    b->next.assign(count, Bank::kNone);
    b->audioStart.assign(count, 0);
    b->audio.assign(kGrain, level);
    buildBlockBounds(*b);
    return b;
}

static std::vector<float> noiseSignal(int n, float amp, std::uint32_t seed = 7)
{
    std::vector<float> x(n);
    for (auto& v : x) {
        seed = seed * 1664525u + 1013904223u;
        v = amp * (float(seed >> 8) / 8388608.f - 1.f);
    }
    return x;
}

static std::vector<float> run(Engine& e, const std::vector<float>& in, int block = 128)
{
    std::vector<float> out(in.size());
    for (std::size_t i = 0; i < in.size(); i += block)
        e.process(&in[i], &out[i], int(std::min<std::size_t>(block, in.size() - i)));
    return out;
}

static void testEngine()
{
    // The pruned search returns exactly what a brute-force scan would.
    {
        auto b = fakeBank(5000, 0, 3);
        std::uint32_t s = 99;
        auto rnd = [&] { s = s * 1664525u + 1013904223u; return float(s >> 8) / 16777216.f; };
        bool exact = true;
        for (int trial = 0; trial < 50; ++trial) {
            float zq[kFeatureStride] = {}, w2[kFeatureStride] = {};
            for (int f = 0; f < kFeatureCount; ++f) { zq[f] = rnd() * 6 - 3; w2[f] = rnd() * rnd() * 4; }
            Engine::Cand top[Engine::kKeep];
            const int n = Engine::search(*b, zq, w2, top, Engine::kKeep);
            std::vector<float> all;
            for (std::size_t u = 0; u < b->count; ++u) {
                float c = 0;
                for (int f = 0; f < kFeatureStride; ++f) { const float d = b->z[u * kFeatureStride + f] - zq[f]; c += w2[f] * d * d; }
                all.push_back(c);
            }
            std::sort(all.begin(), all.end());
            exact = exact && n == Engine::kKeep;
            for (int i = 0; i < n; ++i) exact = exact && std::fabs(top[i].cost - all[i]) <= 1e-3f * (1.f + all[i]);
        }
        CHECK(exact);
    }

    // Silence in, silence out; no allocation-visible state left behind.
    {
        Engine e;
        auto a = fakeBank(200, 8000, 1);
        e.publishBank(Engine::A, a);
        const auto out = run(e, std::vector<float>(48000, 0.f));
        float peak = 0;
        for (float v : out) peak = std::max(peak, std::fabs(v));
        CHECK(peak == 0.f);
    }

    // Crossfade picks the bank: A plays +, B plays -.
    {
        Engine e;
        e.publishBank(Engine::A, fakeBank(300, 8000, 1));
        e.publishBank(Engine::B, fakeBank(300, -8000, 2));
        const auto in = noiseSignal(48000, 0.1f);
        e.setCrossfade(0.f);
        float lo = 0, hi = 0;
        for (float v : run(e, in)) { lo = std::min(lo, v); hi = std::max(hi, v); }
        CHECK(hi > 0.01f && lo >= 0.f);
        e.reset();
        e.setCrossfade(1.f);
        lo = hi = 0;
        for (float v : run(e, in)) { lo = std::min(lo, v); hi = std::max(hi, v); }
        CHECK(lo < -0.01f && hi <= 0.f);
        e.reset();
        e.setCrossfade(0.5f);
        lo = hi = 0;
        for (float v : run(e, in)) { lo = std::min(lo, v); hi = std::max(hi, v); }
        CHECK(lo < -0.01f && hi > 0.01f);  // both banks are heard
    }

    // Same seed, same input: identical output, whatever the block size.
    {
        auto a = fakeBank(400, 5000, 5);
        const auto in = noiseSignal(24000, 0.1f);
        Engine e1, e2;
        e1.publishBank(Engine::A, a);
        e2.publishBank(Engine::A, a);
        CHECK(run(e1, in, 64) == run(e2, in, 100));
    }

    // Large banks are searched across the hop: still produces sound, and is safe to reset mid-search.
    {
        Engine e;
        auto big = fakeBank(120000, 6000, 9);  // > kSyncBlocks blocks
        e.publishBank(Engine::A, big);
        const auto out = run(e, noiseSignal(48000, 0.1f), 64);
        float peak = 0;
        for (float v : out) peak = std::max(peak, std::fabs(v));
        CHECK(peak > 0.01f);
        e.reset();
        CHECK(big->refs.load() == 1);  // only the engine's slot
    }

    // Bank handoff: reference counts return to zero and retired banks are freed.
    {
        Engine e;
        auto a = fakeBank(300, 8000, 1), b = fakeBank(300, 8000, 2);
        std::weak_ptr<const Bank> wa = a, wb = b;
        e.publishBank(Engine::A, a);
        run(e, noiseSignal(8000, 0.1f));
        CHECK(a->refs.load() > 1);  // slot + sounding grains
        e.publishBank(Engine::A, b);
        a.reset();
        run(e, noiseSignal(8000, 0.1f));
        run(e, std::vector<float>(8000, 0.f));  // grains die away
        e.collectGarbage();
        e.collectGarbage();
        CHECK(wa.expired());  // old bank freed once nothing plays from it
        CHECK(!wb.expired());
        e.publishBank(Engine::A, nullptr);
        b.reset();
        run(e, std::vector<float>(8000, 0.f));
        run(e, std::vector<float>(128, 0.f));
        e.collectGarbage();
        CHECK(wb.expired());
    }

    // A transient is answered within a few milliseconds.
    {
        Engine e;
        e.publishBank(Engine::A, fakeBank(300, 8000, 1));
        std::vector<float> in(48000, 0.f);
        const auto burst = noiseSignal(2000, 0.5f);
        std::copy(burst.begin(), burst.end(), in.begin() + 24000);
        // Onset units are required for the fast path; give bank units onset descriptors.
        auto b = fakeBank(300, 8000, 1);
        for (std::uint32_t u = 0; u < 300; ++u) b->onsetUnits.push_back(u);
        b->onsetRaw.assign(300 * kAttackFeatureCount, 0.f);
        b->onsetZ.assign(300 * kAttackFeatureCount, 0.f);
        for (int f = 0; f < kAttackFeatureCount; ++f) { b->onsetMean[f] = 0; b->onsetStd[f] = 1; }
        for (std::uint32_t u = 0; u < 300; ++u) b->onsetRaw[u * kAttackFeatureCount] = -20.f;
        e.publishBank(Engine::A, b);
        const auto out = run(e, in, 64);
        int first = -1;
        for (int i = 20000; i < 48000; ++i)
            if (std::fabs(out[i]) > 0.005f) { first = i; break; }
        CHECK(first >= 24000 && first - 24000 < 480);  // within 10 ms
    }

    // Real files: missing files are reported and left out of the bank.
    {
        namespace fs = std::filesystem;
        const fs::path dir = fs::temp_directory_path() / "replacer_bank_test";
        fs::remove_all(dir);
        fs::create_directories(dir);
        writeWav(dir / "a.wav", synth(48000 * 2, 20000), 48000);
        writeWav(dir / "b.wav", synth(48000 * 2, 30000), 48000);
        Database db;
        CHECK(analyzeFiles(audioFilesIn(dir), dir, db).ok);
        std::shared_ptr<const Bank> full, part;
        BankLoadReport rep;
        CHECK(loadBank(db, dir, full, {}, &rep).ok && rep.missing.empty());
        CHECK(full->count == db.units.size() && full->cacheBytes() == 2ull * 2 * 48000 * 2);
        fs::remove(dir / "b.wav");
        CHECK(loadBank(db, dir, part, {}, &rep).ok);
        CHECK(rep.missing.size() == 1 && part->count < full->count && part->count > 0);
        // ignoring the missing file gives a clean load
        setActive(db, rep.missing, false);
        CHECK(loadBank(db, dir, part, {}, &rep).ok && rep.missing.empty());
        // and the bank plays
        Engine e;
        e.publishBank(Engine::A, full);
        const auto out = run(e, synth(48000, 20000));
        float peak = 0;
        for (float v : out) peak = std::max(peak, std::fabs(v));
        CHECK(peak > 0.01f);
        fs::remove_all(dir);
    }
}

namespace replacer {
struct EngineTestAccess {
    static void limit(Engine& e, float& l, float& r) { e.limit(l, r); }
    static int plan(const Engine& e) { return e.planSteps_; }
    static float steady(const Engine& e) { return e.steady_; }
    static std::uint64_t lastOnset(const Engine& e) { return e.lastOnset_; }
    static const PulseTracker& pulse(const Engine& e) { return e.pulse_; }
    static int align(Engine& e, const Bank* b, std::uint32_t unit, int room) { return e.alignShift(b, unit, room); }
    // Makes voice 0 play `src` from the start, as if a grain had just been spawned.
    static void playVoice(Engine& e, const Bank* b, const std::int16_t* src, int len)
    {
        auto& v = e.voices_[0];
        v = Engine::Voice{};
        v.bank = b;
        v.src = src;
        v.len = len;
        v.invLen = 1.f / float(len);
        v.gain = 1.f;
        v.active = true;
    }
    static void stopVoice(Engine& e) { e.voices_[0] = Engine::Voice{}; }
};
}  // namespace replacer

static void testLimiter()
{
    // Loud bursts of every shape: nothing may exceed the ceiling, quiet passages must pass untouched
    // (delayed by the look-ahead), and the gain must recover afterwards.
    Engine e;
    const int n = 48000;
    std::vector<float> in(n), out(n);
    for (int i = 0; i < n; ++i) {
        const float quiet = 0.2f * std::sin(0.05f * float(i));
        float v = quiet;
        if (i >= 10000 && i < 10500) v = 3.0f * std::sin(0.3f * float(i));  // loud burst
        if (i == 20000) v = 6.0f;                                           // single-sample spike
        in[i] = v;
    }
    for (int i = 0; i < n; ++i) {
        float l = in[i], r = 0.5f * in[i];
        EngineTestAccess::limit(e, l, r);
        out[i] = l;
        CHECK(std::fabs(l) <= Engine::kCeiling + 1e-6f && std::fabs(r) <= Engine::kCeiling + 1e-6f);
    }
    const int d = Engine::latencySamples();
    for (int i = 2000; i < 8000; ++i) CHECK(std::fabs(out[i + d] - in[i]) < 1e-4f);  // untouched when quiet
    for (int i = 40000; i < n - d; ++i) CHECK(std::fabs(out[i + d] - in[i]) < 1e-3f);  // fully released
    float peak = 0.f;
    for (int i = 10000; i < 10600; ++i) peak = std::max(peak, std::fabs(out[i + d]));
    CHECK(peak > 0.9f);  // limiting, not muting
}

// A bank of one long file whose units follow each other every hop, so chains and long grains are possible.
static std::shared_ptr<Bank> longFileBank(int units, std::int16_t level)
{
    auto b = fakeBank(units, level, 11);
    b->audio.assign(std::size_t(units) * kHop + 8 * kGrain, level);
    for (int u = 0; u < units; ++u) {
        b->audioStart[u] = std::uint32_t(u) * kHop;
        b->next[u] = u + 1 < units ? std::uint32_t(u + 1) : Bank::kNone;
    }
    b->audioEnd.assign(units, std::uint32_t(b->audio.size()));
    return b;
}

static void testAdaptiveLength()
{
    auto b = longFileBank(1200, 8000);
    const int n = 48000 * 3;
    // A steady tone for one second, then alternating tones (a changing spectrum), then steady again.
    std::vector<float> x(n);
    float ph = 0.f;
    for (int i = 0; i < n; ++i) {
        float f = 0.05f;
        if (i >= 48000 && i < 96000) f = ((i / 3000) & 1) ? 0.05f : 0.31f;
        ph += f;
        x[i] = 0.1f * std::sin(ph);
    }
    auto trace = [&](float adapt, std::vector<int>& plan, std::vector<float>& out) {
        Engine e;
        e.publishBank(Engine::A, b);
        e.setControl(Length, 8.f);
        e.setControl(Adapt, adapt);
        out.assign(n, 0.f);
        plan.clear();
        for (int i = 0; i < n; i += 128) {
            e.process(&x[i], &out[i], 128);
            plan.push_back(EngineTestAccess::plan(e));
        }
    };
    std::vector<int> plan;
    std::vector<float> out;
    trace(1.f, plan, out);
    int steadyMax = 0, changingMax = 0, finalMax = 0;
    double changingMean = 0;
    int cm = 0;
    for (std::size_t i = 0; i < plan.size(); ++i) {
        const int t = int(i) * 128;
        if (t < 48000) steadyMax = std::max(steadyMax, plan[i]);
        if (t >= 56000 && t < 96000) { changingMax = std::max(changingMax, plan[i]); changingMean += plan[i]; ++cm; }
        if (t >= 130000) finalMax = std::max(finalMax, plan[i]);
    }
    changingMean /= cm;
    std::printf("adaptive length: steady max %d, changing mean %.2f max %d, steady again max %d\n", steadyMax, changingMean, changingMax, finalMax);
    CHECK(steadyMax == 8);
    CHECK(changingMean < 3.0);
    CHECK(finalMax == 8);

    // The level must not swell or dip as the length moves: a constant-level corpus gives a constant-level output.
    std::vector<double> lv;
    for (int i = 24000; i + 480 <= n; i += 480) {
        double m = 0;
        for (int k = 0; k < 480; ++k) m += out[i + k];
        lv.push_back(m / 480);
    }
    std::vector<double> sorted = lv;
    std::sort(sorted.begin(), sorted.end());
    const double med = sorted[sorted.size() / 2];
    std::printf("adaptive level: min %.3f median %.3f max %.3f\n", sorted.front(), med, sorted.back());
    CHECK(sorted.front() > 0.8 * med);
    CHECK(sorted.back() < 1.1 * med);

    // Adapt 0 means every grain is exactly Length.
    trace(0.f, plan, out);
    for (std::size_t i = 20; i < plan.size(); ++i) CHECK(plan[i] == 8);
}

static void testSpliceAlignment()
{
    // A corpus sine with period 100 and a sounding grain with the same sine at another phase: the splice
    // must move the new grain to the offset that puts them in phase (37 samples, or a whole period more).
    auto b = longFileBank(40, 0);
    for (std::size_t i = 0; i < b->audio.size(); ++i) b->audio[i] = std::int16_t(8000 * std::sin(2 * 3.14159265358979 * double(i) / 100.0));
    std::vector<std::int16_t> other(8192);
    for (std::size_t i = 0; i < other.size(); ++i) other[i] = std::int16_t(8000 * std::sin(2 * 3.14159265358979 * double(i + 37) / 100.0));
    b->refs.fetch_add(1000);
    Engine e;
    EngineTestAccess::playVoice(e, b.get(), other.data(), 8192);
    const int d = EngineTestAccess::align(e, b.get(), 0, 4096);
    std::printf("splice offset %d\n", d);
    CHECK(d > 0 && d <= 384);
    CHECK(std::abs((d - 37) % 100) <= 1);
    // Nothing playing: nothing to line up with. Not enough room: no splice.
    EngineTestAccess::stopVoice(e);
    CHECK(EngineTestAccess::align(e, b.get(), 0, 4096) == 0);
    EngineTestAccess::playVoice(e, b.get(), other.data(), 8192);
    CHECK(EngineTestAccess::align(e, b.get(), 0, 200) == 0);
    EngineTestAccess::stopVoice(e);
}

static void testGrainLength()
{
    // One long DC file: units every hop, each followed by the next. Whatever is chosen, the sum of the
    // overlapping envelopes must stay flat at every length, and the level must not change with it.
    const int units = 300;
    auto b = fakeBank(units, 0, 11);
    b->audio.assign(std::size_t(units) * kHop + 8 * kGrain, 8000);
    for (int u = 0; u < units; ++u) {
        b->audioStart[u] = std::uint32_t(u) * kHop;
        b->next[u] = u + 1 < units ? std::uint32_t(u + 1) : Bank::kNone;
    }
    b->audioEnd.assign(units, std::uint32_t(b->audio.size()));
    std::vector<float> tone(96000);
    for (int i = 0; i < 96000; ++i) tone[i] = 0.1f * std::sin(0.058f * float(i));
    double ref = 0;
    for (int k : {1, 2, 4, 8}) {
        Engine e;
        e.publishBank(Engine::A, b);
        e.setControl(Length, float(k));
        const auto out = run(e, tone);
        float lo = 1e9f, hi = -1e9f;
        double mean = 0;
        int cnt = 0;
        for (std::size_t i = 60000; i < out.size(); ++i) { lo = std::min(lo, out[i]); hi = std::max(hi, out[i]); mean += out[i]; ++cnt; }
        mean /= cnt;
        CHECK(mean > 0.01);
        CHECK(hi - lo < 0.05 * mean);  // flat envelope: no ripple at the hop rate
        if (k == 1) ref = mean;
        CHECK(std::fabs(mean - ref) < 0.05 * ref);
    }
    // Length is whole steps, clamped to 1..8.
    {
        MatchParams p;
        p.set(Length, 3.4f);
        CHECK(p.lengthSteps() == 3);
        p.set(Length, 99.f);
        CHECK(p.lengthSteps() == 8);
        p.set(Length, 0.f);
        CHECK(p.lengthSteps() == 1);
    }
    // A unit close to the end of its file gets a shorter grain instead of reading past it (ASan checks the rest).
    {
        Engine e;
        e.publishBank(Engine::A, b);
        e.setControl(Length, 8.f);
        e.setCrossfade(0.f);
        const auto out = run(e, tone);
        for (float v : out) CHECK(std::isfinite(v));
    }
}

static void testStereo()
{
    auto a = fakeBank(400, 6000, 5);
    const auto in = noiseSignal(48000, 0.2f);
    auto runStereo = [&](Engine& e, const std::vector<float>& l, const std::vector<float>& r, std::vector<float>& ol,
                         std::vector<float>& orr) {
        ol.assign(l.size(), 0.f);
        orr.assign(l.size(), 0.f);
        for (std::size_t i = 0; i < l.size(); i += 64)
            e.processStereo(&l[i], &r[i], &ol[i], &orr[i], int(std::min<std::size_t>(64, l.size() - i)));
    };
    auto energy = [](const std::vector<float>& v) { double s = 0; for (float x : v) s += double(x) * x; return s; };
    std::vector<float> zero(in.size(), 0.f), ol, orr;

    {   // a mono input at width 0 stays centred and is identical on both channels
        Engine e;
        e.publishBank(Engine::A, a);
        runStereo(e, in, in, ol, orr);
        CHECK(energy(ol) > 1e-3);
        CHECK(ol == orr);
    }
    {   // hard-left input: nothing on the right; hard-right: nothing on the left
        Engine e;
        e.publishBank(Engine::A, a);
        runStereo(e, in, zero, ol, orr);
        CHECK(energy(ol) > 1e-3 && energy(orr) < 1e-6 * energy(ol));
        e.reset();
        runStereo(e, zero, in, ol, orr);
        CHECK(energy(orr) > 1e-3 && energy(ol) < 1e-6 * energy(orr));
    }
    {   // a source panned half-way follows it
        Engine e;
        e.publishBank(Engine::A, a);
        std::vector<float> l(in.size()), r(in.size());
        for (std::size_t i = 0; i < in.size(); ++i) { l[i] = in[i] * 0.9f; r[i] = in[i] * 0.3f; }
        runStereo(e, l, r, ol, orr);
        CHECK(energy(ol) > 4.0 * energy(orr));
    }
    {   // width scatters a mono input: both sides get sound, and the total power stays comparable
        Engine e0, e1;
        e0.publishBank(Engine::A, a);
        e1.publishBank(Engine::A, a);
        std::vector<float> ol0, or0;
        runStereo(e0, in, in, ol0, or0);
        e1.setWidth(1.f);
        runStereo(e1, in, in, ol, orr);
        CHECK(ol != orr);
        CHECK(energy(ol) > 1e-3 && energy(orr) > 1e-3);
        const double p0 = energy(ol0) + energy(or0), p1 = energy(ol) + energy(orr);
        CHECK(p1 > 0.5 * p0 && p1 < 2.0 * p0);
    }
    {   // the mono path is unchanged: same output as before panning existed (centre = unity)
        Engine e1, e2;
        e1.publishBank(Engine::A, a);
        e2.publishBank(Engine::A, a);
        const auto m = run(e1, in, 64);
        const auto m2 = run(e2, in, 100);
        CHECK(m == m2);
    }
}

// Feeds one onset-strength value per 1 ms block: a 1.0 spike where `hit(blockIndex)` says so.
template <class Hit>
static void runPulse(PulseTracker& t, int seconds, Hit hit, int startBlock = 0)
{
    for (int b = startBlock; b < startBlock + seconds * 1000; ++b) t.push(hit(b), std::uint64_t(b + 1) * 48);
}

static void testPulseTracker()
{
    const int period = 125;  // blocks of 1 ms
    {   // a steady pulse locks, with the right period and beat positions
        PulseTracker t;
        runPulse(t, 8, [&](int b) { return b % period == 0 ? 1.f : 0.f; });
        CHECK(t.locked());
        CHECK(std::fabs(t.periodSamples() - period * 48.0) < 0.03 * period * 48.0);
        const std::uint64_t now = std::uint64_t(8000) * 48;  // block 8000 is a beat
        CHECK(std::fabs(t.offsetToBeat(now)) < 0.1 * period * 48.0);
        const double until = t.untilNextBeat(now - 20 * 48);  // 20 ms before the beat... or just after it
        CHECK(until > 0.0 && until <= period * 48.0 + 1.0);
        std::printf("pulse: locked, period %.1f ms, grip %.2f, conf %.2f\n", t.periodSamples() / 48.0, t.grip(), t.confidence());
    }
    {   // a pulse with 3 ms of jitter and alternating strengths still locks to the beat or a multiple of it
        PulseTracker t;
        unsigned r = 12345;
        std::vector<float> beat(12000, 0.f);
        for (int k = 1; k * period + 4 < 12000; ++k) {
            r = r * 1664525u + 1013904223u;
            beat[k * period + int((r >> 24) % 7) - 3] = (k & 1) ? 1.f : 0.5f;
        }
        runPulse(t, 10, [&](int b) { return beat[b]; });
        CHECK(t.locked());
        const double m = t.periodSamples() / (period * 48.0);
        CHECK(std::fabs(m - std::round(m)) < 0.05 && std::round(m) >= 1.0 && std::round(m) <= 2.0);
    }
    {   // random onsets do not lock
        PulseTracker t;
        unsigned r = 777;
        runPulse(t, 12, [&](int) {
            r = r * 1664525u + 1013904223u;
            return (r >> 24) < 14 ? 1.f : 0.f;
        });
        CHECK(!t.locked());
    }
    {   // locks, then lets go when the pulse stops, then follows a new tempo
        PulseTracker t;
        runPulse(t, 8, [&](int b) { return b % period == 0 ? 1.f : 0.f; });
        CHECK(t.locked());
        unsigned r = 99;
        runPulse(t, 12, [&](int) {
            r = r * 1664525u + 1013904223u;
            return (r >> 24) < 14 ? 1.f : 0.f;
        }, 8000);
        CHECK(!t.locked() && t.grip() == 0.f);
        const int p2 = 150;
        runPulse(t, 10, [&](int b) { return b % p2 == 0 ? 1.f : 0.f; }, 20000);
        CHECK(t.locked());
        CHECK(std::fabs(t.periodSamples() - p2 * 48.0) < 0.03 * p2 * 48.0);
    }
}

// Soft subdivisions over a pad are below the normal onset threshold. Once the pulse is locked the engine finds them.
static void testPulseOnsets()
{
    auto b = longFileBank(1200, 8000);
    const int n = 48000 * 10, period = 6000;  // 125 ms
    std::vector<float> x(n);
    unsigned r = 4242;
    for (int i = 0; i < n; ++i) {
        float v = 0.1f * std::sin(0.06f * i);
        const int k = i % period;
        if (i >= 24000 && k < 960) {  // 20 ms noise burst on every beat
            r = r * 1664525u + 1013904223u;
            v += 0.21f * (float(r >> 8) / 8388608.f - 1.f) * (1.f - k / 960.f);
        }
        x[i] = v;
    }
    auto count = [&](float pulse, std::vector<float>& out, double& onGrid) {
        Engine e;
        e.publishBank(Engine::A, b);
        e.setControl(Pulse, pulse);
        out.assign(n, 0.f);
        int seen = 0, hits = 0;
        std::uint64_t last = 0;
        for (int i = 0; i < n; i += 48) {
            e.process(&x[i], &out[i], 48);
            const std::uint64_t lo = EngineTestAccess::lastOnset(e);
            if (lo != last) {
                last = lo;
                if (i >= 48000 * 5) {
                    ++seen;
                    const int k = int(lo % period);
                    if (k < 400 || k > period - 400) ++hits;
                }
            }
        }
        onGrid = seen ? double(hits) / seen : 0.0;
        return seen;
    };
    std::vector<float> o1, o2;
    double g1, g2;
    const int off = count(0.f, o1, g1);
    const int on = count(1.f, o2, g2);
    std::printf("pulse onsets in 5 s: off %d, on %d (%.0f%% on the beat)\n", off, on, 100.0 * g2);
    CHECK(on >= 30 && on > 3 * (off + 1));
    CHECK(g2 > 0.9);
    for (float v : o2) CHECK(std::isfinite(v));
}

static void testEngineRealtimeSafety()
{
    Engine e;
    auto small = fakeBank(500, 7000, 1), big = fakeBank(120000, 6000, 2);
    for (auto* b : {&small, &big}) {
        (*b)->onsetUnits = {1, 2, 3, 4, 5, 6, 7, 8};
        (*b)->onsetRaw.assign(8 * kAttackFeatureCount, -20.f);
        (*b)->onsetZ.assign(8 * kAttackFeatureCount, 0.f);
        for (int f = 0; f < kAttackFeatureCount; ++f) { (*b)->onsetMean[f] = 0; (*b)->onsetStd[f] = 1; }
    }
    e.publishBank(Engine::A, small);
    e.publishBank(Engine::B, big);
    e.setCrossfade(0.5f);
    std::vector<float> in = noiseSignal(48000 * 2, 0.1f);
    for (int k = 0; k < 6; ++k) {  // bursts to exercise the transient path
        const auto burst = noiseSignal(1500, 0.6f, 100 + k);
        std::copy(burst.begin(), burst.end(), in.begin() + 10000 + k * 14000);
    }
    std::vector<float> out(in.size());
    e.process(in.data(), out.data(), 64);  // first call adopts the banks
    g_allocs = 0;
    g_trap = true;
    for (std::size_t i = 64; i < in.size(); i += 64) {
        if (i == 48000) {  // swap a bank mid-stream; publishing is message-thread work, so not trapped
            g_trap = false;
            e.publishBank(Engine::A, nullptr);
            g_trap = true;
        }
        e.process(&in[i], &out[i], 64);
    }
    g_trap = false;
    CHECK(g_allocs.load() == 0);

    // The stereo path must not allocate either.
    e.reset();
    e.setWidth(0.7f);
    std::vector<float> outR(in.size());
    e.processStereo(in.data(), in.data(), out.data(), outR.data(), 64);
    g_allocs = 0;
    g_trap = true;
    for (std::size_t i = 64; i < in.size(); i += 64) e.processStereo(&in[i], &in[i], &out[i], &outR[i], 64);
    g_trap = false;
    CHECK(g_allocs.load() == 0);

    // Long adaptive grains with splice alignment must not allocate either.
    for (auto* bk : {&small, &big}) (*bk)->audioEnd.assign((*bk)->count, std::uint32_t((*bk)->audio.size()));
    e.reset();
    e.publishBank(Engine::A, small);
    e.setControl(Length, 8.f);
    e.setControl(Adapt, 1.f);
    e.process(in.data(), out.data(), 64);
    g_allocs = 0;
    g_trap = true;
    for (std::size_t i = 64; i < in.size(); i += 64) e.process(&in[i], &out[i], 64);
    g_trap = false;
    CHECK(g_allocs.load() == 0);
}

int main()
{
    testMatchParams();
    testAnalyzer();
    testEngine();
    testLimiter();
    testAdaptiveLength();
    testPulseTracker();
    testPulseOnsets();
    testSpliceAlignment();
    testGrainLength();
    testStereo();
    testEngineRealtimeSafety();
    testDatabase();
    testMissingAndRelink();
    testScanAndSelection();
    testBankSet();
    testAiff();
    std::printf(failures ? "%d failure(s)\n" : "all tests passed\n", failures);
    return failures ? 1 : 0;
}
