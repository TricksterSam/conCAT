#pragma once
#include <juce_audio_utils/juce_audio_utils.h>

#include <array>
#include <memory>

#include "PluginProcessor.h"

class ReplacerEditor;

// Blue (bank B) from the left end of the travel up to the pip, amber (bank A) from the pip to the right end.
class PieLookAndFeel : public juce::LookAndFeel_V4 {
public:
    void drawRotarySlider(juce::Graphics&, int x, int y, int w, int h, float pos, float start, float end,
                          juce::Slider&) override;
};

class BankButton : public juce::Component, public juce::SettableTooltipClient {
public:
    BankButton(ReplacerEditor& e, int i) : editor(e), index(i) {}
    void paint(juce::Graphics&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void update(const replacer::BankManager::View& v)
    {
        if (v.busy != view.busy || v.slot != view.slot || v.loaded != view.loaded || v.done != view.done ||
            v.total != view.total || v.name != view.name || v.units != view.units)
            repaint();
        view = v;
    }

private:
    ReplacerEditor& editor;
    int index;
    replacer::BankManager::View view;
};

class ReplacerEditor : public juce::AudioProcessorEditor, private juce::Timer {
public:
    explicit ReplacerEditor(ReplacerProcessor&);
    ~ReplacerEditor() override;
    void paint(juce::Graphics&) override;
    void resized() override;

    void showBankMenu(int bank);
    ReplacerProcessor& proc;

private:
    struct Knob;
    void timerCallback() override;
    void handle(const replacer::UiRequest&);
    void askMissing(const replacer::UiRequest&);
    void openPicker(const replacer::UiRequest&);
    void analyzeFolder(int bank);
    void chooseNextFolder(int bank);
    void saveFolders(int bank);
    void analyzeFile(int bank);
    void loadDatabase(int bank);

    PieLookAndFeel pieLook_;
    juce::TooltipWindow tooltips_{this, 600};
    std::array<std::unique_ptr<BankButton>, replacer::kNumBanks> buttons_;
    std::vector<std::unique_ptr<Knob>> knobs_;
    std::array<juce::Label, 3> status_;
    float progress_ = 0.f;
    bool active_ = false, indeterminate_ = false;
    juce::Rectangle<int> progressBar_;
    std::unique_ptr<juce::FileChooser> chooser_;
    juce::Array<juce::File> pendingFolders_;
    juce::Component::SafePointer<juce::DialogWindow> picker_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ReplacerEditor)
};
