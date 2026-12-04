#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "PluginEditor.h"

namespace {
constexpr double kEngineRate = 48000.0;
constexpr int kSub = 64;       // host samples handled per step, which bounds the backlog sizes
constexpr int kMargin = 110;   // the windowed-sinc kernel looks about 100 samples ahead
constexpr int kCapacity = 8192;
}  // namespace

// ---------------------------------------------------------------- RateBridge

void RateBridge::prepare(double hostRate, int)
{
    hostRate_ = hostRate;
    bypass_ = std::abs(hostRate - kEngineRate) < 0.5;
    ratioIn_ = hostRate / kEngineRate;
    ratioOut_ = kEngineRate / hostRate;
    needIn_ = static_cast<int>(std::ceil(kChunk * ratioIn_)) + kMargin;
    needOut_ = static_cast<int>(std::ceil(kSub * ratioOut_)) + kMargin;
    for (int c = 0; c < 2; ++c) {
        inBuf_[c].assign(kCapacity + 512, 0.f);
        out48_[c].assign(kCapacity + 512, 0.f);
    }
    reset();
    if (bypass_) {
        latency_ = 0;
    } else {
        const double inWait = needIn_;  // host samples
        const double outFill = (needOut_ + kChunk) * hostRate / kEngineRate;
        latency_ = static_cast<int>(std::lround(inWait + outFill));
    }
}

void RateBridge::reset()
{
    for (int c = 0; c < 2; ++c) {
        interpIn_[c].reset();
        interpOut_[c].reset();
        std::fill(inBuf_[c].begin(), inBuf_[c].end(), 0.f);
        std::fill(out48_[c].begin(), out48_[c].end(), 0.f);
    }
    inCount_ = 0;
    outCount_ = bypass_ ? 0 : needOut_ + kChunk;  // silence that keeps the output side primed
}

void RateBridge::runChunks(replacer::Engine& engine, bool stereo)
{
    while (inCount_ >= needIn_ && outCount_ + kChunk <= kCapacity) {
        int used = 0;
        for (int c = 0; c < (stereo ? 2 : 1); ++c) {
            used = interpIn_[c].process(ratioIn_, inBuf_[c].data(), tmpIn_[c], kChunk);
            std::memmove(inBuf_[c].data(), inBuf_[c].data() + used, sizeof(float) * static_cast<size_t>(inCount_ - used));
        }
        inCount_ -= used;
        if (stereo) engine.processStereo(tmpIn_[0], tmpIn_[1], tmpOut_[0], tmpOut_[1], kChunk);
        else engine.process(tmpIn_[0], tmpOut_[0], kChunk);
        for (int c = 0; c < (stereo ? 2 : 1); ++c)
            std::memcpy(out48_[c].data() + outCount_, tmpOut_[c], sizeof(float) * kChunk);
        outCount_ += kChunk;
    }
}

void RateBridge::process(replacer::Engine& engine, const float* const* in, float* const* out, int n, bool stereo)
{
    const int chans = stereo ? 2 : 1;
    if (bypass_) {
        if (stereo) engine.processStereo(in[0], in[1], out[0], out[1], n);
        else engine.process(in[0], out[0], n);
        return;
    }
    for (int pos = 0; pos < n; pos += kSub) {
        const int m = std::min(kSub, n - pos);
        if (inCount_ + m <= kCapacity) {
            for (int c = 0; c < chans; ++c)
                std::memcpy(inBuf_[c].data() + inCount_, in[c] + pos, sizeof(float) * static_cast<size_t>(m));
            inCount_ += m;
        }
        runChunks(engine, stereo);

        const int need = static_cast<int>(std::ceil(m * ratioOut_)) + kMargin;
        if (outCount_ < need) {
            for (int c = 0; c < chans; ++c) std::fill(out[c] + pos, out[c] + pos + m, 0.f);  // underrun: only if the host stalls
            continue;
        }
        int used = 0;
        for (int c = 0; c < chans; ++c) {
            used = interpOut_[c].process(ratioOut_, out48_[c].data(), out[c] + pos, m);
            std::memmove(out48_[c].data(), out48_[c].data() + used, sizeof(float) * static_cast<size_t>(outCount_ - used));
        }
        outCount_ -= used;
    }
}

// ----------------------------------------------------------- ReplacerProcessor

juce::AudioProcessorValueTreeState::ParameterLayout ReplacerProcessor::makeLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout layout;
    for (const auto& c : replacer::kControls) {
        layout.add(std::make_unique<AudioParameterFloat>(ParameterID{c.id, 1}, c.label,
                                                         NormalisableRange<float>(c.min, c.max, c.step > 0.f ? c.step : 0.01f), c.def,
                                                         AudioParameterFloatAttributes()
                                                             .withLabel("")
                                                             .withStringFromValueFunction([&c](float v, int) {
                                                                 return *c.unit ? String(roundToInt(v * c.displayScale)) + c.unit : String(v, 2);
                                                             })
                                                             .withValueFromStringFunction([&c](const String& t) {
                                                                 return *c.unit ? t.getFloatValue() / c.displayScale : t.getFloatValue();
                                                             })));
    }
    layout.add(std::make_unique<AudioParameterFloat>(
        ParameterID{"crossfade", 1}, "Crossfade", NormalisableRange<float>(0.f, 1.f, 0.001f), 0.f,
        AudioParameterFloatAttributes().withStringFromValueFunction(
            [](float v, int) { return String(juce::roundToInt(v * 100.f)) + " %"; })
            .withValueFromStringFunction([](const String& t) { return t.getFloatValue() / 100.f; })));
    layout.add(std::make_unique<AudioParameterFloat>(
        ParameterID{"width", 1}, "Width", NormalisableRange<float>(0.f, 1.f, 0.001f), 0.f,
        AudioParameterFloatAttributes()
            .withStringFromValueFunction([](float v, int) { return String(juce::roundToInt(v * 100.f)) + " %"; })
            .withValueFromStringFunction([](const String& t) { return t.getFloatValue() / 100.f; })));
    layout.add(std::make_unique<AudioParameterFloat>(
        ParameterID{"mix", 1}, "Mix", NormalisableRange<float>(0.f, 1.f, 0.001f), 1.f,
        AudioParameterFloatAttributes()
            .withStringFromValueFunction([](float v, int) { return String(juce::roundToInt(v * 100.f)) + " %"; })
            .withValueFromStringFunction([](const String& t) { return t.getFloatValue() / 100.f; })));
    return layout;
}

ReplacerProcessor::ReplacerProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      apvts(*this, nullptr, "Replacer", makeLayout())
{
    for (int c = 0; c < replacer::kNumControls; ++c) controlParams_[c] = apvts.getRawParameterValue(replacer::kControls[c].id);
    crossfadeParam_ = apvts.getRawParameterValue("crossfade");
    mixParam_ = apvts.getRawParameterValue("mix");
    widthParam_ = apvts.getRawParameterValue("width");
}

ReplacerProcessor::~ReplacerProcessor() = default;

bool ReplacerProcessor::isBusesLayoutSupported(const BusesLayout& l) const
{
    auto ok = [](const juce::AudioChannelSet& s) { return s == juce::AudioChannelSet::mono() || s == juce::AudioChannelSet::stereo(); };
    return ok(l.getMainInputChannelSet()) && ok(l.getMainOutputChannelSet());
}

void ReplacerProcessor::prepareToPlay(double sampleRate, int maxBlock)
{
    bridge_.prepare(sampleRate, maxBlock);
    scratch_.assign(static_cast<size_t>(std::max(maxBlock, 1)) * 4, 0.f);
    // the engine's limiter look-ahead runs at 48 kHz, so convert it to host samples
    totalLatency_ = bridge_.latency() + static_cast<int>(std::lround(replacer::Engine::latencySamples() * sampleRate / 48000.0));
    for (auto& d : dryDelay_) d.assign(static_cast<size_t>(totalLatency_), 0.f);
    dryPos_ = 0;
    mixSmooth_.reset(sampleRate, 0.02);
    mixSmooth_.setCurrentAndTargetValue(mixParam_->load());
    engine.reset();
    setLatencySamples(totalLatency_);
}

void ReplacerProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();
    const int inCh = getTotalNumInputChannels();
    const int outCh = getTotalNumOutputChannels();
    if (n == 0) return;
    if (static_cast<size_t>(n) * 4 > scratch_.size()) {  // host exceeded its promised block size
        buffer.clear();
        return;
    }

    // Stereo output: the engine pans grains. A mono input feeds both sides, so width alone places it.
    // Mono output: the engine runs on the mono sum.
    const bool stereo = outCh >= 2;
    float* inL = scratch_.data();
    float* inR = inL + n;
    float* outL = inR + n;
    float* outR = outL + n;
    if (inCh >= 2) {
        const float* l = buffer.getReadPointer(0);
        const float* r = buffer.getReadPointer(1);
        if (stereo) {
            std::memcpy(inL, l, sizeof(float) * static_cast<size_t>(n));
            std::memcpy(inR, r, sizeof(float) * static_cast<size_t>(n));
        } else {
            for (int i = 0; i < n; ++i) inL[i] = 0.5f * (l[i] + r[i]);
            std::memcpy(inR, inL, sizeof(float) * static_cast<size_t>(n));
        }
    } else if (inCh == 1) {
        std::memcpy(inL, buffer.getReadPointer(0), sizeof(float) * static_cast<size_t>(n));
        std::memcpy(inR, inL, sizeof(float) * static_cast<size_t>(n));
    } else {
        std::fill(inL, inL + 2 * n, 0.f);
    }

    for (int c = 0; c < replacer::kNumControls; ++c)
        engine.setControl(static_cast<replacer::Control>(c), controlParams_[c]->load());
    engine.setCrossfade(crossfadeParam_->load());
    engine.setWidth(widthParam_->load());
    const float* ins[2] = {inL, inR};
    float* outs[2] = {outL, outR};
    bridge_.process(engine, ins, outs, n, stereo);

    // Equal-power wet/dry. The dry copy is delayed to line up with the wet path.
    mixSmooth_.setTargetValue(mixParam_->load());
    const int dn = static_cast<int>(dryDelay_[0].size());
    for (int i = 0; i < n; ++i) {
        float dryL = inL[i], dryR = inR[i];
        if (dn > 0) {
            std::swap(dryL, dryDelay_[0][static_cast<size_t>(dryPos_)]);
            std::swap(dryR, dryDelay_[1][static_cast<size_t>(dryPos_)]);
            if (++dryPos_ == dn) dryPos_ = 0;
        }
        const float m = mixSmooth_.getNextValue() * 1.5707964f;
        const float w = std::sin(m), d = std::cos(m);
        outL[i] = outL[i] * w + dryL * d;
        if (stereo) outR[i] = outR[i] * w + dryR * d;
    }

    for (int c = 0; c < outCh; ++c) std::memcpy(buffer.getWritePointer(c), c == 0 ? outL : outR, sizeof(float) * static_cast<size_t>(n));
}

juce::AudioProcessorEditor* ReplacerProcessor::createEditor() { return new ReplacerEditor(*this); }

void ReplacerProcessor::getStateInformation(juce::MemoryBlock& dest)
{
    auto xml = apvts.copyState().createXml();
    if (!xml) return;
    const auto st = banks.state();
    auto* b = xml->createNewChildElement("Banks");
    for (int i = 0; i < replacer::kNumBanks; ++i) b->setAttribute("p" + juce::String(i), juce::String::fromUTF8(st.paths[i].c_str()));
    b->setAttribute("slotA", st.slotA);
    b->setAttribute("slotB", st.slotB);
    b->setAttribute("next", st.next);
    copyXmlToBinary(*xml, dest);
}

void ReplacerProcessor::setStateInformation(const void* data, int size)
{
    auto xml = getXmlFromBinary(data, size);
    if (!xml || !xml->hasTagName(apvts.state.getType())) return;
    if (auto* b = xml->getChildByName("Banks")) {
        replacer::BankManager::State st;
        for (int i = 0; i < replacer::kNumBanks; ++i) st.paths[i] = b->getStringAttribute("p" + juce::String(i)).toStdString();
        st.slotA = b->getIntAttribute("slotA", -1);
        st.slotB = b->getIntAttribute("slotB", -1);
        st.next = b->getIntAttribute("next", 0);
        xml->removeChildElement(b, true);
        apvts.replaceState(juce::ValueTree::fromXml(*xml));
        banks.restore(st);
    } else {
        apvts.replaceState(juce::ValueTree::fromXml(*xml));
    }
    updateHostDisplay(ChangeDetails().withProgramChanged(true));  // hosts re-read the parameter values
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new ReplacerProcessor(); }
