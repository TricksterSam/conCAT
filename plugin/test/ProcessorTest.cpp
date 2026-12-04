// Headless check of the plugin processor: real bank, several host rates and block sizes, state round trip.
#include <cmath>
#include <cstdio>
#include <thread>
#include <string>

#include "../src/PluginProcessor.h"

static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { ++failures; std::printf("FAIL %s: ", #c); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static void waitIdle(ReplacerProcessor& p, int bank)
{
    for (int i = 0; i < 6000; ++i) {
        if (p.banks.view(bank).busy == replacer::Busy::Idle) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

int main(int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;
    const char* rdb = argc > 1 ? argv[1] : "/tmp/cello.rdb";
    ReplacerProcessor p;
    p.banks.loadDatabaseFile(0, rdb);
    waitIdle(p, 0);
    CHECK(p.banks.view(0).loaded, "bank did not load");
    p.banks.selectBank(0);

    if (argc > 2 && std::string(argv[2]) == "editor") {
        std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
        ed->addToDesktop(0);
        ed->setVisible(true);
        for (int i = 0; i < 100; ++i) juce::Thread::sleep(30);
        std::printf("editor ok\n");
        ed.reset();
        std::printf("editor closed\n");
        return 0;
    }
    const double rates[] = {44100.0, 48000.0, 96000.0};
    const int blocks[] = {32, 100, 480, 1024};
    for (double sr : rates) {
        for (int bs : blocks) {
            p.setRateAndBufferSizeDetails(sr, bs);
            p.prepareToPlay(sr, bs);
            juce::AudioBuffer<float> buf(2, bs);
            juce::MidiBuffer midi;
            double e = 0, peak = 0;
            long total = 0;
            float ph = 0;
            for (int blk = 0; blk < int(sr * 3 / bs); ++blk) {
                for (int i = 0; i < bs; ++i) {
                    ph += float(220.0 / sr * (1.0 + 0.5 * std::sin(total * 0.0003)));
                    ph -= std::floor(ph);
                    const float v = (ph < 0.5f ? 0.4f : -0.4f) * (blk % 20 < 10 ? 1.f : 0.f);
                    buf.setSample(0, i, v);
                    buf.setSample(1, i, v);
                    ++total;
                }
                p.processBlock(buf, midi);
                if (blk * bs > sr * 1.0)
                    for (int i = 0; i < bs; ++i) {
                        const float y = buf.getSample(0, i);
                        CHECK(std::isfinite(y), "non-finite");
                        e += y * y;
                        peak = std::max(peak, double(std::abs(y)));
                    }
            }
            std::printf("rate %.0f block %4d: rms %.3f peak %.3f latency %d\n", sr, bs, std::sqrt(e / (sr * 2)), peak, p.getLatencySamples());
            CHECK(e > 1e-3, "silent output at %.0f/%d", sr, bs);
            CHECK(peak < 4.0, "peak too high");
        }
    }

    {   // Mix at 0 must pass the input through (after the latency), at 1 must be fully wet
        p.setRateAndBufferSizeDetails(44100.0, 256);
        p.apvts.getParameter("mix")->setValueNotifyingHost(0.f);
        p.prepareToPlay(44100.0, 256);
        juce::AudioBuffer<float> b(2, 256);
        juce::MidiBuffer mm;
        const int lat = p.getLatencySamples();
        double err = 0;
        long t = 0;
        for (int blk = 0; blk < 60; ++blk) {
            for (int i = 0; i < 256; ++i) { b.setSample(0, i, 0.3f * std::sin(0.05f * float(t + i))); b.setSample(1, i, 0.6f * std::sin(0.05f * float(t + i))); }
            p.processBlock(b, mm);
            if (blk > 20)
                for (int i = 0; i < 256; ++i) err = std::max(err, double(std::abs(b.getSample(0, i) - 0.3f * std::sin(0.05f * float(t + i - lat)))));
            t += 256;
        }
        CHECK(err < 1e-3, "dry path not aligned/passed through: err %f", err);
        double errR = 0;
        for (int i = 0; i < 256; ++i) errR = std::max(errR, double(std::abs(b.getSample(1, i) - 0.6f * std::sin(0.05f * float(t - 256 + i - lat)))));
        CHECK(errR < 1e-3, "right dry path wrong: %f", errR);
        p.apvts.getParameter("mix")->setValueNotifyingHost(1.f);
    }
    {   // stereo placement: hard-left input stays left; width spreads a mono input
        p.apvts.getParameter("mix")->setValueNotifyingHost(1.f);
        auto energies = [&](bool leftOnly, float width, double& eL, double& eR) {
            p.apvts.getParameter("width")->setValueNotifyingHost(width);
            p.setRateAndBufferSizeDetails(48000.0, 256);
            p.prepareToPlay(48000.0, 256);
            juce::AudioBuffer<float> b(2, 256);
            juce::MidiBuffer mm;
            eL = eR = 0;
            for (int blk = 0; blk < 400; ++blk) {
                for (int i = 0; i < 256; ++i) {
                    const float v = 0.3f * std::sin(0.31f * float(blk * 256 + i)) * (((blk * 256 + i) / 6000) % 2 ? 0.f : 1.f);
                    b.setSample(0, i, v);
                    b.setSample(1, i, leftOnly ? 0.f : v);
                }
                p.processBlock(b, mm);
                if (blk > 40)
                    for (int i = 0; i < 256; ++i) { eL += b.getSample(0, i) * b.getSample(0, i); eR += b.getSample(1, i) * b.getSample(1, i); }
            }
        };
        double l, r;
        energies(true, 0.f, l, r);
        CHECK(l > 1e-3 && r < 1e-4 * l, "left-only input leaked right: %f vs %f", l, r);
        energies(false, 0.f, l, r);
        CHECK(l > 1e-3 && std::abs(l - r) < 1e-3 * l, "mono input not centred: %f vs %f", l, r);
        energies(false, 1.f, l, r);
        CHECK(l > 1e-3 && r > 1e-3, "width left a side silent");
        std::printf("stereo: width 1 mono input -> L %.3f R %.3f\n", l, r);
        p.apvts.getParameter("width")->setValueNotifyingHost(0.f);
    }
    p.apvts.getParameter("tone")->setValueNotifyingHost(0.9f);
    p.apvts.getParameter("crossfade")->setValueNotifyingHost(0.5f);
    juce::MemoryBlock state;
    p.getStateInformation(state);
    ReplacerProcessor q;
    q.setStateInformation(state.getData(), int(state.getSize()));
    waitIdle(q, 0);
    CHECK(std::abs(q.apvts.getParameter("tone")->getValue() - 0.9f) < 1e-3f, "param state");
    CHECK(std::abs(q.apvts.getParameter("crossfade")->getValue() - 0.5f) < 1e-3f, "crossfade state");
    CHECK(q.banks.view(0).loaded, "bank not restored from state");
    CHECK(q.banks.bankInSlot(0) == 0, "slot A not restored");
    std::printf(failures ? "plugin test: %d FAILURES\n" : "plugin test: all passed\n", failures);
    return failures ? 1 : 0;
}
