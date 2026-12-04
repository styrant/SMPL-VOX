#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <deque>
#include "PluginProcessor.h"

namespace ui
{
struct Theme
{
    juce::Colour bg, panel, edge, ink, dim, ok, warn, well, ctl, seg, sub, knobA, knobB, mark, ledOff, acc, onAcc;
    static Theme make (bool light, float hue);
};

class Knob;
class SegButtons;
class TrimMeter;
class GainMeter;
class Graph;
class IconButton;
class PresetBar;
class ViewPopup;
class AdvancedPanel;
class ToggleBtn;
class LowCutSlider;
class GateFader;
class Slot;
class MeterBar;
class BiSlider;
class Readout;
class Spectrum;
class ModeSwitch;
class DeltaBtn;
class PowerToggle;
class PageTabs;
class FxSend;
class Chip;
class AddSlot;
class PlusBtn;
class Picker;
struct Body;

// Fixed-size logical canvas that the editor scales to fit (dynamic resizing).
struct Content final : juce::Component
{
    std::function<void (juce::Graphics&)> onPaint;
    std::function<void()> onResize;
    std::function<void (const juce::MouseEvent&)> onMouseDown;
    void paint (juce::Graphics& g) override { if (onPaint) onPaint (g); }
    void resized() override { if (onResize) onResize(); }
    void mouseDown (const juce::MouseEvent& e) override { if (onMouseDown) onMouseDown (e); }
};
} // namespace ui

class SmplLvlEditor final : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit SmplLvlEditor (SmplLvlProcessor&);
    ~SmplLvlEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    const ui::Theme& theme() const { return th; }
    void setView (bool light, float hue);
    bool isLight() const { return light; }
    float getHue() const { return hue; }

    SmplLvlProcessor& proc;
    void openAddMenu();

private:
    void timerCallback() override;
    void layoutSize();
    void paintContent (juce::Graphics&);
    void layoutContent();
    int baseHeight() const;

    ui::Content content;
    float scale = 1.0f;
    bool ready = false;
    ui::Theme th;
    bool light = false;
    float hue = 350.0f;
    std::unique_ptr<juce::PropertiesFile> prefs;

    std::unique_ptr<ui::IconButton> viewBtn, bypassBtn, cogBtn, matchBtn;
    std::unique_ptr<ui::TrimMeter> inMeter, outMeter;
    std::unique_ptr<ui::Spectrum> spectrum;
    void refreshGrey();
    std::unique_ptr<ui::IconButton> deltaBtn;
    std::unique_ptr<ui::PresetBar> presetBar;
    std::unique_ptr<juce::ParameterAttachment> deltaAtt;
    int deltaVal = 0;
    // one slot per module id (only the ones in the chain are shown)
    struct ModUi
    {
        std::unique_ptr<ui::Slot> slot;
        std::unique_ptr<juce::Component> body;
        std::vector<std::unique_ptr<juce::Component>> own;
        ui::DeltaBtn* delta = nullptr; ui::PowerToggle* power = nullptr; ui::MeterBar* meter = nullptr;
        ui::Knob* deAmt = nullptr; ui::Knob* deThr = nullptr; juce::Component* live = nullptr;
    };
    std::array<ModUi, smpl::kNumModules> mods;
    std::unique_ptr<ui::AddSlot> addSlot;
    std::unique_ptr<ui::PlusBtn> insBtn;
    std::unique_ptr<ui::Picker> picker;
    int insertPos = -1;
    bool dragOut = false;
    std::vector<int> sepX;
    struct Geo { float w, x0; bool full; };
    Geo geo() const;
    void syncOrder();
    void openPicker (juce::Component& anchor, int pos);
    smpl::Order order = smpl::kDefaultOrder;
    int dragId = -1;
    int focusModule() const;   // module under the mouse (or being adjusted) -> spectrum zoom
    double tonalDb (double f) const;
    void layoutSlots (bool animate);
    void dragSlot (int id, float x);
    std::unique_ptr<ui::AdvancedPanel> advanced;
    std::unique_ptr<ui::ViewPopup> viewPopup;
    std::unique_ptr<juce::ParameterAttachment> bypassAtt, matchAtt;
    bool matched = false;
    bool bypassed = false;

    // FX page (MIX | FX tabs); the MIX page gets a send strip with each FX amount
    std::unique_ptr<ui::PageTabs> pageTabs;
    static constexpr int kNumFx = 4;   // STEREO, DIMENSION, DELAY, REVERB
    std::array<std::unique_ptr<ui::Slot>, kNumFx> fxSlots;
    std::array<std::unique_ptr<ui::FxSend>, kNumFx> fxSends;
    std::unique_ptr<ui::GateFader> stereoF;
    std::unique_ptr<ui::PowerToggle> stereoPower;
    std::vector<std::unique_ptr<ui::Readout>> fxLabels;
    std::vector<std::unique_ptr<Component>> fxOwned;   // DIMENSION / DELAY / REVERB controls, Haas time
    std::array<ui::PowerToggle*, kNumFx> fxPow {};
    std::vector<std::unique_ptr<juce::ParameterAttachment>> fxAtts;
    int page = 0;
    void setPage (int p);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SmplLvlEditor)
};
