#include "replacer/Decode.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>

#define DR_WAV_IMPLEMENTATION
#include <dr_wav.h>
#define DR_FLAC_IMPLEMENTATION
#include <dr_flac.h>
#define DR_MP3_IMPLEMENTATION
#include <dr_mp3.h>

namespace fs = std::filesystem;

namespace replacer {

namespace {

enum class Format { Unknown, Wav, Flac, Mp3, Aiff };

Format formatOf(const fs::path& p)
{
    std::string e = p.extension().string();
    std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (e == ".wav" || e == ".wave") return Format::Wav;
    if (e == ".flac") return Format::Flac;
    if (e == ".mp3") return Format::Mp3;
    if (e == ".aif" || e == ".aiff" || e == ".aifc") return Format::Aiff;
    return Format::Unknown;
}


// AIFF / AIFC with integer PCM (8-32 bit, big endian, or little endian "sowt") or float ("fl32"/"fl64").
class AiffReader {
public:
    bool open(const fs::path& p)
    {
        in_.open(p, std::ios::binary);
        if (!in_) return false;
        char hdr[12];
        if (!in_.read(hdr, 12) || std::memcmp(hdr, "FORM", 4) != 0) return false;
        const bool aifc = std::memcmp(hdr + 8, "AIFC", 4) == 0;
        if (!aifc && std::memcmp(hdr + 8, "AIFF", 4) != 0) return false;
        bool haveComm = false, haveData = false;
        while (!(haveComm && haveData)) {
            char id[4];
            std::uint8_t sz[4];
            if (!in_.read(id, 4) || !in_.read(reinterpret_cast<char*>(sz), 4)) return false;
            const std::uint64_t size = be32(sz);
            const std::streampos body = in_.tellg();
            if (std::memcmp(id, "COMM", 4) == 0 && size >= 18) {
                std::uint8_t c[22] = {};
                in_.read(reinterpret_cast<char*>(c), std::streamsize(std::min<std::uint64_t>(size, 22)));
                if (!in_) return false;
                channels_ = be16(c);
                frames_ = be32(c + 2);
                bits_ = be16(c + 6);
                rate_ = unsigned(std::lround(extended(c + 8)));
                if (aifc) {
                    if (size < 22) return false;
                    if (std::memcmp(c + 18, "NONE", 4) == 0 || std::memcmp(c + 18, "twos", 4) == 0) {}
                    else if (std::memcmp(c + 18, "sowt", 4) == 0) little_ = true;
                    else if (std::memcmp(c + 18, "fl32", 4) == 0 || std::memcmp(c + 18, "FL32", 4) == 0) { float_ = true; bits_ = 32; }
                    else if (std::memcmp(c + 18, "fl64", 4) == 0 || std::memcmp(c + 18, "FL64", 4) == 0) { float_ = true; bits_ = 64; }
                    else return false;  // compressed (ima4, ulaw, ...)
                }
                haveComm = true;
            } else if (std::memcmp(id, "SSND", 4) == 0 && size >= 8) {
                std::uint8_t o[8];
                if (!in_.read(reinterpret_cast<char*>(o), 8)) return false;
                dataPos_ = body + std::streamoff(8 + be32(o));
                haveData = true;
            }
            in_.clear();
            in_.seekg(body + std::streamoff(size + (size & 1)));
            if (!in_) return false;
        }
        if (channels_ == 0 || rate_ == 0 || bits_ < 8 || bits_ > 64 || (bits_ % 8) != 0) return false;
        if (float_ ? (bits_ != 32 && bits_ != 64) : bits_ > 32) return false;
        bytes_ = bits_ / 8;
        in_.clear();
        in_.seekg(dataPos_);
        return true;
    }

    unsigned channels() const { return channels_; }
    unsigned rate() const { return rate_; }
    std::uint64_t frames() const { return frames_; }

    std::uint64_t read(float* out, std::uint64_t frames)
    {
        const std::uint64_t want = std::min(frames, frames_ - pos_);
        raw_.resize(std::size_t(want) * channels_ * bytes_);
        in_.read(reinterpret_cast<char*>(raw_.data()), std::streamsize(raw_.size()));
        const std::uint64_t got = std::uint64_t(in_.gcount()) / (std::uint64_t(channels_) * bytes_);
        const std::uint8_t* q = raw_.data();
        for (std::uint64_t i = 0; i < got * channels_; ++i, q += bytes_) out[i] = sample(q);
        pos_ += got;
        return got;
    }

private:
    static unsigned be16(const std::uint8_t* b) { return unsigned(b[0]) << 8 | b[1]; }
    static std::uint32_t be32(const std::uint8_t* b) { return std::uint32_t(b[0]) << 24 | std::uint32_t(b[1]) << 16 | std::uint32_t(b[2]) << 8 | b[3]; }
    static double extended(const std::uint8_t* b)  // 80-bit IEEE extended
    {
        const int e = int((b[0] & 0x7f) << 8 | b[1]);
        const std::uint64_t m = std::uint64_t(be32(b + 2)) << 32 | be32(b + 6);
        if (e == 0 && m == 0) return 0.0;
        return std::ldexp(double(m), e - 16383 - 63);
    }

    float sample(const std::uint8_t* q) const
    {
        if (float_) {
            if (bits_ == 32) {
                std::uint32_t u = little_ ? (std::uint32_t(q[3]) << 24 | std::uint32_t(q[2]) << 16 | std::uint32_t(q[1]) << 8 | q[0]) : be32(q);
                float f;
                std::memcpy(&f, &u, 4);
                return f;
            }
            std::uint64_t u = 0;
            for (int k = 0; k < 8; ++k) u = u << 8 | q[little_ ? 7 - k : k];
            double d;
            std::memcpy(&d, &u, 8);
            return float(d);
        }
        std::int64_t v = 0;
        for (unsigned k = 0; k < bytes_; ++k) v = v << 8 | q[little_ ? bytes_ - 1 - k : k];
        const unsigned shift = 64 - bits_;
        v = std::int64_t(std::uint64_t(v) << shift) >> shift;  // sign extend
        return float(double(v) / double(std::int64_t(1) << (bits_ - 1)));
    }

    std::ifstream in_;
    std::streampos dataPos_ = 0;
    std::vector<std::uint8_t> raw_;
    unsigned channels_ = 0, rate_ = 0, bits_ = 0, bytes_ = 0;
    std::uint64_t frames_ = 0, pos_ = 0;
    bool little_ = false, float_ = false;
};

constexpr drwav_uint64 kChunkFrames = 4096;

// Owns one open decoder behind a uniform interface.
class Source {
public:
    explicit Source(Format f) : format_(f) {}
    ~Source()
    {
        if (!open_) return;
        switch (format_) {
            case Format::Wav: drwav_uninit(&wav_); break;
            case Format::Flac: drflac_close(flac_); break;
            case Format::Mp3: drmp3_uninit(&mp3_); break;
            default: break;
        }
    }
    Source(const Source&) = delete;
    Source& operator=(const Source&) = delete;

    bool open(const fs::path& p)
    {
        switch (format_) {
            case Format::Wav:
#ifdef _WIN32
                open_ = drwav_init_file_w(&wav_, p.c_str(), nullptr);
#else
                open_ = drwav_init_file(&wav_, p.c_str(), nullptr);
#endif
                if (open_) { channels_ = wav_.channels; rate_ = wav_.sampleRate; frames_ = wav_.totalPCMFrameCount; }
                break;
            case Format::Flac:
#ifdef _WIN32
                flac_ = drflac_open_file_w(p.c_str(), nullptr);
#else
                flac_ = drflac_open_file(p.c_str(), nullptr);
#endif
                open_ = flac_ != nullptr;
                if (open_) { channels_ = flac_->channels; rate_ = flac_->sampleRate; frames_ = flac_->totalPCMFrameCount; }
                break;
            case Format::Mp3:
#ifdef _WIN32
                open_ = drmp3_init_file_w(&mp3_, p.c_str(), nullptr);
#else
                open_ = drmp3_init_file(&mp3_, p.c_str(), nullptr);
#endif
                if (open_) {
                    channels_ = mp3_.channels;
                    rate_ = mp3_.sampleRate;
                    frames_ = mp3_.totalPCMFrameCount == DRMP3_UINT64_MAX ? 0 : mp3_.totalPCMFrameCount;
                }
                break;
            case Format::Aiff:
                open_ = aiff_.open(p);
                if (open_) { channels_ = aiff_.channels(); rate_ = aiff_.rate(); frames_ = aiff_.frames(); }
                break;
            default: break;
        }
        return open_ && channels_ > 0 && rate_ > 0;
    }

    // Exact for WAV/FLAC/AIFF and for MP3 with a length header; 0 if unknown.
    std::uint64_t frames() const { return frames_; }
    unsigned channels() const { return channels_; }
    unsigned rate() const { return rate_; }

    // MP3 without a length header: this walks the whole file.
    std::uint64_t countMp3Frames() { return format_ == Format::Mp3 ? drmp3_get_pcm_frame_count(&mp3_) : 0; }

    std::uint64_t read(float* out, std::uint64_t frames)
    {
        switch (format_) {
            case Format::Wav: return drwav_read_pcm_frames_f32(&wav_, frames, out);
            case Format::Flac: return drflac_read_pcm_frames_f32(flac_, frames, out);
            case Format::Mp3: return drmp3_read_pcm_frames_f32(&mp3_, frames, out);
            case Format::Aiff: return aiff_.read(out, frames);
            default: return 0;
        }
    }

private:
    Format format_;
    bool open_ = false;
    drwav wav_{};
    drflac* flac_ = nullptr;
    drmp3 mp3_{};
    AiffReader aiff_;
    unsigned channels_ = 0, rate_ = 0;
    std::uint64_t frames_ = 0;
};

}  // namespace

bool isAudioFile(const fs::path& file) { return formatOf(file) != Format::Unknown; }

std::optional<AudioInfo> readAudioHeader(const fs::path& file)
{
    const Format f = formatOf(file);
    if (f == Format::Unknown) return std::nullopt;
    Source src(f);
    if (!src.open(file)) return std::nullopt;
    std::uint64_t frames = src.frames();
    if (frames == 0 && f == Format::Mp3) frames = src.countMp3Frames();
    return AudioInfo{frames, double(src.rate())};
}

Status decodeToMono(const fs::path& file, double maxSeconds, DecodedAudio& out)
{
    const Format f = formatOf(file);
    if (f == Format::Unknown) return {false, "unsupported file type"};
    Source src(f);
    if (!src.open(file)) return {false, "cannot open or parse file"};

    const double rate = src.rate();
    const auto maxFrames = static_cast<std::uint64_t>(maxSeconds * rate);
    if (src.frames() > maxFrames) return {false, "longer than the " + std::to_string(int(maxSeconds)) + " s file limit"};

    DecodedAudio d;
    d.sampleRate = rate;
    d.samples.reserve(static_cast<std::size_t>(std::min(src.frames(), maxFrames)));

    const unsigned ch = src.channels();
    std::vector<float> buf(std::size_t(kChunkFrames) * ch);
    for (;;) {
        const std::uint64_t got = src.read(buf.data(), kChunkFrames);
        if (got == 0) break;
        if (d.samples.size() + got > maxFrames) return {false, "longer than the " + std::to_string(int(maxSeconds)) + " s file limit"};
        for (std::uint64_t i = 0; i < got; ++i) {
            float s = 0.f;
            for (unsigned c = 0; c < ch; ++c) s += buf[i * ch + c];
            d.samples.push_back(s / float(ch));
        }
    }
    if (d.samples.empty()) return {false, "no audio data"};
    d.frames = d.samples.size();
    out = std::move(d);
    return {};
}

}  // namespace replacer
