#include "PluginEditor.h"

#include <cmath>

namespace fs = std::filesystem;
namespace rp = replacer;

namespace {
const juce::Colour kSlotA(0xffe8a33d), kSlotB(0xff3fa7e8), kBg(0xff1c1f24), kPanel(0xff2a2e35), kDim(0xff6b7280);
constexpr int kW = 1040, kH = 440;

juce::String fsToJuce(const fs::path& p) { return juce::String::fromUTF8(p.string().c_str()); }
fs::path juceToFs(const juce::File& f) { return fs::path(f.getFullPathName().toStdString()); }
}  // namespace

// ----------------------------------------------------------------- pie knob

void PieLookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int w, int h, float pos, float start, float end,
                                      juce::Slider& s)
{
    const auto b = juce::Rectangle<float>(float(x), float(y), float(w), float(h)).reduced(6.f);
    const float r = std::min(b.getWidth(), b.getHeight()) * 0.5f;
    const auto c = b.getCentre();
    const float angle = start + pos * (end - start);
    const float ring = r * 0.28f;
    const float rr = r - ring * 0.5f;

    auto arc = [&](float a0, float a1, juce::Colour col) {
        juce::Path p;
        p.addCentredArc(c.x, c.y, rr, rr, 0.f, a0, a1, true);
        g.setColour(col);
        g.strokePath(p, juce::PathStrokeType(ring, juce::PathStrokeType::curved, juce::PathStrokeType::butt));
    };
    arc(start, angle, kSlotB);
    arc(angle, end, kSlotA);
    g.setColour(kPanel);
    g.fillEllipse(c.x - (r - ring), c.y - (r - ring), 2 * (r - ring), 2 * (r - ring));
    juce::Path pip;
    pip.addRoundedRectangle(-2.f, -r, 4.f, ring + 3.f, 1.5f);
    g.setColour(juce::Colours::white);
    g.fillPath(pip, juce::AffineTransform::rotation(angle).translated(c.x, c.y));
    juce::ignoreUnused(s);
}

// ---------------------------------------------------------------- controls

struct ReplacerEditor::Knob {
    juce::Slider slider{juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox};
    juce::Label label;
    juce::Label value;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attach;

    Knob(ReplacerEditor& ed, const char* id, const char* text, const char* hint, bool pie, bool percent = false,
         float scale = 1.f, const char* unit = "")
    {
        slider.setRotaryParameters(juce::degreesToRadians(225.f), juce::degreesToRadians(495.f), true);
        slider.setTooltip(hint);
        slider.setDoubleClickReturnValue(true, 0.0);
        if (pie) slider.setLookAndFeel(&ed.pieLook_);
        slider.setColour(juce::Slider::rotarySliderFillColourId, juce::Colour(0xff9aa4b2));
        slider.setColour(juce::Slider::rotarySliderOutlineColourId, kPanel);
        slider.setColour(juce::Slider::thumbColourId, juce::Colours::white);
        label.setText(text, juce::dontSendNotification);
        label.setJustificationType(juce::Justification::centred);
        label.setInterceptsMouseClicks(false, false);
        value.setJustificationType(juce::Justification::centred);
        value.setColour(juce::Label::textColourId, kDim);
        value.setInterceptsMouseClicks(false, false);
        attach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(ed.proc.apvts, id, slider);
        slider.onValueChange = [this, percent, scale, unit] {
            value.setText(*unit ? juce::String(juce::roundToInt(slider.getValue() * scale)) + unit
                          : percent ? juce::String(juce::roundToInt(slider.getValue() * 100.0)) + " %"
                              : juce::String(slider.getValue(), 2),
                          juce::dontSendNotification);
        };
        slider.onValueChange();
        ed.addAndMakeVisible(slider);
        ed.addAndMakeVisible(label);
        ed.addAndMakeVisible(value);
    }
    ~Knob() { slider.setLookAndFeel(nullptr); }
};

void BankButton::paint(juce::Graphics& g)
{
    auto b = getLocalBounds().toFloat().reduced(2.f);
    const bool a = view.slot == 0, bb = view.slot == 1;
    g.setColour(kPanel);
    g.fillRoundedRectangle(b, 6.f);
    g.setColour(a ? kSlotA : bb ? kSlotB : kDim.darker(0.5f));
    g.drawRoundedRectangle(b, 6.f, a || bb ? 3.f : 1.f);

    g.setColour(view.loaded || view.busy != rp::Busy::Idle ? juce::Colours::white : kDim);
    g.setFont(juce::FontOptions(18.f, juce::Font::bold));
    g.drawText(juce::String(index + 1) + (a ? "  A" : bb ? "  B" : ""), b.withHeight(26.f).reduced(8.f, 0.f),
               juce::Justification::centredLeft);
    g.setFont(juce::FontOptions(12.f));
    juce::String t = view.busy != rp::Busy::Idle ? juce::String("working...") : view.loaded ? fsToJuce(view.name) : juce::String("empty - click");
    g.setColour(kDim.brighter(0.4f));
    g.drawText(t, b.reduced(8.f, 0.f).withHeight(20.f).translated(0.f, 26.f), juce::Justification::centredLeft, true);

    if (view.busy != rp::Busy::Idle) {
        auto bar = getLocalBounds().toFloat().reduced(8.f).removeFromBottom(5.f);
        g.setColour(kBg);
        g.fillRoundedRectangle(bar, 2.f);
        g.setColour(juce::Colours::white);
        if (view.total > 0)
            g.fillRoundedRectangle(bar.withWidth(bar.getWidth() * float(view.done) / float(view.total)), 2.f);
        else
            g.fillRoundedRectangle(bar.withWidth(bar.getWidth() * 0.3f).translated(
                                       bar.getWidth() * 0.7f * float(0.5 + 0.5 * std::sin(juce::Time::getMillisecondCounter() * 0.006)), 0.f),
                                   2.f);
    }
}

void BankButton::mouseUp(const juce::MouseEvent& e)
{
    if (!contains(e.getPosition())) return;
    if (e.mods.isPopupMenu() || (!view.loaded && !view.hasPath && view.busy == rp::Busy::Idle))
        editor.showBankMenu(index);
    else if (view.loaded)
        editor.proc.banks.selectBank(index);
}

// ------------------------------------------------------------------ editor

ReplacerEditor::ReplacerEditor(ReplacerProcessor& p) : AudioProcessorEditor(&p), proc(p)
{
    for (int i = 0; i < rp::kNumBanks; ++i) {
        buttons_[i] = std::make_unique<BankButton>(*this, i);
        buttons_[i]->setTooltip("Click to select. Right-click for the bank menu.");
        addAndMakeVisible(*buttons_[i]);
    }
    for (const auto& c : rp::kControls)
        knobs_.push_back(std::make_unique<Knob>(*this, c.id, c.label, c.hint, false, false, c.displayScale, c.unit));
    knobs_.push_back(std::make_unique<Knob>(*this, "crossfade", "Crossfade",
                                            "Chance that a new match comes from bank B instead of bank A", true, true));
    knobs_.push_back(std::make_unique<Knob>(*this, "width", "Width",
                                            "0: grains follow the input's stereo position. 100: grains scatter across the whole field",
                                            false, true));
    knobs_.push_back(std::make_unique<Knob>(*this, "mix", "Mix", "Dry input (0 %) to fully replaced sound (100 %)", false, true));
    for (auto& l : status_) {
        l.setFont(juce::FontOptions(13.f));
        l.setColour(juce::Label::textColourId, juce::Colour(0xffc7ccd4));
        addAndMakeVisible(l);
    }
    setSize(kW, kH);  // after the children exist: this calls resized()
    startTimerHz(15);
    timerCallback();
}

ReplacerEditor::~ReplacerEditor()
{
    stopTimer();
    knobs_.clear();
}

void ReplacerEditor::paint(juce::Graphics& g)
{
    g.fillAll(kBg);
    g.setColour(juce::Colours::white);
    g.setFont(juce::FontOptions(22.f, juce::Font::bold));
    g.drawText("Replacer", 16, 8, 200, 30, juce::Justification::centredLeft);
    if (active_) {
        auto bar = progressBar_.toFloat();
        g.setColour(kPanel);
        g.fillRoundedRectangle(bar, 3.f);
        g.setColour(kSlotB);
        if (indeterminate_) {
            const float w = bar.getWidth() * 0.25f;
            const float x = (bar.getWidth() - w) * float(0.5 + 0.5 * std::sin(juce::Time::getMillisecondCounter() * 0.005));
            g.fillRoundedRectangle(bar.getX() + x, bar.getY(), w, bar.getHeight(), 3.f);
        } else {
            g.fillRoundedRectangle(bar.withWidth(bar.getWidth() * progress_), 3.f);
        }
    }
}

void ReplacerEditor::resized()
{
    if (knobs_.size() < rp::kNumControls + 3 || !buttons_.back()) return;
    auto r = getLocalBounds().reduced(14);
    r.removeFromTop(34);
    auto row = r.removeFromTop(68);
    const int bw = row.getWidth() / rp::kNumBanks;
    for (auto& b : buttons_) b->setBounds(row.removeFromLeft(bw));
    r.removeFromTop(8);
    for (auto& l : status_) l.setBounds(r.removeFromTop(20));
    progressBar_ = r.removeFromTop(14).reduced(2, 4);
    r.removeFromTop(10);

    const int n = int(knobs_.size()) - 3;  // crossfade, width and mix get their own cells
    auto mix = r.removeFromRight(100);
    auto wid = r.removeFromRight(100);
    auto xf = r.removeFromRight(150);
    const int kw = r.getWidth() / n;
    auto place = [](Knob& k, juce::Rectangle<int> cell) {
        k.label.setBounds(cell.removeFromTop(20));
        k.value.setBounds(cell.removeFromBottom(20));
        k.slider.setBounds(cell);
    };
    for (int i = 0; i < n; ++i) place(*knobs_[i], r.removeFromLeft(kw).withTrimmedTop(40).withTrimmedBottom(40));
    place(*knobs_[n], xf.withTrimmedTop(20));
    place(*knobs_[n + 1], wid.withTrimmedTop(40).withTrimmedBottom(40));
    place(*knobs_[n + 2], mix.withTrimmedTop(40).withTrimmedBottom(40));
}

void ReplacerEditor::timerCallback()
{
    for (int i = 0; i < rp::kNumBanks; ++i) buttons_[i]->update(proc.banks.view(i));
    const auto lines = proc.banks.statusLines();
    for (int i = 0; i < 3; ++i) status_[i].setText(juce::String::fromUTF8(lines[i].c_str()), juce::dontSendNotification);
    float f = -1.f;
    active_ = proc.banks.activity(f);
    indeterminate_ = active_ && f < 0.f;
    progress_ = juce::jlimit(0.f, 1.f, f);
    if (active_) repaint(progressBar_.expanded(2));
    for (auto& b : buttons_) if (active_) b->repaint();

    rp::UiRequest r;
    while (proc.banks.popRequest(r)) handle(r);
}

void ReplacerEditor::handle(const rp::UiRequest& r)
{
    if (r.kind == rp::UiRequest::Missing) askMissing(r);
    else openPicker(r);
}

void ReplacerEditor::showBankMenu(int i)
{
    const auto v = proc.banks.view(i);
    juce::PopupMenu m;
    m.addSectionHeader("Bank " + juce::String(i + 1) + (v.name.empty() ? juce::String() : ": " + fsToJuce(v.name)));
    m.addItem("Analyze folder(s)...", [this, i] { analyzeFolder(i); });
    m.addItem("Analyze single file...", [this, i] { analyzeFile(i); });
    m.addItem("Load database...", [this, i] { loadDatabase(i); });
    m.addItem("Reload / check for missing files", v.hasPath, false, [this, i] { proc.banks.recheck(i); });
    m.addItem("Clear bank", v.hasPath || v.loaded, false, [this, i] { proc.banks.clear(i); });
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(buttons_[i].get()));
}

void ReplacerEditor::analyzeFolder(int bank)
{
    pendingFolders_.clear();
    chooseNextFolder(bank);
}

// One folder at a time; after each, ask whether to add another to the same bank.
void ReplacerEditor::chooseNextFolder(int bank)
{
    chooser_ = std::make_unique<juce::FileChooser>(pendingFolders_.isEmpty() ? "Choose a folder of sounds" : "Choose another folder",
                                                   pendingFolders_.isEmpty() ? juce::File() : pendingFolders_.getLast().getParentDirectory(), "", true);
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [this, bank](const juce::FileChooser& fc) {
                              const juce::File dir = fc.getResult();
                              if (dir.isDirectory() && !pendingFolders_.contains(dir)) pendingFolders_.add(dir);
                              if (pendingFolders_.isEmpty()) return;
                              if (!dir.isDirectory()) {
                                  saveFolders(bank);
                                  return;
                              }
                              juce::String list;
                              for (auto& f : pendingFolders_) list += "\n  " + f.getFileName();
                              juce::AlertWindow::showOkCancelBox(
                                  juce::MessageBoxIconType::QuestionIcon, "Folders chosen", "Folders chosen:" + list + "\n\nAdd another folder to this bank?",
                                  "Add another...", "Done", this,
                                  juce::ModalCallbackFunction::create([this, bank](int more) {
                                      if (more) chooseNextFolder(bank);
                                      else saveFolders(bank);
                                  }));
                          });
}

void ReplacerEditor::saveFolders(int bank)
{
    if (pendingFolders_.isEmpty()) return;
    const juce::File first = pendingFolders_[0];
    chooser_ = std::make_unique<juce::FileChooser>("Save the bank database", first.getChildFile("bank.rdb"), "*.rdb", true);
    chooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                          [this, bank](const juce::FileChooser& fc2) {
                              juce::File out = fc2.getResult();
                              if (out == juce::File()) return;
                              out = out.withFileExtension("rdb");
                              std::vector<fs::path> dirs;
                              for (auto& f : pendingFolders_) dirs.push_back(juceToFs(f));
                              proc.banks.analyze(bank, dirs, juceToFs(out));
                          });
}

void ReplacerEditor::analyzeFile(int bank)
{
    chooser_ = std::make_unique<juce::FileChooser>("Choose a sound file", juce::File(), "*.wav;*.wave;*.flac;*.mp3;*.aif;*.aiff;*.aifc", true);
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this, bank](const juce::FileChooser& fc) {
                              const juce::File sound = fc.getResult();
                              if (!sound.existsAsFile()) return;
                              chooser_ = std::make_unique<juce::FileChooser>(
                                  "Save the bank database", sound.getParentDirectory().getChildFile(sound.getFileNameWithoutExtension() + ".rdb"),
                                  "*.rdb", true);
                              chooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                                                    [this, bank, sound](const juce::FileChooser& fc2) {
                                                        juce::File out = fc2.getResult();
                                                        if (out == juce::File()) return;
                                                        out = out.withFileExtension("rdb");
                                                        proc.banks.analyze(bank, juceToFs(sound), juceToFs(out));
                                                    });
                          });
}

void ReplacerEditor::loadDatabase(int bank)
{
    chooser_ = std::make_unique<juce::FileChooser>("Choose a bank database", juce::File(), "*.rdb", true);
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this, bank](const juce::FileChooser& fc) {
                              const juce::File f = fc.getResult();
                              if (f.existsAsFile()) proc.banks.loadDatabaseFile(bank, juceToFs(f));
                          });
}

void ReplacerEditor::askMissing(const rp::UiRequest& r)
{
    const juce::String msg = "Bank " + juce::String(r.bank + 1) + " (" + fsToJuce(r.name) + "): " + juce::String(int(r.count)) +
                             " sound file(s) can't be found where they were analyzed.\n\n"
                             "Locate: choose the folder where they are now.\nIgnore: play without them (relink later from the bank menu).";
    juce::AlertWindow::showOkCancelBox(
        juce::MessageBoxIconType::WarningIcon, "Missing sound files", msg, "Locate folder...", "Ignore", this,
        juce::ModalCallbackFunction::create([this, r](int locate) {
            if (!locate) {
                proc.banks.resolveMissing(r, fs::path());
                return;
            }
            chooser_ = std::make_unique<juce::FileChooser>("Folder containing the moved sounds", juce::File(), "", true);
            chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                                  [this, r](const juce::FileChooser& fc) {
                                      const juce::File d = fc.getResult();
                                      if (d.isDirectory()) proc.banks.resolveMissing(r, juceToFs(d));
                                  });
        }));
}

namespace {
// The over-budget folder picker. Closing it any way but "Analyze" cancels the analysis.
class PickerContent : public juce::Component, private juce::Timer {
public:
    PickerContent(std::shared_ptr<rp::PickSession> s, std::function<void()> closeFn) : session(std::move(s)), close(std::move(closeFn))
    {
        addAndMakeVisible(header);
        header.setText("Too much audio for one bank. Choose folders:", juce::dontSendNotification);
        addAndMakeVisible(budget);
        addAndMakeVisible(view);
        view.setViewedComponent(&list, false);
        const auto& nodes = session->scan.nodes;
        std::vector<int> depth(nodes.size(), 0);
        int rows = 0;
        for (std::size_t d = 0; d < nodes.size(); ++d) {
            const auto& n = nodes[d];
            if (n.parent >= 0) depth[d] = depth[n.parent] + 1;
            if (n.ownFiles == 0) continue;
            if (++rows > 300) break;
            auto t = std::make_unique<juce::ToggleButton>();
            const std::string name = d == 0 ? n.path.string() : n.path.filename().string();
            t->setButtonText(juce::String(std::string(depth[d] * 2, ' ')) + juce::String::fromUTF8(name.c_str()) + "   (" +
                             juce::String(n.ownFiles) + " files, " + juce::String(juce::roundToInt(n.ownSeconds / 60.0)) + " min)");
            const int dir = static_cast<int>(d);
            auto* raw = t.get();
            t->onClick = [this, raw, dir] {
                if (raw->getToggleState()) {
                    if (session->sel.fits(dir, false)) session->sel.select(dir, false);
                    else raw->setToggleState(false, juce::dontSendNotification);
                } else {
                    session->sel.deselect(dir, false);
                }
            };
            list.addAndMakeVisible(*t);
            rowDirs.push_back(dir);
            toggles.push_back(std::move(t));
        }
        for (auto* b : {&autoFit, &go, &cancel}) addAndMakeVisible(*b);
        autoFit.onClick = [this] { session->sel.autoFit(); syncToggles(); };
        go.onClick = [this] { session->submit(); close(); };
        cancel.onClick = [this] { close(); };
        setSize(520, 440);
        syncToggles();
        startTimerHz(10);
    }
    ~PickerContent() override { session->cancel(); }  // no-op once submitted

    void resized() override
    {
        auto r = getLocalBounds().reduced(10);
        header.setBounds(r.removeFromTop(24));
        budget.setBounds(r.removeFromTop(24));
        auto bottom = r.removeFromBottom(34);
        autoFit.setBounds(bottom.removeFromLeft(200));
        cancel.setBounds(bottom.removeFromRight(90));
        bottom.removeFromRight(8);
        go.setBounds(bottom.removeFromRight(140));
        view.setBounds(r.reduced(0, 6));
        list.setSize(view.getMaximumVisibleWidth(), int(toggles.size()) * 26);
        for (std::size_t i = 0; i < toggles.size(); ++i) toggles[i]->setBounds(0, int(i) * 26, list.getWidth(), 26);
    }

private:
    void syncToggles()
    {
        for (std::size_t i = 0; i < toggles.size(); ++i)
            toggles[i]->setToggleState(session->sel.isSelected(rowDirs[i]), juce::dontSendNotification);
    }
    void timerCallback() override
    {
        const auto r = session->sel.remaining();
        const double s = std::max(0.0, r.seconds);
        budget.setText("Left: " + juce::String(int(s / 3600)) + "h " + juce::String(int(std::fmod(s, 3600) / 60)).paddedLeft('0', 2) + "m, " +
                           juce::String(std::max(0L, r.files)) + " files, " +
                           juce::String(std::max(0.0, double(r.cacheBytes)) / 1073741824.0, 2) + " GB",
                       juce::dontSendNotification);
    }

    std::shared_ptr<rp::PickSession> session;
    std::function<void()> close;
    juce::Label header, budget;
    juce::Viewport view;
    juce::Component list;
    std::vector<std::unique_ptr<juce::ToggleButton>> toggles;
    std::vector<int> rowDirs;
    juce::TextButton autoFit{"Auto-fit (smallest first)"}, go{"Analyze selection"}, cancel{"Cancel"};
};
}  // namespace

void ReplacerEditor::openPicker(const rp::UiRequest& r)
{
    if (picker_ != nullptr) {  // only one picker at a time; a second request is cancelled
        r.pick->cancel();
        return;
    }
    juce::DialogWindow::LaunchOptions o;
    auto* content = new PickerContent(r.pick, [this] {
        juce::MessageManager::callAsync([w = picker_] { if (w != nullptr) w->exitModalState(0); });
    });
    o.content.setOwned(content);
    o.dialogTitle = "Bank " + juce::String(r.bank + 1) + ": choose folders";
    o.dialogBackgroundColour = kBg;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = true;
    o.resizable = false;
    picker_ = o.launchAsync();
}
