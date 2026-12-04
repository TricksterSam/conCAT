#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <array>
#include <vector>

#include "replacer/BankManager.hpp"
#include "replacer/Engine.hpp"
#include "replacer/MatchParams.hpp"

// Host-rate <-> 48 kHz mono streaming around the Engine. Allocates only in prepare().
class RateBridge {
public:
    static constexpr int kChunk = 48;  // engine block at 48 kHz
    void prepare(double hostRate, int maxHostBlock);
    void reset();
    // Same-length streams. With stereo = false only channel 0 is used (mono engine path).
    void process(replacer::Engine& engine, const float* const* in, float* const* out, int n, bool stereo);
    int latency() const { return latency_; }

private:
    void runChunks(replacer::Engine& engine, bool stereo);

    double hostRate_ = 48000.0, ratioIn_ = 1.0, ratioOut_ = 1.0;
    bool bypass_ = true;
    int latency_ = 0;
    juce::WindowedSincInterpolator interpIn_[2], interpOut_[2];
    std::vector<float> inBuf_[2], out48_[2];  // host-rate input backlog, 48 kHz output backlog
    int inCount_ = 0, outCount_ = 0;
    int needIn_ = 0, needOut_ = 0;
    float tmpIn_[2][kChunk]{}, tmpOut_[2][kChunk]{};
};

class ReplacerProcessor : public juce::AudioProcessor {
public:
    ReplacerProcessor();
    ~ReplacerProcessor() override;

    void prepareToPlay(double sampleRate, int maximumExpectedSamplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Replacer"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState apvts;
    replacer::Engine engine;
    replacer::BankManager banks{engine};  // after engine: its worker is joined first

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout makeLayout();

    std::array<std::atomic<float>*, replacer::kNumControls> controlParams_{};
    std::atomic<float>* crossfadeParam_ = nullptr;
    std::atomic<float>* mixParam_ = nullptr;
    juce::SmoothedValue<float> mixSmooth_;
    std::atomic<float>* widthParam_ = nullptr;
    int totalLatency_ = 0;
    std::vector<float> dryDelay_[2];  // delays the dry signal by the wet path's resampler latency
    int dryPos_ = 0;
    RateBridge bridge_;
    std::vector<float> scratch_;  // 4 channels: in L/R, out L/R

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ReplacerProcessor)
};
