#include "replacer/Analyzer.hpp"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <thread>

#include "replacer/Features.hpp"
#include "replacer/Onsets.hpp"
#include "replacer/Resample.hpp"

namespace fs = std::filesystem;

namespace replacer {

namespace {

struct FileResult {
    bool ok = false;
    std::string reason;
    FileEntry entry;
    std::vector<Unit> units;  // Unit::file is assigned when merging
    std::vector<float> features;
    double seconds = 0.0;
};

struct Anchor {
    std::size_t pos;
    bool onset;
};

// Per-thread state, reused across files.
struct Worker {
    FeatureExtractor extractor;
    OnsetDetector onsets;
};

void analyzeOne(const fs::path& file, const fs::path& baseDir, const AnalyzeOptions& opt, Worker& w, FileResult& r)
{
    DecodedAudio audio;
    const Status st = opt.decoder ? opt.decoder(file, opt.maxFileSeconds, audio)
                                  : decodeToMono(file, opt.maxFileSeconds, audio);
    if (!st) { r.reason = st.message; return; }
    r.seconds = double(audio.frames) / audio.sampleRate;

    std::vector<float> x = resample(audio.samples.data(), audio.samples.size(), audio.sampleRate, kAnalysisRate);
    std::vector<float>().swap(audio.samples);
    const std::size_t n = x.size();
    if (n < std::size_t(kGrain)) { r.reason = "too short to analyze"; return; }

    std::vector<Anchor> anchors{{0, beginsWithAttack(x.data(), n)}};
    for (std::size_t o : w.onsets.detect(x.data(), n)) {
        if (o < 256) anchors[0].onset = true;
        else anchors.push_back({o, true});
    }

    std::vector<std::uint32_t> starts, flags;
    for (std::size_t j = 0; j < anchors.size(); ++j) {
        const std::size_t end = j + 1 < anchors.size() ? anchors[j + 1].pos : n;
        const std::uint32_t flag = anchors[j].onset ? kUnitOnset : 0u;
        if (anchors[j].pos + kGrain > n) {  // anchor too close to the end for a full grain
            const auto last = static_cast<std::uint32_t>(n - kGrain);
            if (starts.empty() || starts.back() != last) { starts.push_back(last); flags.push_back(flag); }
            continue;
        }
        for (std::size_t s = anchors[j].pos; s < end && s + kGrain <= n; s += kHop) {
            starts.push_back(static_cast<std::uint32_t>(s));
            flags.push_back(s == anchors[j].pos ? flag : 0u);
        }
    }

    r.units.reserve(starts.size());
    r.features.resize(starts.size() * kFeatureCount);
    for (std::size_t i = 0; i < starts.size(); ++i) {
        r.units.push_back({0, starts[i], kGrain, flags[i]});
        w.extractor.extract(x.data() + starts[i], &r.features[i * kFeatureCount]);
    }
    r.entry = makeFileEntry(file, baseDir, audio.sampleRate, audio.frames);
    r.ok = true;
}

}  // namespace

std::vector<fs::path> audioFilesIn(const fs::path& dir)
{
    std::vector<fs::path> files;
    std::error_code ec;
    for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end;
         it.increment(ec)) {
        std::error_code e2;
        if (it->is_regular_file(e2) && isAudioFile(it->path())) files.push_back(it->path());
    }
    std::sort(files.begin(), files.end());
    return files;
}

Status analyzeFiles(const std::vector<fs::path>& files, const fs::path& baseDir, Database& db,
                    const AnalyzeOptions& options, AnalysisReport* report)
{
    AnalysisReport local;
    AnalysisReport& rep = report ? *report : local;
    rep = {};

    std::vector<FileResult> results(files.size());
    std::atomic<std::size_t> next{0};
    std::size_t done = 0;
    double doneSeconds = 0.0;
    std::mutex progressMutex;
    auto cancelled = [&] { return options.cancel && options.cancel->load(); };

    auto run = [&] {
        Worker w;
        for (;;) {
            if (cancelled()) return;
            const std::size_t i = next.fetch_add(1);
            if (i >= files.size()) return;
            try {
                analyzeOne(files[i], baseDir, options, w, results[i]);
            } catch (const std::exception& e) {
                results[i] = {};
                results[i].reason = std::string("error: ") + e.what();
            }
            if (options.progress || options.detail) {
                std::lock_guard<std::mutex> lock(progressMutex);
                ++done;
                doneSeconds += results[i].seconds;
                if (options.progress) options.progress(done, files.size());
                if (options.detail) options.detail(done, files.size(), doneSeconds);
            }
        }
    };

    unsigned threads = options.threads ? options.threads : std::thread::hardware_concurrency();
    threads = std::max(1u, std::min<unsigned>(threads, static_cast<unsigned>(std::max<std::size_t>(files.size(), 1))));
    std::vector<std::thread> pool;
    for (unsigned t = 1; t < threads; ++t) pool.emplace_back(run);
    run();
    for (auto& t : pool) t.join();

    if (cancelled()) {
        rep.cancelled = true;
        return {false, "cancelled"};
    }

    // Merge in file order so the result does not depend on thread scheduling.
    Database fresh;
    fresh.featureCount = kFeatureCount;
    fresh.featureSet = kFeatureSetVersion;
    fresh.analysisRate = kAnalysisRate;
    for (std::size_t i = 0; i < files.size(); ++i) {
        FileResult& r = results[i];
        if (!r.ok) { rep.skipped.push_back({files[i], r.reason}); continue; }
        const double seconds = rep.audioSeconds + r.seconds;
        if (fresh.files.size() + 1 > options.limits.maxFiles || seconds > options.limits.maxSeconds ||
            cacheBytesFor(seconds) > options.limits.maxCacheBytes) {
            rep.skipped.push_back({files[i], "would exceed the bank limits"});
            continue;
        }
        rep.audioSeconds = seconds;
        const auto fileIndex = static_cast<std::uint32_t>(fresh.files.size());
        fresh.files.push_back(std::move(r.entry));
        for (Unit u : r.units) { u.file = fileIndex; fresh.units.push_back(u); }
        fresh.features.insert(fresh.features.end(), r.features.begin(), r.features.end());
        std::vector<Unit>().swap(r.units);
        std::vector<float>().swap(r.features);
    }
    if (fresh.units.empty()) return {false, "no analyzable audio found"};

    // z-score statistics over every unit.
    std::vector<double> mean(kFeatureCount, 0.0), var(kFeatureCount, 0.0);
    const std::size_t count = fresh.units.size();
    for (std::size_t u = 0; u < count; ++u)
        for (int f = 0; f < kFeatureCount; ++f) mean[f] += fresh.features[u * kFeatureCount + f];
    for (double& m : mean) m /= double(count);
    for (std::size_t u = 0; u < count; ++u)
        for (int f = 0; f < kFeatureCount; ++f) {
            const double d = fresh.features[u * kFeatureCount + f] - mean[f];
            var[f] += d * d;
        }
    for (int f = 0; f < kFeatureCount; ++f) {
        fresh.mean.push_back(static_cast<float>(mean[f]));
        fresh.stddev.push_back(static_cast<float>(std::sqrt(var[f] / double(count)) + 1e-6));
    }

    choosePathMode(fresh, baseDir);
    rep.filesAnalyzed = fresh.files.size();
    rep.units = count;
    db = std::move(fresh);
    return {};
}

}  // namespace replacer
