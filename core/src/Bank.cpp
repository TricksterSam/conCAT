#include "replacer/Bank.hpp"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <thread>

#include "replacer/Resample.hpp"

namespace fs = std::filesystem;

namespace replacer {

namespace {

enum class FileState { Skipped, Ok, Missing, Changed, Unreadable };

struct LoadedFile {
    FileState state = FileState::Skipped;
    std::vector<std::int16_t> audio;
};

// Converts to 16 bit with TPDF dither from a deterministic generator.
std::vector<std::int16_t> toInt16(const std::vector<float>& x)
{
    std::vector<std::int16_t> out(x.size());
    std::uint32_t s = 22222u;
    auto uniform = [&s] {
        s = s * 1664525u + 1013904223u;
        return static_cast<float>(s >> 8) * (1.0f / 16777216.0f) - 0.5f;
    };
    for (std::size_t i = 0; i < x.size(); ++i) {
        const float v = x[i] * 32767.f + uniform() + uniform();
        out[i] = static_cast<std::int16_t>(std::lround(std::max(-32768.f, std::min(32767.f, v))));
    }
    return out;
}

}  // namespace

void buildBlockBounds(Bank& b)
{
    const std::size_t blocks = (b.count + kBankBlock - 1) / kBankBlock;
    b.blockMin.assign(blocks * kFeatureStride, 0.f);
    b.blockMax.assign(blocks * kFeatureStride, 0.f);
    for (std::size_t blk = 0; blk < blocks; ++blk) {
        const std::size_t first = blk * kBankBlock, last = std::min(b.count, first + kBankBlock);
        for (int f = 0; f < kFeatureStride; ++f) {
            float lo = b.z[first * kFeatureStride + f], hi = lo;
            for (std::size_t u = first + 1; u < last; ++u) {
                lo = std::min(lo, b.z[u * kFeatureStride + f]);
                hi = std::max(hi, b.z[u * kFeatureStride + f]);
            }
            b.blockMin[blk * kFeatureStride + f] = lo;
            b.blockMax[blk * kFeatureStride + f] = hi;
        }
    }
}

Status loadBank(const Database& db, const fs::path& baseDir, std::shared_ptr<const Bank>& out,
                const BankLoadOptions& opt, BankLoadReport* report)
{
    BankLoadReport local;
    BankLoadReport& rep = report ? *report : local;
    rep = {};
    if (db.featureSet != kFeatureSetVersion || db.featureCount != kFeatureCount)
        return {false, "this database was analyzed with a different feature set; re-analyze it"};
    if (db.analysisRate != static_cast<std::uint32_t>(kAnalysisRate)) return {false, "unsupported analysis rate"};

    auto cancelled = [&] { return opt.cancel && opt.cancel->load(); };
    std::vector<LoadedFile> loaded(db.files.size());
    std::atomic<std::size_t> nextFile{0};
    std::size_t done = 0;
    std::mutex progressMutex;

    auto run = [&] {
        for (;;) {
            if (cancelled()) return;
            const std::size_t i = nextFile.fetch_add(1);
            if (i >= db.files.size()) return;
            const FileEntry& f = db.files[i];
            LoadedFile& r = loaded[i];
            if (f.active) {
                const auto path = locateFile(f, db.pathMode, baseDir);
                std::error_code ec;
                if (!path) {
                    r.state = FileState::Missing;
                } else if (fs::file_size(*path, ec) != f.size || ec) {
                    r.state = FileState::Changed;
                } else {
                    try {
                        DecodedAudio a;
                        const Status st = opt.decoder ? opt.decoder(*path, opt.maxFileSeconds, a)
                                                      : decodeToMono(*path, opt.maxFileSeconds, a);
                        if (st) {
                            r.audio = toInt16(resample(a.samples.data(), a.samples.size(), a.sampleRate, kAnalysisRate));
                            r.state = FileState::Ok;
                        } else {
                            r.state = FileState::Unreadable;
                        }
                    } catch (const std::exception&) {
                        r.state = FileState::Unreadable;
                    }
                }
            }
            if (opt.progress) {
                std::lock_guard<std::mutex> lock(progressMutex);
                opt.progress(++done, db.files.size());
            }
        }
    };

    unsigned threads = opt.threads ? opt.threads : std::thread::hardware_concurrency();
    threads = std::max(1u, std::min<unsigned>(threads, static_cast<unsigned>(std::max<std::size_t>(db.files.size(), 1))));
    std::vector<std::thread> pool;
    for (unsigned t = 1; t < threads; ++t) pool.emplace_back(run);
    run();
    for (auto& t : pool) t.join();
    if (cancelled()) {
        rep.cancelled = true;
        return {false, "cancelled"};
    }

    // Lay the cache out in file order, releasing each file's buffer once copied so peak
    // memory stays close to the final size.
    auto bank = std::make_shared<Bank>();
    bank->name = db.name;
    bank->mean = db.mean;
    bank->stddev = db.stddev;

    std::vector<std::uint64_t> base(db.files.size(), 0), fileLength(db.files.size(), 0);
    std::vector<char> usable(db.files.size(), 0);
    std::uint64_t total = 0;
    for (std::size_t i = 0; i < db.files.size(); ++i) {
        switch (loaded[i].state) {
            case FileState::Missing: rep.missing.push_back(int(i)); continue;
            case FileState::Changed: rep.changed.push_back(int(i)); continue;
            case FileState::Unreadable: rep.unreadable.push_back(int(i)); continue;
            case FileState::Skipped: continue;
            case FileState::Ok: break;
        }
        const std::uint64_t bytes = (total + loaded[i].audio.size()) * sizeof(std::int16_t);
        if (bytes > opt.limits.maxCacheBytes) { rep.truncated = true; std::vector<std::int16_t>().swap(loaded[i].audio); continue; }
        base[i] = total;
        fileLength[i] = loaded[i].audio.size();
        usable[i] = 1;
        total += loaded[i].audio.size();
    }
    bank->audio.reserve(total);
    for (std::size_t i = 0; i < db.files.size(); ++i) {
        if (!usable[i]) continue;
        bank->audio.insert(bank->audio.end(), loaded[i].audio.begin(), loaded[i].audio.end());
        std::vector<std::int16_t>().swap(loaded[i].audio);
        loaded[i].audio.shrink_to_fit();
    }
    // Select the units that can be played.
    const std::size_t n = db.units.size();
    std::vector<std::uint32_t> remap(n, Bank::kNone);
    std::size_t count = 0;
    for (std::size_t u = 0; u < n; ++u) {
        const Unit& un = db.units[u];
        if (un.file >= db.files.size() || !usable[un.file]) continue;
        if (std::uint64_t(un.start) + un.length > fileLength[un.file]) continue;  // file differs from the analysis
        remap[u] = static_cast<std::uint32_t>(count++);
    }
    if (count == 0) return {false, "none of the files in this bank could be loaded"};

    Bank& b = *bank;
    b.count = count;
    b.z.assign(count * kFeatureStride, 0.f);
    b.loudnessDb.resize(count);
    b.next.assign(count, Bank::kNone);
    b.audioStart.resize(count);
    b.audioEnd.resize(count);
    for (std::size_t u = 0; u < n; ++u) {
        const std::uint32_t k = remap[u];
        if (k == Bank::kNone) continue;
        const Unit& un = db.units[u];
        const float* f = db.feature(u);
        for (int i = 0; i < kFeatureCount; ++i) b.z[k * kFeatureStride + i] = (f[i] - db.mean[i]) / db.stddev[i];
        b.loudnessDb[k] = f[kFeatLoudness];
        b.audioStart[k] = static_cast<std::uint32_t>(base[un.file] + un.start);
        b.audioEnd[k] = static_cast<std::uint32_t>(base[un.file] + fileLength[un.file]);
        if (u + 1 < n && db.units[u + 1].file == un.file && !(db.units[u + 1].flags & kUnitOnset))
            b.next[k] = remap[u + 1];
        if (un.flags & kUnitOnset) b.onsetUnits.push_back(k);
    }

    buildBlockBounds(b);

    // Short-window descriptors of the onset units.
    const std::size_t m = b.onsetUnits.size();
    b.onsetRaw.resize(m * kAttackFeatureCount);
    b.onsetZ.resize(m * kAttackFeatureCount);
    if (m) {
        AttackDescriptor desc;
        std::vector<float> span(kAttackSpan);
        for (std::size_t i = 0; i < m; ++i) {
            const std::int16_t* a = b.audio.data() + b.audioStart[b.onsetUnits[i]];
            for (int s = 0; s < kAttackSpan; ++s) span[s] = a[s] * (1.0f / 32768.0f);
            desc.extract(span.data(), &b.onsetRaw[i * kAttackFeatureCount]);
        }
        for (int f = 0; f < kAttackFeatureCount; ++f) {
            double mean = 0, var = 0;
            for (std::size_t i = 0; i < m; ++i) mean += b.onsetRaw[i * kAttackFeatureCount + f];
            mean /= double(m);
            for (std::size_t i = 0; i < m; ++i) {
                const double d = b.onsetRaw[i * kAttackFeatureCount + f] - mean;
                var += d * d;
            }
            b.onsetMean[f] = static_cast<float>(mean);
            b.onsetStd[f] = static_cast<float>(std::sqrt(var / double(m)) + 1e-6);
            for (std::size_t i = 0; i < m; ++i)
                b.onsetZ[i * kAttackFeatureCount + f] =
                    (b.onsetRaw[i * kAttackFeatureCount + f] - b.onsetMean[f]) / b.onsetStd[f];
        }
    }

    rep.unitsLoaded = count;
    out = std::move(bank);
    return {};
}

}  // namespace replacer
