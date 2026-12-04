// Headless test for the Rack module: includes the module source and drives it directly.
// Build and run with rack/test/run.sh.
#include "../src/Replacer.cpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>

Plugin* pluginInstance = nullptr;
using rp::Busy;
using rp::UiRequest;
using rp::PickSession;
static int failures = 0;
#define CHECK(c)                                                              \
    do {                                                                      \
        if (!(c)) {                                                           \
            std::printf("FAIL line %d: %s\n", __LINE__, #c);                  \
            ++failures;                                                       \
        }                                                                     \
    } while (0)

static void writeWav(const fs::path& p, const std::vector<float>& x, int rate = 48000)
{
    std::ofstream f(p, std::ios::binary);
    auto w32 = [&](std::uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    auto w16 = [&](std::uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    const std::uint32_t bytes = std::uint32_t(x.size() * 2);
    f.write("RIFF", 4); w32(36 + bytes); f.write("WAVEfmt ", 8);
    w32(16); w16(1); w16(1); w32(rate); w32(rate * 2); w16(2); w16(16);
    f.write("data", 4); w32(bytes);
    for (float v : x) w16(std::uint16_t(std::int16_t(std::lround(std::max(-1.f, std::min(1.f, v)) * 32767.f))));
}

static std::vector<float> tone(float hz, float seconds, std::uint32_t seed)
{
    std::vector<float> x(std::size_t(seconds * 48000));
    std::uint32_t r = seed;
    for (std::size_t i = 0; i < x.size(); ++i) {
        r = r * 1664525u + 1013904223u;
        const float n = float(r >> 8) / float(1 << 24) - 0.5f;
        const float env = std::exp(-3.f * float(i) / float(x.size()));
        x[i] = env * (0.4f * std::sin(6.2831853f * hz * float(i) / 48000.f) + 0.1f * n);
    }
    return x;
}

static rp::BankManager::View waitIdle(Replacer& m, int bank, double timeoutS = 60)
{
    const auto t0 = std::chrono::steady_clock::now();
    for (;;) {
        rp::BankManager::View v = m.banks.view(bank);
        if (v.busy == Busy::Idle) return v;
        if (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() > timeoutS) return v;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

// Plays the UI's role for requests: answers with `onRequest` until the bank settles.
template <class F>
static rp::BankManager::View waitIdleServing(Replacer& m, int bank, F onRequest)
{
    const auto t0 = std::chrono::steady_clock::now();
    for (;;) {
        UiRequest r;
        while (m.banks.popRequest(r)) onRequest(r);
        rp::BankManager::View v = m.banks.view(bank);
        if (v.busy == Busy::Idle) return v;
        if (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() > 120) return v;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

struct Run { double rms = 0, peak = 0; bool finite = true; double usPerSample = 0; };

static Run runAudio(Replacer& m, const std::vector<float>& in, float rate)
{
    Module::SampleRateChangeEvent e;
    e.sampleRate = rate;
    e.sampleTime = 1.f / rate;
    m.onSampleRateChange(e);
    Module::ProcessArgs a;
    a.sampleRate = rate;
    a.sampleTime = 1.f / rate;
    Run r;
    double sum = 0;
    const auto t0 = std::chrono::steady_clock::now();
    for (float x : in) {
        m.inputs[Replacer::AUDIO_IN].setVoltage(x * 5.f);
        m.process(a);
        const float y = m.outputs[Replacer::AUDIO_OUT].getVoltage();
        if (!std::isfinite(y)) r.finite = false;
        sum += double(y) * y;
        r.peak = std::max(r.peak, double(std::fabs(y)));
    }
    r.usPerSample = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / in.size();
    r.rms = std::sqrt(sum / in.size());
    return r;
}

int main()
{
    const fs::path tmp = fs::temp_directory_path() / "replacer_rack_test";
    fs::remove_all(tmp);
    fs::create_directories(tmp / "a");
    fs::create_directories(tmp / "b");
    for (int i = 0; i < 12; ++i) writeWav(tmp / "a" / ("a" + std::to_string(i) + ".wav"), tone(200.f + 90.f * i, 0.8f, i + 1));
    for (int i = 0; i < 12; ++i) writeWav(tmp / "b" / ("b" + std::to_string(i) + ".wav"), tone(1500.f + 300.f * i, 0.6f, i + 50));
    const std::vector<float> input = tone(440.f, 3.0f, 99);

    // 1. silence in, nothing out, with no banks loaded
    {
        Replacer m;
        const Run r = runAudio(m, std::vector<float>(48000, 0.f), 48000);
        CHECK(r.finite && r.peak < 1e-6);
    }

    // 2. analyze a folder, select it, process at several host rates
    {
        Replacer m;
        m.banks.analyze(0, tmp / "a", tmp / "a" / "a.rdb");
        rp::BankManager::View v = waitIdle(m, 0);
        CHECK(v.loaded && v.units > 0 && v.message.empty());
        CHECK(fs::exists(tmp / "a" / "a.rdb"));
        m.banks.selectBank(0);
        CHECK(m.banks.bankInSlot(0) == 0);
        for (float rate : {48000.f, 44100.f, 96000.f}) {
            const Run r = runAudio(m, input, rate);
            std::printf("rate %.0f: rms %.3f peak %.3f, %.3f us/sample (budget %.2f)\n", rate, r.rms, r.peak, r.usPerSample,
                        1e6 / rate);
            CHECK(r.finite);
            CHECK(r.rms > 0.05 && r.rms < 5.0);
            CHECK(r.peak <= 10.0);
            CHECK(r.usPerSample < 1e6 / rate * 0.5);
        }
        std::printf("status: %s | %s | %s\n", m.banks.statusLines()[0].c_str(), m.banks.statusLines()[1].c_str(), m.banks.statusLines()[2].c_str());

        // 3. second bank, A/B alternation and crossfade
        m.banks.analyze(1, tmp / "b", tmp / "b" / "b.rdb");
        CHECK(waitIdle(m, 1).loaded);
        m.banks.selectBank(1);
        CHECK(m.banks.bankInSlot(0) == 0 && m.banks.bankInSlot(1) == 1);
        m.params[Replacer::CROSSFADE].setValue(1.f);
        const Run rb = runAudio(m, input, 48000);
        CHECK(rb.finite && rb.rms > 0.05);
        m.params[Replacer::CROSSFADE].setValue(0.f);
        const Run ra = runAudio(m, input, 48000);
        CHECK(ra.finite && ra.rms > 0.05);

        // 4. patch JSON round trip
        json_t* j = m.dataToJson();
        Replacer m2;
        m2.dataFromJson(j);
        json_decref(j);
        CHECK(waitIdle(m2, 0).loaded && waitIdle(m2, 1).loaded);
        CHECK(m2.banks.bankInSlot(0) == 0 && m2.banks.bankInSlot(1) == 1);
        const Run r2 = runAudio(m2, input, 48000);
        CHECK(r2.finite && r2.rms > 0.05);

        // 5. reset clears everything
        Module::ResetEvent re;
        m2.onReset(re);
        CHECK(m2.banks.bankInSlot(0) == -1 && !m2.banks.view(0).hasPath);
        const Run r3 = runAudio(m2, std::vector<float>(48000, 0.f), 48000);
        CHECK(r3.finite && r3.peak < 1e-4);
    }

    // 6. missing files: ignore, then relink
    {
        Replacer m;
        m.banks.analyze(2, tmp / "a", tmp / "a" / "c.rdb");
        CHECK(waitIdle(m, 2).loaded);
        const std::size_t full = m.banks.view(2).units;
        fs::create_directories(tmp / "moved");
        for (int i = 0; i < 3; ++i) fs::rename(tmp / "a" / ("a" + std::to_string(i) + ".wav"), tmp / "moved" / ("a" + std::to_string(i) + ".wav"));

        m.banks.recheck(2);
        int requests = 0;
        rp::BankManager::View v = waitIdleServing(m, 2, [&](const UiRequest& r) {
            ++requests;
            CHECK(r.kind == UiRequest::Missing && r.count == 3);
            m.banks.resolveMissing(r, fs::path());  // ignore
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        v = waitIdleServing(m, 2, [&](const UiRequest&) { ++requests; });
        CHECK(requests == 1);
        CHECK(v.loaded && v.units < full && v.units > 0);

        // relink: the ignored files are found in the new place and come back
        UiRequest fake;
        fake.kind = UiRequest::Missing;
        fake.bank = 2;
        fake.gen = m.banks.generation(2);
        m.banks.resolveMissing(fake, tmp / "moved");
        v = waitIdle(m, 2);
        CHECK(v.loaded && v.units == full);
    }

    // 7. over-budget folder: the picker request appears, and autoFit lets analysis continue
    {
        fs::create_directories(tmp / "big" / "x");
        fs::create_directories(tmp / "big" / "y");
        const std::vector<float> tiny = tone(300.f, 0.12f, 7);
        for (int i = 0; i < 3000; ++i) {
            writeWav(tmp / "big" / "x" / (std::to_string(i) + ".wav"), tiny);
            writeWav(tmp / "big" / "y" / (std::to_string(i) + ".wav"), tiny);
        }
        Replacer m;
        m.banks.analyze(3, tmp / "big", tmp / "big" / "big.rdb");
        int picks = 0;
        rp::BankManager::View v = waitIdleServing(m, 3, [&](const UiRequest& r) {
            CHECK(r.kind == UiRequest::Pick);
            ++picks;
            r.pick->sel.autoFit();
            std::lock_guard<std::mutex> l(r.pick->m);
            r.pick->state = PickSession::Submitted;
            r.pick->cv.notify_all();
        });
        CHECK(picks == 1);
        CHECK(v.loaded && v.units > 0);
        std::printf("picker: bank loaded with %zu units\n", v.units);

        // cancelling the picker leaves the bank unchanged and idle
        Replacer m2;
        m2.banks.analyze(0, tmp / "big", tmp / "big" / "big2.rdb");
        v = waitIdleServing(m2, 0, [&](const UiRequest& r) {
            std::lock_guard<std::mutex> l(r.pick->m);
            r.pick->state = PickSession::Cancelled;
            r.pick->cv.notify_all();
        });
        CHECK(!v.loaded && v.message == "cancelled");
    }

    // single file as the source, and a non-audio file is rejected
    {
        Replacer m;
        m.banks.analyze(0, tmp / "b" / "b3.wav", tmp / "b" / "single.rdb");
        const rp::BankManager::View v = waitIdle(m, 0);
        CHECK(v.loaded && v.units > 0 && v.units < 100);
        std::ofstream(tmp / "b" / "notes.txt") << "hi";
        m.banks.analyze(1, tmp / "b" / "notes.txt", tmp / "b" / "bad.rdb");
        const rp::BankManager::View w = waitIdle(m, 1);
        CHECK(!w.loaded && w.message == "not a supported audio file");
    }

    // 8. destroying a module mid-analysis must not hang or crash
    {
        Replacer m;
        m.banks.analyze(0, tmp / "big", tmp / "big" / "big3.rdb");
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    fs::remove_all(tmp);
    std::printf(failures ? "%d failure(s)\n" : "rack harness: all passed\n", failures);
    return failures ? 1 : 0;
}
