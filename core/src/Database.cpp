#include <chrono>
#include <cstring>
#include <fstream>

#include "replacer/Database.hpp"

namespace fs = std::filesystem;

namespace replacer {

namespace {

constexpr char kMagic[4] = {'R', 'P', 'D', 'B'};
constexpr std::size_t kHeaderSize = 4 + 4 + 4 + 4 + 4 + 4 + 8 + 8;
constexpr std::uint64_t kFnvInit = 1469598103934665603ull;

std::uint64_t fnv1a(std::uint64_t h, const void* data, std::size_t n)
{
    const auto* p = static_cast<const unsigned char*>(data);
    for (std::size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}

struct Writer {
    std::vector<std::uint8_t> buf;
    void u32(std::uint32_t v) { for (int i = 0; i < 4; ++i) buf.push_back(std::uint8_t(v >> (8 * i))); }
    void u64(std::uint64_t v) { for (int i = 0; i < 8; ++i) buf.push_back(std::uint8_t(v >> (8 * i))); }
    void f32(float f) { std::uint32_t b; std::memcpy(&b, &f, 4); u32(b); }
    void f64(double d) { std::uint64_t b; std::memcpy(&b, &d, 8); u64(b); }
    void str(const std::string& s) { u32(std::uint32_t(s.size())); buf.insert(buf.end(), s.begin(), s.end()); }
};

// Every read is bounds-checked; after any failure `ok` stays false and reads return 0.
struct Reader {
    const std::uint8_t* p;
    std::size_t n;
    std::size_t pos = 0;
    bool ok = true;

    std::size_t left() const { return n - pos; }
    bool need(std::size_t k)
    {
        if (!ok || left() < k) { ok = false; return false; }
        return true;
    }
    // True if `count` elements of at least `elemBytes` each can still exist.
    bool fits(std::uint64_t count, std::uint64_t elemBytes)
    {
        if (!ok || count > left() / elemBytes) { ok = false; return false; }
        return true;
    }
    std::uint32_t u32()
    {
        if (!need(4)) return 0;
        std::uint32_t v = 0;
        for (int i = 0; i < 4; ++i) v |= std::uint32_t(p[pos + i]) << (8 * i);
        pos += 4;
        return v;
    }
    std::uint64_t u64()
    {
        if (!need(8)) return 0;
        std::uint64_t v = 0;
        for (int i = 0; i < 8; ++i) v |= std::uint64_t(p[pos + i]) << (8 * i);
        pos += 8;
        return v;
    }
    float f32() { const std::uint32_t b = u32(); float f; std::memcpy(&f, &b, 4); return f; }
    double f64() { const std::uint64_t b = u64(); double d; std::memcpy(&d, &b, 8); return d; }
    std::string str()
    {
        const std::uint32_t len = u32();
        if (!need(len)) return {};
        std::string s(reinterpret_cast<const char*>(p + pos), len);
        pos += len;
        return s;
    }
};

fs::path fromUtf8(const std::string& s) { return fs::u8path(s); }

fs::path absoluteNormal(const fs::path& p)
{
    std::error_code ec;
    fs::path a = fs::absolute(p, ec);
    return (ec ? p : a).lexically_normal();
}

bool isUnder(const fs::path& abs, const fs::path& base)
{
    const fs::path rel = abs.lexically_relative(base);
    if (rel.empty()) return false;
    const std::string first = rel.begin()->generic_string();
    return first != "..";
}

std::string relativeTo(const fs::path& abs, const fs::path& base)
{
    const fs::path rel = abs.lexically_relative(absoluteNormal(base));
    return (rel.empty() ? abs : rel).generic_u8string();
}

Status validate(const Database& db)
{
    if (db.featureCount == 0 || db.featureCount > kMaxFeatureCount) return {false, "invalid feature count"};
    if (db.features.size() != db.units.size() * db.featureCount) return {false, "feature table size mismatch"};
    if (db.mean.size() != db.featureCount || db.stddev.size() != db.featureCount)
        return {false, "normalization statistics size mismatch"};
    for (const Unit& u : db.units)
        if (u.file >= db.files.size()) return {false, "unit refers to a missing file entry"};
    return {};
}

}  // namespace

std::size_t Database::activeUnitCount() const
{
    std::size_t n = 0;
    for (std::size_t i = 0; i < units.size(); ++i) n += unitActive(i);
    return n;
}

std::uint64_t hashFile(const fs::path& p)
{
    std::error_code ec;
    const std::uint64_t size = fs::file_size(p, ec);
    if (ec) return 0;
    std::ifstream f(p, std::ios::binary);
    if (!f) return 0;

    constexpr std::size_t kChunk = 65536;
    std::vector<char> buf(2 * kChunk);
    std::uint64_t h = kFnvInit;
    unsigned char sz[8];
    for (int i = 0; i < 8; ++i) sz[i] = std::uint8_t(size >> (8 * i));
    h = fnv1a(h, sz, 8);

    auto feed = [&](std::uint64_t offset, std::size_t len) {
        f.clear();
        f.seekg(static_cast<std::streamoff>(offset));
        f.read(buf.data(), static_cast<std::streamsize>(len));
        h = fnv1a(h, buf.data(), static_cast<std::size_t>(f.gcount()));
    };
    if (size <= 2 * kChunk) {
        feed(0, static_cast<std::size_t>(size));
    } else {
        feed(0, kChunk);
        feed(size - kChunk, kChunk);
    }
    return h ? h : 1;
}

FileEntry makeFileEntry(const fs::path& file, const fs::path& baseDir, double sampleRate, std::uint64_t frames)
{
    const fs::path abs = absoluteNormal(file);
    FileEntry e;
    e.absPath = abs.generic_u8string();
    e.relPath = relativeTo(abs, baseDir);
    std::error_code ec;
    e.size = fs::file_size(abs, ec);
    const auto t = fs::last_write_time(abs, ec);
    if (!ec) e.mtime = std::chrono::duration_cast<std::chrono::seconds>(t.time_since_epoch()).count();
    e.hash = hashFile(abs);
    e.sampleRate = sampleRate;
    e.frames = frames;
    return e;
}

int addFile(Database& db, const fs::path& file, const fs::path& baseDir, double sampleRate, std::uint64_t frames)
{
    db.files.push_back(makeFileEntry(file, baseDir, sampleRate, frames));
    return static_cast<int>(db.files.size()) - 1;
}

void choosePathMode(Database& db, const fs::path& baseDir)
{
    const fs::path base = absoluteNormal(baseDir);
    bool allUnder = true;
    for (const FileEntry& f : db.files) allUnder = allUnder && isUnder(fromUtf8(f.absPath), base);
    db.pathMode = allUnder ? PathMode::ProjectRelative : PathMode::Absolute;
}

Status saveDatabase(const Database& db, const fs::path& path)
{
    if (Status s = validate(db); !s) return s;

    Writer body;
    body.str(db.name);
    body.u32(std::uint32_t(db.selectedDirs.size()));
    for (const auto& d : db.selectedDirs) body.str(d);
    body.u32(std::uint32_t(db.files.size()));
    for (const FileEntry& f : db.files) {
        body.str(f.relPath);
        body.str(f.absPath);
        body.u64(f.size);
        body.u64(static_cast<std::uint64_t>(f.mtime));
        body.u64(f.hash);
        body.f64(f.sampleRate);
        body.u64(f.frames);
        body.u32(f.active ? 1 : 0);
    }
    for (float v : db.mean) body.f32(v);
    for (float v : db.stddev) body.f32(v);
    body.u32(std::uint32_t(db.units.size()));
    for (const Unit& u : db.units) { body.u32(u.file); body.u32(u.start); body.u32(u.length); body.u32(u.flags); }
    for (float v : db.features) body.f32(v);

    Writer out;
    out.buf.insert(out.buf.end(), kMagic, kMagic + 4);
    out.u32(kDbVersion);
    out.u32(db.featureCount);
    out.u32(db.featureSet);
    out.u32(static_cast<std::uint32_t>(db.pathMode));
    out.u32(db.analysisRate);
    out.u64(body.buf.size());
    out.u64(fnv1a(kFnvInit, body.buf.data(), body.buf.size()));
    out.buf.insert(out.buf.end(), body.buf.begin(), body.buf.end());

    fs::path tmp = path;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return {false, "cannot write " + tmp.string()};
        f.write(reinterpret_cast<const char*>(out.buf.data()), static_cast<std::streamsize>(out.buf.size()));
        f.flush();
        if (!f) return {false, "write failed (disk full?)"};
    }
    std::error_code ec;
    fs::rename(tmp, path, ec);
    if (ec) {
        fs::remove(tmp, ec);
        return {false, "cannot replace " + path.string()};
    }
    return {};
}

Status loadDatabase(const fs::path& path, Database& out)
{
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return {false, "cannot open " + path.string()};
    const std::streamoff size = f.tellg();
    if (size < static_cast<std::streamoff>(kHeaderSize)) return {false, "file too small to be a database"};
    std::vector<std::uint8_t> data(static_cast<std::size_t>(size));
    f.seekg(0);
    if (!f.read(reinterpret_cast<char*>(data.data()), size)) return {false, "read failed"};

    if (std::memcmp(data.data(), kMagic, 4) != 0) return {false, "not a Replacer database"};
    Reader h{data.data(), data.size(), 4};
    const std::uint32_t version = h.u32();
    if (version == 0 || version > kDbVersion)
        return {false, "database version " + std::to_string(version) + " is not supported by this build"};

    Database db;
    db.featureCount = h.u32();
    db.featureSet = h.u32();
    const std::uint32_t mode = h.u32();
    db.analysisRate = h.u32();
    const std::uint64_t bodySize = h.u64();
    const std::uint64_t checksum = h.u64();
    if (db.featureCount == 0 || db.featureCount > kMaxFeatureCount || mode > 1)
        return {false, "corrupt header"};
    db.pathMode = static_cast<PathMode>(mode);
    if (bodySize != data.size() - kHeaderSize) return {false, "database is truncated or has trailing data"};
    if (fnv1a(kFnvInit, data.data() + kHeaderSize, std::size_t(bodySize)) != checksum)
        return {false, "checksum mismatch: database is corrupt"};

    Reader r{data.data() + kHeaderSize, std::size_t(bodySize)};
    db.name = r.str();
    const std::uint32_t nDirs = r.u32();
    if (r.fits(nDirs, 4))
        for (std::uint32_t i = 0; i < nDirs; ++i) db.selectedDirs.push_back(r.str());
    const std::uint32_t nFiles = r.u32();
    if (r.fits(nFiles, 52)) {
        db.files.reserve(nFiles);
        for (std::uint32_t i = 0; i < nFiles && r.ok; ++i) {
            FileEntry e;
            e.relPath = r.str();
            e.absPath = r.str();
            e.size = r.u64();
            e.mtime = static_cast<std::int64_t>(r.u64());
            e.hash = r.u64();
            e.sampleRate = r.f64();
            e.frames = r.u64();
            e.active = r.u32() != 0;
            db.files.push_back(std::move(e));
        }
    }
    if (r.fits(std::uint64_t(db.featureCount) * 2, 4)) {
        for (std::uint32_t i = 0; i < db.featureCount; ++i) db.mean.push_back(r.f32());
        for (std::uint32_t i = 0; i < db.featureCount; ++i) db.stddev.push_back(r.f32());
    }
    const std::uint32_t nUnits = r.u32();
    if (r.fits(nUnits, 16 + std::uint64_t(db.featureCount) * 4)) {
        db.units.reserve(nUnits);
        for (std::uint32_t i = 0; i < nUnits; ++i) {
            Unit u;
            u.file = r.u32();
            u.start = r.u32();
            u.length = r.u32();
            u.flags = r.u32();
            db.units.push_back(u);
        }
        db.features.reserve(std::size_t(nUnits) * db.featureCount);
        for (std::size_t i = 0; i < std::size_t(nUnits) * db.featureCount; ++i) db.features.push_back(r.f32());
    }
    if (!r.ok || r.left() != 0) return {false, "corrupt database body"};
    if (Status s = validate(db); !s) return s;

    out = std::move(db);
    return {};
}

std::vector<fs::path> candidatePaths(const FileEntry& f, PathMode mode, const fs::path& baseDir)
{
    std::vector<fs::path> c;
    if (!f.relPath.empty()) c.push_back((baseDir / fromUtf8(f.relPath)).lexically_normal());
    if (!f.absPath.empty()) c.push_back(fromUtf8(f.absPath));
    if (mode == PathMode::Absolute && c.size() == 2) std::swap(c[0], c[1]);
    return c;
}

std::optional<fs::path> locateFile(const FileEntry& f, PathMode mode, const fs::path& baseDir)
{
    for (const fs::path& p : candidatePaths(f, mode, baseDir)) {
        std::error_code ec;
        if (fs::is_regular_file(p, ec)) return p;
    }
    return std::nullopt;
}

std::vector<FileStatus> checkFiles(const Database& db, const fs::path& baseDir)
{
    std::vector<FileStatus> r;
    r.reserve(db.files.size());
    for (const FileEntry& f : db.files) {
        const auto p = locateFile(f, db.pathMode, baseDir);
        std::error_code ec;
        if (!p) r.push_back(FileStatus::Missing);
        else if (fs::file_size(*p, ec) != f.size || ec) r.push_back(FileStatus::Changed);
        else r.push_back(FileStatus::Ok);
    }
    return r;
}

std::vector<int> missingFiles(const Database& db, const fs::path& baseDir, bool includeInactive)
{
    std::vector<int> m;
    for (std::size_t i = 0; i < db.files.size(); ++i) {
        if (!includeInactive && !db.files[i].active) continue;
        if (!locateFile(db.files[i], db.pathMode, baseDir)) m.push_back(static_cast<int>(i));
    }
    return m;
}

void setActive(Database& db, const std::vector<int>& idx, bool active)
{
    for (int i : idx)
        if (i >= 0 && static_cast<std::size_t>(i) < db.files.size()) db.files[i].active = active;
}

}  // namespace replacer
