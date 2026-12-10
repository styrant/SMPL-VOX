#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <deque>
#include "PluginProcessor.h"

namespace ui
{
struct Theme
{
    juce::Colour bg, panel, edge, ink, dim, ok, warn, well, ctl, seg, sub, knobA, knobB, mark, ledOff, acc, onAcc;
    float lw = 1.0f; bool hc = false;   // outline scale; contrast modes
    static Theme make (bool light, float hue, int hcMode = 0, bool dark2 = false);   // hcMode 1 CONTRAST, 2 SOFT; dark2: darker body greys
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
class Face;
class Card;
class Tile;
class FocusBox;
class ViewToggle;
class StyleList;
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
    int themeMode() const { return contrast > 0 ? 2 + contrast : light ? 2 : dark2 ? 1 : 0; }   // 0 DARK 1 DARK 2 2 LIGHT 3 CONTRAST 4 SOFT
    void setThemeMode (int m) { contrast = m >= 3 ? m - 2 : 0; dark2 = m == 1; setView (m == 2, hue); }
    float getHue() const { return hue; }
    float getUiScale() const { return scale; }
    void setUiScale (float s) { scale = s; layoutSize(); }
    bool getLabels() const { return labels; }
    void setLabels (bool b);

    SmplLvlProcessor& proc;
    void openAddMenu();
    std::unique_ptr<juce::Component> valueEntry;   // typed value box (right-click > Type value)

    // 0 focus view, 1 grid view; the selected module (focus view); every card flipped or not (editor_snapshot uses these)
    void setViewMode (int v);
    void selectModule (int uid);
    void flipAll (bool f);

private:
    void timerCallback() override;
    void layoutSize();
    void paintContent (juce::Graphics&);
    void layoutContent();
    int baseHeight() const;

    ui::Content content;
    float scale = 1.0f;
    bool labels = false;   // chain tiles: name only (off) or name + value + activity (on); prefs "labels"
    int chainRows = 1;
    bool ready = false;
    ui::Theme th;
    bool light = false, dark2 = false; int contrast = 0;
    float hue = 350.0f;
    std::unique_ptr<juce::PropertiesFile> prefs;

    std::unique_ptr<ui::IconButton> viewBtn, bypassBtn, matchBtn, deltaBtn, linkBtn;
    std::unique_ptr<ui::ViewToggle> viewToggle;
    std::unique_ptr<ui::TrimMeter> inMeter, outMeter;
    std::unique_ptr<ui::Spectrum> spectrum;
    std::unique_ptr<ui::PresetBar> presetBar;
    std::unique_ptr<ui::ViewPopup> viewPopup;
    std::unique_ptr<juce::ParameterAttachment> bypassAtt, matchAtt, linkAtt;
    bool matched = false, bypassed = false, linked = false;
    int deltaVal = 0;
    void syncDelta();
    void refreshGrey();

    // chain modules 0..14 (smpl ids) and the FX 15..18: a card (grid view) and a tile (focus view) each
    static constexpr int kNumUid = smpl::kNumModules;   // effects are chain modules since 1.1.29
    struct Item
    {
        std::unique_ptr<ui::Card> card;
        std::unique_ptr<ui::Tile> tile;
        std::vector<std::unique_ptr<juce::Component>> own;
        ui::DeltaBtn* delta = nullptr;
    };
    std::array<Item, kNumUid> items;
    std::unique_ptr<juce::Viewport> gridVp;
    juce::Component gridBox, tileBox;
    std::unique_ptr<ui::AddSlot> addCard, addTile;
    std::unique_ptr<ui::FocusBox> focusBox;
    ui::DeltaBtn* focusDelta = nullptr;
    std::unique_ptr<ui::Picker> picker;
    int view = 0, sel = -1, dragId = -1, resTab = 0;
    juce::uint32 flipMask = 0;
    smpl::Order order = smpl::kDefaultOrder;
    std::vector<int> cells() const;                    // grid / tile order: chain, -1 for the "+", then FX
    void buildFace (int uid, int kind, ui::Face& f);   // kind 0 card front, 1 card back, 2 focus panel
    bool hasBack (int uid) const;
    void buildFocus();
    void syncOrder();
    void layoutItems (bool animate);
    void dragItem (int uid, juce::Point<float> p);
    void openPicker (juce::Component& anchor);
    void setResTab (int t);
    void saveUi();
    juce::String titleOf (int uid) const;
    juce::String summaryOf (int uid) const;
    float activityOf (int uid) const;
    juce::RangedAudioParameter* onParamOf (int uid) const;
    juce::Rectangle<int> gridCell (int i) const;
    juce::Rectangle<int> tileCell (int i, int n) const;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SmplLvlEditor)
};
