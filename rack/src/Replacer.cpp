#include "plugin.hpp"

#include <algorithm>
#include <osdialog.h>

#include <filesystem>

#include "replacer/BankManager.hpp"
#include "replacer/Engine.hpp"
#include "replacer/MatchParams.hpp"

namespace fs = std::filesystem;
namespace rp = replacer;

namespace rr {

constexpr int kBlock = 32;
constexpr int kEngineRate = 48000;
constexpr std::size_t kPageRows = 20;

// Fixed-capacity FIFO so the audio thread never allocates.
template <int N>
struct Fifo {
    std::array<float, N> d{};
    int r = 0, w = 0, n = 0;
    void clear() { r = w = n = 0; }
    int size() const { return n; }
    void push(float x)
    {
        if (n == N) return;
        d[w] = x;
        w = (w + 1) % N;
        ++n;
    }
    float peek(int k) const { return d[(r + k) % N]; }
    void pop(int k)
    {
        r = (r + k) % N;
        n -= k;
    }
};

}  // namespace rr
using namespace rr;

using rp::Busy;
using rp::PickSession;
using rp::UiRequest;

struct Replacer : Module {
    enum ParamId {
        TONE, LOUDNESS, BRIGHTNESS, ATTACK, SMOOTHNESS, VARIETY, FRESHNESS,  // same order as rp::Control
        CROSSFADE,
        LENGTH,  // rp::Length and rp::Adapt: placed last so patches saved before they existed still load
        ADAPT,
        PULSE,
        PARAMS_LEN
    };
    enum InputId { AUDIO_IN, CROSSFADE_IN, INPUTS_LEN };
    enum OutputId { AUDIO_OUT, OUTPUTS_LEN };
    enum LightId { PULSE_LIGHT, LIGHTS_LEN };

    static_assert(int(rp::Pulse) == rp::kNumControls - 1 && int(rp::Adapt) == rp::kNumControls - 2 && int(rp::Length) == rp::kNumControls - 3 && int(rp::Freshness) == int(FRESHNESS), "knobs must follow the shared control order");
    static int paramFor(int control) { return control == rp::Length ? int(LENGTH) : control == rp::Adapt ? int(ADAPT) : control == rp::Pulse ? int(PULSE) : control; }

    Replacer()
    {
        config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
        for (int c = 0; c < rp::kNumControls; ++c) {
            const auto& i = rp::kControls[c];
            const int p = paramFor(c);
            configParam(p, i.min, i.max, i.def, i.label, i.unit, 0.f, i.displayScale);
            paramQuantities[p]->description = i.hint;
            if (i.step > 0.f) paramQuantities[p]->snapEnabled = true;
        }
        configParam(CROSSFADE, 0.f, 1.f, 0.f, "Crossfade (bank A to bank B)", "%", 0.f, 100.f);
        paramQuantities[CROSSFADE]->description =
            "Chance that a new match is taken from bank B instead of bank A. A CV input adds 0-10 V = 0-100%";
        configInput(AUDIO_IN, "Audio");
        configInput(CROSSFADE_IN, "Crossfade CV (0 to 10 V)");
        configOutput(AUDIO_OUT, "Audio");

        if (APP && APP->engine) setRates(APP->engine->getSampleRate());
        resetStream();
    }

    void process(const ProcessArgs& args) override
    {
        const float x = inputs[AUDIO_IN].getVoltage() * 0.2f;  // +-5 V -> +-1

        float up[4];
        int inN = 1, upN = 4;
        srcIn_.process(&x, 1, &inN, up, 1, &upN);
        for (int k = 0; k < upN; ++k) in48_.push(up[k]);

        while (in48_.size() >= kBlock) {
            updateControls();
            float blockIn[kBlock], blockOut[kBlock];
            for (int k = 0; k < kBlock; ++k) blockIn[k] = in48_.peek(k);
            in48_.pop(kBlock);
            engine_.process(blockIn, blockOut, kBlock);
            lights[PULSE_LIGHT].setBrightness(engine_.pulseGrip());
            for (int k = 0; k < kBlock; ++k) out48_.push(blockOut[k]);
        }

        float feed[4];
        const int avail = std::min(out48_.size(), 4);
        for (int k = 0; k < avail; ++k) feed[k] = out48_.peek(k);
        int fi = avail, fo = 1;
        float y = 0.f;
        srcOut_.process(feed, 1, &fi, &y, 1, &fo);
        out48_.pop(fi);
        if (fo == 0) y = 0.f;
        outputs[AUDIO_OUT].setVoltage(clamp(y * 5.f, -10.f, 10.f));
    }

    void onSampleRateChange(const SampleRateChangeEvent& e) override
    {
        setRates(e.sampleRate);
        resetStream();
    }

    void onReset(const ResetEvent& e) override
    {
        if (APP) Module::onReset(e);  // resets the knobs; needs the running app
        banks.clearAll();
        resetStream();
        engine_.reset();
    }

    json_t* dataToJson() override
    {
        const rp::BankManager::State st = banks.state();
        json_t* root = json_object();
        json_t* arr = json_array();
        for (auto& p : st.paths) json_array_append_new(arr, json_string(p.c_str()));
        json_object_set_new(root, "banks", arr);
        json_object_set_new(root, "slotA", json_integer(st.slotA));
        json_object_set_new(root, "slotB", json_integer(st.slotB));
        json_object_set_new(root, "next", json_integer(st.next));
        return root;
    }

    void dataFromJson(json_t* root) override
    {
        rp::BankManager::State st;
        json_t* arr = json_object_get(root, "banks");
        for (int i = 0; arr && i < rp::kNumBanks && i < static_cast<int>(json_array_size(arr)); ++i) {
            json_t* s = json_array_get(arr, i);
            if (json_is_string(s)) st.paths[i] = json_string_value(s);
        }
        auto num = [&](const char* k, int def) {
            json_t* v = json_object_get(root, k);
            return json_is_integer(v) ? static_cast<int>(json_integer_value(v)) : def;
        };
        st.slotA = num("slotA", -1);
        st.slotB = num("slotB", -1);
        st.next = num("next", 0);
        banks.restore(st);
    }

    rp::Engine engine_;
    rp::BankManager banks{engine_};  // after engine_: its worker is joined before the engine goes away

private:
    void setRates(float hostRate)
    {
        srcIn_.setRates(static_cast<int>(hostRate), kEngineRate);
        srcOut_.setRates(kEngineRate, static_cast<int>(hostRate));
    }

    void resetStream()
    {
        in48_.clear();
        out48_.clear();
        for (int k = 0; k < 2 * kBlock; ++k) out48_.push(0.f);
    }

    void updateControls()
    {
        for (int c = 0; c < rp::kNumControls; ++c) engine_.setControl(static_cast<rp::Control>(c), params[paramFor(c)].getValue());
        float xf = params[CROSSFADE].getValue();
        if (inputs[CROSSFADE_IN].isConnected()) xf += inputs[CROSSFADE_IN].getVoltage() * 0.1f;
        engine_.setCrossfade(clamp(xf, 0.f, 1.f));
    }

    dsp::SampleRateConverter<1> srcIn_, srcOut_;
    Fifo<4096> in48_, out48_;
};

// ---- panel ----------------------------------------------------------------------------------

namespace {

const NVGcolor kText = nvgRGB(0xd8, 0xdd, 0xe4);
const NVGcolor kDim = nvgRGB(0x8a, 0x93, 0x9f);
const NVGcolor kSlotA = nvgRGB(0xe8, 0xa3, 0x3d);
const NVGcolor kSlotB = nvgRGB(0x3f, 0xa7, 0xe8);

void setFont(const widget::Widget::DrawArgs& a, float size)
{
    std::shared_ptr<window::Font> font = APP->window->loadFont(asset::system("res/fonts/ShareTechMono-Regular.ttf"));
    if (font) nvgFontFaceId(a.vg, font->handle);
    nvgFontSize(a.vg, size);
}

// Determinate bar when fraction >= 0, otherwise a sweeping block so it is clear work is happening.
void drawProgress(const widget::Widget::DrawArgs& a, float x, float y, float w, float h, float fraction)
{
    nvgBeginPath(a.vg);
    nvgRect(a.vg, x, y, w, h);
    nvgFillColor(a.vg, nvgRGBA(0xd8, 0xdd, 0xe4, 50));
    nvgFill(a.vg);
    nvgBeginPath(a.vg);
    if (fraction >= 0.f) {
        nvgRect(a.vg, x, y, w * fraction, h);
    } else {
        const float len = w * 0.3f;
        const float t = std::fmod(float(system::getTime()) * 0.8f, 1.f);
        const float x0 = x + (w - len) * (0.5f - 0.5f * std::cos(t * 2.f * float(M_PI)));
        nvgRect(a.vg, x0, y, len, h);
    }
    nvgFillColor(a.vg, kText);
    nvgFill(a.vg);
}

struct Caption : widget::TransparentWidget {
    std::string text;
    float size = 8.f;
    NVGcolor color = kDim;
    void draw(const DrawArgs& a) override
    {
        setFont(a, size);
        nvgFillColor(a.vg, color);
        nvgTextAlign(a.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgText(a.vg, box.size.x / 2, box.size.y / 2, text.c_str(), nullptr);
    }
};

// White wire across the title band: a sine wave on the left, a break for the name, then the wave carries on and
// morphs into a wireframe cat sitting at the right edge (the wire becomes its tail).
struct TitleWire : widget::TransparentWidget {
    static constexpr float kMidY = 7.f, kAmp = 2.6f, kWave = 8.4f;  // mm
    static constexpr float kLeft0 = 5.f, kLeft1 = 31.f, kRight0 = 50.5f, kRight1 = 76.3f;

    // Unit box: x 0..1 along the span, y -1 (top of ears) .. 1 (ground). Starts where the wave meets the tail.
    static const std::vector<Vec>& catOutline()
    {
        static const std::vector<Vec> pts = {
            {0.00f, 0.00f}, {0.05f, 0.50f}, {0.12f, 0.88f}, {0.22f, 0.92f}, {0.30f, 0.70f}, {0.33f, 0.25f},
            {0.39f, -0.20f}, {0.46f, -0.42f}, {0.53f, -0.50f}, {0.55f, -0.98f}, {0.62f, -0.70f}, {0.70f, -0.98f},
            {0.73f, -0.52f}, {0.82f, -0.38f}, {0.84f, -0.24f}, {0.77f, -0.16f}, {0.70f, -0.10f}, {0.68f, 0.25f},
            {0.70f, 0.92f}, {0.84f, 0.92f}, {0.70f, 0.92f}, {0.30f, 0.92f}, {0.30f, 0.70f}};
        return pts;
    }

    static float waveY(float x, float t) { return kMidY + kAmp * std::sin(6.2831853f * x / kWave - t); }

    void draw(const DrawArgs& a) override
    {
        const float t = float(system::getTime()) * 1.6f;
        const float px = mm2px(1.f);
        nvgSave(a.vg);
        nvgScale(a.vg, px, px);
        nvgStrokeColor(a.vg, nvgRGBA(255, 255, 255, 235));
        nvgStrokeWidth(a.vg, 0.35f);
        nvgLineCap(a.vg, NVG_ROUND);
        nvgLineJoin(a.vg, NVG_ROUND);

        nvgBeginPath(a.vg);
        for (int i = 0; i <= 60; ++i) {
            const float x = kLeft0 + (kLeft1 - kLeft0) * i / 60.f;
            if (i == 0) nvgMoveTo(a.vg, x, waveY(x, t));
            else nvgLineTo(a.vg, x, waveY(x, t));
        }
        nvgStroke(a.vg);

        // Resample the outline evenly by length, then blend each point from the wave toward the cat.
        const auto& c = catOutline();
        const float spanW = kRight1 - kRight0, catW = spanW, catH = 4.6f;
        std::vector<float> cum(c.size(), 0.f);
        for (std::size_t i = 1; i < c.size(); ++i) cum[i] = cum[i - 1] + std::hypot(c[i].x - c[i - 1].x, c[i].y - c[i - 1].y);
        const int n = 160;
        nvgBeginPath(a.vg);
        std::size_t seg = 1;
        for (int i = 0; i <= n; ++i) {
            const float u = float(i) / n;
            const float d = u * cum.back();
            while (seg < c.size() - 1 && cum[seg] < d) ++seg;
            const float f = (d - cum[seg - 1]) / std::max(1e-6f, cum[seg] - cum[seg - 1]);
            const float cx = c[seg - 1].x + (c[seg].x - c[seg - 1].x) * f;
            const float cy = c[seg - 1].y + (c[seg].y - c[seg - 1].y) * f;
            const float catX = kRight0 + cx * catW, catY = kMidY + cy * catH;
            const float wx = kRight0 + spanW * u;
            float w = std::min(1.f, std::max(0.f, u / 0.2f));
            w = w * w * (3.f - 2.f * w);
            const float x = wx + (catX - wx) * w, y = waveY(wx, t) + (catY - waveY(wx, t)) * w;
            if (i == 0) nvgMoveTo(a.vg, x, y);
            else nvgLineTo(a.vg, x, y);
        }
        nvgStroke(a.vg);
        nvgRestore(a.vg);
    }
};

struct StatusDisplay : widget::TransparentWidget {
    Replacer* module = nullptr;
    void draw(const DrawArgs& a) override
    {
        std::array<std::string, 3> t = {"A 1 example  40191 units", "B -", ""};
        if (module) t = module->banks.statusLines();
        setFont(a, 9.f);
        nvgTextAlign(a.vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        for (int k = 0; k < 3; ++k) {
            nvgFillColor(a.vg, k == 0 ? kSlotA : k == 1 ? kSlotB : kDim);
            nvgScissor(a.vg, 0, 0, box.size.x, box.size.y);
            nvgText(a.vg, 0, 5.f + 11.f * k, t[k].c_str(), nullptr);
            nvgResetScissor(a.vg);
        }
        float frac = 0.f;
        if (module && module->banks.activity(frac)) drawProgress(a, 0.f, box.size.y - 3.f, box.size.x, 3.f, frac);
    }
};

// Ring around the knob drawn like a pie chart: the bank B share (blue) grows from the left as the
// crossfade rises, and the rest of the ring stays bank A (amber).
struct CrossfadeKnob : componentlibrary::RoundBlackKnob {
    void draw(const DrawArgs& a) override
    {
        float x = 0.5f;
        if (engine::ParamQuantity* q = getParamQuantity()) x = rescale(q->getValue(), q->getMinValue(), q->getMaxValue(), 0.f, 1.f);
        const float cx = box.size.x / 2, cy = box.size.y / 2, r = box.size.x / 2 + 3.f;
        const float lo = minAngle - float(M_PI) / 2, hi = maxAngle - float(M_PI) / 2, mid = lo + (hi - lo) * x;
        auto arc = [&](float from, float to, NVGcolor c) {
            if (to - from < 1e-4f) return;
            nvgBeginPath(a.vg);
            nvgArc(a.vg, cx, cy, r, from, to, NVG_CW);
            nvgStrokeColor(a.vg, c);
            nvgStrokeWidth(a.vg, 3.f);
            nvgLineCap(a.vg, NVG_BUTT);
            nvgStroke(a.vg);
        };
        arc(lo, mid, kSlotB);
        arc(mid, hi, kSlotA);
        RoundBlackKnob::draw(a);
    }
};

void openFolderDialogAndAnalyze(Replacer* m, int bank)
{
    char* dir = osdialog_file(OSDIALOG_OPEN_DIR, nullptr, nullptr, nullptr);
    if (!dir) return;
    const fs::path folder = dir;
    std::free(dir);
    osdialog_filters* filters = osdialog_filters_parse("Replacer database:rdb");
    char* out = osdialog_file(OSDIALOG_SAVE, folder.string().c_str(), "bank.rdb", filters);
    osdialog_filters_free(filters);
    if (!out) return;
    fs::path rdb = out;
    std::free(out);
    if (rdb.extension() != ".rdb") rdb += ".rdb";
    m->banks.analyze(bank, folder, rdb);
}

// Asks for one folder after another until the user has no more to add.
void openFoldersDialogAndAnalyze(Replacer* m, int bank)
{
    std::vector<fs::path> folders;
    for (;;) {
        char* dir = osdialog_file(OSDIALOG_OPEN_DIR, folders.empty() ? nullptr : folders.back().parent_path().string().c_str(), nullptr, nullptr);
        if (!dir) break;
        const fs::path folder = dir;
        std::free(dir);
        if (std::find(folders.begin(), folders.end(), folder) == folders.end()) folders.push_back(folder);
        std::string list;
        for (const auto& f : folders) list += "\n  " + f.filename().string();
        const std::string msg = string::f("Folders chosen:%s\n\nAdd another folder to this bank?", list.c_str());
        if (!osdialog_message(OSDIALOG_INFO, OSDIALOG_YES_NO, msg.c_str())) break;
    }
    if (folders.empty()) return;
    osdialog_filters* filters = osdialog_filters_parse("Replacer database:rdb");
    char* out = osdialog_file(OSDIALOG_SAVE, folders[0].string().c_str(), "bank.rdb", filters);
    osdialog_filters_free(filters);
    if (!out) return;
    fs::path rdb = out;
    std::free(out);
    if (rdb.extension() != ".rdb") rdb += ".rdb";
    m->banks.analyze(bank, folders, rdb);
}

void openFileDialogAndAnalyze(Replacer* m, int bank)
{
    osdialog_filters* sounds = osdialog_filters_parse("Sound files:wav,wave,flac,mp3,aif,aiff,aifc");
    char* file = osdialog_file(OSDIALOG_OPEN, nullptr, nullptr, sounds);
    osdialog_filters_free(sounds);
    if (!file) return;
    const fs::path sound = file;
    std::free(file);
    osdialog_filters* filters = osdialog_filters_parse("Replacer database:rdb");
    const std::string dir = sound.parent_path().string();
    char* out = osdialog_file(OSDIALOG_SAVE, dir.c_str(), (sound.stem().string() + ".rdb").c_str(), filters);
    osdialog_filters_free(filters);
    if (!out) return;
    fs::path rdb = out;
    std::free(out);
    if (rdb.extension() != ".rdb") rdb += ".rdb";
    m->banks.analyze(bank, sound, rdb);
}

void openDatabaseDialog(Replacer* m, int bank)
{
    osdialog_filters* filters = osdialog_filters_parse("Replacer database:rdb");
    char* path = osdialog_file(OSDIALOG_OPEN, nullptr, nullptr, filters);
    osdialog_filters_free(filters);
    if (!path) return;
    const fs::path rdb = path;
    std::free(path);
    m->banks.loadDatabaseFile(bank, rdb);
}

struct BankButton : widget::OpaqueWidget {
    Replacer* module = nullptr;
    int index = 0;
    bool hover = false;

    void draw(const DrawArgs& a) override
    {
        rp::BankManager::View v;
        if (module) v = module->banks.view(index);
        else {
            v.loaded = index < 3;
            v.slot = index == 0 ? 0 : index == 1 ? 1 : -1;
        }
        const float w = box.size.x, h = box.size.y;
        NVGcolor fill = nvgRGB(0x2a, 0x30, 0x38);
        if (v.loaded || v.hasPath) fill = nvgRGB(0x4a, 0x55, 0x65);
        if (v.slot == 0) fill = kSlotA;
        if (v.slot == 1) fill = kSlotB;
        nvgBeginPath(a.vg);
        nvgRoundedRect(a.vg, 0.5f, 0.5f, w - 1, h - 1, 3.f);
        nvgFillColor(a.vg, fill);
        nvgFill(a.vg);
        nvgStrokeColor(a.vg, hover ? kText : nvgRGB(0x5a, 0x64, 0x72));
        nvgStrokeWidth(a.vg, 1.f);
        nvgStroke(a.vg);

        if (v.busy != Busy::Idle) {
            const bool known = v.total > 0 && (v.busy == Busy::Analyzing || v.busy == Busy::Loading);
            drawProgress(a, 2.f, h - 5.f, w - 4.f, 3.f, known ? std::min(1.f, float(v.done) / float(v.total)) : -1.f);
        }

        setFont(a, 12.f);
        nvgFillColor(a.vg, v.slot >= 0 ? nvgRGB(0x14, 0x17, 0x1b) : kText);
        nvgTextAlign(a.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgText(a.vg, w / 2, h / 2 - 1.f, std::to_string(index + 1).c_str(), nullptr);
    }

    void onEnter(const EnterEvent& e) override { hover = true; }
    void onLeave(const LeaveEvent& e) override { hover = false; }

    void onButton(const ButtonEvent& e) override
    {
        if (e.action != GLFW_PRESS || !module) return;
        if (e.button == GLFW_MOUSE_BUTTON_LEFT) {
            const rp::BankManager::View v = module->banks.view(index);
            if (!v.hasPath && !v.loaded && v.busy == Busy::Idle) openMenu();  // empty bank: offer to fill it
            else module->banks.selectBank(index);
            e.consume(this);
        } else if (e.button == GLFW_MOUSE_BUTTON_RIGHT) {
            openMenu();
            e.consume(this);
        }
    }

    void openMenu()
    {
        Replacer* m = module;
        const int i = index;
        const rp::BankManager::View v = m->banks.view(i);
        ui::Menu* menu = createMenu();
        menu->addChild(createMenuLabel(string::f("Bank %d%s", i + 1, v.name.empty() ? "" : (": " + v.name).c_str())));
        menu->addChild(createMenuItem("Analyze folder...", "", [=]() { openFolderDialogAndAnalyze(m, i); }));
        menu->addChild(createMenuItem("Analyze several folders...", "", [=]() { openFoldersDialogAndAnalyze(m, i); }));
        menu->addChild(createMenuItem("Analyze single file...", "", [=]() { openFileDialogAndAnalyze(m, i); }));
        menu->addChild(createMenuItem("Load database...", "", [=]() { openDatabaseDialog(m, i); }));
        menu->addChild(createMenuItem("Reload / check for missing files", "", [=]() { m->banks.recheck(i); }, !v.hasPath));
        menu->addChild(createMenuItem("Clear bank", "", [=]() { m->banks.clear(i); }, !v.hasPath && !v.loaded));
    }
};

// Closing the picker menu any other way than "Analyze" cancels the analysis.
struct PickGuard : widget::Widget {
    std::shared_ptr<PickSession> session;
    ~PickGuard() override
    {
        session->cancel();
    }
};

struct BudgetLabel : ui::MenuLabel {
    std::shared_ptr<PickSession> session;
    void step() override
    {
        const auto r = session->sel.remaining();
        const double s = std::max(0.0, r.seconds);
        text = string::f("Left: %dh %02dm, %ld files, %.2f GB", int(s / 3600), int(std::fmod(s, 3600) / 60),
                         std::max(0L, r.files), std::max(0.0, double(r.cacheBytes)) / 1073741824.0);
        MenuLabel::step();
    }
};

struct PickItem : ui::MenuItem {
    std::shared_ptr<PickSession> session;
    int dir = 0;
    std::string suffix;

    void step() override
    {
        const bool on = session->sel.isSelected(dir);
        rightText = (on ? std::string(CHECKMARK_STRING) + " " : std::string()) + suffix;
        disabled = !on && !session->sel.fits(dir, false);
        MenuItem::step();
    }
    // Not calling the base keeps the menu open so several folders can be toggled.
    void onAction(const ActionEvent& e) override
    {
        if (session->sel.isSelected(dir)) session->sel.deselect(dir, false);
        else if (session->sel.fits(dir, false)) session->sel.select(dir, false);
    }
};

}  // namespace

struct ReplacerWidget : app::ModuleWidget {
    Replacer* mod = nullptr;
    std::shared_ptr<PickSession> activePick;

    ReplacerWidget(Replacer* module)
    {
        mod = module;
        setModule(module);
        setPanel(createPanel(asset::plugin(pluginInstance, "res/Replacer.svg")));

        auto caption = [&](const std::string& text, float x, float y, float size = 8.f, NVGcolor c = kDim) {
            Caption* l = new Caption;
            l->text = text;
            l->size = size;
            l->color = c;
            l->box.size = mm2px(Vec(18.f, 4.f));
            l->box.pos = mm2px(Vec(x, y)).minus(l->box.size.div(2.f));
            addChild(l);
        };
        TitleWire* wire = new TitleWire;
        wire->box.size = mm2px(Vec(81.28f, 13.f));
        addChild(wire);
        caption("conCAT", 40.64f, 7.f, 15.f, kText);

        for (int i = 0; i < rp::kNumBanks; ++i) {
            BankButton* b = new BankButton;
            b->module = module;
            b->index = i;
            b->box.size = mm2px(Vec(7.f, 7.f));
            b->box.pos = mm2px(Vec(7.4f + i * 8.5f, 15.5f));
            addChild(b);
        }
        StatusDisplay* s = new StatusDisplay;
        s->module = module;
        s->box.pos = mm2px(Vec(6.f, 25.f));
        s->box.size = mm2px(Vec(69.f, 12.f));
        addChild(s);

        const float col[4] = {11.f, 29.f, 47.f, 65.f};
        const float row1 = 48.f, row2 = 68.f;
        const Replacer::ParamId top[4] = {Replacer::TONE, Replacer::LOUDNESS, Replacer::BRIGHTNESS, Replacer::ATTACK};
        const Replacer::ParamId mid[4] = {Replacer::SMOOTHNESS, Replacer::VARIETY, Replacer::FRESHNESS, Replacer::CROSSFADE};
        for (int k = 0; k < 4; ++k) {
            addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(col[k], row1)), module, top[k]));
            if (mid[k] == Replacer::CROSSFADE) addParam(createParamCentered<CrossfadeKnob>(mm2px(Vec(col[k], row2)), module, mid[k]));
            else addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(col[k], row2)), module, mid[k]));
            caption(rp::kControls[top[k]].label, col[k], row1 + 8.f);
            caption(k == 3 ? "Crossfade" : rp::kControls[mid[k]].label, col[k], row2 + 8.f);
        }
        addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(col[0], 87.f)), module, Replacer::PULSE));
        caption(rp::kControls[rp::Pulse].label, col[0], 87.f + 8.f);
        addChild(createLightCentered<SmallLight<WhiteLight>>(mm2px(Vec(col[0] + 5.5f, 87.f - 5.5f)), module, Replacer::PULSE_LIGHT));
        addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(col[1], 87.f)), module, Replacer::LENGTH));
        caption(rp::kControls[rp::Length].label, col[1], 87.f + 8.f);
        addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(col[2], 87.f)), module, Replacer::ADAPT));
        caption(rp::kControls[rp::Adapt].label, col[2], 87.f + 8.f);
        addInput(createInputCentered<PJ301MPort>(mm2px(Vec(col[3], 87.f)), module, Replacer::CROSSFADE_IN));
        caption("X-fade CV", col[3], 87.f + 6.5f);

        addInput(createInputCentered<PJ301MPort>(mm2px(Vec(col[0], 112.f)), module, Replacer::AUDIO_IN));
        caption("IN", col[0], 112.f + 6.5f);
        addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(col[3], 112.f)), module, Replacer::AUDIO_OUT));
        caption("OUT", col[3], 112.f + 6.5f);
    }

    void step() override
    {
        if (mod && !(activePick && pickWaiting())) {
            UiRequest r;
            if (mod->banks.popRequest(r)) {
                if (r.kind == UiRequest::Missing) askMissing(r);
                else openPicker(r);
            }
        }
        ModuleWidget::step();
    }

    bool pickWaiting()
    {
        std::lock_guard<std::mutex> l(activePick->m);
        return activePick->state == PickSession::Waiting;
    }

    void askMissing(const UiRequest& r)
    {
        const std::string msg = string::f(
            "Bank %d (%s): %zu sound file(s) can't be found where they were analyzed.\n\n"
            "Yes: choose the folder where they are now.\nNo: ignore them (they can be relinked later).",
            r.bank + 1, r.name.c_str(), r.count);
        if (!osdialog_message(OSDIALOG_WARNING, OSDIALOG_YES_NO, msg.c_str())) {
            mod->banks.resolveMissing(r, fs::path());
            return;
        }
        char* dir = osdialog_file(OSDIALOG_OPEN_DIR, nullptr, nullptr, nullptr);
        if (!dir) return;  // left unresolved; the bank plays without the missing files
        const fs::path folder = dir;
        std::free(dir);
        mod->banks.resolveMissing(r, folder);
    }

    void openPicker(const UiRequest& r)
    {
        activePick = r.pick;
        ui::Menu* menu = createMenu();
        menu->addChild(createMenuLabel("Too much audio for one bank. Choose folders:"));
        BudgetLabel* budget = new BudgetLabel;
        budget->session = r.pick;
        menu->addChild(budget);

        const rp::ScanResult& scan = r.pick->scan;
        std::vector<int> depth(scan.nodes.size(), 0);
        std::vector<int> rowsList;
        for (std::size_t d = 0; d < scan.nodes.size(); ++d) {
            if (scan.nodes[d].parent >= 0) depth[d] = depth[scan.nodes[d].parent] + 1;
            if (scan.nodes[d].ownFiles > 0) rowsList.push_back(static_cast<int>(d));
        }
        // A menu taller than the window can't be used, so long lists go into submenus of kPageRows folders.
        auto makeItem = [&](int d) {
            const rp::DirNode& n = scan.nodes[d];
            PickItem* item = new PickItem;
            item->session = r.pick;
            item->dir = d;
            item->text = std::string(depth[d] * 2, ' ') + n.path.filename().string();
            item->suffix = string::f("%u files, %.0f min", n.ownFiles, n.ownSeconds / 60.0);
            return item;
        };
        if (rowsList.size() <= kPageRows) {
            for (int d : rowsList) menu->addChild(makeItem(d));
        } else {
            for (std::size_t first = 0; first < rowsList.size(); first += kPageRows) {
                const std::size_t last = std::min(rowsList.size(), first + kPageRows);
                std::vector<int> page(rowsList.begin() + first, rowsList.begin() + last);
                const std::string title = scan.nodes[page.front()].path.filename().string();
                std::shared_ptr<PickSession> pk = r.pick;
                menu->addChild(createSubmenuItem(string::f("%zu-%zu  %s ...", first + 1, last, title.c_str()), "",
                    [=](ui::Menu* sub) {
                        for (int d : page) {
                            PickItem* item = new PickItem;
                            item->session = pk;
                            item->dir = d;
                            item->text = std::string(depth[d] * 2, ' ') + pk->scan.nodes[d].path.filename().string();
                            item->suffix = string::f("%u files, %.0f min", pk->scan.nodes[d].ownFiles, pk->scan.nodes[d].ownSeconds / 60.0);
                            sub->addChild(item);
                        }
                    }));
            }
        }

        std::shared_ptr<PickSession> sess = r.pick;
        menu->addChild(createMenuItem("Auto-fit (smallest folders first)", "", [sess]() { sess->sel.autoFit(); }));
        menu->addChild(createMenuItem("Analyze selection", "", [sess]() {
            sess->submit();
        }, false, true));
        menu->addChild(createMenuItem("Cancel", "", []() {}, false, true));
        PickGuard* guard = new PickGuard;
        guard->session = r.pick;
        menu->addChild(guard);
    }
};

Model* modelReplacer = createModel<Replacer, ReplacerWidget>("Replacer");
