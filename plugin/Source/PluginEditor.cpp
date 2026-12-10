#include "PluginEditor.h"
#include <juce_dsp/juce_dsp.h>

using namespace juce;

namespace ui
{

// ---------------------------------------------------------------- theme
Theme Theme::make (bool light, float hue, int contrast, bool dark2)
{
    Theme t;
    const float h = hue / 360.0f;
    if (! light)
    {
        t.bg = Colour (0xff121316); t.panel = Colour (0xff1b1d22); t.edge = Colour (0xff2a2d34); t.ink = Colour (0xffe8e9ec);
        t.dim = Colour (0xff8a8f99); t.ok = Colour (0xff4dd6a0); t.warn = Colour (0xffffc04d); t.well = Colour (0xff0d0e11);
        t.ctl = Colour (0xff262931); t.seg = Colour (0xff1f2127); t.sub = Colour (0xff15171b);
        t.knobA = Colour (0xff30333b); t.knobB = Colour (0xff1a1c21); t.mark = Colours::white.withAlpha (0.6f); t.ledOff = Colour (0xff333333);
        t.acc = Colour::fromHSL (h, 1.0f, 0.65f, 1.0f);
    }
    else
    {
        t.bg = Colour (0xffe6e8ec); t.panel = Colour (0xfff7f8fa); t.edge = Colour (0xffd3d6dd); t.ink = Colour (0xff1b1d22);
        t.dim = Colour (0xff6b7080); t.ok = Colour (0xff23a877); t.warn = Colour (0xffd9961a); t.well = Colours::white;
        t.ctl = Colour (0xffeceef2); t.seg = Colour (0xffeceef2); t.sub = Colour (0xfff0f1f4);
        t.knobA = Colours::white; t.knobB = Colour (0xffdde0e6); t.mark = Colour (0xff1b1d22).withAlpha (0.55f); t.ledOff = Colour (0xffc9ccd3);
        t.acc = Colour::fromHSL (h, 0.85f, 0.52f, 1.0f);
    }
    t.onAcc = Colours::white;
    if (dark2 && ! light && contrast == 0)
    {   // DARK 2: darker body, same control greys
        t.bg = Colour (0xff08090b); t.panel = Colour (0xff0e0f12); t.well = Colour (0xff050507); t.sub = Colour (0xff0e0f12);
    }
    if (contrast > 0 && ! light)
    {   // CONTRAST: pure black / white, 1.5 px outlines (control edges >= 3:1). SOFT: #121212 / #E6E6E6, less glare
        const bool soft = contrast == 2;
        const Colour b = soft ? Colour (0xff121212) : Colours::black;
        t.bg = b; t.panel = b; t.well = b; t.ctl = b; t.seg = b; t.sub = b; t.knobA = b; t.knobB = b;
        t.ink = soft ? Colour (0xffe6e6e6) : Colours::white;
        t.dim = soft ? Colour (0xffb8b8b8) : Colour (0xffc8c8c8);
        t.edge = soft ? Colour (0xff7a7a7a) : Colour (0xff8a8a8a);
        t.mark = t.ink; t.ledOff = t.edge;
        t.acc = soft ? Colour::fromHSL (h, 0.6f, 0.70f, 1.0f) : Colour::fromHSL (h, 1.0f, 0.72f, 1.0f);
        auto lin = [] (float c) { return c <= 0.04045f ? c / 12.92f : std::pow ((c + 0.055f) / 1.055f, 2.4f); };
        const float L = 0.2126f * lin (t.acc.getFloatRed()) + 0.7152f * lin (t.acc.getFloatGreen()) + 0.0722f * lin (t.acc.getFloatBlue());
        t.onAcc = L > 0.179f ? Colours::black : Colours::white;   // whichever reads better on the accent
        t.lw = 1.5f; t.hc = true;
    }
    return t;
}

static Font uiFont (float size, bool bold = false) { return Font (FontOptions (size, bold ? Font::bold : Font::plain)); }

static float levelPos (float db) { return jlimit (0.0f, 1.0f, (db + 60.0f) / 60.0f); }

// Base for components that draw with the editor's theme
struct Themed
{
    explicit Themed (SmplLvlEditor& e) : ed (e) {}
    const Theme& th() const { return ed.theme(); }
    SmplLvlEditor& ed;
};

// ---------------------------------------------------------------- shared control helpers: fine modifier, typed value, right-click menu
static bool fineMods (const ModifierKeys& m) { return m.isShiftDown() || m.isCtrlDown(); }

static void applyTyped (RangedAudioParameter& p, String t)
{
    t = t.trim();
    if (t.isEmpty()) return;
    float norm = -1.0f;
    if (auto* c = dynamic_cast<AudioParameterChoice*> (&p))
    {
        int idx = -1;
        for (int i = 0; i < c->choices.size() && idx < 0; ++i) if (c->choices[i].equalsIgnoreCase (t)) idx = i;
        for (int i = 0; i < c->choices.size() && idx < 0; ++i) if (c->choices[i].startsWithIgnoreCase (t)) idx = i;
        if (idx < 0 && t.containsOnly ("0123456789")) idx = t.getIntValue() - 1;
        if (idx < 0 || idx >= c->choices.size()) return;
        norm = c->convertTo0to1 ((float) idx);
    }
    else if (dynamic_cast<AudioParameterBool*> (&p) != nullptr)
    {
        const auto l = t.toLowerCase();
        if (l == "on" || l == "1" || l == "true") norm = 1.0f;
        else if (l == "off" || l == "0" || l == "false") norm = 0.0f;
        else return;
    }
    else if (! t.containsAnyOf ("0123456789")) norm = p.getValueForText (t);
    else
    {
        double v = t.getDoubleValue();
        if (t.containsIgnoreCase ("k") && (p.getCurrentValueAsText().containsIgnoreCase ("hz") || p.getLabel().containsIgnoreCase ("hz"))) v *= 1000.0;
        norm = p.getValueForText (String (v));
    }
    norm = jlimit (0.0f, 1.0f, norm);
    p.beginChangeGesture(); p.setValueNotifyingHost (norm); p.endChangeGesture();
}

static void typeValue (SmplLvlEditor& ed, Component& c, RangedAudioParameter& p)
{
    auto* te = new TextEditor();
    ed.valueEntry.reset (te);
    const auto& t = ed.theme();
    te->setColour (TextEditor::backgroundColourId, t.well);
    te->setColour (TextEditor::textColourId, t.ink);
    te->setColour (TextEditor::outlineColourId, t.acc);
    te->setColour (TextEditor::focusedOutlineColourId, t.acc);
    te->setColour (TextEditor::highlightColourId, t.acc.withAlpha (0.4f));
    te->setColour (CaretComponent::caretColourId, t.ink);
    te->setJustification (Justification::centred);
    te->setFont (uiFont (12.0f, true));
    te->setText (p.getCurrentValueAsText(), false);
    te->selectAll();
    const auto a = ed.getLocalArea (&c, c.getLocalBounds());
    te->setBounds (a.withSizeKeepingCentre (jmax (72, a.getWidth()), 24).constrainedWithin (ed.getLocalBounds()));
    ed.addAndMakeVisible (te);
    auto close = [sp = Component::SafePointer<SmplLvlEditor> (&ed), te]
    { MessageManager::callAsync ([sp, te] { if (sp != nullptr && sp->valueEntry.get() == te) sp->valueEntry.reset(); }); };
    te->onReturnKey = [te, &p, close] { applyTyped (p, te->getText()); close(); };
    te->onEscapeKey = close;
    te->onFocusLost = close;
    te->grabKeyboardFocus();
}

// right-click on a control: "Type value" plus the host's own items (automation etc.). False if not a popup click.
static bool paramMenu (SmplLvlEditor& ed, Component& c, const MouseEvent& e, RangedAudioParameter* p)
{
    if (! e.mods.isPopupMenu()) return false;
    if (p == nullptr) return true;
    auto typeIt = [sp = Component::SafePointer<SmplLvlEditor> (&ed), cp = Component::SafePointer<Component> (&c), p]
                  { if (sp != nullptr && cp != nullptr) typeValue (*sp, *cp, *p); };
    // in a VST3 host: the host's own menu (automation etc.) with "Type value" added to it
    static std::unique_ptr<HostProvidedContextMenu> hostMenu;   // kept until the next menu: its item targets must outlive the popup
    if (auto* hc = ed.getHostContext())
        if (auto hm = hc->getContextMenuForParameter (p))
        {
            hostMenu = std::move (hm);
            hostMenu->addPluginItem ("Type value", typeIt);
            hostMenu->showNativeMenu (ed.getLocalPoint (&c, e.position).roundToInt());
            return true;
        }
    PopupMenu m;   // no host menu (other formats / hosts without one)
    m.addItem ("Type value", typeIt);
    m.showMenuAsync (PopupMenu::Options().withTargetScreenArea (Rectangle<int> (e.getScreenX(), e.getScreenY(), 1, 1)));
    return true;
}

// ---------------------------------------------------------------- knob with optional sticky detents
class Knob final : public Component, Themed
{
public:
    using Fmt = std::function<String (float norm)>;

    Knob (SmplLvlEditor& e, RangedAudioParameter& p, String lbl, bool isBig, Fmt f, std::vector<float> det = {})
        : Themed (e), param (p), label (std::move (lbl)), big (isBig), fmt (std::move (f)), detents (std::move (det)),
          att (p, [this] (float v) { norm = param.convertTo0to1 (v); repaint(); }, nullptr)
    {
        att.sendInitialUpdate();
        setRepaintsOnMouseActivity (false);
    }

    std::function<bool()> ledOn;   // shows an LED next to the label when set
    float hold = 0.05f;            // extra drag travel per detent

    int size = 0;              // explicit diameter (0 = default)
    bool showLabel = true;     // false: the chain slot draws the title
    bool bipolar = false;      // arc grows from the centre (e.g. a +/- dB trim)
    bool valueInside = false;  // mini knob: value inside, caption always under it
    float labelSize = 11.0f;   // caption font (smaller on cards)
    int knobSize() const { return size > 0 ? size : (big ? 128 : 74); }

    void paint (Graphics& g) override
    {
        const float s = (float) knobSize();
        const auto r = Rectangle<float> ((getWidth() - s) / 2.0f, showLabel ? 9.0f : valueInside ? 4.0f : (getHeight() - s) / 2.0f, s, s);
        const auto c = r.getCentre();
        const float stroke = big ? 6.0f : (s < 40 ? 2.5f : s < 60 ? 3.5f : 4.0f), rad = s / 2 + (s < 40 ? 2.5f : s < 60 ? 3 : 4);

        // body
        g.setGradientFill (ColourGradient (th().knobA, c.x, r.getY() + s * 0.35f, th().knobB, c.x, r.getBottom() + s * 0.2f, true));
        g.fillEllipse (r);
        g.setColour (th().edge);
        g.drawEllipse (r, 1.0f * th().lw);

        // arcs
        const float a0 = -MathConstants<float>::pi * 0.75f, a1 = MathConstants<float>::pi * 0.75f;
        Path bgArc; bgArc.addCentredArc (c.x, c.y, rad, rad, 0, a0, a1, true);
        g.setColour (th().edge);
        g.strokePath (bgArc, PathStrokeType (stroke, PathStrokeType::curved, PathStrokeType::rounded));
        const float from = bipolar ? 0.5f : 0.0f;
        if (std::abs (norm - from) > 0.002f)
        {
            const float b0 = a0 + (a1 - a0) * std::min (from, norm), b1 = a0 + (a1 - a0) * std::max (from, norm);
            Path fg; fg.addCentredArc (c.x, c.y, rad, rad, 0, b0, b1, true);
            g.setColour (th().acc);
            g.strokePath (fg, PathStrokeType (stroke, PathStrokeType::curved, PathStrokeType::rounded));
        }
        // detent ticks
        g.setColour (th().dim);
        for (auto d : detents)
        {
            const float a = a0 + (a1 - a0) * d;
            const Point<float> dir (std::sin (a), -std::cos (a));
            g.drawLine (Line<float> (c + dir * (rad + 5), c + dir * (rad + 9)), 1.5f);
        }

        if (s < 40 && valueInside)
        {
            g.setColour (th().ink); g.setFont (uiFont (s < 26 ? 7.0f : 8.5f, true));
            g.drawText (fmt (norm), r.expanded (4, 0), Justification::centred, false);
            g.setColour (th().dim); g.setFont (uiFont (6.5f));
            g.drawText (label.toUpperCase(), Rectangle<float> (0, r.getBottom() + 3, (float) getWidth(), 8), Justification::centred, false);
            return;
        }
        if (s < 40)   // mini knob: no number inside; the caption shows the value while hovered or dragged
        {
            const bool show = dragging || isMouseOverOrDragging();
            g.setFont (uiFont (10.0f, show)); g.setColour (show ? th().ink : th().dim);
            g.drawText (show ? fmt (norm) : label.toUpperCase(), Rectangle<float> (0, r.getBottom() + 6, (float) getWidth(), 14), Justification::centred);
            return;
        }
        // value
        g.setColour (th().ink);
        {
            float fs = big ? 26.0f : (s < 40 ? 11.0f : s < 60 ? 12.0f : 13.0f);
            const auto txt = fmt (norm);
            g.setFont (uiFont (fs, true));
            while (fs > 8.5f && GlyphArrangement::getStringWidth (g.getCurrentFont(), txt) > s * 0.92f) { fs -= 0.5f; g.setFont (uiFont (fs, true)); }
            g.drawText (txt, r.expanded (2, 0), Justification::centred, false);
        }
        if (! showLabel) return;

        // label (+ optional LED)
        auto lr = Rectangle<float> (0, r.getBottom() + 10, (float) getWidth(), 14);
        g.setFont (uiFont (labelSize));
        const auto text = label.toUpperCase();
        const float tw = GlyphArrangement::getStringWidth (g.getCurrentFont(), text) + 2.0f * text.length();
        float tx = lr.getCentreX() - tw / 2;
        if (ledOn)
        {
            const bool on = ledOn();
            tx += 7;
            auto led = Rectangle<float> (tx - 14, lr.getCentreY() - 4, 8, 8);
            if (on) { g.setColour (th().warn.withAlpha (0.4f)); g.fillEllipse (led.expanded (2)); }
            g.setColour (on ? th().warn : th().ledOff);
            g.fillEllipse (led);
        }
        g.setColour (th().dim);
        drawSpaced (g, text, tx, lr.getY(), lr.getHeight());
    }

    static void drawSpaced (Graphics& g, const String& t, float x, float y, float h)
    {
        for (auto ch : t)
        {
            const String s = String::charToString (ch);
            const float w = GlyphArrangement::getStringWidth (g.getCurrentFont(), s);
            if (ch == ' ') { x += w * 0.5f; continue; }   // letter spacing already opens the word gap
            g.drawText (s, Rectangle<float> (x, y, w + 1, h), Justification::centredLeft, false);
            x += w + 2.0f;
        }
    }

    void mouseDown (const MouseEvent& e) override
    {
        if (paramMenu (ed, *this, e, &param)) return;
        att.beginGesture();
        dragging = true;
        y0 = e.position.y;
        raw0 = toRaw (norm);
    }

    void mouseDrag (const MouseEvent& e) override
    {
        if (! dragging) return;
        const float sens = fineMods (e.mods) ? 600.0f : 200.0f;
        setNorm (toVal (raw0 + (y0 - e.position.y) / sens), false);
    }

    void mouseUp (const MouseEvent&) override
    {
        if (dragging) att.endGesture();
        dragging = false;
    }

    void mouseDoubleClick (const MouseEvent&) override
    {
        att.setValueAsCompleteGesture (param.convertFrom0to1 (param.getDefaultValue()));
    }

    void mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w) override
    {
        const float dy = w.deltaY != 0 ? w.deltaY : w.deltaX; if (dy == 0) return;
        setNorm (norm + (dy > 0 ? 1.0f : -1.0f) * (fineMods (e.mods) ? 0.002f : 0.01f) * (w.isReversed ? -1.0f : 1.0f), true);
    }

private:
    void setNorm (float v, bool complete)
    {
        v = jlimit (0.0f, 1.0f, v);
        const float d = param.convertFrom0to1 (v);
        if (complete) att.setValueAsCompleteGesture (d);
        else att.setValueAsPartOfGesture (d);
    }

    // sticky detents: each detent occupies 'hold' of extra drag travel where the value stays put
    float toVal (float r) const
    {
        float off = 0;
        for (auto d : detents)
        {
            const float s0 = d + off;
            if (r < s0) return r - off;
            if (r <= s0 + hold) return d;
            off += hold;
        }
        return r - off;
    }

    float toRaw (float v) const
    {
        int n = 0;
        for (auto d : detents)
        {
            if (std::abs (v - d) < 1e-4f) return v + n * hold + hold / 2;
            if (d < v) ++n;
        }
        return v + n * hold;
    }

    RangedAudioParameter& param;
    String label;
    bool big;
    Fmt fmt;
    std::vector<float> detents;
    ParameterAttachment att;
    float norm = 0, y0 = 0, raw0 = 0;
    bool dragging = false;
};

// ---------------------------------------------------------------- segmented selector (choice or bool param)
class SegButtons final : public Component, Themed
{
public:
    RangedAudioParameter* prm0;
    SegButtons (SmplLvlEditor& e, RangedAudioParameter& p, StringArray opts)
        : Themed (e), prm0 (&p), options (std::move (opts)),
          att (p, [this] (float v) { index = roundToInt (v); repaint(); }, nullptr)
    {
        att.sendInitialUpdate();
    }

    int preferredWidth() const { return options.size() * 44; }
    std::vector<Colour> onBg, onFg;   // optional per-option colours when selected

    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        Path clip; clip.addRoundedRectangle (r, 6.0f);
        g.saveState();
        g.reduceClipRegion (clip);
        const float w = r.getWidth() / (float) options.size();
        for (int i = 0; i < options.size(); ++i)
        {
            auto b = Rectangle<float> (r.getX() + w * i, r.getY(), w, r.getHeight());
            const bool sel = i == index, custom = (size_t) i < onBg.size();
            g.setColour (sel ? (custom ? onBg[(size_t) i] : th().acc) : th().seg);
            g.fillRect (b);
            g.setColour (sel ? (custom ? onFg[(size_t) i] : th().onAcc) : th().dim);
            g.setFont (uiFont (10.0f, true));
            g.drawText (options[i], b, Justification::centred);
        }
        g.restoreState();
        g.setColour (th().edge);
        g.drawRoundedRectangle (r, 6.0f, 1.0f * th().lw);
    }

    void mouseDown (const MouseEvent& e) override
    {
        if (paramMenu (ed, *this, e, prm0)) return;
        const int i = jlimit (0, options.size() - 1, (int) (e.position.x / getWidth() * options.size()));
        att.setValueAsCompleteGesture ((float) i);
    }

private:
    StringArray options;
    ParameterAttachment att;
    int index = 0;
};

// ---------------------------------------------------------------- IN / OUT meter: drag to trim, double-click resets
class TrimMeter final : public Component, Themed
{
public:
    TrimMeter (SmplLvlEditor& e, RangedAudioParameter& p, String lbl, bool rightSide)
        : Themed (e), param (p), label (std::move (lbl)), right (rightSide),
          att (p, [this] (float v) { gainDb = v; repaint(); }, nullptr)
    {
        att.sendInitialUpdate();
        setMouseCursor (MouseCursor::UpDownResizeCursor);
    }

    float levelDb = -120, targetDb = -18, peakDb = -120;
    bool clipNow = false;   // a sample reached full scale since the last frame
    static constexpr float kTop = 10, kWellH = 128, kBarH = 124;
    static float yOf (float db) { return jlimit (0.0f, 1.0f, -db / 54.0f) * kBarH; }

    void paint (Graphics& g) override
    {
        const float wx = right ? 18.0f : 14.0f;
        const Rectangle<float> well (wx, kTop, 12, kWellH);
        g.setColour (th().well); g.fillRoundedRectangle (well, 6);
        g.setColour (th().edge); g.drawRoundedRectangle (well.reduced (0.5f), 6, 1 * th().lw);
        const auto bar = well.reduced (2);

        // fill: one fixed gradient revealed from the bottom (green, yellow, amber, red)
        const float h = kBarH - yOf (levelDb);
        if (h > 0.5f)
        {
            Path clip; clip.addRoundedRectangle (bar.withTop (bar.getBottom() - h), 4);
            ColourGradient gr (th().ok, 0, bar.getBottom(), Colour (0xffe5534b), 0, bar.getY(), false);
            gr.addColour (0.55, th().ok); gr.addColour (0.80, Colour (0xffd6c94a)); gr.addColour (0.90, Colour (0xfff0b030));
            g.setGradientFill (gr); g.fillPath (clip);
        }
        // sample-peak hold: 1 s, then falls 15 dB/s
        const double now = Time::getMillisecondCounterHiRes();
        if (peakDb >= peak) { peak = peakDb; peakT = now; }
        else if (now - peakT > 1000) peak = jmax (peakDb, peak - (float) (15.0 * (now - lastT) / 1000.0));
        lastT = now;
        if (peak > -54) { g.setColour (th().ink); g.fillRoundedRectangle (bar.getX(), bar.getBottom() - (kBarH - yOf (peak)) - 1, bar.getWidth(), 2, 1); }
        // clip light: 3 s after a full-scale sample (click it to clear)
        if (clipNow) { clipUntil = now + 3000; clipNow = false; }
        const bool lit = now < clipUntil;
        const Rectangle<float> cl (wx + 3, kTop - 9, 6, 5);
        if (lit) { g.setColour (Colour (0xffe5534b).withAlpha (0.4f)); g.fillRoundedRectangle (cl.expanded (2), 3); }
        g.setColour (lit ? Colour (0xffe5534b) : th().ledOff); g.fillRoundedRectangle (cl, 2);

        // dB scale on the inner side
        g.setFont (uiFont (7.5f));
        for (int d : { 0, -6, -12, -18, -24, -36, -48 })
        {
            const float y = kTop + 2 + yOf ((float) d);
            g.setColour (th().edge.brighter (0.2f));
            g.fillRect (right ? wx - 2 : wx + 11, y - 0.5f, 3.0f, 1.0f);
            g.setColour (th().dim.withAlpha (0.8f));
            if (right) g.drawText (String (d), Rectangle<float> (wx - 16, y - 4, 13, 8), Justification::centredRight, false);
            else       g.drawText (String (d), Rectangle<float> (wx + 15, y - 4, 13, 8), Justification::centredLeft, false);
        }
        // target marker
        {
            const float y = kTop + 2 + yOf (targetDb);
            Path t;
            if (right) t.addTriangle (wx, y - 3, wx, y + 3, wx - 3, y);
            else       t.addTriangle (wx + 12, y - 3, wx + 12, y + 3, wx + 15, y);
            g.setColour (th().acc); g.fillPath (t);
        }
        // label + trim
        const float cx = wx + 6;
        g.setColour (th().dim); g.setFont (uiFont (9.0f));
        Knob::drawSpaced (g, label, cx - (label.length() * 7.0f) / 2, kTop + 132, 12);
        g.setColour (hover ? th().acc : th().ink); g.setFont (uiFont (11.0f, true));
        g.drawText ((gainDb > 0 ? "+" : "") + String (gainDb, 1), Rectangle<float> (cx - 22, kTop + 145, 44, 14), Justification::centred, false);
    }

    void mouseEnter (const MouseEvent&) override { hover = true; repaint(); }
    void mouseExit (const MouseEvent&) override { hover = false; repaint(); }
    void mouseDown (const MouseEvent& e) override
    {
        if (paramMenu (ed, *this, e, &param)) return;
        if (e.position.y < kTop) { clipUntil = 0; peak = -90; repaint(); return; }   // clip light: reset
        att.beginGesture(); y0 = e.position.y; v0 = gainDb; dragging = true;
    }
    void mouseDrag (const MouseEvent& e) override
    {
        if (! dragging) return;
        float v = v0 + (y0 - e.position.y) * (fineMods (e.mods) ? 0.05f : 0.2f);
        if (std::abs (v) < 0.3f) v = 0;   // small snap at 0 dB
        att.setValueAsPartOfGesture (jlimit (-24.0f, 24.0f, std::round (v * 10) / 10));
    }
    void mouseUp (const MouseEvent&) override { if (dragging) att.endGesture(); dragging = false; }
    void mouseDoubleClick (const MouseEvent&) override { att.setValueAsCompleteGesture (0.0f); }
    void mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w) override
    {
        const float dy = w.deltaY != 0 ? w.deltaY : w.deltaX; if (dy == 0) return;
        att.setValueAsCompleteGesture (jlimit (-24.0f, 24.0f, gainDb + (dy > 0 ? 1.0f : -1.0f) * (fineMods (e.mods) ? 0.1f : 0.5f)));
    }

private:
    RangedAudioParameter& param;
    String label;
    bool right, dragging = false;
    ParameterAttachment att;
    float gainDb = 0, y0 = 0, v0 = 0, peak = -90;
    double peakT = 0, lastT = 0, clipUntil = 0;
    bool hover = false;
};

// ---------------------------------------------------------------- gain meter (centre zero, +/-24 dB)
class GainMeter final : public Component, Themed
{
public:
    explicit GainMeter (SmplLvlEditor& e) : Themed (e) {}
    float gainDb = 0;

    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (th().well);
        g.fillRoundedRectangle (r, 8.0f);
        const float mid = r.getCentreY(), hh = jmin (r.getHeight() / 2, std::abs (gainDb) / 24.0f * r.getHeight() / 2);
        g.setColour (th().acc);
        g.fillRect (r.getX() + 1, gainDb >= 0 ? mid - hh : mid, r.getWidth() - 2, hh);
        g.setColour (th().mark);
        g.fillRect (r.getX(), mid, r.getWidth(), 1.0f);
        g.setColour (th().dim);
        g.setFont (uiFont (10.0f));
        g.drawText ("GAIN", r.removeFromBottom (18), Justification::centred);
        g.setColour (th().edge);
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (0.5f), 8.0f, 1.0f * th().lw);
    }
};

// ---------------------------------------------------------------- history graph + shaper bands
class Graph final : public Component, Themed
{
public:
    explicit Graph (SmplLvlEditor& e) : Themed (e) {}

    struct Pt { float L, g; bool valid; };
    std::deque<Pt> hist;
    float targetDb = -18, gateDb = -80;
    bool showBands = false;
    std::array<float, 8> bands {};
    std::array<float, 8> bandHz {};
    int numBands = 0;

    void push (Pt p)
    {
        hist.push_back (p);
        const auto maxN = (size_t) jmax (10, getWidth() / 2);
        while (hist.size() > maxN) hist.pop_front();
    }

    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (th().well);
        g.fillRoundedRectangle (r, 8.0f);
        const float W = r.getWidth(), H = r.getHeight(), x0 = r.getX(), y0 = r.getY();
        auto yL = [&] (float l) { return y0 + H - (jlimit (-60.0f, 0.0f, l) + 60.0f) / 60.0f * H; };
        auto yG = [&] (float gg) { return y0 + H / 2 - jlimit (-24.0f, 24.0f, gg) / 24.0f * (H / 2); };

        const float dash[] = { 3.0f, 5.0f };
        g.setColour (th().mark.withMultipliedAlpha (0.6f));
        g.drawDashedLine (Line<float> (x0, yL (targetDb), x0 + W, yL (targetDb)), dash, 2, 1.0f);
        if (gateDb > -80)
        {
            g.setColour (th().warn.withAlpha (0.5f));
            g.drawDashedLine (Line<float> (x0, yL (gateDb), x0 + W, yL (gateDb)), dash, 2, 1.0f);
        }

        auto trace = [&] (bool level, Colour col)
        {
            Path p;
            bool pen = false;
            float x = x0;
            for (auto& pt : hist)
            {
                if (! pt.valid) { pen = false; x += 2; continue; }
                const float y = level ? yL (pt.L) : yG (pt.g);
                if (pen) p.lineTo (x, y); else p.startNewSubPath (x, y);
                pen = true;
                x += 2;
            }
            g.setColour (col);
            g.strokePath (p, PathStrokeType (1.5f));
        };
        trace (true, th().dim);
        trace (false, th().acc);

        if (showBands && numBands > 0)
        {
            const float bw = 13, gap = 4, bx = x0 + W - numBands * (bw + gap) - 8, yc = y0 + H - 36, sc = 25.0f / 12.0f;
            g.setColour (th().well.withAlpha (0.85f));
            g.fillRect (bx - 6, yc - 31, numBands * (bw + gap) + 8, 64.0f);
            g.setColour (th().mark.withMultipliedAlpha (0.5f));
            g.drawLine (bx - 2, yc, bx + numBands * (bw + gap), yc, 1.0f);
            g.setFont (uiFont (9.0f));
            for (int i = 0; i < numBands; ++i)
            {
                const float x = bx + i * (bw + gap), h = bands[(size_t) i] * sc;
                g.setColour (h >= 0 ? th().warn : th().ok);
                g.fillRect (x, h >= 0 ? yc - h : yc, bw, std::abs (h));
                const float hz = bandHz[(size_t) i];
                g.setColour (th().dim);
                g.drawText (hz >= 1000 ? String (hz / 1000, 0) + "k" : String ((int) hz), Rectangle<float> (x - 4, yc + 18, bw + 8, 12), Justification::centred);
            }
        }
        g.setColour (th().edge);
        g.drawRoundedRectangle (r, 8.0f, 1.0f * th().lw);
    }
};

// ---------------------------------------------------------------- round icon button
class IconButton final : public Component, Themed
{
public:
    enum Kind { power, palette, cog, match, delta, link };
    IconButton (SmplLvlEditor& e, Kind k) : Themed (e), kind (k) { setMouseCursor (MouseCursor::PointingHandCursor); }
    std::function<void()> onClick;
    bool on = false, accentWhenOn = false;

    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (1);
        const bool acc = on && accentWhenOn;
        g.setColour (acc ? th().acc : th().ctl);
        g.fillEllipse (r);
        g.setColour (acc ? th().acc : (on ? th().dim : th().edge));
        g.drawEllipse (r, 1.0f * th().lw);
        g.setColour (acc ? th().onAcc : (on ? th().ink : th().dim));
        const auto c = r.getCentre();
        const PathStrokeType st (1.7f, PathStrokeType::curved, PathStrokeType::rounded);
        Path p;
        if (kind == power)
        {
            p.addCentredArc (c.x, c.y, 5.5f, 5.5f, 0, 0.75f, MathConstants<float>::twoPi - 0.75f, true);
            p.startNewSubPath (c.x, c.y - 7); p.lineTo (c.x, c.y - 1);
            g.strokePath (p, st);
        }
        else if (kind == delta)   // listen to the difference
        {
            g.setFont (uiFont (14.0f, true));
            g.drawText (String::fromUTF8 ("\xce\x94"), r, Justification::centred);
        }
        else if (kind == match)   // gain-matched A/B bypass
        {
            g.setFont (uiFont (9.5f, true));
            g.drawText ("BYP", r, Justification::centred);
        }
        else if (kind == link)   // delta through the chain
        {
            p.addRoundedRectangle (c.x - 8, c.y - 2.5f, 9, 5, 2.5f); p.addRoundedRectangle (c.x - 1, c.y - 2.5f, 9, 5, 2.5f);
            g.strokePath (p, PathStrokeType (1.5f), AffineTransform::rotation (-0.6f, c.x, c.y));
        }
        else if (kind == palette)
        {
            p.addEllipse (c.x - 7, c.y - 7, 14, 14);
            g.strokePath (p, st);
            for (auto d : { Point<float> (-3.5f, 0.5f), Point<float> (-1.5f, -3.5f), Point<float> (2.5f, -3.0f) })
                g.fillEllipse (c.x + d.x - 1.2f, c.y + d.y - 1.2f, 2.4f, 2.4f);
            g.fillEllipse (c.x + 1.0f, c.y + 1.5f, 3.5f, 3.5f);
        }
        else
        {
            for (int i = 0; i < 8; ++i)
            {
                const float a = MathConstants<float>::twoPi * i / 8;
                p.startNewSubPath (c + Point<float> (std::sin (a), -std::cos (a)) * 5.0f);
                p.lineTo (c + Point<float> (std::sin (a), -std::cos (a)) * 7.5f);
            }
            p.addEllipse (c.x - 5, c.y - 5, 10, 10);
            g.strokePath (p, PathStrokeType (1.8f));
            g.drawEllipse (c.x - 2, c.y - 2, 4, 4, 1.4f);
        }
    }

    void mouseUp (const MouseEvent& e) override
    {
        if (onClick && getLocalBounds().contains (e.getPosition())) onClick();
    }

private:
    Kind kind;
};

// ---------------------------------------------------------------- horizontal parameter slider (advanced panel)
class HSlider final : public Component, Themed
{
public:
    HSlider (SmplLvlEditor& e, RangedAudioParameter& p, String lbl)
        : Themed (e), param (p), label (std::move (lbl)),
          att (p, [this] (float v) { value = v; repaint(); }, nullptr)
    {
        att.sendInitialUpdate();
    }

    bool compact = false;   // one line: label, track, value (TUNE Humanize)

    void paint (Graphics& g) override
    {
        if (compact)
        {
            auto r = getLocalBounds().toFloat();
            g.setFont (uiFont (8.5f)); g.setColour (th().dim);
            const float lw = GlyphArrangement::getStringWidth (g.getCurrentFont(), label) + 6;
            g.drawText (label, r.removeFromLeft (lw), Justification::centredLeft, false);
            g.setFont (uiFont (10.0f, true)); g.setColour (th().ink);
            g.drawText (String (roundToInt (value)), r.removeFromRight (18), Justification::centredRight, false);
            track = r.withSizeKeepingCentre (r.getWidth() - 8, 3);
            const float n = param.convertTo0to1 (value);
            g.setColour (th().edge); g.fillRoundedRectangle (track, 1.5f);
            g.setColour (th().acc); g.fillRoundedRectangle (track.withWidth (track.getWidth() * n), 1.5f);
            g.fillEllipse (track.getX() + track.getWidth() * n - 4, track.getCentreY() - 4, 8, 8);
            return;
        }
        auto r = getLocalBounds().toFloat();
        auto top = r.removeFromTop (16);
        g.setFont (uiFont (12.0f));
        g.setColour (th().dim);
        g.drawText (label, top, Justification::centredLeft);
        g.setColour (th().ink);
        g.setFont (uiFont (12.0f, true));
        g.drawText (param.getCurrentValueAsText(), top, Justification::centredRight);
        track = r.withSizeKeepingCentre (r.getWidth() - 12, 4).withY (r.getCentreY());
        const float n = param.convertTo0to1 (value);
        g.setColour (th().edge);
        g.fillRoundedRectangle (track, 2);
        g.setColour (th().acc);
        g.fillRoundedRectangle (track.withWidth (track.getWidth() * n), 2);
        g.fillEllipse (track.getX() + track.getWidth() * n - 7, track.getCentreY() - 7, 14, 14);
    }

    void mouseDown (const MouseEvent& e) override { if (paramMenu (ed, *this, e, &param)) return; att.beginGesture(); set (e, false); }
    void mouseDrag (const MouseEvent& e) override { if (! e.mods.isPopupMenu()) set (e, false); }
    void mouseUp (const MouseEvent& e) override { if (! e.mods.isPopupMenu()) att.endGesture(); }
    void mouseDoubleClick (const MouseEvent&) override { att.setValueAsCompleteGesture (param.convertFrom0to1 (param.getDefaultValue())); }
    void mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w) override
    {
        const float dy = w.deltaY != 0 ? w.deltaY : w.deltaX; if (dy == 0) return;
        const float n = param.convertTo0to1 (value) + (dy > 0 ? 1.0f : -1.0f) * (fineMods (e.mods) ? 0.002f : 0.01f) * (w.isReversed ? -1.0f : 1.0f);
        att.setValueAsCompleteGesture (param.convertFrom0to1 (jlimit (0.0f, 1.0f, n)));
    }

private:
    void set (const MouseEvent& e, bool)
    {
        const float n = jlimit (0.0f, 1.0f, (e.position.x - track.getX()) / jmax (1.0f, track.getWidth()));
        att.setValueAsPartOfGesture (param.convertFrom0to1 (n));
    }

    RangedAudioParameter& param;
    String label;
    ParameterAttachment att;
    float value = 0;
    Rectangle<float> track;
};

// ---------------------------------------------------------------- two-handle frequency range on one track (SAT range)
class RangeSlider final : public Component, Themed
{
public:
    RangeSlider (SmplLvlEditor& e, RangedAudioParameter& l, RangedAudioParameter& h, String lbl)
        : Themed (e), pl (l), ph (h), label (std::move (lbl)),
          al (l, [this] (float v) { vl = v; repaint(); }, nullptr), ah (h, [this] (float v) { vh = v; repaint(); }, nullptr)
    { al.sendInitialUpdate(); ah.sendInitialUpdate(); }

    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        auto top = r.removeFromTop (16);
        g.setFont (uiFont (12.0f)); g.setColour (th().dim); g.drawText (label, top, Justification::centredLeft);
        g.setFont (uiFont (12.0f, true)); g.setColour (th().ink);
        g.drawText (pl.getCurrentValueAsText() + " - " + ph.getCurrentValueAsText(), top, Justification::centredRight);
        track = r.withSizeKeepingCentre (r.getWidth() - 12, 4).withY (r.getCentreY());
        const float a = pl.convertTo0to1 (vl), b = ph.convertTo0to1 (vh), x0 = track.getX() + track.getWidth() * a, x1 = track.getX() + track.getWidth() * b;
        g.setColour (th().edge); g.fillRoundedRectangle (track, 2);
        g.setColour (th().acc); g.fillRect (Rectangle<float> (x0, track.getY(), x1 - x0, track.getHeight()));
        g.fillEllipse (x0 - 7, track.getCentreY() - 7, 14, 14); g.fillEllipse (x1 - 7, track.getCentreY() - 7, 14, 14);
    }
    void mouseDown (const MouseEvent& e) override
    {
        const float n = pos (e), a = pl.convertTo0to1 (vl), b = ph.convertTo0to1 (vh);
        dragHi = std::abs (n - b) < std::abs (n - a) || (a == b && n > a);
        if (paramMenu (ed, *this, e, dragHi ? &ph : &pl)) return;
        (dragHi ? ah : al).beginGesture(); set (e);
    }
    void mouseDrag (const MouseEvent& e) override { if (! e.mods.isPopupMenu()) set (e); }
    void mouseUp (const MouseEvent& e) override { if (! e.mods.isPopupMenu()) (dragHi ? ah : al).endGesture(); }
    void mouseDoubleClick (const MouseEvent&) override
    {
        al.setValueAsCompleteGesture (pl.convertFrom0to1 (pl.getDefaultValue())); ah.setValueAsCompleteGesture (ph.convertFrom0to1 (ph.getDefaultValue()));
    }
private:
    float pos (const MouseEvent& e) const { return jlimit (0.0f, 1.0f, (e.position.x - track.getX()) / jmax (1.0f, track.getWidth())); }
    void set (const MouseEvent& e)
    {
        const float f = (dragHi ? ph : pl).convertFrom0to1 (pos (e));
        if (dragHi) ah.setValueAsPartOfGesture (jmax (f, vl * 1.5f));   // keep at least about half an octave between the handles
        else        al.setValueAsPartOfGesture (jmin (f, vh / 1.5f));
    }
    RangedAudioParameter &pl, &ph;
    String label;
    ParameterAttachment al, ah;
    float vl = 60, vh = 20000;
    bool dragHi = false;
    Rectangle<float> track;
};

// ---------------------------------------------------------------- advanced panel (behind the cog)
// FX pre / post filter: low cut and high cut on one 20 Hz - 20 kHz log track, with a small band-pass slope icon
class FilterRange final : public Component, Themed
{
public:
    FilterRange (SmplLvlEditor& e, RangedAudioParameter& l, RangedAudioParameter& h, String lbl)
        : Themed (e), pl (l), ph (h), label (std::move (lbl)),
          al (l, [this] (float v) { vl = v; repaint(); }, nullptr), ah (h, [this] (float v) { vh = v; repaint(); }, nullptr)
    { al.sendInitialUpdate(); ah.sendInitialUpdate(); setMouseCursor (MouseCursor::LeftRightResizeCursor); }
    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat(); const float cy = r.getCentreY();
        Path ic;   // band-pass slope
        ic.startNewSubPath (1, cy + 4); ic.lineTo (5, cy - 3); ic.lineTo (11, cy - 3); ic.lineTo (15, cy + 4);
        g.setColour (th().dim); g.strokePath (ic, PathStrokeType (1.3f, PathStrokeType::curved, PathStrokeType::rounded));
        g.setFont (uiFont (10.0f)); g.drawText (label, Rectangle<float> (19, 0, 30, r.getHeight()), Justification::centredLeft);
        auto f = [] (float v) { return v >= 1000 ? String (v / 1000, v >= 10000 ? 0 : 1) + "k" : String (roundToInt (v)); };
        g.setFont (uiFont (10.0f, true)); g.setColour (th().ink);
        g.drawText (f (vl) + "-" + f (vh), Rectangle<float> (r.getRight() - 52, 0, 52, r.getHeight()), Justification::centredRight);
        track = Rectangle<float> (52, cy - 1.5f, r.getWidth() - 52 - 58, 3);
        const float x0 = xOf (vl), x1 = xOf (vh);
        g.setColour (th().edge); g.fillRoundedRectangle (track, 1.5f);
        g.setColour (th().acc); g.fillRect (Rectangle<float> (x0, track.getY(), x1 - x0, track.getHeight()));
        g.fillRoundedRectangle (x0 - 2.5f, cy - 6, 5, 12, 1.5f); g.fillRoundedRectangle (x1 - 2.5f, cy - 6, 5, 12, 1.5f);
    }
    void mouseDown (const MouseEvent& e) override { dragHi = std::abs (e.position.x - xOf (vh)) < std::abs (e.position.x - xOf (vl)); if (paramMenu (ed, *this, e, dragHi ? &ph : &pl)) return; (dragHi ? ah : al).beginGesture(); set (e); }
    void mouseDrag (const MouseEvent& e) override { if (! e.mods.isPopupMenu()) set (e); }
    void mouseUp (const MouseEvent& e) override { if (! e.mods.isPopupMenu()) (dragHi ? ah : al).endGesture(); }
    void mouseDoubleClick (const MouseEvent&) override
    { al.setValueAsCompleteGesture (pl.convertFrom0to1 (pl.getDefaultValue())); ah.setValueAsCompleteGesture (ph.convertFrom0to1 (ph.getDefaultValue())); }
private:
    float xOf (float hz) const { return track.getX() + track.getWidth() * jlimit (0.0f, 1.0f, std::log (hz / 20.0f) / std::log (1000.0f)); }
    void set (const MouseEvent& e)
    {
        const float n = jlimit (0.0f, 1.0f, (e.position.x - track.getX()) / jmax (1.0f, track.getWidth())), hz = 20.0f * std::pow (1000.0f, n);
        auto& p = dragHi ? ph : pl; const auto rg = p.getNormalisableRange();
        const float v = jlimit (rg.start, rg.end, dragHi ? jmax (hz, vl * 1.5f) : jmin (hz, vh / 1.5f));
        (dragHi ? ah : al).setValueAsPartOfGesture (v);
    }
    RangedAudioParameter &pl, &ph; String label; ParameterAttachment al, ah;
    float vl = 20, vh = 20000; bool dragHi = false; Rectangle<float> track;
};

class AdvancedPanel final : public Component, Themed
{
public:
    // One column per module: LEVEL | SHAPE (two columns) | EQ | COMP + SAT. EQ / COMP / SAT switch between
    // their first and second instance with 1 | 2 (shown while a second instance is in the chain).
    AdvancedPanel (SmplLvlEditor& e, AudioProcessorValueTreeState& s)
        : Themed (e),
          target (e, *s.getParameter (ids::target), "Target"),
          speed (e, *s.getParameter (ids::shapeSpeed), "Speed"),
          range (e, *s.getParameter (ids::shapeBoost), "Boost"),
          cut (e, *s.getParameter (ids::shapeCut), "Cut"),
          lo (e, *s.getParameter (ids::shapeLo), "From"),
          hi (e, *s.getParameter (ids::shapeHi), "To"),
          mode (e, *s.getParameter (ids::shapeDynamic), StringArray { "STATIC", "DYNAMIC" }),
          fmt (e, *s.getParameter (ids::tuneFormant), StringArray { "OFF", "ON" }),
          dchain (e, *s.getParameter (ids::deltaChain), StringArray { "OFF", "ON" }),
          tabs (e)
    {
        for (Component* c : std::initializer_list<Component*> { &target, &speed, &range, &cut, &mode, &lo, &hi, &fmt, &dchain })
            addAndMakeVisible (c);
        for (int i = 0; i < 2; ++i)
        {
            auto P = [&s, i] (const char* id) -> RangedAudioParameter& { return *s.getParameter (i ? String (id) + "2" : String (id)); };
            autoG[i] = std::make_unique<SegButtons> (e, P (ids::compAuto), StringArray { "OFF", "ON" });
            eqLoF[i] = std::make_unique<HSlider> (e, P (ids::eqLoHz), "Low freq");
            eqMidF[i] = std::make_unique<HSlider> (e, P (ids::eqMidHz), "Mid freq");
            eqHiF[i] = std::make_unique<HSlider> (e, P (ids::eqHiHz), "High freq");
            satRange[i] = std::make_unique<RangeSlider> (e, P (ids::satLo), P (ids::satHi), "Range");
            satOs[i] = std::make_unique<SegButtons> (e, P (ids::satQ), StringArray { "2x", "4x", "8x" });
            for (Component* c : inst (i)) addChildComponent (c);
        }
        addChildComponent (tabs);
        tabs.onChange = [this] (int i) { setInst (i); };
        setInst (0);
    }

    float gainDb = 0, inputDb = -120;

    void setHasSecond (bool h)
    {
        if (h == hasSecond) return;
        hasSecond = h; tabs.setVisible (h);
        if (! h) setInst (0);
        repaint();
    }
    void setInst (int i)
    {
        sel = i; tabs.sel = i; tabs.repaint();
        for (int k = 0; k < 2; ++k) for (Component* c : inst (k)) c->setVisible (k == i);
        repaint();
    }

    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (th().sub); g.fillRoundedRectangle (r, 10);
        g.setColour (th().edge); g.drawRoundedRectangle (r, 10, 1 * th().lw);

        // group headings in the module-title style, thin rules between groups
        g.setFont (uiFont (10.5f)); g.setColour (th().dim);
        auto head = [&] (const String& t, int col, int span = 1)
        {
            const auto c = cell (col, 0).withRight (cell (col + span - 1, 0).getRight());
            Knob::drawSpaced (g, t, (float) c.getX(), (float) getLocalBounds().reduced (14, 12).getY(), 14);
        };
        const String n2 = sel == 1 ? " 2" : "";
        head ("LEVEL", 0); head ("SHAPE", 1, 2); head ("EQ" + n2, 3); head ("COMP" + n2, 4);
        Knob::drawSpaced (g, "SAT" + n2, (float) cell (4, 2).getX(), (float) cell (4, 2).getY() - 22, 14);
        Knob::drawSpaced (g, "TUNE", (float) cell (0, 2).getX(), (float) cell (0, 2).getY() - 22, 14);
        { const auto c = cell (0, 2); g.setFont (uiFont (12.0f)); g.setColour (th().dim);
          g.drawText ("Formant", Rectangle<int> (c.getX(), c.getY() - 2, c.getWidth(), 20), Justification::centredLeft); }
        g.setColour (th().edge);
        for (int c : { 1, 3, 4 }) g.fillRect ((float) cell (c, 0).getX() - kGap / 2.0f, (float) cell (c, 0).getY(), 1.0f, (float) (cell (c, 2).getBottom() - cell (c, 0).getY()));

        // LEVEL status (read-only), set apart from the controls
        auto st = cell (0, 1).toFloat().translated (0, -12);   // clear of the TUNE heading below
        auto line = [&] (const String& k, const String& v, Rectangle<float> rr)
        {
            g.setFont (uiFont (11.0f)); g.setColour (th().dim); g.drawText (k, rr, Justification::centredLeft);
            g.drawText (v, rr, Justification::centredRight);
        };
        line ("Gain now", (gainDb > 0 ? "+" : "") + String (gainDb, 1) + " dB", st.removeFromTop (16));
        line ("Input", inputDb < -100 ? String ("-inf") : String (inputDb, 1) + " dB", st.removeFromTop (16));
        g.setFont (uiFont (12.0f)); g.setColour (th().dim);
        g.drawText ("Mode", cell (1, 0).toFloat().removeFromTop (16), Justification::centredLeft);
        g.drawText ("Auto gain", cell (4, 0).toFloat().removeFromTop (16), Justification::centredLeft);
        { const auto c = cell (0, 2); g.drawText ("Delta chain", Rectangle<int> (c.getX(), c.getY() + 22, c.getWidth(), 20), Justification::centredLeft); }
    }

    void resized() override
    {
        target.setBounds (cell (0, 0));
        mode.setBounds (cell (1, 0).withTrimmedTop (19).withHeight (20));
        speed.setBounds (cell (2, 0));
        range.setBounds (cell (1, 1)); cut.setBounds (cell (2, 1));
        lo.setBounds (cell (1, 2)); hi.setBounds (cell (2, 2)); { const auto c = cell (0, 2); fmt.setBounds (c.getRight() - 96, c.getY() - 2, 96, 20); }
        { const auto c = cell (0, 2); dchain.setBounds (c.getRight() - 96, c.getY() + 22, 96, 20); }
        for (int i = 0; i < 2; ++i)
        {
            eqLoF[i]->setBounds (cell (3, 0)); eqMidF[i]->setBounds (cell (3, 1)); eqHiF[i]->setBounds (cell (3, 2));
            autoG[i]->setBounds (cell (4, 0).withTrimmedTop (19).withHeight (20));
            satRange[i]->setBounds (cell (4, 2));
            satOs[i]->setBounds (cell (4, 2).getRight() - 108, cell (4, 2).getY() - 27, 108, 18);
        }
        tabs.setBounds (getWidth() - 14 - 52, 9, 52, 18);
    }

private:
    static constexpr int kGap = 22, kHead = 18, kRowH = 46;
    Rectangle<int> cell (int col, int row) const
    {
        auto r = getLocalBounds().reduced (14, 12);
        const int w = (r.getWidth() - 4 * kGap) / 5;
        return Rectangle<int> (r.getX() + col * (w + kGap), r.getY() + kHead + row * kRowH, w, 38);
    }
    std::vector<Component*> inst (int i) { return { autoG[i].get(), eqLoF[i].get(), eqMidF[i].get(), eqHiF[i].get(), satRange[i].get(), satOs[i].get() }; }

    struct InstTabs final : Component, Themed
    {
        explicit InstTabs (SmplLvlEditor& e) : Themed (e) { setMouseCursor (MouseCursor::PointingHandCursor); }
        int sel = 0; std::function<void (int)> onChange;
        void paint (Graphics& g) override
        {
            auto r = getLocalBounds().toFloat().reduced (0.5f);
            g.setColour (th().well); g.fillRoundedRectangle (r, 6);
            const float w = r.getWidth() / 2;
            for (int i = 0; i < 2; ++i)
            {
                const auto c = Rectangle<float> (r.getX() + i * w, r.getY(), w, r.getHeight()).reduced (2);
                if (i == sel) { g.setColour (th().acc); g.fillRoundedRectangle (c, 4); }
                g.setColour (i == sel ? th().onAcc : th().dim); g.setFont (uiFont (10.0f, true));
                g.drawText (String (i + 1), c, Justification::centred);
            }
        }
        void mouseDown (const MouseEvent& e) override { const int i = e.position.x < getWidth() / 2.0f ? 0 : 1; if (onChange) onChange (i); }
    };

    HSlider target, speed, range, cut, lo, hi;
    SegButtons mode;
    SegButtons fmt;   // TUNE formant
    SegButtons dchain;   // module delta runs through the rest of the chain
    std::unique_ptr<SegButtons> autoG[2];   // COMP auto gain, on by default; here so it can be bypassed
    std::unique_ptr<HSlider> eqLoF[2], eqMidF[2], eqHiF[2];
    std::unique_ptr<RangeSlider> satRange[2];
    std::unique_ptr<SegButtons> satOs[2];
    InstTabs tabs;
    int sel = 0; bool hasSecond = false;
};

// ---------------------------------------------------------------- single on/off button (AUTO / MANUAL)
class ToggleBtn final : public Component, Themed
{
public:
    RangedAudioParameter* prm0;
    ToggleBtn (SmplLvlEditor& e, RangedAudioParameter& p, String onText, String offText)
        : Themed (e), prm0 (&p), on (std::move (onText)), off (std::move (offText)),
          att (p, [this] (float v) { state = v > 0.5f; repaint(); }, nullptr)
    {
        att.sendInitialUpdate();
        setMouseCursor (MouseCursor::PointingHandCursor);
    }

    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (state ? th().acc : th().seg);
        g.fillRoundedRectangle (r, 6.0f);
        g.setColour (state ? th().acc : th().edge);
        g.drawRoundedRectangle (r, 6.0f, 1.0f * th().lw);
        g.setColour (state ? th().onAcc : th().dim);
        g.setFont (uiFont (10.0f, true));
        g.drawText (state ? on : off, r, Justification::centred);
    }

    void mouseDown (const MouseEvent& e) override { if (paramMenu (ed, *this, e, prm0)) return; att.setValueAsCompleteGesture (state ? 0.0f : 1.0f); }

private:
    String on, off;
    ParameterAttachment att;
    bool state = false;
};

// ---------------------------------------------------------------- low cut: left-right slider with sticky notches
class LowCutSlider final : public Component, Themed
{
public:
    LowCutSlider (SmplLvlEditor& e, RangedAudioParameter& p, std::vector<float> det)
        : Themed (e), param (p), detents (std::move (det)),
          att (p, [this] (float v) { norm = param.convertTo0to1 (v); repaint(); }, nullptr)
    {
        att.sendInitialUpdate();
        setMouseCursor (MouseCursor::LeftRightResizeCursor);
    }
    float hold = 0.05f;

    void paint (Graphics& g) override
    {
        const auto tr = track();
        const float hz = SmplLvlProcessor::lowCutHzFromNorm (norm);
        g.setColour (th().ink);
        g.setFont (uiFont (12.0f, true));
        g.drawText (hz <= 0 ? String ("OFF") : String (roundToInt (hz)) + " Hz", Rectangle<float> (0, getHeight() / 2.0f - 46, (float) getWidth(), 15), Justification::centred);

        g.setColour (th().edge);
        g.fillRoundedRectangle (tr, 3);
        g.setColour (th().acc);
        g.fillRoundedRectangle (tr.withWidth (tr.getWidth() * norm), 3);

        g.setColour (th().dim);
        g.setFont (uiFont (8.5f));
        {   // only 80 Hz is marked (the 40/60/100/120 notches still hold)
            const float x = tr.getX() + tr.getWidth() * SmplLvlProcessor::lowCutNormFromHz (80.0f);
            g.fillRect (x - 0.5f, tr.getBottom() + 6, 1.0f, 4.0f);
        }

        // cap
        const float cx = tr.getX() + tr.getWidth() * norm;
        auto cap = Rectangle<float> (cx - 7, tr.getCentreY() - 10, 14, 20);
        g.setGradientFill (ColourGradient (th().knobA, 0, cap.getY(), th().knobB, 0, cap.getBottom(), false));
        g.fillRoundedRectangle (cap, 4);
        g.setColour (th().edge);
        g.drawRoundedRectangle (cap, 4, 1 * th().lw);
        g.setColour (th().ink);
        g.fillRoundedRectangle (cx - 1, cap.getY() + 5, 2, 10, 1);

    }

    void mouseDown (const MouseEvent& e) override { if (paramMenu (ed, *this, e, &param)) return; att.beginGesture(); x0 = e.position.x; raw0 = toRaw (norm); }
    void mouseDrag (const MouseEvent& e) override
    {
        if (e.mods.isPopupMenu()) return;
        const float v = toVal (raw0 + (e.position.x - x0) / (track().getWidth() * (fineMods (e.mods) ? 4.0f : 1.0f)));
        att.setValueAsPartOfGesture (param.convertFrom0to1 (jlimit (0.0f, 1.0f, v)));
    }
    void mouseUp (const MouseEvent& e) override { if (! e.mods.isPopupMenu()) att.endGesture(); }
    void mouseDoubleClick (const MouseEvent&) override { att.setValueAsCompleteGesture (param.convertFrom0to1 (0.0f)); }

private:
    Rectangle<float> track() const { return { getWidth() / 2.0f - 40, getHeight() / 2.0f - 3, 80, 6 }; }
    float toVal (float r) const
    {
        float off = 0;
        for (auto d : detents) { const float s0 = d + off; if (r < s0) return r - off; if (r <= s0 + hold) return d; off += hold; }
        return r - off;
    }
    float toRaw (float v) const
    {
        int n = 0;
        for (auto d : detents) { if (std::abs (v - d) < 1e-4f) return v + n * hold + hold / 2; if (d < v) ++n; }
        return v + n * hold;
    }
    RangedAudioParameter& param;
    std::vector<float> detents;
    ParameterAttachment att;
    float norm = 0, x0 = 0, raw0 = 0;
};

// ---------------------------------------------------------------- gate: up-down fader
class GateFader final : public Component, Themed
{
public:
    using Fmt = std::function<String (float)>;
    GateFader (SmplLvlEditor& e, RangedAudioParameter& p, Fmt f = {}, float dflt = -80.0f)
        : Themed (e), param (p), fmt (std::move (f)), def (dflt), att (p, [this] (float v) { db = v; repaint(); }, nullptr)
    {
        att.sendInitialUpdate();
        setMouseCursor (MouseCursor::UpDownResizeCursor);
    }
    std::function<bool()> ledOn;
    std::vector<float> detents;   // sticky notches (normalised), drawn as ticks beside the track
    bool fillTop = false;         // fill from the top down to the cap (low-pass: the cut region)

    void paint (Graphics& g) override
    {
        const float n = param.convertTo0to1 (db);
        const auto tr = track();
        g.setColour (th().edge.brighter (0.3f));
        for (float d : detents) g.fillRect (tr.getX() - 7, tr.getBottom() - tr.getHeight() * d - 0.5f, 4.0f, 1.0f);
        g.setColour (th().ink);
        g.setFont (uiFont (12.0f, true));
        g.drawText (fmt ? fmt (db) : (db <= -79.5f ? String ("OFF") : String (roundToInt (db)) + " dB"), Rectangle<float> (0, tr.getY() - 18, (float) getWidth(), 15), Justification::centred);

        g.setColour (th().edge);
        g.fillRoundedRectangle (tr, 3);
        g.setColour (th().acc);
        if (fillTop) { if (n < 0.999f) g.fillRoundedRectangle (tr.withBottom (tr.getBottom() - tr.getHeight() * n), 3); }
        else g.fillRoundedRectangle (tr.withTop (tr.getBottom() - tr.getHeight() * n), 3);

        const float cy = tr.getBottom() - tr.getHeight() * n;
        auto cap = Rectangle<float> (tr.getCentreX() - 12, cy - 6, 24, 12);
        g.setGradientFill (ColourGradient (th().knobA, 0, cap.getY(), th().knobB, 0, cap.getBottom(), false));
        g.fillRoundedRectangle (cap, 4);
        g.setColour (th().edge);
        g.drawRoundedRectangle (cap, 4, 1 * th().lw);
        g.setColour (th().ink);
        g.fillRoundedRectangle (cap.getX() + 6, cy - 1, cap.getWidth() - 12, 2, 1);

    }

    void mouseDown (const MouseEvent& e) override { if (paramMenu (ed, *this, e, &param)) return; att.beginGesture(); y0 = e.position.y; n0 = param.convertTo0to1 (db); }
    void mouseDrag (const MouseEvent& e) override
    {
        if (e.mods.isPopupMenu()) return;
        float n = n0 + (y0 - e.position.y) / (track().getHeight() * (fineMods (e.mods) ? 4.0f : 1.0f));
        if (! fineMods (e.mods)) for (float d : detents) if (std::abs (n - d) < 0.025f) { n = d; break; }
        att.setValueAsPartOfGesture (param.convertFrom0to1 (jlimit (0.0f, 1.0f, n)));
    }
    void mouseUp (const MouseEvent& e) override { if (! e.mods.isPopupMenu()) att.endGesture(); }
    void mouseDoubleClick (const MouseEvent&) override { att.setValueAsCompleteGesture (def); }

private:
    Rectangle<float> track() const { return { getWidth() / 2.0f - 2.5f, getHeight() / 2.0f - trackLen / 2, 5, trackLen }; }   // 56 px = dial incl. arc
public:
    float trackLen = 56;
private:
    RangedAudioParameter& param;
    Fmt fmt;
    float def;
    ParameterAttachment att;
    float db = -80, y0 = 0, n0 = 0;
};

// ---------------------------------------------------------------- chain slot: title (drag handle), delta + power, scaled controls, style
struct Body final : Component { Body() { setInterceptsMouseClicks (false, true); } };

class Slot final : public Component, Themed
{
public:
    explicit Slot (SmplLvlEditor& e) : Themed (e) {}
    std::function<void()> onDragStart, onDragEnd, onRemove;
    std::function<void (float xInParent, float yInParent)> onDrag;
    std::function<void (Rectangle<int>)> layout;   // with a body: body coordinates (control centre at y 54); else slot coordinates
    std::function<bool()> ledOn;
    Rectangle<float> ledRect;                       // body coordinates when there is a body
    String title;
    bool dragging = false, half = false, removable = true, draggable = true;
    static constexpr int kTitleY = 1, kBodyY = 36, kStyleY = 147, kBodyM = 4;
    bool moduleOff = false, greyAll = false;
    Component* power = nullptr; Component* delta = nullptr; Component* body = nullptr; Component* style = nullptr;
    float scaleK = 1;

    void setHoverX (bool h) { if (h != showX) { showX = h; repaint(); } }
    void setState (bool off, bool grey)
    {
        if (off == moduleOff && grey == greyAll) return;
        moduleOff = off; greyAll = grey;
        for (auto* c : getChildren()) if (c != power) c->setInterceptsMouseClicks (! off, ! off);   // an off module's controls rest
        if (body != nullptr && ! off) body->setInterceptsMouseClicks (false, true);
        repaint();
    }
    void paintOverChildren (Graphics& g) override
    {
        if (! moduleOff && ! greyAll) return;
        g.setColour (th().panel.withAlpha (0.7f));   // fades everything under it
        const int top = greyAll ? 17 : kBodyY;       // a switched-off module keeps its power toggle readable
        g.fillRect (0, top, getWidth(), getHeight() - top);
        if (! greyAll && delta != nullptr) g.fillRect (delta->getBounds().expanded (1));
    }

    void paint (Graphics& g) override
    {
        const bool narrow = getWidth() < 90;
        g.setFont (uiFont (narrow ? 10.0f : 11.0f));
        float w = 0;
        for (auto ch : title) { const float cw = GlyphArrangement::getStringWidth (g.getCurrentFont(), String::charToString (ch)); w += ch == ' ' ? cw * 0.5f : cw + 2; }
        const float tx = getWidth() / 2.0f - (w - 2) / 2;
        if (ledOn && ! ledRect.isEmpty())   // status light under the module's meter
        {
            auto lr = ledRect;
            if (body != nullptr) lr = lr.translated ((float) body->getX(), (float) body->getY()).transformedBy (body->getTransform());
            const bool on = ledOn();
            if (on) { g.setColour (th().warn.withAlpha (0.4f)); g.fillEllipse (lr.expanded (2)); }
            g.setColour (on ? th().warn : th().ledOff); g.fillEllipse (lr);
        }
        const auto gr = grip().toFloat();
        if (hover || dragging) { g.setColour (th().ctl); g.fillRoundedRectangle (gr, 4); }
        g.setColour (dragging ? th().acc : (hover ? th().ink : th().dim));
        Knob::drawSpaced (g, title, tx, (float) kTitleY, 14);
        if (showX && removable && ! dragging)
        {
            const auto xr = xRect().toFloat();
            if (overX) { g.setColour (Colour (0xffe5534b)); g.fillRoundedRectangle (xr, 4); }
            g.setColour (overX ? Colours::white : th().dim);
            const auto c = xr.getCentre();
            g.drawLine (c.x - 3, c.y - 3, c.x + 3, c.y + 3, 1.4f); g.drawLine (c.x - 3, c.y + 3, c.x + 3, c.y - 3, 1.4f);
        }
    }
    void resized() override
    {
        const int w = getWidth();
        // body: laid out 111..116.5 wide inside a kBodyM margin each side (full slots); wider slots scale it up (max 1.2),
        // narrower ones (more modules) scale it down
        const float bm = half ? 0.0f : (float) kBodyM, avail = (float) w - 2 * bm, fw = half ? 2.0f * w : avail;
        scaleK = fw < 111.0f ? fw / 111.0f : jlimit (1.0f, 1.2f, fw / 116.5f);
        if (power != nullptr && delta != nullptr) { const int x0 = w / 2 - 20; delta->setBounds (x0, 21, 18, 13); power->setBounds (x0 + 20, 15, 24, 24); }
        else if (power != nullptr) power->setBounds (w / 2 - 12, 15, 24, 24);
        if (body != nullptr)
        {
            const int bw = roundToInt (avail / scaleK);
            body->setTransform ({});
            body->setBounds (0, kBodyY, bw, 114);
            body->setTransform (AffineTransform::scale (scaleK, scaleK, 0, 90).translated (bm, 0));
            if (layout) layout ({ 0, 0, bw, 114 });
        }
        else if (layout) layout (getLocalBounds());
        if (style != nullptr) { const int sw = jmin (w - 4, 110); style->setBounds (w / 2 - sw / 2, kStyleY, sw, 26); }
    }

    void mouseMove (const MouseEvent& e) override
    {
        const bool ox = showX && removable && xRect().contains (e.getPosition());
        const bool h = ! ox && draggable && grip().contains (e.getPosition());
        if (h != hover || ox != overX) { hover = h; overX = ox; setMouseCursor (h ? MouseCursor::DraggingHandCursor : ox ? MouseCursor::PointingHandCursor : MouseCursor::NormalCursor); repaint(); }
    }
    void mouseExit (const MouseEvent&) override { if (hover || overX) { hover = overX = false; repaint(); } }
    void mouseDown (const MouseEvent& e) override
    {
        if (showX && removable && xRect().contains (e.getPosition())) { if (onRemove) onRemove(); return; }
        if (! draggable || ! grip().contains (e.getPosition())) return;
        dragging = true; toFront (false); repaint();
        if (onDragStart) onDragStart();
    }
    void mouseDrag (const MouseEvent& e) override
    {
        if (dragging && onDrag) { const auto p = e.getEventRelativeTo (getParentComponent()).position; onDrag (p.x, p.y); }
    }
    void mouseUp (const MouseEvent&) override
    {
        if (! dragging) return;
        dragging = false; repaint();
        if (onDragEnd) onDragEnd();
    }

private:
    Rectangle<int> grip() const { const int gw = jmax (30, jmin (96, getWidth() - 36)); return { getWidth() / 2 - gw / 2, 0, gw, 16 }; }
    Rectangle<int> xRect() const { return { getWidth() - 18, 1, 14, 14 }; }
    bool hover = false, showX = false, overX = false;
};

// ---------------------------------------------------------------- small vertical meter beside a module's control
class MeterBar final : public Component, Themed
{
public:
    enum Mode { level, centre, reduction };
    MeterBar (SmplLvlEditor& e, Mode m, float maxDb, std::array<int, 5> scale) : Themed (e), mode (m), range (maxDb), ticks (scale) { setInterceptsMouseClicks (false, false); }
    float value = 0; bool highlight = false; float mark = -1;   // reduction: red limit line (dB), < 0 none
    bool allLabels = false, labels = true; String caption;   // LIMIT: label every tick, optional caption under the bar
    static constexpr int kBarW = 5;

    void paint (Graphics& g) override
    {
        if (caption.isNotEmpty()) { g.setColour (th().dim); g.setFont (uiFont (getWidth() < 12 ? 5.5f : 6.0f)); g.drawText (caption, Rectangle<float> (0, (float) getHeight() - 7, (float) getWidth(), 7), Justification::centredLeft, false); }
        auto r = Rectangle<float> (0, 0, (float) kBarW, (float) getHeight() - (caption.isNotEmpty() ? 9.0f : 0.0f));
        const float h = r.getHeight();
        g.setColour (th().edge); g.fillRoundedRectangle (r, 2.5f);
        // fill (as a 0..1 fraction from the bar's reference edge)
        float frac;
        g.setColour (mode == level ? (highlight ? th().warn : th().dim) : th().acc);
        if (mode == level)       { frac = jlimit (0.0f, 1.0f, (value + range) / range); g.fillRoundedRectangle (r.withTop (h * (1 - frac)), 2.5f); }
        else if (mode == centre) { frac = jlimit (-1.0f, 1.0f, value / range); const float f = frac * h / 2; g.fillRect (r.getX(), f >= 0 ? h / 2 - f : h / 2, r.getWidth(), std::abs (f)); }
        else                     { frac = jlimit (0.0f, 1.0f, value / range); g.fillRoundedRectangle (r.withHeight (h * frac), 2.5f); }
        // tick lines across the bar at the inner scale steps
        g.setColour (th().panel.withAlpha (0.9f));
        for (int i = 1; i < 4; ++i) g.fillRect (0.0f, h * i / 4.0f - 0.5f, (float) kBarW, 1.0f);
        if (mode == centre) { g.setColour (th().ink); g.fillRect (-1.0f, h / 2 - 0.5f, kBarW + 2.0f, 1.0f); }
        // peak hold: holds ~1 s, then eases back
        const double now = Time::getMillisecondCounterHiRes();
        const float mag = mode == centre ? std::abs (frac) : frac;
        if (mag >= peak) { peak = mag; peakT = now; } else if (now - peakT > 900) peak = jmax (mag, peak - 0.02f);
        float py = mode == level ? h * (1 - peak) : mode == reduction ? h * peak : (frac >= 0 ? h / 2 - peak * h / 2 : h / 2 + peak * h / 2);
        g.setColour (th().ink); g.fillRect (-1.0f, jlimit (0.0f, h - 2, py - 1), kBarW + 2.0f, 2.0f);
        if (mode == reduction && mark >= 0 && mark < range) { g.setColour (Colour (0xffdd4444)); g.fillRect (-2.0f, jlimit (0.0f, h - 2, h * mark / range - 1), kBarW + 4.0f, 2.0f); }
        // labels to the right
        g.setColour (th().dim); g.setFont (uiFont (7.5f));
        for (int i = 0; labels && i < 5; i += allLabels ? 1 : 2)
        {
            const float y = h * i / 4.0f;
            g.drawText ((ticks[(size_t) i] > 0 ? "+" : "") + String (ticks[(size_t) i]), Rectangle<float> (kBarW + 1.5f, jlimit (0.0f, h - 8, y - 4), 16, 8), Justification::centredLeft);
        }
    }
private:
    Mode mode; float range; std::array<int, 5> ticks; float peak = 0; double peakT = 0;
};

// ---------------------------------------------------------------- mode switch: ‹ full name ›, optional colour per mode
class ModeSwitch final : public Component, Themed
{
public:
    // One compact button: the name steps to the next style (shift-click / wheel step back), the arrow or a right-click
    // opens a list of every style with a short description.
    RangedAudioParameter* prm0;
    ModeSwitch (SmplLvlEditor& e, RangedAudioParameter& p, StringArray n, StringArray d = {})
        : Themed (e), prm0 (&p), names (std::move (n)), desc (std::move (d)), att (p, [this] (float v) { idx = roundToInt (v); if (! groupStart.empty()) lastPick[(size_t) groupOf (idx)] = idx; repaint(); if (onChange) onChange(); }, nullptr)
    { att.sendInitialUpdate(); setMouseCursor (MouseCursor::PointingHandCursor); }
    std::vector<Colour> bg, fg;
    bool labelStyle = false;
    String fixedText;   // labelStyle: show this instead of the current style's name
    std::vector<Colour> textDark, textLight;   // optional per-style name colour
    std::function<String()> prefix;            // shown before the name (TUNE: the key); a click on it calls onPrefix
    std::function<void()> onPrefix;
    std::function<String()> suffix;            // shown after the name (TUNE: excluded-note count)
    std::function<void()> onClick;             // set: a click outside the dots calls this instead of stepping
    std::function<void()> onChange;            // called after the value changes (SHAPE: the NOISE / VOCAL toggle)
    // groups (SHAPE: noise 0..2, vocal 3..12): the dots, the arrows and the wheel stay inside the current group
    void setGroups (std::vector<int> starts, std::vector<int> firstPick)
    { groupStart = std::move (starts); lastPick = std::move (firstPick); if (idx >= 0) lastPick[(size_t) groupOf (idx)] = idx; repaint(); }
    int groupOf (int i) const { int g = 0; for (size_t k = 1; k < groupStart.size(); ++k) if (i >= groupStart[k]) g = (int) k; return g; }
    int currentGroup() const { return groupOf (idx); }
    void pickGroup (int g) { if (g != currentGroup()) att.setValueAsCompleteGesture ((float) lastPick[(size_t) g]); }
    std::vector<std::unique_ptr<ParameterAttachment>> watched;
    void watch (RangedAudioParameter& p) { watched.push_back (std::make_unique<ParameterAttachment> (p, [this] (float) { repaint(); }, nullptr)); }
    std::unique_ptr<ParameterAttachment> prefixAtt;
    void setPrefixParam (RangedAudioParameter& p) { prefixAtt = std::make_unique<ParameterAttachment> (p, [this] (float) { repaint(); }, nullptr); }
    bool hover = false; int hoverSide = 0;
    void mouseEnter (const MouseEvent& e) override { mouseMove (e); }
    void mouseMove (const MouseEvent& e) override
    {
        if (onClick) setMouseCursor (textR.expanded (4, 2).contains (e.position) || dotAt (e.position) >= 0 ? MouseCursor::PointingHandCursor : MouseCursor::NormalCursor);
        const int side = e.position.x < getWidth() / 2.0f ? -1 : 1;
        if (! labelStyle && (! hover || side != hoverSide)) { hover = true; hoverSide = side; repaint(); }
    }
    void mouseExit (const MouseEvent&) override { if (hover) { hover = false; repaint(); } }   // a fader label that opens the style list (EQ AIR)

    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        if (labelStyle)
        {
            // no box: name + small triangle, whole width for the text
            const String txt = fixedText.isNotEmpty() ? fixedText : names[idx].toUpperCase();
            g.setColour (fixedText.isNotEmpty() ? th().dim : th().ink); g.setFont (uiFont (fixedText.isNotEmpty() ? (getWidth() < 22 ? 6.0f : 7.0f) : 8.0f));
            const float tw = GlyphArrangement::getStringWidth (g.getCurrentFont(), txt) + 1;
            if (getWidth() < 22) { g.drawFittedText (txt, r.toNearestInt(), Justification::centred, 1, 0.8f); return; }   // narrow: no room for the triangle
            const float x0 = r.getCentreX() - (tw + 8) / 2;
            g.drawFittedText (txt, Rectangle<float> (x0, r.getY(), jmin (tw, r.getWidth() - 8), r.getHeight()).toNearestInt(), Justification::centredLeft, 1, 0.8f);
            Path tri; const float cx = jmin (x0 + tw + 5, r.getRight() - 3), cy = r.getCentreY();
            tri.addTriangle (cx - 2.5f, cy - 1, cx + 2.5f, cy - 1, cx, cy + 2);
            g.setColour (th().dim); g.fillPath (tri);
            return;
        }
        auto body = r;   // no box: name + dots only
        // name + one dot per style (the current one lit), centred together
        const int n = gHi() - gLo();
        const float dotW = n * 9.0f, gap = 6;
        g.setFont (uiFont (12.0f));
        const String shown = (prefix ? prefix() + " " + names[idx] : names[idx]) + (suffix ? suffix() : String());
        const float nameW = GlyphArrangement::getStringWidth (g.getCurrentFont(), shown) + 1;
        if (prefix)
        {
            const auto tb = body.withTrimmedBottom (9);
            prefixR = Rectangle<float> (tb.getCentreX() - nameW / 2, tb.getY(), GlyphArrangement::getStringWidth (g.getCurrentFont(), prefix()) + 3, tb.getHeight());
        }
        const bool inline_ = false; juce::ignoreUnused (nameW, gap);   // name centred, dots centred under it
        // per-style text colour (dark theme, light theme); falls back to ink
        const auto& tc = ed.isLight() ? textLight : textDark;
        g.setColour ((size_t) idx < tc.size() && ! tc[(size_t) idx].isTransparent() ? tc[(size_t) idx] : th().ink);
        float dx, dy;
        if (inline_)
        {
            const float x = body.getCentreX() - (nameW + gap + dotW) / 2;
            g.drawText (names[idx], Rectangle<float> (x, r.getY(), nameW, r.getHeight()), Justification::centredLeft, false);
            dx = x + nameW + gap; dy = r.getCentreY() - 2.0f;
        }
        else
        {
            g.drawFittedText (shown, body.withTrimmedBottom (9).reduced (3, 0).toNearestInt(), Justification::centred, 1, 0.8f);
            { const auto tb = body.withTrimmedBottom (9); textR = tb.withSizeKeepingCentre (jmin (nameW, tb.getWidth() - 6), tb.getHeight()); }
            dx = dotX0(); dy = dotY();
        }
        for (int i = 0; i < n; ++i) { g.setColour (i + gLo() == idx ? th().acc : th().edge.brighter (0.25f)); g.fillEllipse (dx + i * 9.0f, dy, 4, 4); }
        if (hover && ! onClick)   // < and > beside the name: left half steps back, right half steps on
        {
            const float cy = body.withTrimmedBottom (9).getCentreY(), off = jmin (nameW / 2 + 9, body.getWidth() / 2 - 4);
            g.setColour (hoverSide < 0 ? th().ink : th().dim);
            Path a; a.startNewSubPath (body.getCentreX() - off + 2, cy - 4); a.lineTo (body.getCentreX() - off - 1.5f, cy); a.lineTo (body.getCentreX() - off + 2, cy + 4);
            g.strokePath (a, PathStrokeType (1.5f, PathStrokeType::curved, PathStrokeType::rounded));
            g.setColour (hoverSide > 0 ? th().ink : th().dim);
            Path b; b.startNewSubPath (body.getCentreX() + off - 2, cy - 4); b.lineTo (body.getCentreX() + off + 1.5f, cy); b.lineTo (body.getCentreX() + off - 2, cy + 4);
            g.strokePath (b, PathStrokeType (1.5f, PathStrokeType::curved, PathStrokeType::rounded));
        }
    }
    void mouseDown (const MouseEvent& e) override
    {
        if (paramMenu (ed, *this, e, prm0)) return;
        if (labelStyle) { showList(); return; }
        if (onClick && dotAt (e.position) < 0) { if (textR.expanded (4, 2).contains (e.position)) onClick(); return; }
        if (onPrefix && prefixR.contains (e.position)) { onPrefix(); return; }
        if (const int d = dotAt (e.position); d >= 0) { att.setValueAsCompleteGesture ((float) (d + gLo())); return; }   // click a dot = pick that style
        step (e.position.x < getWidth() / 2.0f || fineMods (e.mods) ? -1 : 1);
    }
    void mouseWheelMove (const MouseEvent&, const MouseWheelDetails& w) override { if (w.deltaY != 0) step (w.deltaY < 0 ? 1 : -1); }
private:
    Rectangle<float> prefixR, textR;   // textR: the drawn name (onClick only reacts there)
    static constexpr float kArrow = 14.0f;
    static constexpr float kDot = 9.0f;
    std::vector<int> groupStart, lastPick;
    int gLo() const { return groupStart.empty() ? 0 : groupStart[(size_t) groupOf (idx)]; }
    int gHi() const { if (groupStart.empty()) return names.size(); const auto g = (size_t) groupOf (idx); return g + 1 < groupStart.size() ? groupStart[g + 1] : names.size(); }
    float dotX0() const { return getWidth() / 2.0f - (gHi() - gLo()) * kDot / 2 + 2.5f; }
    float dotY() const { return getHeight() - 6.5f; }
    int dotAt (Point<float> p) const
    {
        if (p.y < dotY() - 6) return -1;   // dot row: from just above the dots to the bottom edge
        const int i = (int) std::floor ((p.x - dotX0() + (kDot - 4) / 2) / kDot);
        return i >= 0 && i < gHi() - gLo() ? i : -1;
    }
    void step (int d) { const int lo = gLo(), n = gHi() - lo; att.setValueAsCompleteGesture ((float) (lo + (idx - lo + d + n) % n)); }
    void showList()
    {
        PopupMenu m;
        for (int i = 0; i < names.size(); ++i)
        {
            PopupMenu::Item it (names[i]); it.itemID = i + 1; it.isTicked = i == idx;
            if (itemCurve) it.customComponent = new CurveItem (*this, i);   // small name + a drawn curve instead of a description
            else if (i < desc.size()) it.shortcutKeyDescription = desc[i];
            m.addItem (it);
        }
        SafePointer<ModeSwitch> self (this);
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (this).withMinimumWidth (getWidth()),
                         [self] (int r) { if (self != nullptr && r > 0) self->att.setValueAsCompleteGesture ((float) (r - 1)); });
    }
    // popup row: style name (small) + its curve
    struct CurveItem final : PopupMenu::CustomComponent
    {
        CurveItem (ModeSwitch& o, int i) : owner (o), index (i) {}
        void getIdealSize (int& w, int& h) override { w = 128; h = 22; }
        void paint (Graphics& g) override
        {
            const auto& t = owner.th();
            auto r = getLocalBounds().toFloat();
            if (isItemHighlighted()) { g.setColour (t.acc.withAlpha (0.25f)); g.fillRoundedRectangle (r.reduced (2, 1), 3); }
            const bool cur = index == owner.idx;
            g.setColour (cur ? t.acc : t.ink); g.setFont (uiFont (10.0f, cur));
            g.drawText (owner.names[index], r.withTrimmedLeft (8).withWidth (54), Justification::centredLeft);
            owner.itemCurve (g, r.withTrimmedLeft (64).reduced (4, 4), index, cur);
        }
        ModeSwitch& owner; int index;
    };
    friend struct CurveItem;
public:
    std::function<void (Graphics&, Rectangle<float>, int, bool)> itemCurve;   // set to draw a curve per style in the list
private:
    StringArray names, desc; ParameterAttachment att; int idx = 0;
};

// ---------------------------------------------------------------- group toggle for a grouped ModeSwitch (SHAPE: NOISE | VOCAL)
class GroupToggle final : public Component, Themed
{
public:
    GroupToggle (SmplLvlEditor& e, ModeSwitch& s, StringArray n) : Themed (e), sw (s), names (std::move (n))
    { sw.onChange = [this] { repaint(); }; setMouseCursor (MouseCursor::PointingHandCursor); }
    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        Path clip; clip.addRoundedRectangle (r, 4.0f);
        g.saveState(); g.reduceClipRegion (clip);
        const bool vert = getHeight() > getWidth();   // stacked when taller than wide
        const float w = (vert ? r.getHeight() : r.getWidth()) / (float) names.size();
        for (int i = 0; i < names.size(); ++i)
        {
            const auto b = vert ? Rectangle<float> (r.getX(), r.getY() + w * (float) i, r.getWidth(), w)
                                : Rectangle<float> (r.getX() + w * (float) i, r.getY(), w, r.getHeight());
            const bool sel = i == sw.currentGroup();
            g.setColour (sel ? th().acc : th().seg); g.fillRect (b);
            g.setColour (sel ? th().onAcc : th().dim); g.setFont (uiFont (jmin (8.0f, (float) getWidth() / 4.0f), true));
            g.drawText (names[i], b, Justification::centred);
        }
        g.restoreState();
        g.setColour (th().edge); g.drawRoundedRectangle (r, 4.0f, 1.0f * th().lw);
    }
    void mouseDown (const MouseEvent& e) override
    {
        if (paramMenu (ed, *this, e, sw.prm0)) return;
        const bool vert = getHeight() > getWidth();
        sw.pickGroup (jlimit (0, names.size() - 1, (int) (vert ? e.position.y / (float) getHeight() * (float) names.size()
                                                               : e.position.x / (float) getWidth() * (float) names.size())));
    }
private:
    ModeSwitch& sw; StringArray names;
};

// ---------------------------------------------------------------- RES: band tabs (1 | 2) and the LEARN button
class ResTabs final : public Component, Themed
{
public:
    explicit ResTabs (SmplLvlEditor& e) : Themed (e) { setMouseCursor (MouseCursor::PointingHandCursor); }
    int tab = 0;
    std::function<void (int)> onChange;
    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        Path clip; clip.addRoundedRectangle (r, 3.0f);
        g.saveState(); g.reduceClipRegion (clip);
        for (int i = 0; i < 2; ++i)
        {
            const auto b = Rectangle<float> (r.getX() + r.getWidth() / 2 * (float) i, r.getY(), r.getWidth() / 2, r.getHeight());
            g.setColour (i == tab ? th().acc : th().seg); g.fillRect (b);
            g.setColour (i == tab ? th().onAcc : th().dim); g.setFont (uiFont (8.0f, true));
            g.drawText (String (i + 1), b, Justification::centred);
        }
        g.restoreState();
        g.setColour (th().edge); g.drawRoundedRectangle (r, 3.0f, 1.0f * th().lw);
    }
    void mouseDown (const MouseEvent& e) override
    {
        const int t = e.position.x < (float) getWidth() / 2 ? 0 : 1;
        if (t != tab && onChange) onChange (t);
    }
};

class LearnBtn final : public Component, Themed
{
public:
    explicit LearnBtn (SmplLvlEditor& e) : Themed (e) { setMouseCursor (MouseCursor::PointingHandCursor); }
    std::function<bool()> isOn;
    std::function<void()> onClick;
    std::function<String()> label;   // optional text while on
    void paint (Graphics& g) override
    {
        const bool on = isOn && isOn();
        const auto r = Rectangle<float> (0, 0, jmin (64.0f, (float) getWidth() - 2), 15).withCentre (getLocalBounds().toFloat().getCentre());
        const float a = on ? 0.7f + 0.3f * std::cos ((float) Time::getMillisecondCounter() * 0.0063f) : 1.0f;
        g.setColour ((on ? th().acc : th().seg).withMultipliedAlpha (a)); g.fillRoundedRectangle (r, 4);
        if (! on) { g.setColour (th().edge); g.drawRoundedRectangle (r.reduced (0.5f), 4, 1 * th().lw); }
        g.setColour (on ? th().onAcc : th().dim); g.setFont (uiFont (8.5f, true));
        g.drawText (on && label ? label() : String ("LEARN"), r, Justification::centred);
    }
    void mouseDown (const MouseEvent&) override { if (onClick) onClick(); repaint(); }
};

// ---------------------------------------------------------------- LIMIT: pill button (speed cycle / AUTO toggle)
class PillBtn final : public Component, Themed
{
public:
    PillBtn (SmplLvlEditor& e, RangedAudioParameter& p, bool isToggle, StringArray n = {})
        : Themed (e), param (p), toggle (isToggle), names (std::move (n)), att (p, [this] (float v) { val = v; repaint(); }, nullptr)
    { att.sendInitialUpdate(); setMouseCursor (MouseCursor::PointingHandCursor); }
    void paint (Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat().reduced (0.5f);
        const bool on = toggle && val > 0.5f;
        g.setColour (on ? th().acc : th().seg); g.fillRoundedRectangle (r, 3.5f);
        if (! on) { g.setColour (th().edge); g.drawRoundedRectangle (r, 3.5f, 1.0f * th().lw); }
        g.setColour (on ? th().onAcc : toggle ? th().dim : th().ink); g.setFont (uiFont (7.5f, true));
        g.drawText (toggle ? String ("AUTO") : names[jlimit (0, names.size() - 1, roundToInt (val))], r, Justification::centred);
    }
    void mouseDown (const MouseEvent&) override
    {
        const float next = toggle ? (val > 0.5f ? 0.0f : 1.0f) : (float) ((roundToInt (val) + 1) % names.size());
        att.setValueAsCompleteGesture (next);
    }
private:
    RangedAudioParameter& param; bool toggle; StringArray names; float val = 0;
    ParameterAttachment att;
};

// ---------------------------------------------------------------- LIMIT: peak meter with THR (accent) / CEIL (amber) dashes
class LimitMeter final : public Component, Themed
{
public:
    static constexpr float kRange = 48.0f, kBarX = 20.0f, kBarW = 6.0f;
    LimitMeter (SmplLvlEditor& e, RangedAudioParameter& t, RangedAudioParameter& c)
        : Themed (e), thrP (t), ceilP (c),
          thrA (t, [this] (float) { repaint(); }, nullptr), ceilA (c, [this] (float) { repaint(); }, nullptr)
    { setMouseCursor (MouseCursor::UpDownResizeCursor); }
    std::function<float()> level;     // dBFS
    bool showThr = true, showCeil = false;

    void paint (Graphics& g) override
    {
        const float h = (float) getHeight() - 2, y0 = 1;
        auto yOf = [&] (float db) { return y0 + jlimit (0.0f, 1.0f, -db / kRange) * h; };
        const auto bar = Rectangle<float> (kBarX, y0, kBarW, h);
        g.setColour (th().edge); g.fillRoundedRectangle (bar, 2.5f);
        const float lv = level ? level() : -120.0f;
        const double now = Time::getMillisecondCounterHiRes();
        if (lv >= hold || now - holdT > 1500) { hold = lv; holdT = now; }
        if (lv > -kRange) { g.setColour (th().ok); g.fillRoundedRectangle (bar.withTop (yOf (lv)), 2.5f); }
        if (hold > -kRange) { g.setColour (Colours::white); g.fillRect (kBarX, yOf (hold) - 0.75f, kBarW, 1.5f); }
        // scale: tick every 3 dB, label every 6
        g.setFont (uiFont (6.5f));
        for (int d = 0; d <= (int) kRange; d += 3)
        {
            const float y = yOf ((float) -d);
            g.setColour (th().dim.withAlpha (0.7f)); g.fillRect (kBarX + kBarW + 1, y - 0.5f, d % 6 ? 2.0f : 3.5f, 1.0f);
            if (d % 6 == 0) { g.setColour (th().dim); g.drawText (String (-d), Rectangle<float> (kBarX + kBarW + 5, jlimit (0.0f, (float) getHeight() - 7, y - 3.5f), 16, 7), Justification::centredLeft, false); }
        }
        auto handle = [&] (RangedAudioParameter& p, Colour col, const char* name)
        {
            const float db = p.convertFrom0to1 (p.getValue()), y = yOf (db);
            g.setColour (Colours::white.withAlpha (0.6f)); g.fillRoundedRectangle (kBarX - 3, y - 2, kBarW + 6, 4, 1.5f);
            g.setColour (col); g.fillRoundedRectangle (kBarX - 2.5f, y - 1.25f, kBarW + 5, 2.5f, 1.25f);
            g.setFont (uiFont (6.0f)); g.drawText (name, Rectangle<float> (0, y - 7.5f, kBarX - 4, 7), Justification::centredRight, false);
            g.setColour (th().ink); g.setFont (uiFont (6.0f, true)); g.drawText (String (db, 1), Rectangle<float> (0, y - 0.5f, kBarX - 4, 7), Justification::centredRight, false);
        };
        if (showThr) handle (thrP, th().acc, "THR");
        if (showCeil) handle (ceilP, th().warn, "CEIL");
    }
    void mouseDown (const MouseEvent& e) override
    {
        auto yOf = [&] (RangedAudioParameter& p) { return 1 + jlimit (0.0f, 1.0f, -p.convertFrom0to1 (p.getValue()) / kRange) * ((float) getHeight() - 2); };
        drag = nullptr; float best = 1e9f;
        if (showThr) { const float d = std::abs (e.position.y - yOf (thrP)); if (d < best) { best = d; drag = &thrA; dragP = &thrP; } }
        if (showCeil) { const float d = std::abs (e.position.y - yOf (ceilP)); if (d < best) { best = d; drag = &ceilA; dragP = &ceilP; } }
        if (drag == nullptr || best > 10) { drag = nullptr; return; }
        startDb = dragP->convertFrom0to1 (dragP->getValue()); drag->beginGesture();
    }
    void mouseDrag (const MouseEvent& e) override
    {
        if (drag == nullptr) return;
        const float k = kRange / ((float) getHeight() - 2) * (fineMods (e.mods) ? 0.25f : 1.0f);
        drag->setValueAsPartOfGesture (jlimit (-kRange, 0.0f, startDb - (float) e.getDistanceFromDragStartY() * k));
    }
    void mouseUp (const MouseEvent&) override { if (drag != nullptr) drag->endGesture(); drag = nullptr; }
    void mouseDoubleClick (const MouseEvent& e) override
    {
        mouseDown (e);
        if (drag == nullptr) return;
        drag->setValueAsPartOfGesture (dragP->convertFrom0to1 (dragP->getDefaultValue())); drag->endGesture(); drag = nullptr;
    }
private:
    RangedAudioParameter& thrP; RangedAudioParameter& ceilP;
    ParameterAttachment thrA, ceilA;
    ParameterAttachment* drag = nullptr; RangedAudioParameter* dragP = nullptr;
    float startDb = 0, hold = -120; double holdT = 0;
};

// ---------------------------------------------------------------- TUNE key picker (popover under the key / scale label)
// click a key: root; right-click a key: exclude / include it; click the mark above a key: bias none / up / down;
// the scale row resets the exclusions and the marks
class KeyPicker final : public Component, Themed
{
public:
    KeyPicker (SmplLvlEditor& e, AudioProcessorValueTreeState& s)
        : Themed (e), keyP (*s.getParameter (ids::tuneKey)), scaleP (*s.getParameter (ids::tuneScale))
    {
        auto rp = [this] (float) { repaint(); };
        atts.push_back (std::make_unique<ParameterAttachment> (keyP, rp, nullptr));
        atts.push_back (std::make_unique<ParameterAttachment> (scaleP, rp, nullptr));
        for (int i = 0; i < 12; ++i)
        {
            noteP[(size_t) i] = s.getParameter (ids::tuneNote (i)); biasP[(size_t) i] = s.getParameter (ids::tuneBias (i));
            atts.push_back (std::make_unique<ParameterAttachment> (*noteP[(size_t) i], rp, nullptr));
            atts.push_back (std::make_unique<ParameterAttachment> (*biasP[(size_t) i], rp, nullptr));
        }
        setSize (kW, kH);
        setWantsKeyboardFocus (true);
    }
    static constexpr int kW = 322, kH = 164;

    void paint (Graphics& g) override
    {
        static const char* nm[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        const auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (th().panel); g.fillRoundedRectangle (r, 10);
        g.setColour (th().edge); g.drawRoundedRectangle (r, 10, 1 * th().lw);
        const int key = curKey(), sc = curScale();
        auto paintKey = [&] (int pc, bool black)
        {
            const auto kr = keyRect (pc);
            const bool inS = inScale (pc, key, sc), on = inS && noteOn (pc), sel = pc == key && on;
            Colour fill = black ? th().well : th().ctl, txt = th().dim;
            if (on) { fill = fill.interpolatedWith (th().acc, black ? 0.28f : 0.25f); txt = th().ink; }
            if (inS && ! on) { fill = th().sub; txt = th().dim.withAlpha (0.45f); }
            if (sel) { fill = th().acc; txt = th().onAcc; }
            g.setColour (fill); g.fillRoundedRectangle (kr, black ? 3.0f : 4.0f);
            g.setColour (th().edge.darker (0.4f)); g.drawRoundedRectangle (kr, black ? 3.0f : 4.0f, 1 * th().lw);
            g.setColour (txt); g.setFont (uiFont (black ? 9.0f : 11.0f));
            const auto tr = kr.withTrimmedTop (kr.getHeight() - (black ? 14.0f : 18.0f));
            g.drawText (nm[pc], tr, Justification::centred);
            if (inS && ! on) g.drawLine (tr.getCentreX() - 6, tr.getCentreY(), tr.getCentreX() + 6, tr.getCentreY(), 1);
            if (on)
            {
                const auto mr = markRect (pc); const int b = bias (pc);
                if (b != 0) { g.setColour (th().acc); g.fillRoundedRectangle (mr, 3); }
                g.setColour (b != 0 ? th().onAcc : th().dim); g.setFont (uiFont (11.0f, b != 0));
                g.drawText (b == 1 ? String (CharPointer_UTF8 ("\xe2\x86\x92")) : b == 2 ? String (CharPointer_UTF8 ("\xe2\x86\x90")) : String (CharPointer_UTF8 ("\xc2\xb7")), mr, Justification::centred);
            }
        };
        for (int pc : kWhite) paintKey (pc, false);
        for (int pc : kBlack) paintKey (pc, true);
        static const char* sn[] = { "CHROMATIC", "MAJOR", "MINOR" };
        const auto sr = scaleRow();
        g.setColour (th().edge); g.drawRoundedRectangle (sr, 5, 1 * th().lw);
        for (int i = 0; i < 3; ++i)
        {
            const auto c = segRect (i);
            if (i == sc) { g.setColour (th().acc); g.fillRoundedRectangle (c.reduced (1), 4); }
            g.setColour (i == sc ? th().onAcc : th().dim); g.setFont (uiFont (10.0f, true));
            g.drawText (sn[i], c, Justification::centred);
        }
    }

    void mouseDown (const MouseEvent& e) override
    {
        const auto p = e.position;
        for (int i = 0; i < 3; ++i) if (segRect (i).contains (p))
        {
            setP (scaleP, (float) i);
            for (int k = 0; k < 12; ++k) { setP (*noteP[(size_t) k], 1.0f); setP (*biasP[(size_t) k], 0.0f); }
            return;
        }
        const int key = curKey(), sc = curScale();
        for (int pass = 0; pass < 2; ++pass)   // marks first, then black keys over white
            for (int pc : pass == 0 ? kAll : kHit)
            {
                if (pass == 0)
                {
                    if (! (inScale (pc, key, sc) && noteOn (pc)) || ! markRect (pc).contains (p)) continue;
                    setP (*biasP[(size_t) pc], (float) ((bias (pc) + 1) % 3)); return;
                }
                if (! keyRect (pc).contains (p)) continue;
                if (e.mods.isPopupMenu()) { if (inScale (pc, key, sc)) setP (*noteP[(size_t) pc], noteOn (pc) ? 0.0f : 1.0f); }
                else setP (keyP, (float) pc);
                return;
            }
    }
    bool keyPressed (const KeyPress& k) override { if (k == KeyPress::escapeKey) { close(); return true; } return false; }
    void inputAttemptWhenModal() override { close(); }

    static void open (SmplLvlEditor& ed, Component& anchor, AudioProcessorValueTreeState& s)
    {
        auto* kp = new KeyPicker (ed, s);
        ed.valueEntry.reset (kp);
        const auto a = ed.getLocalArea (&anchor, anchor.getLocalBounds());
        const float sc = anchor.getWidth() > 0 ? (float) a.getWidth() / (float) anchor.getWidth() : 1.0f;
        const int w = roundToInt (kW * sc), h = roundToInt (kH * sc);
        auto x = jlimit (4, jmax (4, ed.getWidth() - w - 4), a.getCentreX() - w / 2);
        auto y = a.getBottom() + 2; if (y + h > ed.getHeight() - 4) y = jmax (4, a.getY() - h - 2);
        kp->setTransform (AffineTransform::scale (sc).translated ((float) x, (float) y));
        ed.addAndMakeVisible (kp);
        kp->enterModalState (true, nullptr, false);
    }

private:
    static constexpr int kWhite[7] = { 0, 2, 4, 5, 7, 9, 11 }, kBlack[5] = { 1, 3, 6, 8, 10 };
    static constexpr int kAll[12] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 }, kHit[12] = { 1, 3, 6, 8, 10, 0, 2, 4, 5, 7, 9, 11 };
    static constexpr float kPad = 14, kMarkH = 16, kWhiteW = 40, kWhiteH = 94, kBlackW = 26, kBlackH = 56;
    static int whiteIndex (int pc) { for (int i = 0; i < 7; ++i) if (kWhite[i] == pc) return i; return -1; }
    static bool isBlack (int pc) { return whiteIndex (pc) < 0; }
    Rectangle<float> keyRect (int pc) const
    {
        const float top = kPad + kMarkH + 2;
        if (! isBlack (pc)) return { kPad + whiteIndex (pc) * (kWhiteW + 2), top, kWhiteW, kWhiteH };
        const int left = whiteIndex (pc - 1);   // a black key sits over the gap after the white key below it
        return { kPad + (left + 1) * (kWhiteW + 2) - 1 - kBlackW / 2, top, kBlackW, kBlackH };
    }
    Rectangle<float> markRect (int pc) const { const auto k = keyRect (pc); return { k.getCentreX() - 10, kPad, 20, kMarkH }; }
    Rectangle<float> scaleRow() const { return { kPad, kPad + kMarkH + 2 + kWhiteH + 10, kW - 2 * kPad, 24 }; }
    Rectangle<float> segRect (int i) const { const auto r = scaleRow(); return r.withWidth (r.getWidth() / 3).withX (r.getX() + i * r.getWidth() / 3); }
    static bool inScale (int pc, int key, int sc)
    {
        static constexpr int maj[] = { 0, 2, 4, 5, 7, 9, 11 }, mnr[] = { 0, 2, 3, 5, 7, 8, 10 };
        if (sc == 0) return true;
        const int d = ((pc - key) % 12 + 12) % 12;
        for (int s : (sc == 1 ? maj : mnr)) if (s == d) return true;
        return false;
    }
    int curKey() const { return jlimit (0, 11, roundToInt (keyP.convertFrom0to1 (keyP.getValue()))); }
    int curScale() const { return jlimit (0, 2, roundToInt (scaleP.convertFrom0to1 (scaleP.getValue()))); }
    bool noteOn (int pc) const { return noteP[(size_t) pc]->getValue() > 0.5f; }
    int bias (int pc) const { auto* p = biasP[(size_t) pc]; return jlimit (0, 2, roundToInt (p->convertFrom0to1 (p->getValue()))); }
    static void setP (RangedAudioParameter& p, float v) { p.beginChangeGesture(); p.setValueNotifyingHost (p.convertTo0to1 (v)); p.endChangeGesture(); }
    void close()
    {
        exitModalState (0);
        MessageManager::callAsync ([sp = Component::SafePointer<SmplLvlEditor> (&ed), me = this] { if (sp != nullptr && sp->valueEntry.get() == me) sp->valueEntry.reset(); });
    }

    RangedAudioParameter &keyP, &scaleP;
    std::array<RangedAudioParameter*, 12> noteP {}, biasP {};
    std::vector<std::unique_ptr<ParameterAttachment>> atts;
};

// ---------------------------------------------------------------- per-module delta button (one choice parameter for all)
class DeltaBtn final : public Component, Themed
{
public:
    // lit while the delta in effect is this one (polled by the editor's timer: the per-module params and the old list both count)
    DeltaBtn (SmplLvlEditor& e, std::function<int()> getDelta, std::function<void (int)> setDelta, int value)
        : Themed (e), mine (value), get (std::move (getDelta)), set (std::move (setDelta))
    { sync(); setMouseCursor (MouseCursor::PointingHandCursor); }
    void sync() { const bool n = get() == mine; if (n != on) { on = n; repaint(); } }
    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (on ? th().acc : th().seg); g.fillRoundedRectangle (r, 5);
        g.setColour (on ? th().acc : th().edge); g.drawRoundedRectangle (r, 5, 1 * th().lw);
        g.setColour (on ? th().onAcc : th().dim); g.setFont (uiFont (10.5f, true));
        g.drawText (String::fromUTF8 ("\xce\x94"), r, Justification::centred);
    }
    void mouseDown (const MouseEvent&) override { set (on ? 0 : mine); sync(); }
private:
    int mine; std::function<int()> get; std::function<void (int)> set; bool on = false;
};

// ---------------------------------------------------------------- module power: round toggle under the title (lit = on)
class PowerToggle final : public Component, Themed
{
public:
    RangedAudioParameter* prm0;
    PowerToggle (SmplLvlEditor& e, RangedAudioParameter& p)
        : Themed (e), prm0 (&p), att (p, [this] (float v) { on = v > 0.5f; repaint(); if (onChange) onChange(); }, nullptr)
    { setMouseCursor (MouseCursor::PointingHandCursor); }
    std::function<void()> onChange, onTurnedOff;
    bool on = true;
    float rad = 10;
    void init() { att.sendInitialUpdate(); }
    void paint (Graphics& g) override
    {
        const auto c = getLocalBounds().toFloat().getCentre();
        const float k = rad / 10;
        if (on) { g.setColour (th().acc.withAlpha (0.35f)); g.fillEllipse (c.x - rad - 2.5f, c.y - rad - 2.5f, 2 * rad + 5, 2 * rad + 5); }
        g.setColour (on ? th().acc : th().seg); g.fillEllipse (c.x - rad, c.y - rad, 2 * rad, 2 * rad);
        g.setColour (on ? th().acc : th().edge); g.drawEllipse (c.x - rad + 0.5f, c.y - rad + 0.5f, 2 * rad - 1, 2 * rad - 1, 1 * th().lw);
        Path p;   // power symbol
        p.addCentredArc (c.x, c.y + 0.5f * k, 5 * k, 5 * k, 0, MathConstants<float>::pi * 0.22f, MathConstants<float>::pi * 1.78f, true);
        p.startNewSubPath (c.x, c.y - 6 * k); p.lineTo (c.x, c.y - 0.5f * k);
        g.setColour (on ? th().onAcc : th().dim);
        g.strokePath (p, PathStrokeType (1.8f * jmax (0.8f, k), PathStrokeType::curved, PathStrokeType::rounded));
    }
    void mouseDown (const MouseEvent& e) override
    {
        if (paramMenu (ed, *this, e, prm0)) return;
        const bool turningOff = on;
        att.setValueAsCompleteGesture (on ? 0.0f : 1.0f);
        if (turningOff && onTurnedOff) onTurnedOff();
    }
private:
    ParameterAttachment att;
};

// ---------------------------------------------------------------- EQ band: up/down slider, 0 dB in the middle
class BiSlider final : public Component, Themed
{
public:
    BiSlider (SmplLvlEditor& e, RangedAudioParameter& p, String lbl, bool unipolar = false)
        : Themed (e), param (p), label (std::move (lbl)), uni (unipolar), att (p, [this] (float v) { db = v; repaint(); }, nullptr)
    { att.sendInitialUpdate(); setMouseCursor (MouseCursor::UpDownResizeCursor); }

    void paint (Graphics& g) override
    {
        const auto tr = track();
        const float n = param.convertTo0to1 (db), cy = tr.getBottom() - tr.getHeight() * n, mid = uni ? tr.getBottom() : tr.getCentreY();
        g.setColour (th().edge); g.fillRoundedRectangle (tr, 2);
        if (! uni) { g.setColour (th().dim); g.fillRect (tr.getCentreX() - 6, mid - 0.5f, 12.0f, 1.0f); }
        g.setColour (th().acc); g.fillRect (tr.getX(), jmin (cy, mid), tr.getWidth(), std::abs (cy - mid));
        auto cap = Rectangle<float> (tr.getCentreX() - capW / 2, cy - 5, capW, 10);
        g.setGradientFill (ColourGradient (th().knobA, 0, cap.getY(), th().knobB, 0, cap.getBottom(), false));
        g.fillRoundedRectangle (cap, 3); g.setColour (th().edge); g.drawRoundedRectangle (cap, 3, 1 * th().lw);
        g.setColour (th().dim); g.setFont (uiFont (getWidth() < 18 ? 6.0f : 7.0f));
        g.drawFittedText (label, Rectangle<float> (0, tr.getBottom() + 6, (float) getWidth(), 10).toNearestInt(), Justification::centred, 1, 0.7f);
    }
    void mouseDown (const MouseEvent& e) override { if (paramMenu (ed, *this, e, &param)) return; att.beginGesture(); y0 = e.position.y; n0 = param.convertTo0to1 (db); }
    void mouseDrag (const MouseEvent& e) override
    {
        if (e.mods.isPopupMenu()) return;
        float n = n0 + (y0 - e.position.y) / (track().getHeight() * (fineMods (e.mods) ? 4.0f : 1.0f));
        if (! uni && std::abs (n - 0.5f) < 0.015f) n = 0.5f;   // gentle snap at 0 dB
        att.setValueAsPartOfGesture (param.convertFrom0to1 (jlimit (0.0f, 1.0f, n)));
    }
    void mouseUp (const MouseEvent& e) override { if (! e.mods.isPopupMenu()) att.endGesture(); }
    void mouseDoubleClick (const MouseEvent&) override { att.setValueAsCompleteGesture (param.convertFrom0to1 (param.getDefaultValue())); }
    void mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w) override
    { const float dy = w.deltaY != 0 ? w.deltaY : w.deltaX; if (dy == 0) return; const auto& r = param.getNormalisableRange();
      if (r.end - r.start > 1000) { att.setValueAsCompleteGesture (r.convertFrom0to1 (jlimit (0.0f, 1.0f, r.convertTo0to1 (db) + (dy > 0 ? 0.02f : -0.02f) * (fineMods (e.mods) ? 0.2f : 1.0f)))); return; }
      att.setValueAsCompleteGesture (jlimit (r.start, r.end, db + (dy > 0 ? 1.0f : -1.0f) * (uni ? 2.5f : 0.5f) * (fineMods (e.mods) ? 0.2f : 1.0f))); }

private:
    Rectangle<float> track() const { return { getWidth() / 2.0f - 2, getHeight() / 2.0f - trackLen / 2, 4, trackLen }; }
public:
    float trackLen = 56;
private:
    RangedAudioParameter& param; String label; bool uni; ParameterAttachment att; float db = 0, y0 = 0, n0 = 0;
public:
    float capW = 18;
};

// ---------------------------------------------------------------- small text readout (LEVEL gain, EQ bands)
// TUNE: the note being sung, and where it sits against that note (+-50 cents): grey = input, accent = corrected
class PitchMeter final : public Component, Themed
{
public:
    explicit PitchMeter (SmplLvlEditor& e) : Themed (e) { setInterceptsMouseClicks (false, false); }
    std::function<float()> hz, corr;   // detected Hz (0 = no pitch), correction in cents
    void paint (Graphics& g) override
    {
        static const char* nm[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        auto r = getLocalBounds().toFloat(); const auto top = r.removeFromTop (13);
        const float x0 = r.getX() + 10, x1 = r.getRight() - 10, y = r.getCentreY(), mid = (x0 + x1) / 2, half = (x1 - x0) / 2;
        g.setColour (th().well); g.fillRoundedRectangle (x0 - 2, y - 2, x1 - x0 + 4, 4, 2);
        g.setColour (th().dim); g.fillRect (Rectangle<float> (mid - 0.75f, y - 6, 1.5f, 12));
        g.setFont (uiFont (11.0f, true));
        const float f = hz ? hz() : 0.0f;
        if (f <= 0) { g.setColour (th().dim); g.drawText (String (CharPointer_UTF8 ("\xe2\x80\x93")), top, Justification::centred); return; }
        const double mi = 69 + 12 * std::log2 (f / 440.0), mo = mi + (corr ? corr() : 0.0f) / 100.0; const int nn = (int) std::lround (mo);
        g.setColour (th().ink); g.drawText (String (nm[(nn % 12 + 12) % 12]) + String (nn / 12 - 1), top, Justification::centred);
        auto x = [&] (double m) { return mid + (float) jlimit (-1.0, 1.0, (m - nn) * 2) * half; };
        g.setColour (th().dim); g.fillEllipse (x (mi) - 3, y - 3, 6, 6);
        g.setColour (th().acc); g.fillEllipse (x (mo) - 3.5f, y - 3.5f, 7, 7);
    }
};

class Readout final : public Component, Themed
{
public:
    explicit Readout (SmplLvlEditor& e) : Themed (e) { setInterceptsMouseClicks (false, false); }
    std::function<String()> text;
    std::function<StringArray()> cols; std::vector<float> colX;   // optional: one value centred over each x (EQ: one per fader)
    bool dim = false, style = false;   // style: same look as a module's style name
    float fontSize = 0;                // > 0: bold at this size
    float plainSize = 0;               // > 0: regular weight at this size (captions)
    void paint (Graphics& g) override
    {
        g.setColour (dim ? th().dim : th().ink); g.setFont (fontSize > 0 ? uiFont (fontSize, true) : plainSize > 0 ? uiFont (plainSize) : style ? uiFont (15.0f) : uiFont (dim ? 11.0f : 12.0f, ! dim));
        if (cols)
        {
            const auto v = cols();
            for (int i = 0; i < v.size() && i < (int) colX.size(); ++i)
            {   // digits centred on the fader; a +/- sign hangs to their left
                String num = v[i]; String sign;
                if (num.startsWithChar ('+') || num.startsWithChar ('-')) { sign = num.substring (0, 1); num = num.substring (1); }
                const float w = GlyphArrangement::getStringWidth (g.getCurrentFont(), num), x = colX[(size_t) i] - w / 2;
                g.drawText (num, Rectangle<float> (x, 0, w + 2, (float) getHeight()), Justification::centredLeft, false);
                if (sign.isNotEmpty()) g.drawText (sign, Rectangle<float> (x - 15, 0, 14, (float) getHeight()), Justification::centredRight, false);
            }
            return;
        }
        g.drawText (text ? text() : String(), getLocalBounds(), Justification::centred);
    }
};

// ---------------------------------------------------------------- shared spectrum: input fill, output line, one tonal-change line
class Spectrum final : public Component, Themed
{
public:
    static constexpr int kOrder = 13, N = 1 << kOrder;   // 8192-point FFT (5.9 Hz bins at 48 kHz)
    explicit Spectrum (SmplLvlEditor& e) : Themed (e), fft (kOrder), win ((size_t) N, juce::dsp::WindowingFunction<float>::hann, false)
    {
        setInterceptsMouseClicks (true, false);   // only on the RES handles / LEARN marker (hitTest)
        lacc.assign ((size_t) N / 2 + 1, 0);
        ringIn.assign ((size_t) N, 0); ringOut.assign ((size_t) N, 0); data.assign ((size_t) N * 2, 0);
        for (auto* m : { &magIn, &magOut }) m->assign ((size_t) N / 2 + 1, -120.0);
        cumIn.assign ((size_t) N / 2 + 2, 0); cumOut.assign ((size_t) N / 2 + 2, 0);
    }
    std::function<double (double)> tonal;   // dB of the combined tonal processing at f
    String zoomLabel;
    double sr = 48000, wantLo = 20, wantHi = 20000;
    bool flatLine = false;

    void push (const float* in, const float* out, int n)
    {
        for (int i = 0; i < n; ++i) { ringIn[(size_t) wpos] = in[i]; ringOut[(size_t) wpos] = out[i]; wpos = (wpos + 1) % N; }
        pushed += n;
    }

    // ---- RES overlay: both bands (the selected one in full), live cut, max range dashed; LEARN marker
    struct ResView { bool show = false; int cur = 0; float hz[2] {}, q[2] {}, range[2] {}, gr[2] {}; float sug = 0; };
    ResView res;
    std::function<void (int)> onResPick;
    std::function<void (int, float)> onResHz, onResQ;
    std::function<void (int, bool)> onResGesture;
    // ---- DE-ESS band: shaded lo..hi, edges draggable (edge 0 lo, 1 hi)
    struct DsView { bool show = false; float lo = 4000, hi = 14000; } ds;
    std::function<void (int, float)> onDsHz; std::function<void (int, bool)> onDsGesture;
    int dsEdge (float x) const { if (! ds.show) return -1; const float a = std::abs (x - xHz (ds.lo)), b = std::abs (x - xHz (ds.hi)); return jmin (a, b) > 6 ? -1 : (a <= b ? 0 : 1); }
    int dsDrag = -1;
    std::function<void()> onSugClick;

    // ---- LEARN: long-term input spectrum (signal above -50 dBFS); peak = most prominent 1/6 oct over its octave, 150 Hz..10 kHz
    int learnBand = -1; float learnSug = 0;
    std::function<void (int, float)> onLearned;
    void startLearn (int b, float avoidHz) { learnBand = b; learnAvoid = avoidHz; std::fill (lacc.begin(), lacc.end(), 0.0); learnN = 0; learnSug = 0; }
    void stopLearn() { learnBand = -1; learnSug = 0; }

    bool hitTest (int x, int y) override { return dsEdge ((float) x) >= 0 || res.show && (bandAt ((float) x, (float) y, 9) >= 0 || onSug ((float) x, (float) y)); }
    void mouseMove (const MouseEvent& e) override { setMouseCursor (hitTest (e.x, e.y) ? MouseCursor::PointingHandCursor : MouseCursor::NormalCursor); }
    void mouseDown (const MouseEvent& e) override
    {
        dsDrag = dsEdge (e.position.x);
        if (dsDrag >= 0) { if (onDsGesture) onDsGesture (dsDrag, true); return; }
        if (onSug (e.position.x, e.position.y)) { if (onSugClick) onSugClick(); return; }
        dragBand = bandAt (e.position.x, e.position.y, 9);
        if (dragBand < 0) return;
        if (onResPick) onResPick (dragBand);
        if (onResGesture) onResGesture (dragBand, true);
    }
    void mouseDrag (const MouseEvent& e) override { if (dsDrag >= 0) { if (onDsHz) onDsHz (dsDrag, (float) hzX (e.position.x)); return; } if (dragBand >= 0 && onResHz) onResHz (dragBand, (float) jlimit (80.0, 12000.0, hzX (e.position.x))); }
    void mouseUp (const MouseEvent&) override { if (dsDrag >= 0) { if (onDsGesture) onDsGesture (dsDrag, false); dsDrag = -1; return; } if (dragBand >= 0 && onResGesture) onResGesture (dragBand, false); dragBand = -1; }
    void mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w) override
    {
        const int b = bandAt (e.position.x, e.position.y, 30);
        const float dy = w.deltaY != 0 ? w.deltaY : w.deltaX;
        if (b >= 0 && dy != 0 && onResQ) onResQ (b, (dy > 0) != w.isReversed ? 1.1f : 1.0f / 1.1f);
    }

    void analyse()
    {
        auto run = [&] (const std::vector<float>& ring, std::vector<double>& mag, std::vector<double>& cum)
        {
            for (int i = 0; i < N; ++i) data[(size_t) i] = ring[(size_t) ((wpos + i) % N)];
            win.multiplyWithWindowingTable (data.data(), (size_t) N);
            fft.performFrequencyOnlyForwardTransform (data.data(), true);
            for (int k = 1; k <= N / 2; ++k)
            {
                const double db = 20 * std::log10 (data[(size_t) k] / (N / 4.0) + 1e-7);
                double& m = mag[(size_t) k];
                m = db > m ? m * 0.4 + db * 0.6 : m * 0.85 + db * 0.15;   // fast rise, slower fall
            }
            cum[0] = 0;
            for (int k = 0; k <= N / 2; ++k) cum[(size_t) k + 1] = cum[(size_t) k] + std::pow (10.0, mag[(size_t) jmax (1, k)] / 10);
        };
        run (ringIn, magIn, cumIn);
        if (learnBand >= 0 && pushed > 0)   // data[] holds the input frame's magnitudes here
        {
            const int m = jmin (pushed, N);
            double e = 0;
            for (int i = 1; i <= m; ++i) { const float v = ringIn[(size_t) ((wpos - i + N) % N)]; e += (double) v * v; }
            if (10 * std::log10 (e / m + 1e-20) > -50)
            {
                for (int k = 1; k <= N / 2; ++k) { const double a = data[(size_t) k] / (N / 4.0); lacc[(size_t) k] += a * a * m; }
                learnN += m;
            }
            if (learnBand == kShapeLearn)
            {
                if (learnN >= 3.0 * sr) { stopLearn(); int t; float lo, hi; shapeFit (t, lo, hi); if (onShapeLearned) onShapeLearned (t, lo, hi); }
                pushed = 0; run (ringOut, magOut, cumOut); repaint(); return;
            }
            learnSug = pickPeak();
            if (learnN >= 3.0 * sr) { const int b = learnBand; const float hz = learnSug; stopLearn(); if (hz > 0 && onLearned) onLearned (b, hz); }
        }
        pushed = 0;
        run (ringOut, magOut, cumOut);
        // glide toward the wanted zoom range
        repaint();
    }

    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (th().well); g.fillRoundedRectangle (r, 8);
        const float W = r.getWidth(), H = r.getHeight(), x0 = r.getX(), y0 = r.getY();
        auto F = [&] (float x) { return z0 * std::pow (z1 / z0, (double) (x - x0) / W); };
        auto X = [&] (double f) { return x0 + (float) (std::log (f / z0) / std::log (z1 / z0)) * W; };
        auto Y = [&] (double db) { return y0 + H - 10 - (float) ((db + 90) / 78) * (H - 16); };
        auto Yc = [&] (double db) { return y0 + H / 2 - (float) (db / 15) * (H / 2 - 12); };

        g.setFont (uiFont (9.5f));
        for (double f : { 20.0, 30.0, 50.0, 100.0, 200.0, 300.0, 500.0, 1000.0, 2000.0, 3000.0, 5000.0, 10000.0, 20000.0 })
        {
            const float x = X (f); if (x < x0 + 8 || x > x0 + W - 8) continue;
            g.setColour (th().ink.withAlpha (0.06f)); g.fillRect (x, y0, 1.0f, H - 12);
            g.setColour (th().dim); g.drawText (f >= 1000 ? String (f / 1000, 0) + "k" : String ((int) f), Rectangle<float> (x - 16, y0 + H - 12, 32, 11), Justification::centred);
        }
        // +/- gain scale of the tonal-change line
        g.setFont (uiFont (9.0f));
        for (int d : { 12, 6, 0, -6, -12 })
        {
            const float y = Yc (d);
            g.setColour (th().ink.withAlpha (d == 0 ? 0.12f : 0.06f)); g.fillRect (x0 + 26, y - 0.5f, W - 26, d == 0 ? 1.5f : 1.0f);
            g.setColour (th().dim); g.drawText ((d > 0 ? "+" : "") + String (d), Rectangle<float> (x0 + 2, y - 6, 20, 12), Justification::centredRight);
        }
        Path in, out, tl;
        for (float x = x0; x <= x0 + W; x += 1.5f)
        {
            const double f = F (x);
            const float yi = Y (level (f, magIn, cumIn)), yo = Y (level (f, magOut, cumOut));
            if (x == x0) { in.startNewSubPath (x, yi); out.startNewSubPath (x, yo); } else { in.lineTo (x, yi); out.lineTo (x, yo); }
            const float yt = Yc (flatLine || ! tonal ? 0.0 : jlimit (-15.0, 15.0, tonal (f)));
            if (x == x0) tl.startNewSubPath (x, yt); else tl.lineTo (x, yt);
        }
        Path fill (in); fill.lineTo (x0 + W, y0 + H); fill.lineTo (x0, y0 + H); fill.closeSubPath();
        g.setColour (th().ink.withAlpha (th().hc ? 0.3f : 0.11f)); g.fillPath (fill);
        g.setColour (th().ink); g.strokePath (out, PathStrokeType (th().hc ? 2.0f : 1.3f));
        Path tf (tl); tf.lineTo (x0 + W, Yc (0)); tf.lineTo (x0, Yc (0)); tf.closeSubPath();
        g.setColour (th().acc.withAlpha (0.08f)); g.fillPath (tf);
        g.setColour (th().acc); g.strokePath (tl, PathStrokeType (th().hc ? 2.5f : 2.0f, PathStrokeType::curved, PathStrokeType::rounded));

        if (res.show) paintRes (g, X, Yc, F, y0);
        if (ds.show)
        {
            const auto pr = plot(); const float a = xHz (ds.lo), b = xHz (ds.hi);
            g.setColour (th().acc.withAlpha (0.12f)); g.fillRect (a, pr.getY(), b - a, pr.getHeight());
            g.setColour (th().acc); g.fillRect (a - 1, pr.getY(), 2.0f, pr.getHeight()); g.fillRect (b - 1, pr.getY(), 2.0f, pr.getHeight());
            g.setFont (uiFont (8.0f));
            g.drawText (String (ds.lo / 1000, 1) + "k", Rectangle<float> (a + 3, pr.getY() + 3, 36, 10), Justification::centredLeft);
            g.drawText (String (ds.hi / 1000, 1) + "k", Rectangle<float> (b - 39, pr.getY() + 3, 36, 10), Justification::centredRight);
        }

        // legend: bottom-right, on a translucent pill
        g.setFont (uiFont (9.0f));
        struct It { const char* t; Colour c; float h; };
        const It items[] = { { "input", th().ink.withAlpha (0.25f), 6 }, { "output", th().ink, 2 }, { "tonal change", th().acc, 2 } };
        float lw = 16 + 2 * 14;
        for (auto& it : items) lw += 17 + GlyphArrangement::getStringWidth (g.getCurrentFont(), it.t);
        const Rectangle<float> pill (x0 + W - 8 - lw, y0 + 132, lw, 15);
        g.setColour (th().well.withAlpha (0.8f)); g.fillRoundedRectangle (pill, 5);
        float lx = pill.getX() + 8;
        for (auto& it : items)
        {
            g.setColour (it.c); g.fillRoundedRectangle (lx, pill.getCentreY() - it.h / 2, 12, it.h, 1.0f);
            const float tw = GlyphArrangement::getStringWidth (g.getCurrentFont(), it.t);
            g.setColour (th().dim); g.drawText (it.t, Rectangle<float> (lx + 17, pill.getY(), tw + 2, pill.getHeight()), Justification::centredLeft, false);
            lx += 17 + tw + 14;
        }
    }

private:
    Rectangle<float> plot() const { return getLocalBounds().toFloat().reduced (0.5f); }
    float xHz (double f) const { const auto r = plot(); return r.getX() + (float) (std::log (f / z0) / std::log (z1 / z0)) * r.getWidth(); }
    double hzX (float x) const { const auto r = plot(); return z0 * std::pow (z1 / z0, (double) (x - r.getX()) / r.getWidth()); }
    float ycDb (double db) const { const auto r = plot(); return r.getY() + r.getHeight() / 2 - (float) (db / 15) * (r.getHeight() / 2 - 12); }
    int bandAt (float x, float y, float tol) const
    {
        int best = -1; float bd = tol;
        for (int b : { res.cur, 1 - res.cur })
        {
            const float d = tol > 20 ? std::abs (x - xHz (res.hz[b])) : std::hypot (x - xHz (res.hz[b]), y - ycDb (-res.gr[b]));
            if (d < bd) { bd = d; best = b; }
        }
        return best;
    }
    bool onSug (float x, float y) const { return res.show && res.sug > 0 && std::abs (x - xHz (res.sug)) < 9 && y < plot().getY() + 18; }

    template <typename FX, typename FY, typename FF>
    void paintRes (Graphics& g, FX X, FY Yc, FF F, float y0)
    {
        for (int b : { 1 - res.cur, res.cur })
        {
            const float al = b == res.cur ? 1.0f : 0.4f;
            const double hz = res.hz[b], half = std::asinh (1.0 / (2.0 * res.q[b])) / std::log (2.0), ext = 2.6 * half;
            const float xa = X (hz * std::pow (2.0, -ext)), xb = X (hz * std::pow (2.0, ext));
            auto curve = [&] (double d)
            {
                Path p;
                for (float x = xa; x <= xb + 1; x += 1.5f)
                {
                    const double u = std::log2 (F (jmin (x, xb)) / hz) / half;
                    const float y = Yc (-d * std::exp (-0.69 * u * u));
                    if (x == xa) p.startNewSubPath (x, y); else p.lineTo (x, y);
                }
                return p;
            };
            if (res.range[b] > 0.05f)
            {
                Path dashed; const float dl[] = { 3.0f, 3.0f };
                PathStrokeType (1.0f).createDashedStroke (dashed, curve (res.range[b]), dl, 2);
                g.setColour (th().acc.withAlpha (0.55f * al)); g.fillPath (dashed);
            }
            if (res.gr[b] > 0.02f)
            {
                const Path c = curve (res.gr[b]);
                Path f (c); f.lineTo (xb, Yc (0)); f.lineTo (xa, Yc (0)); f.closeSubPath();
                g.setColour (th().acc.withAlpha (0.18f * al)); g.fillPath (f);
                g.setColour (th().acc.withAlpha (al)); g.strokePath (c, PathStrokeType (1.6f));
            }
            const float hx = X (hz), hy = Yc (-res.gr[b]);
            g.setColour (th().acc.withAlpha (al)); g.fillEllipse (hx - 6.5f, hy - 6.5f, 13, 13);
            g.setColour (th().onAcc.withAlpha (al)); g.setFont (uiFont (8.0f, true));
            g.drawText (String (b + 1), Rectangle<float> (hx - 6.5f, hy - 6.5f, 13, 13), Justification::centred);
        }
        if (res.sug > 0)
        {
            const float x = X (res.sug);
            Path t; t.addTriangle (x - 4.5f, y0 + 3, x + 4.5f, y0 + 3, x, y0 + 9.5f);
            g.setColour (th().ink); g.fillPath (t);
            g.setColour (th().dim); g.setFont (uiFont (8.5f));
            g.drawText (res.sug >= 1000 ? String (res.sug / 1000, 1) + "K" : String (roundToInt (res.sug)), Rectangle<float> (x + 7, y0 + 1, 40, 11), Justification::centredLeft);
        }
    }

public:
    static constexpr int kShapeLearn = 9;   // learnBand value for SHAPE LEARN (RES uses 0 / 1)
    std::function<void (int, float, float)> onShapeLearned;
    float learnSecs() const { return (float) (learnN / sr); }
    // SHAPE LEARN: closest measured target (octave levels vs pink, mean removed) + the voice's range (1/3 oct within 30 dB of its peak)
    void shapeFit (int& tone, float& lo, float& hi) const
    {
        std::vector<double> c ((size_t) N / 2 + 2, 0.0);
        for (int k = 0; k <= N / 2; ++k) c[(size_t) k + 1] = c[(size_t) k] + lacc[(size_t) k];
        auto lvl = [&] (double f, double oct)
        {
            const int a = jmax (1, (int) std::floor (f * std::pow (2.0, -oct / 2) * N / sr)), b = jmin (N / 2, (int) std::ceil (f * std::pow (2.0, oct / 2) * N / sr));
            return 10 * std::log10 ((c[(size_t) b + 1] - c[(size_t) a]) / (b - a + 1) + 1e-30) + 10 * std::log10 (f / 1000);
        };
        static constexpr double fb[8] = { 125, 250, 500, 1000, 2000, 4000, 8000, 12000 };
        double L[8], m = 0; for (int i = 0; i < 8; ++i) { L[i] = lvl (fb[i], 1.0); m += L[i] / 8; }
        double best = 1e30; tone = 3;
        for (int t = 3; t < smpl::Engine::kNumTargets; ++t)
        {
            double d[8], dm = 0; for (int i = 0; i < 8; ++i) { d[i] = smpl::Engine::targetOffsetDb (t, fb[i]); dm += d[i] / 8; }
            double e = 0; for (int i = 0; i < 8; ++i) { const double x = (L[i] - m) - (d[i] - dm); e += x * x; }
            if (e < best) { best = e; tone = t; }
        }
        double pk = -1e30; for (double f = 40; f <= 18000; f *= std::pow (2.0, 1.0 / 12)) pk = jmax (pk, lvl (f, 1.0 / 3));
        lo = 20; for (double f = 20; f <= 2000; f *= std::pow (2.0, 1.0 / 12)) if (lvl (f, 1.0 / 3) > pk - 30) { lo = (float) f; break; }
        hi = 20000; for (double f = 20000; f >= 1000; f /= std::pow (2.0, 1.0 / 12)) if (lvl (f, 1.0 / 3) > pk - 30) { hi = (float) f; break; }
    }
private:

    float pickPeak() const
    {
        if (learnN <= 0) return 0;
        std::vector<double> c ((size_t) N / 2 + 2, 0.0);
        for (int k = 0; k <= N / 2; ++k) c[(size_t) k + 1] = c[(size_t) k] + lacc[(size_t) k];
        auto avg = [&] (double f, double oct)
        {
            const int a = jmax (1, (int) std::floor (f * std::pow (2.0, -oct / 2) * N / sr)), b = jmin (N / 2, (int) std::ceil (f * std::pow (2.0, oct / 2) * N / sr));
            return (c[(size_t) b + 1] - c[(size_t) a]) / (b - a + 1) + 1e-30;
        };
        double best = -1e9; float bf = 0;
        for (double f = 150; f <= 10000; f *= std::pow (2.0, 1.0 / 48))
        {
            if (learnAvoid > 0 && std::abs (std::log2 (f / learnAvoid)) < 1.0 / 3) continue;
            const double p = 10 * std::log10 (avg (f, 1.0 / 6) / avg (f, 1.0));
            if (p > best) { best = p; bf = (float) f; }
        }
        return bf;
    }
    std::vector<double> lacc;
    double learnN = 0; float learnAvoid = 0; int pushed = 0, dragBand = -1;

    // Catmull-Rom between bins where they are sparse (low end); power average over the fractional-octave width otherwise
    double level (double f, const std::vector<double>& mag, const std::vector<double>& cum) const
    {
        const double w = jmin (1.0 / 6, 1.0 / 12 + jmax (0.0, std::log2 (f / 1000)) / 12 * (1.0 / 6 - 1.0 / 12) * 2.5);
        const double k0 = f * std::pow (2.0, -w / 2) * N / sr, k1 = f * std::pow (2.0, w / 2) * N / sr;
        if (k1 - k0 < 2)
        {
            const double kf = f * N / sr; const int k = (int) kf; const double u = kf - k;
            auto M = [&] (int i) { return mag[(size_t) jlimit (1, N / 2, i)]; };
            if (k < 1) return M (1);
            const double p0 = M (k - 1), p1 = M (k), p2 = M (k + 1), p3 = M (k + 2);
            return p1 + 0.5 * u * (p2 - p0 + u * (2 * p0 - 5 * p1 + 4 * p2 - p3 + u * (3 * (p1 - p2) + p3 - p0)));
        }
        const int a = jmax (1, (int) std::floor (k0)), b = jmin (N / 2, (int) std::ceil (k1));
        return 10 * std::log10 ((cum[(size_t) b + 1] - cum[(size_t) a]) / (b - a + 1) + 1e-20);
    }

    juce::dsp::FFT fft;
    juce::dsp::WindowingFunction<float> win;
    std::vector<float> ringIn, ringOut, data;
    std::vector<double> magIn, magOut, cumIn, cumOut;
    int wpos = 0;
    double z0 = 20, z1 = 20000;
};

// ---------------------------------------------------------------- view settings popup (theme + accent hue)
// Manual update check against the repo's rolling "latest" pre-release (only runs when asked; never blocks audio or UI)
#ifndef SMPL_BUILD
 #define SMPL_BUILD 0
#endif
class UpdateCheck final : private Thread
{
public:
    enum State { idle, checking, upToDate, available, failed };
    std::function<void()> onChange;
    UpdateCheck() : Thread ("SMPL VOX update check") {}
    ~UpdateCheck() override { stopThread (8000); }

    void start() { if (state == checking) return; state = checking; notify(); startThread(); }
    State getState() const { return state; }
    String latestVersion() const { return latest; }
    static String installedVersion() { return String (JucePlugin_VersionString) + (SMPL_BUILD > 0 ? "-pre." + String (SMPL_BUILD) : String (" (local build)")); }
    static void openReleasePage() { URL ("https://github.com/styrant/SMPL-LVL/releases/tag/latest").launchInDefaultBrowser(); }

private:
    // "0.5.0-pre.16" -> { 0, 5, 0, 16 }
    static std::array<int, 4> parse (const String& v)
    {
        std::array<int, 4> out {};
        StringArray p; p.addTokens (v.upToFirstOccurrenceOf ("-", false, false), ".", "");
        for (int i = 0; i < 3 && i < p.size(); ++i) out[(size_t) i] = p[i].getIntValue();
        out[3] = v.fromLastOccurrenceOf (".", false, false).getIntValue() * (v.contains ("-pre.") ? 1 : 0);
        return out;
    }
    void run() override
    {
        State result = failed;
        auto opts = URL::InputStreamOptions (URL::ParameterHandling::inAddress)
                        .withConnectionTimeoutMs (6000)
                        .withExtraHeaders ("User-Agent: SMPL-VOX-update-check\r\nAccept: application/vnd.github+json");
        if (auto in = URL ("https://api.github.com/repos/styrant/SMPL-LVL/releases/tags/latest").createInputStream (opts))
        {
            const auto json = JSON::parse (in->readEntireStreamAsString());
            // release name: "SMPL VOX 0.5.0-pre.16 (pre-release)"
            const auto v = json["name"].toString().fromFirstOccurrenceOf ("SMPL VOX ", false, false).upToFirstOccurrenceOf (" ", false, false).trim();
            if (v.isNotEmpty() && ! threadShouldExit())
            {
                latest = v;
                auto mine = parse (String (JucePlugin_VersionString) + "-pre." + String (SMPL_BUILD));
                result = parse (v) > mine ? available : upToDate;
            }
        }
        state = result;
        notify();
    }
    void notify() { MessageManager::callAsync ([this, alive = std::weak_ptr<int> (token)] { if (! alive.expired() && onChange) onChange(); }); }
    std::atomic<State> state { idle };
    String latest;
    std::shared_ptr<int> token = std::make_shared<int> (0);
};

class ViewPopup final : public Component, Themed
{
public:
    explicit ViewPopup (SmplLvlEditor& e) : Themed (e) { upd.onChange = [this] { repaint(); }; }

    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (Colours::black.withAlpha (0.18f));
        g.fillRoundedRectangle (r.translated (0, 3), 10);
        g.setColour (th().panel);
        g.fillRoundedRectangle (r, 10);
        g.setColour (th().edge);
        g.drawRoundedRectangle (r, 10, 1 * th().lw);

        g.setFont (uiFont (12.0f));
        g.setColour (th().dim);
        g.drawText ("Theme", Rectangle<float> (12, 12, 80, 20), Justification::centredLeft);
        g.drawText ("Size", Rectangle<float> (12, 66, 80, 20), Justification::centredLeft);
        g.drawText ("Labels", Rectangle<float> (12, 98, 80, 20), Justification::centredLeft);
        g.drawText ("Accent hue", Rectangle<float> (12, 130, 120, 16), Justification::centredLeft);

        // labels seg
        const auto ls = labRect();
        for (int i = 0; i < 2; ++i)
        {
            auto b = ls.withWidth (ls.getWidth() / 2).translated (i * ls.getWidth() / 2, 0);
            const bool sel = (i == 1) == ed.getLabels();
            g.setColour (sel ? th().acc : th().seg);
            g.fillRect (b);
            g.setColour (sel ? th().onAcc : th().dim);
            g.setFont (uiFont (10.0f, true));
            g.drawText (i == 0 ? "OFF" : "ON", b, Justification::centred);
        }
        g.setColour (th().edge);
        g.drawRect (ls, 1.0f * th().lw);

        // size seg
        const auto zs = sizeRect();
        for (int i = 0; i < 4; ++i)
        {
            auto b = zs.withWidth (zs.getWidth() / 4).translated (i * zs.getWidth() / 4, 0);
            const bool sel = std::abs (ed.getUiScale() - kSizes[i]) < 0.02f;
            g.setColour (sel ? th().acc : th().seg);
            g.fillRect (b);
            g.setColour (sel ? th().onAcc : th().dim);
            g.setFont (uiFont (10.0f, true));
            g.drawText (StringArray { "S", "M", "L", "XL" }[i], b, Justification::centred);
        }
        g.setColour (th().edge);
        g.drawRect (zs, 1.0f * th().lw);

        // theme seg
        const auto seg = segRect();
        for (int i = 0; i < 5; ++i)
        {
            auto b = Rectangle<float> (seg.getX() + (i % 3) * seg.getWidth() / 3, seg.getY() + (i / 3) * seg.getHeight() / 2, seg.getWidth() / 3, seg.getHeight() / 2);
            const bool sel = i == ed.themeMode();
            g.setColour (sel ? th().acc : th().seg);
            g.fillRect (b);
            g.setColour (sel ? th().onAcc : th().dim);
            g.setFont (uiFont (9.0f, true));
            g.drawText (StringArray { "DARK", "DARK 2", "LIGHT", "CONTRAST", "SOFT" }[i], b, Justification::centred);
            if (i >= 3) { g.setColour (th().edge); g.fillRect (b.getX(), b.getY(), b.getWidth(), 1.0f); }
            if (i % 3) { g.setColour (th().edge); g.fillRect (b.getX(), b.getY(), 1.0f, b.getHeight()); }
        }
        g.setColour (th().edge);
        g.drawRect (seg, 1.0f * th().lw);

        // hue bar
        const auto hb = hueRect();
        ColourGradient grad (Colour::fromHSV (0.0f, 1.0f, 1.0f, 1.0f), hb.getX(), 0, Colour::fromHSV (0.999f, 1.0f, 1.0f, 1.0f), hb.getRight(), 0, false);
        for (int i = 1; i < 6; ++i) grad.addColour (i / 6.0, Colour::fromHSV (i / 6.0f, 1.0f, 1.0f, 1.0f));
        g.setGradientFill (grad);
        g.fillRoundedRectangle (hb, 5);
        const float x = hb.getX() + hb.getWidth() * ed.getHue() / 360.0f;
        g.setColour (th().acc);
        g.fillEllipse (x - 8, hb.getCentreY() - 8, 16, 16);
        g.setColour (th().ink);
        g.drawEllipse (x - 8, hb.getCentreY() - 8, 16, 16, 2);

        // updates
        g.setColour (th().edge);
        g.fillRect (12.0f, 180.0f, (float) getWidth() - 24, 1.0f);
        g.setColour (th().dim);
        g.setFont (uiFont (11.0f));
        g.drawText ("Version " + UpdateCheck::installedVersion(), Rectangle<float> (12, 188, (float) getWidth() - 24, 16), Justification::centredLeft);
        const auto b = updRect();
        const auto st = upd.getState();
        const bool hot = st == UpdateCheck::available;
        g.setColour (hot ? th().acc : th().seg);
        g.fillRoundedRectangle (b, 5);
        g.setColour (hot ? th().acc : th().edge);
        g.drawRoundedRectangle (b, 5, 1 * th().lw);
        g.setColour (hot ? th().onAcc : st == UpdateCheck::failed ? th().warn : th().ink);
        g.setFont (uiFont (10.0f, true));
        const String t = st == UpdateCheck::checking ? "CHECKING..."
                       : st == UpdateCheck::upToDate ? "UP TO DATE  (CHECK AGAIN)"
                       : st == UpdateCheck::available ? "DOWNLOAD " + upd.latestVersion()
                       : st == UpdateCheck::failed ? "COULDN'T REACH GITHUB  (RETRY)"
                       : "CHECK FOR UPDATES";
        g.drawText (t, b, Justification::centred);
    }

    void mouseDown (const MouseEvent& e) override
    {
        if (updRect().contains (e.position))
        {
            if (upd.getState() == UpdateCheck::available) UpdateCheck::openReleasePage();
            else upd.start();
            repaint();
            return;
        }
        const auto seg = segRect();
        if (seg.contains (e.position)) { { const int m = jlimit (0, 2, (int) ((e.position.x - seg.getX()) / seg.getWidth() * 3)) + (e.position.y > seg.getCentreY() ? 3 : 0); if (m < 5) ed.setThemeMode (m); } repaint(); return; }
        const auto zs = sizeRect();
        const auto ls = labRect();
        if (ls.contains (e.position)) { ed.setLabels (e.position.x > ls.getCentreX()); repaint(); return; }
        if (zs.contains (e.position)) { ed.setUiScale (kSizes[jlimit (0, 3, (int) ((e.position.x - zs.getX()) / zs.getWidth() * 4))]); repaint(); return; }
        draggingHue = hueRect().expanded (0, 8).contains (e.position);
        mouseDrag (e);
    }

    void mouseDrag (const MouseEvent& e) override
    {
        if (! draggingHue) return;
        const auto hb = hueRect();
        ed.setView (ed.isLight(), jlimit (0.0f, 360.0f, (e.position.x - hb.getX()) / hb.getWidth() * 360.0f));
    }

private:
    Rectangle<float> segRect() const { return { (float) getWidth() - 12 - 168, 12, 168, 40 }; }
    Rectangle<float> sizeRect() const { return { (float) getWidth() - 12 - 120, 66, 120, 20 }; }
    Rectangle<float> labRect() const { return { (float) getWidth() - 12 - 100, 98, 100, 20 }; }
    Rectangle<float> hueRect() const { return { 14, 154, (float) getWidth() - 28, 10 }; }
    Rectangle<float> updRect() const { return { 12, 210, (float) getWidth() - 24, 22 }; }
    static constexpr float kSizes[4] = { 0.8f, 1.0f, 1.25f, 1.5f };
    bool draggingHue = false;
    UpdateCheck upd;
};

// ---------------------------------------------------------------- preset bar: < name v >
// "Init" resets every control and the module order; user presets are XML files in Documents/SMPL VOX/Presets.
class PresetBar final : public Component, Themed
{
public:
    explicit PresetBar (SmplLvlEditor& e) : Themed (e) {}

    static File folder() { return File::getSpecialLocation (File::userDocumentsDirectory).getChildFile ("SMPL VOX").getChildFile ("Presets"); }
    static Array<File> list()
    {
        auto a = folder().findChildFiles (File::findFiles, false, "*.smplvox");
        a.sort();
        return a;
    }
    String current() const { return ed.proc.apvts.state.getProperty ("preset", "Init").toString(); }

    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour (th().well); g.fillRoundedRectangle (r, 8);
        g.setColour (th().edge); g.drawRoundedRectangle (r.reduced (0.5f), 8, 1 * th().lw);
        g.setColour (th().dim); g.setFont (uiFont (13.0f, true));
        g.drawText ("<", prevRect(), Justification::centred);
        g.drawText (">", nextRect(), Justification::centred);
        g.setColour (th().ink); g.setFont (uiFont (12.0f, true));
        g.drawText (current(), nameRect().reduced (4, 0), Justification::centred, true);
    }
    void mouseUp (const MouseEvent& e) override
    {
        if (prevRect().contains (e.position)) step (-1);
        else if (nextRect().contains (e.position)) step (1);
        else showMenu();
    }

private:
    Rectangle<float> prevRect() const { return { 0, 0, 24, (float) getHeight() }; }
    Rectangle<float> nextRect() const { return { (float) getWidth() - 24, 0, 24, (float) getHeight() }; }
    Rectangle<float> nameRect() const { return getLocalBounds().toFloat().reduced (24, 0); }

    void step (int d)
    {
        auto a = list();   // Init sits before the user presets
        int i = 0;
        for (int k = 0; k < a.size(); ++k) if (a[k].getFileNameWithoutExtension() == current()) i = k + 1;
        const int n = a.size() + 1;
        i = (i + d + n) % n;
        if (i == 0) loadInit(); else load (a[i - 1]);
    }
    void showMenu()
    {
        auto a = list();
        PopupMenu m;
        m.addItem (1, "Init", true, current() == "Init");
        if (! a.isEmpty()) m.addSeparator();
        for (int k = 0; k < a.size(); ++k) m.addItem (100 + k, a[k].getFileNameWithoutExtension(), true, a[k].getFileNameWithoutExtension() == current());
        m.addSeparator();
        m.addItem (2, "Save preset...");
        m.addItem (3, "Delete \"" + current() + "\"", current() != "Init" && folder().getChildFile (current() + ".smplvox").existsAsFile());
        m.addItem (4, "Open preset folder");
        SafePointer<PresetBar> self (this);
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (this).withMinimumWidth (getWidth()), [self, a] (int r)
        {
            if (self == nullptr || r == 0) return;
            if (r == 1) self->loadInit();
            else if (r >= 100) self->load (a[r - 100]);
            else if (r == 2) self->askSave();
            else if (r == 3) { self->folder().getChildFile (self->current() + ".smplvox").moveToTrash(); self->loadInit(); }
            else if (r == 4) { folder().createDirectory(); folder().startAsProcess(); }
        });
    }
    void setName (const String& n) { ed.proc.apvts.state.setProperty ("preset", n, nullptr); repaint(); }
    void loadInit()
    {
        for (auto* p : ed.proc.getParameters())
            if (auto* rp = dynamic_cast<RangedAudioParameter*> (p)) rp->setValueNotifyingHost (rp->getDefaultValue());
        ed.proc.setOrder (smpl::kDefaultOrder);
        setName ("Init");
    }
    void load (const File& f)
    {
        if (auto xml = parseXML (f))
        {
            MemoryBlock mb; AudioProcessor::copyXmlToBinary (*xml, mb);
            ed.proc.setStateInformation (mb.getData(), (int) mb.getSize());
            setName (f.getFileNameWithoutExtension());
        }
    }
    void askSave()
    {
        auto* w = new AlertWindow ("Save preset", "Preset name:", MessageBoxIconType::NoIcon);
        w->addTextEditor ("name", current() == "Init" ? String() : current());
        w->addButton ("Save", 1, KeyPress (KeyPress::returnKey));
        w->addButton ("Cancel", 0, KeyPress (KeyPress::escapeKey));
        SafePointer<PresetBar> self (this);
        w->enterModalState (true, ModalCallbackFunction::create ([self, w] (int r)
        {
            const auto name = File::createLegalFileName (w->getTextEditorContents ("name").trim());
            if (self == nullptr || r != 1 || name.isEmpty() || name == "Init") return;
            folder().createDirectory();
            self->setName (name);
            if (auto xml = self->ed.proc.apvts.copyState().createXml()) xml->writeTo (folder().getChildFile (name + ".smplvox"));
        }), true);
    }
};

} // namespace ui

namespace ui
{
// ---------------------------------------------------------------- MIX | FX page switch (header)
class PageTabs final : public Component, Themed
{
public:
    explicit PageTabs (SmplLvlEditor& e) : Themed (e) { setMouseCursor (MouseCursor::PointingHandCursor); }
    int page = 0;
    std::function<void (int)> onChange;
    std::function<bool()> fxActive;   // amber light on the FX tab while on MIX
    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (th().well); g.fillRoundedRectangle (r, 8);
        g.setColour (th().edge); g.drawRoundedRectangle (r, 8, 1 * th().lw);
        const char* t[2] = { "MIX", "FX" };
        g.setFont (uiFont (11.0f, true));
        for (int i = 0; i < 2; ++i)
        {
            const auto c = tab (i);
            if (i == page) { g.setColour (th().acc); g.fillRoundedRectangle (c, 6); }
            g.setColour (i == page ? th().onAcc : th().dim);
            g.drawText (t[i], c, Justification::centred);
        }
        if (page == 0 && fxActive && fxActive())
        {
            const auto c = tab (1);
            g.setColour (th().warn.withAlpha (0.4f)); g.fillEllipse (c.getRight() - 10, c.getY() + 2, 7, 7);
            g.setColour (th().warn); g.fillEllipse (c.getRight() - 9, c.getY() + 3, 5, 5);
        }
    }
    void mouseDown (const MouseEvent& e) override
    {
        const int p = e.position.x < getWidth() / 2.0f ? 0 : 1;
        if (p != page) { page = p; repaint(); if (onChange) onChange (p); }
    }
private:
    Rectangle<float> tab (int i) const { const float w = (getWidth() - 4) / 2.0f; return { 2 + i * w, 2, w, getHeight() - 4.0f }; }
};

// ---------------------------------------------------------------- FX send on the MIX page: light (= power), name, amount bar, value
class FxSend final : public Component, Themed
{
public:
    FxSend (SmplLvlEditor& e, String n, RangedAudioParameter* amt, RangedAudioParameter* onP) : Themed (e), name (std::move (n)), param (amt)
    {
        if (param != nullptr)
        {
            att = std::make_unique<ParameterAttachment> (*param, [this] (float v) { val = v; repaint(); }, nullptr);
            att->sendInitialUpdate();
            setMouseCursor (MouseCursor::LeftRightResizeCursor);
        }
        if (onP != nullptr)
        {
            onAtt = std::make_unique<ParameterAttachment> (*onP, [this] (float v) { on = v > 0.5f; repaint(); if (onChange) onChange(); }, nullptr);
            onAtt->sendInitialUpdate();
        }
    }
    std::function<void()> onChange;
    bool on = false;

    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (th().well); g.fillRoundedRectangle (r, 8);
        g.setColour (th().edge); g.drawRoundedRectangle (r, 8, 1 * th().lw);
        const float cy = r.getCentreY();
        const bool live = param != nullptr;
        const auto led = ledRect();
        if (live && on) { g.setColour (th().acc.withAlpha (0.35f)); g.fillEllipse (led.expanded (2)); }
        g.setColour (live && on ? th().acc : th().ledOff); g.fillEllipse (led);
        g.setFont (uiFont (10.0f));
        g.setColour (th().dim);
        Knob::drawSpaced (g, name, 26.0f, cy - 7, 14);
        const auto b = bar();
        g.setColour (th().edge); g.fillRoundedRectangle (b, 2);
        if (! live) return;
        const float n = param->convertTo0to1 (val), x = b.getX() + b.getWidth() * n;
        g.setColour (on ? th().acc : th().ledOff); g.fillRoundedRectangle (b.withRight (x), 2);
        g.setColour (on ? th().ink : th().dim); g.fillRoundedRectangle (x - 3, cy - 7, 6, 14, 2);
        g.setFont (uiFont (12.0f, true)); g.setColour (on ? th().ink : th().dim);
        g.drawText (String (roundToInt (val)), Rectangle<float> (b.getRight() + 4, cy - 7, r.getRight() - b.getRight() - 12, 14), Justification::centredRight);
    }
    void mouseDown (const MouseEvent& e) override
    {
        if (param == nullptr) return;
        if (e.mods.isPopupMenu()) { paramMenu (ed, *this, e, param); return; }
        if (e.position.x < 22) { if (onAtt) onAtt->setValueAsCompleteGesture (on ? 0.0f : 1.0f); return; }
        att->beginGesture(); dragging = true; set (e.position.x);
    }
    void mouseDrag (const MouseEvent& e) override { if (dragging) set (e.position.x); }
    void mouseUp (const MouseEvent&) override { if (dragging) { dragging = false; att->endGesture(); } }
    void mouseDoubleClick (const MouseEvent& e) override
    {
        if (param != nullptr && e.position.x >= 22) att->setValueAsCompleteGesture (param->convertFrom0to1 (param->getDefaultValue()));
    }
private:
    Rectangle<float> ledRect() const { return { 11, getHeight() / 2.0f - 3, 6, 6 }; }
    Rectangle<float> bar() const { return { 104, getHeight() / 2.0f - 2, getWidth() - 104 - 40.0f, 4 }; }
    void set (float x) { const auto b = bar(); att->setValueAsPartOfGesture (param->convertFrom0to1 (jlimit (0.0f, 1.0f, (x - b.getX()) / b.getWidth()))); }
    String name;
    RangedAudioParameter* param;
    std::unique_ptr<ParameterAttachment> att, onAtt;
    float val = 0;
    bool dragging = false;
};

// ---------------------------------------------------------------- small value chip (SAT Trim / Mix): drag up/down
class Chip final : public Component, Themed
{
public:
    using Fmt = std::function<String (float)>;
    Chip (SmplLvlEditor& e, RangedAudioParameter& p, String l, Fmt f)
        : Themed (e), param (p), label (std::move (l)), fmt (std::move (f)), att (p, [this] (float v) { val = v; repaint(); }, nullptr)
    { att.sendInitialUpdate(); setMouseCursor (MouseCursor::UpDownResizeCursor); setRepaintsOnMouseActivity (true); }
    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (th().well); g.fillRoundedRectangle (r, 5);
        g.setColour (isMouseOverOrDragging() ? th().edge.brighter (0.3f) : th().edge); g.drawRoundedRectangle (r, 5, 1 * th().lw);
        const String v = fmt (val);
        g.setFont (uiFont (8.0f)); const float lw = GlyphArrangement::getStringWidth (g.getCurrentFont(), label);
        g.setFont (uiFont (10.0f, true)); const float vw = GlyphArrangement::getStringWidth (g.getCurrentFont(), v);
        const float x = r.getCentreX() - (lw + 3 + vw) / 2;
        g.setColour (th().dim); g.setFont (uiFont (8.0f)); g.drawText (label, Rectangle<float> (x, r.getY(), lw + 1, r.getHeight()), Justification::centredLeft, false);
        g.setColour (th().ink); g.setFont (uiFont (10.0f, true)); g.drawText (v, Rectangle<float> (x + lw + 3, r.getY(), vw + 2, r.getHeight()), Justification::centredLeft, false);
    }
    void mouseDown (const MouseEvent& e) override { if (paramMenu (ed, *this, e, &param)) return; att.beginGesture(); y0 = e.position.y; n0 = param.convertTo0to1 (val); }
    void mouseDrag (const MouseEvent& e) override
    {
        if (e.mods.isPopupMenu()) return;
        const float n = n0 + (y0 - e.position.y) / (120.0f * (fineMods (e.mods) ? 4.0f : 1.0f));
        att.setValueAsPartOfGesture (param.convertFrom0to1 (jlimit (0.0f, 1.0f, n)));
    }
    void mouseUp (const MouseEvent& e) override { if (! e.mods.isPopupMenu()) att.endGesture(); }
    void mouseDoubleClick (const MouseEvent&) override { att.setValueAsCompleteGesture (param.convertFrom0to1 (param.getDefaultValue())); }
    void mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w) override
    {
        const float dy = w.deltaY != 0 ? w.deltaY : w.deltaX; if (dy == 0) return;
        const int steps = param.getNumSteps();
        const float st = steps > 1 && steps <= 64 ? 1.0f / (float) (steps - 1) : (fineMods (e.mods) ? 0.004f : 0.02f);   // a choice moves one item per notch
        att.setValueAsCompleteGesture (param.convertFrom0to1 (jlimit (0.0f, 1.0f, param.convertTo0to1 (val) + (dy > 0 ? st : -st))));
    }
private:
    RangedAudioParameter& param; String label; Fmt fmt; ParameterAttachment att; float val = 0, y0 = 0, n0 = 0;
};

// ---------------------------------------------------------------- "+" at the end of the chain
class AddSlot final : public Component, Themed
{
public:
    explicit AddSlot (SmplLvlEditor& e) : Themed (e) { setMouseCursor (MouseCursor::PointingHandCursor); setRepaintsOnMouseActivity (true); }
    std::function<void()> onClick;
    void paint (Graphics& g) override
    {
        const bool h = isMouseOver();
        auto r = getLocalBounds().toFloat().reduced (1);
        if (h) { g.setColour (th().acc.withAlpha (0.1f)); g.fillRoundedRectangle (r, 10); }
        Path p; p.addRoundedRectangle (r, 10);
        Path d; const float dash[] = { 4, 3 }; PathStrokeType (1.0f).createDashedStroke (d, p, dash, 2);
        g.setColour (h ? th().acc : th().edge.brighter (0.3f)); g.fillPath (d);
        g.setColour (h ? th().acc : th().dim); g.setFont (uiFont (24.0f));
        g.drawText ("+", getLocalBounds(), Justification::centred);
    }
    void mouseUp (const MouseEvent& e) override { if (onClick && getLocalBounds().contains (e.getPosition())) onClick(); }
};

// ---------------------------------------------------------------- "+" on a divider (insert between modules)
class PlusBtn final : public Component, Themed
{
public:
    explicit PlusBtn (SmplLvlEditor& e) : Themed (e) { setMouseCursor (MouseCursor::PointingHandCursor); }
    std::function<void()> onClick;
    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour (th().panel); g.fillEllipse (r);
        g.setColour (th().acc); g.fillEllipse (r.reduced (3));
        g.setColour (th().onAcc); const auto c = r.getCentre();
        g.fillRect (c.x - 4, c.y - 0.75f, 8.0f, 1.5f); g.fillRect (c.x - 0.75f, c.y - 4, 1.5f, 8.0f);
    }
    void mouseUp (const MouseEvent& e) override { if (onClick && getLocalBounds().contains (e.getPosition())) onClick(); }
};

// ---------------------------------------------------------------- module picker: narrow list hanging above the "+"
class Picker final : public Component, Themed
{
public:
    explicit Picker (SmplLvlEditor& e) : Themed (e) { setMouseCursor (MouseCursor::PointingHandCursor); }
    ~Picker() override { Desktop::getInstance().removeGlobalMouseListener (&outside); }
    struct Item { int base; String name, count; };
    std::function<void (int)> onPick;
    static constexpr int kW = 124, kRowH = 20;

    void show (std::vector<Item> it, Rectangle<int> anchor)
    {
        items = std::move (it); hoverI = -1;
        if (items.empty()) return;
        const int h = (int) items.size() * kRowH + 8, pw = getParentWidth();
        setBounds (jlimit (12, pw - 12 - kW, anchor.getCentreX() - kW / 2), anchor.getY() - h - 4 >= 12 ? anchor.getY() - h - 4 : jmin (anchor.getBottom() + 4, getParentHeight() - h - 12), kW, h);
        setVisible (true); toFront (false);
        Desktop::getInstance().addGlobalMouseListener (&outside);
    }
    void hide() { setVisible (false); Desktop::getInstance().removeGlobalMouseListener (&outside); }

    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (th().well); g.fillRoundedRectangle (r, 8);
        g.setColour (th().edge.brighter (0.25f)); g.drawRoundedRectangle (r, 8, 1 * th().lw);
        for (int i = 0; i < (int) items.size(); ++i)
        {
            const auto row = Rectangle<float> (4, 4.0f + i * kRowH, kW - 8.0f, (float) kRowH);
            if (i == hoverI) { g.setColour (th().ctl); g.fillRoundedRectangle (row, 5); }
            g.setColour (th().ink); g.setFont (uiFont (10.0f, true));
            Knob::drawSpaced (g, items[(size_t) i].name, row.getX() + 6, row.getY() + 3, 14);
            g.setColour (th().acc); g.setFont (uiFont (9.0f));
            g.drawText (items[(size_t) i].count, row.withTrimmedRight (6), Justification::centredRight, false);
        }
    }
    void mouseMove (const MouseEvent& e) override { const int i = rowAt (e.position.y); if (i != hoverI) { hoverI = i; repaint(); } }
    void mouseExit (const MouseEvent&) override { hoverI = -1; repaint(); }
    void mouseDown (const MouseEvent& e) override
    {
        const int i = rowAt (e.position.y);
        if (i < 0) return;
        const int b = items[(size_t) i].base;
        hide();
        if (onPick) onPick (b);
    }
private:
    int rowAt (float y) const { const int i = (int) std::floor ((y - 4) / kRowH); return i >= 0 && i < (int) items.size() ? i : -1; }
    struct Outside final : MouseListener
    {
        explicit Outside (Picker& p) : owner (p) {}
        void mouseDown (const MouseEvent& e) override
        {
            if (e.eventComponent != &owner && ! owner.isParentOf (e.eventComponent) && owner.isVisible()) owner.hide();
        }
        Picker& owner;
    } outside { *this };
    std::vector<Item> items; int hoverI = -1;
};

// ================================================================ 1.1.26 layout: grid of cards (front / back) and focus view (tiles + panel)
// a group of controls with its own layout and per-frame updates (card front, card back, focus panel)
class Face final : public Component
{
public:
    Face() { setInterceptsMouseClicks (false, true); }
    std::vector<std::unique_ptr<Component>> own;
    std::function<void (Rectangle<int>)> layout;
    std::vector<std::function<void()>> ticks;
    std::function<void (int)> resTab;   // RES: band shown
    template <typename T> T* add (std::unique_ptr<T> p, bool visible = true)
    {
        auto* r = p.get();
        if (visible) addAndMakeVisible (*r); else addChildComponent (*r);
        own.push_back (std::move (p));
        return r;
    }
    void resized() override { if (layout) layout (getLocalBounds()); }
    void tick() { for (auto& t : ticks) t(); }
};

// ---------------------------------------------------------------- style list: one button per choice (focus view)
class StyleList final : public Component, Themed
{
public:
    StyleList (SmplLvlEditor& e, RangedAudioParameter& p, StringArray n, int c = 1)
        : Themed (e), prm0 (&p), names (std::move (n)), cols (jmax (1, c)), att (p, [this] (float v) { idx = roundToInt (v); repaint(); }, nullptr)
    { att.sendInitialUpdate(); setMouseCursor (MouseCursor::PointingHandCursor); }
    RangedAudioParameter* prm0;
    int rowH = 24;
    int rows() const { return (names.size() + cols - 1) / cols; }
    int preferredHeight() const { return rows() * rowH + (rows() - 1) * 4; }
    void paint (Graphics& g) override
    {
        for (int i = 0; i < names.size(); ++i)
        {
            const auto b = cell (i).toFloat().reduced (0.5f);
            const bool on = i == idx;
            g.setColour (on ? th().acc : th().seg); g.fillRoundedRectangle (b, 6);
            g.setColour (on ? th().acc : th().edge); g.drawRoundedRectangle (b, 6, 1 * th().lw);
            g.setColour (on ? th().onAcc : th().dim); g.setFont (uiFont (10.5f, true));
            g.drawFittedText (names[i], b.toNearestInt().reduced (3, 0), Justification::centred, 1, 0.8f);
        }
    }
    void mouseDown (const MouseEvent& e) override
    {
        if (paramMenu (ed, *this, e, prm0)) return;
        for (int i = 0; i < names.size(); ++i) if (cell (i).contains (e.getPosition())) { att.setValueAsCompleteGesture ((float) i); return; }
    }
private:
    Rectangle<int> cell (int i) const
    {
        const int gap = 4, w = (getWidth() - gap * (cols - 1)) / cols;
        return { (i % cols) * (w + gap), (i / cols) * (rowH + gap), w, rowH };
    }
    StringArray names; int cols; ParameterAttachment att; int idx = 0;
};

// ---------------------------------------------------------------- pills for one group of styles (SHAPE: the noise or the vocal targets)
class GroupPills final : public Component, Themed
{
public:
    GroupPills (SmplLvlEditor& e, RangedAudioParameter& p, StringArray n, std::vector<int> starts)
        : Themed (e), prm0 (&p), names (std::move (n)), st (std::move (starts)), att (p, [this] (float v) { idx = roundToInt (v); repaint(); }, nullptr)
    { att.sendInitialUpdate(); setMouseCursor (MouseCursor::PointingHandCursor); }
    RangedAudioParameter* prm0;
    static constexpr int kCols = 5, kCellW = 76, kRowH = 24, kGap = 4;
    void paint (Graphics& g) override
    {
        const auto [a, b] = range();
        for (int i = a; i < b; ++i)
        {
            const auto c = cell (i - a, b - a).toFloat().reduced (0.5f);
            const bool on = i == idx;
            g.setColour (on ? th().acc : th().seg); g.fillRoundedRectangle (c, 6);
            g.setColour (on ? th().acc : th().edge); g.drawRoundedRectangle (c, 6, 1 * th().lw);
            g.setColour (on ? th().onAcc : th().dim); g.setFont (uiFont (10.0f, true));
            g.drawFittedText (names[i], c.toNearestInt().reduced (3, 0), Justification::centred, 1, 0.8f);
        }
    }
    void mouseDown (const MouseEvent& e) override
    {
        if (paramMenu (ed, *this, e, prm0)) return;
        const auto [a, b] = range();
        for (int i = a; i < b; ++i) if (cell (i - a, b - a).contains (e.getPosition())) { att.setValueAsCompleteGesture ((float) i); return; }
    }
private:
    std::pair<int, int> range() const
    {
        size_t g = 0; for (size_t k = 1; k < st.size(); ++k) if (idx >= st[k]) g = k;
        return { st[g], g + 1 < st.size() ? st[g + 1] : names.size() };
    }
    Rectangle<int> cell (int j, int n) const
    {
        const int row = j / kCols, inRow = jmin (kCols, n - row * kCols), w = inRow * kCellW + (inRow - 1) * kGap;
        return { (getWidth() - w) / 2 + (j % kCols) * (kCellW + kGap), row * (kRowH + kGap), kCellW, kRowH };
    }
    StringArray names; std::vector<int> st; ParameterAttachment att; int idx = 0;
};

// ---------------------------------------------------------------- header: focus | grid view switch
class ViewToggle final : public Component, Themed
{
public:
    explicit ViewToggle (SmplLvlEditor& e) : Themed (e) { setMouseCursor (MouseCursor::PointingHandCursor); }
    int view = 0;   // 0 focus, 1 grid
    std::function<void (int)> onChange;
    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (th().ctl); g.fillRoundedRectangle (r, 9);
        g.setColour (th().edge); g.drawRoundedRectangle (r, 9, 1 * th().lw);
        for (int k = 0; k < 2; ++k)
        {
            const auto b = Rectangle<float> (r.getX() + k * r.getWidth() / 2, r.getY(), r.getWidth() / 2, r.getHeight()).reduced (2.5f);
            const bool on = k == view;
            if (on) { g.setColour (th().acc); g.fillRoundedRectangle (b, 7); }
            g.setColour (on ? th().onAcc : th().dim);
            const auto c = b.getCentre();
            if (k == 0) { for (int i = 0; i < 3; ++i) g.fillRoundedRectangle (c.x - 7 + i * 5.0f, c.y - 7, 4, 4, 1); g.fillRoundedRectangle (c.x - 7, c.y - 1, 14, 8, 1.5f); }
            else for (int i = 0; i < 4; ++i) g.fillRoundedRectangle (c.x - 7 + (i % 2) * 8.0f, c.y - 7 + (i / 2) * 8.0f, 6, 6, 1.5f);
        }
    }
    void mouseDown (const MouseEvent& e) override
    {
        const int k = e.position.x < getWidth() / 2.0f ? 0 : 1;
        if (k != view) { view = k; repaint(); if (onChange) onChange (k); }
    }
};

// ---------------------------------------------------------------- grid card: title row (delta, name, power), activity bar, front / back faces
class Card final : public Component, Themed, private Timer
{
public:
    Card (SmplLvlEditor& e, String t) : Themed (e), title (std::move (t)) {}
    String title;
    Face front; std::unique_ptr<Face> back;
    Component* power = nullptr; Component* delta = nullptr;
    std::function<void()> onOpen, onRemove, onFlip, onDragStart, onDragEnd;
    std::function<void (Point<float>)> onDrag;   // pointer in the parent
    bool removable = true, draggable = true, flipped = false, moduleOff = false, greyAll = false, showBar = true;
    float activity = 0;
    static constexpr int kHeadH = 30, kBarY = 34;

    void init()
    {
        addAndMakeVisible (front);
        if (back) addChildComponent (*back);
        if (delta) addAndMakeVisible (*delta);
        if (power) addAndMakeVisible (*power);
        setFlipped (flipped, false);
    }
    Face& shown() { return flipped && back ? *back : front; }
    void setFlipped (bool f, bool animate)
    {
        flipped = f && back != nullptr;
        if (! animate || ! isShowing()) { stopTimer(); anim = -1; setTransform ({}); applyFaces(); return; }
        anim = 0; startTimerHz (60);
    }
    void setState (bool off, bool grey)
    {
        if (off == moduleOff && grey == greyAll) return;
        moduleOff = off; greyAll = grey;
        front.setInterceptsMouseClicks (false, ! off);
        if (back) back->setInterceptsMouseClicks (false, ! off);
        repaint();
    }
    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        const bool bk = flipped && (anim < 0 || anim >= 0.5f);
        g.setColour (bk ? th().bg.interpolatedWith (th().sub, 0.4f) : th().sub); g.fillRoundedRectangle (r, 12);
        g.setColour (dragging ? th().acc : th().edge); g.drawRoundedRectangle (r, 12, 1 * th().lw);
        g.setFont (uiFont (10.5f));
        float w = 0; for (auto ch : title) { const float cw = GlyphArrangement::getStringWidth (g.getCurrentFont(), String::charToString (ch)); w += ch == ' ' ? cw * 0.5f : cw + 2; }
        g.setColour (titleHover || dragging ? th().acc : th().ink);
        Knob::drawSpaced (g, title, getWidth() / 2.0f - (w - 2) / 2, 9, 14);
        if (showBar && ! bk)
        {
            auto bar = Rectangle<float> (getWidth() * 0.2f, (float) kBarY, getWidth() * 0.6f, 4);
            g.setColour (th().edge); g.fillRoundedRectangle (bar, 2);
            if (activity > 0.005f) { g.setColour (th().acc); g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * jlimit (0.0f, 1.0f, activity)), 2); }
        }
        if (back)
        {
            const auto c = flipR().toFloat().getCentre();
            if (flipHover) { g.setColour (th().ctl); g.fillRoundedRectangle (flipR().toFloat(), 5); }
            g.setColour (flipHover || bk ? th().acc : th().dim);
            Path p;
            p.addCentredArc (c.x, c.y, 5, 5, 0, -2.3f, -0.4f, true); p.addCentredArc (c.x, c.y, 5, 5, 0, 0.85f, 2.75f, true);
            p.startNewSubPath (c.x + 3.2f, c.y - 5.8f); p.lineTo (c.x + 4.6f, c.y - 3.0f); p.lineTo (c.x + 1.6f, c.y - 2.6f);
            p.startNewSubPath (c.x - 3.2f, c.y + 5.8f); p.lineTo (c.x - 4.6f, c.y + 3.0f); p.lineTo (c.x - 1.6f, c.y + 2.6f);
            g.strokePath (p, PathStrokeType (1.4f, PathStrokeType::curved, PathStrokeType::rounded));
        }
    }
    void paintOverChildren (Graphics& g) override
    {
        if ((moduleOff || greyAll) && ! dragging)
        {
            g.setColour (th().sub.withAlpha (0.65f));
            Path p; p.addRoundedRectangle (getLocalBounds().toFloat().reduced (1).withTrimmedTop ((float) kHeadH - 2), 11);
            g.fillPath (p);
        }
        if (showX && removable && ! dragging)
        {
            const auto xr = xRect().toFloat();
            if (overX) { g.setColour (Colour (0xffe5534b)); g.fillRoundedRectangle (xr, 4); }
            g.setColour (overX ? Colours::white : th().dim);
            const auto c = xr.getCentre();
            g.drawLine (c.x - 3, c.y - 3, c.x + 3, c.y + 3, 1.4f); g.drawLine (c.x - 3, c.y + 3, c.x + 3, c.y - 3, 1.4f);
        }
    }
    void resized() override
    {
        const int w = getWidth(), h = getHeight();
        if (delta) delta->setBounds (12, 9, 20, 14);
        if (power) power->setBounds (w - 34, 4, 24, 24);
        const auto fr = Rectangle<int> (0, kBarY + 6, w, h - kBarY - 6);
        front.setBounds (fr);
        if (back) back->setBounds (Rectangle<int> (0, kHeadH, w, h - kHeadH - 24));
    }
    void setHoverX (bool hv) { if (hv != showX) { showX = hv; repaint(); } }
    void mouseMove (const MouseEvent& e) override
    {
        const bool ox = showX && removable && xRect().contains (e.getPosition()), th_ = titleR().contains (e.getPosition()), fh = back && flipR().contains (e.getPosition());
        if (ox != overX || th_ != titleHover || fh != flipHover) { overX = ox; titleHover = th_; flipHover = fh; repaint(); }
        setMouseCursor (ox || fh || th_ ? MouseCursor::PointingHandCursor : MouseCursor::NormalCursor);
    }
    void mouseExit (const MouseEvent&) override { if (overX || titleHover || flipHover) { overX = titleHover = flipHover = false; repaint(); } }
    void mouseDown (const MouseEvent& e) override
    {
        pressTitle = false;
        if (showX && removable && xRect().contains (e.getPosition())) { if (onRemove) onRemove(); return; }
        if (back && flipR().contains (e.getPosition())) { setFlipped (! flipped, true); if (onFlip) onFlip(); return; }
        if (titleR().contains (e.getPosition())) { pressTitle = true; down = e.position; }
    }
    void mouseDrag (const MouseEvent& e) override
    {
        if (! pressTitle || ! draggable) return;
        if (! dragging && e.position.getDistanceFrom (down) > 4) { dragging = true; toFront (false); repaint(); if (onDragStart) onDragStart(); }
        if (dragging && onDrag) onDrag (e.getEventRelativeTo (getParentComponent()).position);
    }
    void mouseUp (const MouseEvent&) override
    {
        if (dragging) { dragging = false; repaint(); if (onDragEnd) onDragEnd(); }
        else if (pressTitle && onOpen) onOpen();
        pressTitle = false;
    }
    bool dragging = false;
private:
    void applyFaces() { front.setVisible (! flipped); if (back) back->setVisible (flipped); repaint(); }
    void timerCallback() override
    {
        const bool before = anim < 0.5f;
        anim += 1.0f / 11.0f;
        if (before && anim >= 0.5f) applyFaces();
        if (anim >= 1) { stopTimer(); anim = -1; setTransform ({}); repaint(); return; }
        const float sx = jmax (0.03f, std::abs (1 - 2 * anim));
        const auto c = getBounds().toFloat().getCentre();
        setTransform (AffineTransform::scale (sx, 1, c.x, c.y));
    }
    Rectangle<int> titleR() const { return { 40, 2, getWidth() - 80, 26 }; }
    Rectangle<int> xRect() const { return { getWidth() - 30, kBarY + 2, 16, 16 }; }
    Rectangle<int> flipR() const { return { getWidth() - 28, getHeight() - 26, 20, 20 }; }
    float anim = -1; Point<float> down;
    bool showX = false, overX = false, titleHover = false, flipHover = false, pressTitle = false;
};

// ---------------------------------------------------------------- focus view tile: power light, name, summary, activity bar
class Tile final : public Component, Themed
{
public:
    Tile (SmplLvlEditor& e, String t, RangedAudioParameter* onP) : Themed (e), title (std::move (t))
    {
        if (onP != nullptr)
        {
            att = std::make_unique<ParameterAttachment> (*onP, [this] (float v) { on = v > 0.5f; repaint(); if (onPower) onPower(); }, nullptr);
            att->sendInitialUpdate();
        }
        setMouseCursor (MouseCursor::PointingHandCursor);
    }
    String title; std::function<String()> summary; std::function<void()> onSelect, onRemove, onDragStart, onDragEnd, onPower;
    std::function<void (Point<float>)> onDrag;
    float activity = 0; bool selected = false, soloed = false, removable = true, draggable = true, greyAll = false, on = true, dragging = false;
    void setHoverX (bool hv) { if (hv != showX) { showX = hv; repaint(); } }
    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (selected ? th().ctl : th().sub); g.fillRoundedRectangle (r, 9);
        const bool dash = th().hc && (! on || greyAll) && ! selected && ! dragging;
        if (dash) { Path p; p.addRoundedRectangle (r, 9); Path d; const float dl[] = { 4.0f, 3.0f }; PathStrokeType (th().lw).createDashedStroke (d, p, dl, 2); g.setColour (th().edge); g.fillPath (d); }
        else { g.setColour (selected || dragging ? th().acc : th().edge); g.drawRoundedRectangle (r, 9, (selected ? (th().hc ? 2.5f : 1.5f) : 1.0f) * (selected ? 1.0f : th().lw)); }
        const float a = on && ! greyAll ? 1.0f : th().hc ? 0.75f : 0.45f;
        const auto led = ledR().toFloat().reduced (3);
        if (on && ! greyAll) { g.setColour ((soloed ? th().warn : th().acc).withAlpha (0.35f)); g.fillEllipse (led.expanded (2)); }
        if (th().hc && ! on) { g.setColour (th().edge); g.drawEllipse (led.reduced (1), th().lw); }
        else { g.setColour (on ? (soloed ? th().warn : th().acc) : th().ledOff); g.fillEllipse (led); }
        if (! ed.getLabels())
        {
            const float x0 = (float) ledR().getRight() + 4, avail = (float) getWidth() - x0 - 6;
            float fs = 9.5f, tw = 0;   // long names (DIMENSION 2) shrink to fit the tile
            { const auto fnt = uiFont (fs, selected); for (auto ch : title) { const float w = GlyphArrangement::getStringWidth (fnt, String::charToString (ch)); tw += ch == ' ' ? w * 0.5f : w + 2.0f; } }
            if (tw > avail) fs = jmax (6.5f, fs * avail / tw);
            g.setColour ((selected ? th().ink : th().dim).withMultipliedAlpha (a)); g.setFont (uiFont (fs, selected));
            Knob::drawSpaced (g, title, x0, (float) (getHeight() - 12) / 2, 12);
        }
        else
        {
        g.setColour (th().dim.withMultipliedAlpha (a)); g.setFont (uiFont (9.0f));
        Knob::drawSpaced (g, title, (float) ledR().getRight() + 2, 7, 12);
        g.setColour (th().ink.withMultipliedAlpha (a)); g.setFont (uiFont (13.0f, true));
        g.drawFittedText (summary ? summary() : String(), Rectangle<int> (11, 21, getWidth() - 20, 16), Justification::centredLeft, 1, 0.75f);
        auto bar = Rectangle<float> (11, (float) getHeight() - 11, (float) getWidth() - 22, 4);
        g.setColour (th().edge); g.fillRoundedRectangle (bar, 2);
        if (activity > 0.005f) { g.setColour (th().acc.withMultipliedAlpha (a)); g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * jlimit (0.0f, 1.0f, activity)), 2); }
        }
        if (showX && removable && ! dragging)
        {
            const auto xr = xRect().toFloat();
            if (overX) { g.setColour (Colour (0xffe5534b)); g.fillRoundedRectangle (xr, 4); }
            g.setColour (overX ? Colours::white : th().dim);
            const auto c = xr.getCentre();
            g.drawLine (c.x - 3, c.y - 3, c.x + 3, c.y + 3, 1.4f); g.drawLine (c.x - 3, c.y + 3, c.x + 3, c.y - 3, 1.4f);
        }
    }
    void mouseMove (const MouseEvent& e) override { const bool ox = showX && removable && xRect().contains (e.getPosition()); if (ox != overX) { overX = ox; repaint(); } }
    void mouseExit (const MouseEvent&) override { if (overX) { overX = false; repaint(); } }
    void mouseDown (const MouseEvent& e) override
    {
        pressed = false;
        if (showX && removable && xRect().contains (e.getPosition())) { if (onRemove) onRemove(); return; }
        if (att != nullptr && ledR().contains (e.getPosition())) { att->setValueAsCompleteGesture (on ? 0.0f : 1.0f); return; }
        pressed = true; down = e.position;
    }
    void mouseDrag (const MouseEvent& e) override
    {
        if (! pressed || ! draggable) return;
        if (! dragging && e.position.getDistanceFrom (down) > 4) { dragging = true; toFront (false); repaint(); if (onDragStart) onDragStart(); }
        if (dragging && onDrag) onDrag (e.getEventRelativeTo (getParentComponent()).position);
    }
    void mouseUp (const MouseEvent&) override
    {
        if (dragging) { dragging = false; repaint(); if (onDragEnd) onDragEnd(); }
        else if (pressed && onSelect) onSelect();
        pressed = false;
    }
private:
    Rectangle<int> ledR() const { return ed.getLabels() ? Rectangle<int> { 5, 2, 16, 16 } : Rectangle<int> { 7, (getHeight() - 16) / 2, 16, 16 }; }
    Rectangle<int> xRect() const { return { getWidth() - 20, ed.getLabels() ? 4 : (getHeight() - 15) / 2, 15, 15 }; }
    std::unique_ptr<ParameterAttachment> att;
    Point<float> down; bool pressed = false, showX = false, overX = false;
};

// ---------------------------------------------------------------- focus view: the selected module's full controls
class FocusBox final : public Component, Themed
{
public:
    explicit FocusBox (SmplLvlEditor& e) : Themed (e) {}
    std::unique_ptr<Face> face;
    std::vector<int> seps;   // x of thin separators
    String title;
    bool greyAll = false, moduleOff = false;
    static constexpr int kLeftW = 170, kBarH = 44;   // body keeps its old width (panel - kLeftW), left-aligned under the bar
    void setFace (std::unique_ptr<Face> f) { face = std::move (f); if (face) { addAndMakeVisible (*face); resized(); } repaint(); }
    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (th().sub); g.fillRoundedRectangle (r, 14);
        g.setColour (th().acc.withAlpha (0.7f)); g.drawRoundedRectangle (r, 14, 1);
        g.setColour (th().edge);
        g.fillRect (14.0f, (float) kBarH, (float) getWidth() - 28, 1.0f);
        for (int x : seps) g.fillRect ((float) x, (float) kBarH + 16, 1.0f, (float) getHeight() - kBarH - 32);
        g.setColour (th().ink); g.setFont (uiFont (14.0f, true));
        Knob::drawSpaced (g, title, 22, (kBarH - 20) / 2.0f, 20);
    }
    void paintOverChildren (Graphics& g) override
    {
        if (! moduleOff && ! greyAll) return;
        g.setColour (th().sub.withAlpha (0.65f));
        g.fillRoundedRectangle (getLocalBounds().toFloat().reduced (1).withTrimmedTop ((float) kBarH + 1), 13);
    }
    void resized() override { if (face) face->setBounds (getLocalBounds()); }
};

} // namespace ui

// ================================================================ editor
// Layout D: shared spectrum on top, eight equal chain slots below. Every slot has the same rows:
// grip (0-16) / control area (18-106, centred) / buttons or readout (110-130) / delta (136-152) / title (162).
static constexpr int kW = 1100, kH = 712;
static constexpr float kMinScale = 0.6f, kMaxScale = 2.0f;
static constexpr int kPad = 24, kSpecY = 62;
static constexpr int kGridY = 206, kGridH = 490, kCardH = 238, kGap = 10, kCols = 4;   // grid view
static constexpr int kTileCols = 12, kFocusH = 346;   // focus view: spectrum, the module panel, then the chain (one row, a second past 12)
static int tileRowH (bool labels) { return labels ? 52 : 30; }

namespace
{
double biquadMagDb (const smpl::Biquad& c, double f, double sr)
{
    const double w = 2 * MathConstants<double>::pi * f / sr, cw = std::cos (w), c2 = std::cos (2 * w), sw = std::sin (w), s2 = std::sin (2 * w);
    const double nr = c.b0 + c.b1 * cw + c.b2 * c2, ni = -(c.b1 * sw + c.b2 * s2);
    const double dr = 1 + c.a1 * cw + c.a2 * c2, di = -(c.a1 * sw + c.a2 * s2);
    return 10 * std::log10 ((nr * nr + ni * ni) / (dr * dr + di * di) + 1e-30);
}
enum { kStereoU = smpl::kStereo, kDimU = smpl::kDim, kDlyU = smpl::kDelay, kRevU = smpl::kReverb };
const StringArray kTones { "Brown", "Pink", "White", "Uni-Vox", "All Hits", "Country", "Electronic", "Latin", "Hip-Hop", "Pop", "Low", "Mid", "High" };
const char* kKeys[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
// style parameter and names per module / FX (nullptr: none)
const char* styleIdOf (int base)
{
    switch (base)
    {
        case smpl::kGate: return ids::gateMode;  case smpl::kShape: return ids::tone;   case smpl::kDeEss: return ids::deessMode;
        case smpl::kComp: return ids::compChar;  case smpl::kEq: return ids::eqChar;    case smpl::kSat: return ids::satMode;
        case smpl::kTune: return ids::tuneScale; case smpl::kLimit: return ids::limStyle;
        case kStereoU: return ids::stereoMode;   case kDimU: return ids::dimType;       case kDlyU: return ids::dlyPing; case kRevU: return ids::revSync;
        default: return nullptr;
    }
}
StringArray styleNamesOf (int base)
{
    switch (base)
    {
        case smpl::kGate: return { "Smooth", "Hard" };  case smpl::kShape: return kTones;  case smpl::kDeEss: return { "Smart", "Smart 2", "Manual" };
        case smpl::kComp: return { "Classic", "76", "1B", "2B", "XV", "Pro" };  case smpl::kEq: return { "Clean", "Smooth", "Vintage" };
        case smpl::kSat: return { "Clean", "Even", "Odd", "Crush", "Tube", "Class A", "Model B" };  case smpl::kTune: return { "Chromatic", "Major", "Minor" };
        case smpl::kLimit: return { "Vocal", "Clip", "Hybrid" };
        case kStereoU: return { "Width", "Haas" };  case kDimU: return { "Chorus", "Flanger", "Phaser" };  case kDlyU: return { "Stereo", "Ping-pong" };  case kRevU: return { "Free", "Sync" };
        default: return {};
    }
}
void shapeColours (ui::ModeSwitch& ts)
{
    ts.setGroups ({ 0, 3 }, { 1, 3 });
    ts.bg = { Colour (0xff8a5a34), Colour (0xffff8fb3), Colour (0xfff4f4f6), Colour (0xff9887ef) };
    ts.fg = { Colours::white, Colour (0xff3a0d1c), Colour (0xff1b1d22), Colours::white };
    ts.textDark  = { Colour (0xffc98a5a), Colour (0xffff8fb3), Colour (0xffffffff), Colour() };
    ts.textLight = { Colour (0xff8a5228), Colour (0xffd2477a), Colour (0xff7d8696), Colour() };
}
void centre (Component* c, int cx, int y, int w, int h) { if (c != nullptr) c->setBounds (cx - w / 2, y, w, h); }
// equal cells, centred in r: items laid out in rows of 'cols'
void gridPlace (const std::vector<Component*>& v, Rectangle<int> r, int cols, int cw, int ch)
{
    const int n = (int) v.size(); if (n == 0) return;
    cols = jmin (cols, n);
    const int rows = (n + cols - 1) / cols, y0 = r.getY() + (r.getHeight() - rows * ch) / 2;
    for (int i = 0; i < n; ++i)
    {
        const int row = i / cols, inRow = jmin (cols, n - row * cols), x0 = r.getCentreX() - inRow * cw / 2;
        v[(size_t) i]->setBounds (x0 + (i % cols) * cw, y0 + row * ch, cw, ch);
    }
}
}

// ---------------------------------------------------------------- small helper: instance tabs (1 | 2, 1 | +)
namespace ui
{
class InstTabs final : public Component, Themed
{
public:
    explicit InstTabs (SmplLvlEditor& e) : Themed (e) { setMouseCursor (MouseCursor::PointingHandCursor); }
    StringArray labels; int cur = 0; std::function<void (int)> onClick;
    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        const float w = r.getWidth() / labels.size();
        for (int i = 0; i < labels.size(); ++i)
        {
            const auto b = Rectangle<float> (r.getX() + i * w, r.getY(), w, r.getHeight()).reduced (1);
            const bool on = i == cur;
            g.setColour (on ? th().acc : th().seg); g.fillRoundedRectangle (b, 6);
            g.setColour (on ? th().acc : th().edge); g.drawRoundedRectangle (b, 6, 1 * th().lw);
            g.setColour (on ? th().onAcc : th().dim); g.setFont (uiFont (11.0f, true)); g.drawText (labels[i], b, Justification::centred);
        }
    }
    void mouseDown (const MouseEvent& e) override { const int i = jlimit (0, labels.size() - 1, (int) (e.position.x / getWidth() * labels.size())); if (onClick) onClick (i); }
};
}

SmplLvlEditor::SmplLvlEditor (SmplLvlProcessor& p) : AudioProcessorEditor (&p), proc (p)
{
    PropertiesFile::Options o;
    o.applicationName = "SMPL VOX";
    o.filenameSuffix = "settings";
    o.folderName = "SMPL VOX";
    o.osxLibrarySubFolder = "Application Support";
   #if JUCE_LINUX
    o.folderName = ".config/SMPL VOX";
   #endif
    prefs = std::make_unique<PropertiesFile> (o);
    light = prefs->getBoolValue ("light", false);
    hue = (float) prefs->getDoubleValue ("hue", 350.0);
    scale = jlimit (kMinScale, kMaxScale, (float) prefs->getDoubleValue ("scale", 1.0));
    labels = prefs->getBoolValue ("labels", false);
    contrast = light ? 0 : jlimit (0, 2, prefs->getIntValue ("contrast", 0));
    dark2 = ! light && contrast == 0 && prefs->getBoolValue ("dark2", false);
    th = ui::Theme::make (light, hue, contrast, dark2);
    content.setSize (kW, kH);

    auto& s = proc.apvts;
    view = jlimit (0, 1, (int) s.state.getProperty ("uiView", 0));
    sel = (int) s.state.getProperty ("uiSel", -1);
    flipMask = (juce::uint32) (int) s.state.getProperty ("uiFlip", 0);

    viewBtn = std::make_unique<ui::IconButton> (*this, ui::IconButton::palette);
    presetBar = std::make_unique<ui::PresetBar> (*this);
    bypassBtn = std::make_unique<ui::IconButton> (*this, ui::IconButton::power);
    bypassBtn->accentWhenOn = true;
    matchBtn = std::make_unique<ui::IconButton> (*this, ui::IconButton::match);
    matchBtn->accentWhenOn = true;
    deltaBtn = std::make_unique<ui::IconButton> (*this, ui::IconButton::delta);
    deltaBtn->accentWhenOn = true;
    linkBtn = std::make_unique<ui::IconButton> (*this, ui::IconButton::link);
    linkBtn->accentWhenOn = true;
    viewToggle = std::make_unique<ui::ViewToggle> (*this);
    viewToggle->view = view;
    viewToggle->onChange = [this] (int v) { setViewMode (v); };

    inMeter = std::make_unique<ui::TrimMeter> (*this, *s.getParameter (ids::inGain), "IN", false);
    outMeter = std::make_unique<ui::TrimMeter> (*this, *s.getParameter (ids::outGain), "OUT", true);
    spectrum = std::make_unique<ui::Spectrum> (*this);

    gridVp = std::make_unique<Viewport>();
    gridVp->setViewedComponent (&gridBox, false);
    gridVp->setScrollBarsShown (true, false);
    gridVp->setScrollBarThickness (6);
    focusBox = std::make_unique<ui::FocusBox> (*this);
    picker = std::make_unique<ui::Picker> (*this);
    addCard = std::make_unique<ui::AddSlot> (*this);
    addTile = std::make_unique<ui::AddSlot> (*this);
    addCard->onClick = [this] { openPicker (*addCard); };
    addTile->onClick = [this] { openPicker (*addTile); };
    gridBox.addChildComponent (*addCard);
    tileBox.addChildComponent (*addTile);

    // ---- one card + one tile per module / FX
    for (int uid = 0; uid < kNumUid; ++uid)
    {
        auto& it = items[(size_t) uid];
        it.card = std::make_unique<ui::Card> (*this, titleOf (uid));
        auto& c = *it.card;
        RangedAudioParameter* onP = onParamOf (uid);
        auto* pw = new ui::PowerToggle (*this, *onP);
        it.own.emplace_back (pw);
        pw->rad = 9; c.power = pw;
        pw->onChange = [this] { refreshGrey(); };
        {
            auto* d = new ui::DeltaBtn (*this, [this] { return proc.effectiveDelta(); }, [this] (int v) { proc.setDelta (v); }, 2 + uid);
            it.own.emplace_back (d);
            it.delta = d; c.delta = d;
            pw->onTurnedOff = [this, uid] { if (proc.effectiveDelta() == 2 + uid) proc.setDelta (0); };
        }
        buildFace (uid, 0, c.front);
        if (hasBack (uid)) { c.back = std::make_unique<ui::Face>(); buildFace (uid, 1, *c.back); }
        c.flipped = (flipMask >> uid) & 1u;
        c.removable = c.draggable = true;
        c.init();
        c.onOpen = [this, uid] { selectModule (uid); setViewMode (0); };
        c.onFlip = [this, uid] { flipMask ^= (1u << uid); saveUi(); };
        c.onRemove = [this, uid] { picker->hide(); proc.removeModule (uid); syncOrder(); };
        c.onDragStart = [this, uid] { dragId = uid; };
        c.onDrag = [this, uid] (Point<float> pt) { dragItem (uid, pt); };
        c.onDragEnd = [this] { dragId = -1; layoutItems (true); };
        gridBox.addChildComponent (c);

        it.tile = std::make_unique<ui::Tile> (*this, titleOf (uid), onP);
        auto& t = *it.tile;
        t.removable = t.draggable = true;
        t.summary = [this, uid] { return summaryOf (uid); };
        t.onSelect = [this, uid] { selectModule (uid); };
        t.onRemove = [this, uid] { picker->hide(); proc.removeModule (uid); syncOrder(); };
        t.onPower = [this] { refreshGrey(); };
        t.onDragStart = [this, uid] { dragId = uid; };
        t.onDrag = [this, uid] (Point<float> pt) { dragItem (uid, pt); };
        t.onDragEnd = [this] { dragId = -1; layoutItems (true); };
        tileBox.addChildComponent (t);
    }
    {   // RES on the display: handles drag frequency, wheel Q; LEARN sets the band to the peak at a 3 dB range
        auto setP = [this] (const String& id, float v) { auto* pp = proc.apvts.getParameter (id); pp->beginChangeGesture(); pp->setValueNotifyingHost (pp->convertTo0to1 (v)); pp->endChangeGesture(); };
        auto learned = [this, setP] (int b, float hz) { setP (ids::res (b, 0), hz); setP (ids::res (b, 3), 3.0f); setResTab (b); };
        spectrum->onLearned = learned;
        spectrum->onShapeLearned = [this, setP] (int tone, float lo, float hi) { setP (ids::tone, (float) tone); setP (ids::shapeLo, lo); setP (ids::shapeHi, hi); };
        spectrum->onSugClick = [this, learned] { const int b = spectrum->learnBand; const float hz = spectrum->learnSug; spectrum->stopLearn(); if (b >= 0 && hz > 0) learned (b, hz); };
        spectrum->onResPick = [this] (int b) { if (b != resTab) setResTab (b); };
        spectrum->onResGesture = [this] (int b, bool begin) { auto* pp = proc.apvts.getParameter (ids::res (b, 0)); if (begin) pp->beginChangeGesture(); else pp->endChangeGesture(); };
        spectrum->onDsHz = [this] (int e, float hz) { const bool two = sel == smpl::kDeEss2; auto* pp = proc.apvts.getParameter (String (e ? ids::deessHi : ids::deessLo) + (two ? "2" : "")); pp->setValueNotifyingHost (pp->convertTo0to1 (hz)); };
        spectrum->onDsGesture = [this] (int e, bool begin) { const bool two = sel == smpl::kDeEss2; auto* pp = proc.apvts.getParameter (String (e ? ids::deessHi : ids::deessLo) + (two ? "2" : "")); if (begin) pp->beginChangeGesture(); else pp->endChangeGesture(); };
        spectrum->onResHz = [this] (int b, float hz) { auto* pp = proc.apvts.getParameter (ids::res (b, 0)); pp->setValueNotifyingHost (pp->convertTo0to1 (hz)); };
        spectrum->onResQ = [this, setP] (int b, float k) { const float q = proc.apvts.getRawParameterValue (ids::res (b, 1))->load(); setP (ids::res (b, 1), jlimit (1.0f, 16.0f, q * k)); };
    }
    viewPopup = std::make_unique<ui::ViewPopup> (*this);

    for (Component* c : std::initializer_list<Component*> { viewBtn.get(), presetBar.get(), bypassBtn.get(), matchBtn.get(), deltaBtn.get(), linkBtn.get(), viewToggle.get(),
                                                           inMeter.get(), outMeter.get(), spectrum.get() })
        content.addAndMakeVisible (c);
    content.addChildComponent (*gridVp);
    content.addChildComponent (tileBox);
    content.addChildComponent (*focusBox);
    content.addChildComponent (viewPopup.get());
    content.addChildComponent (picker.get());

    content.onPaint = [this] (Graphics& g) { paintContent (g); };
    content.onResize = [this] { layoutContent(); };
    content.onMouseDown = [this] (const MouseEvent&)
    {
        if (viewPopup->isVisible()) { viewPopup->setVisible (false); viewBtn->on = false; viewBtn->repaint(); }
    };
    addAndMakeVisible (content);

    bypassAtt = std::make_unique<ParameterAttachment> (*s.getParameter (ids::bypass),
                                                       [this] (float v) { bypassed = v > 0.5f; bypassBtn->on = bypassed; bypassBtn->repaint(); refreshGrey(); }, nullptr);
    bypassAtt->sendInitialUpdate();
    bypassBtn->onClick = [this] { bypassAtt->setValueAsCompleteGesture (bypassed ? 0.0f : 1.0f); };
    matchAtt = std::make_unique<ParameterAttachment> (*s.getParameter (ids::matchBypass),
                                                      [this] (float v) { matched = v > 0.5f; matchBtn->on = matched; matchBtn->repaint(); refreshGrey(); }, nullptr);
    matchAtt->sendInitialUpdate();
    matchBtn->onClick = [this] { matchAtt->setValueAsCompleteGesture (matched ? 0.0f : 1.0f); };
    linkAtt = std::make_unique<ParameterAttachment> (*s.getParameter (ids::deltaChain),
                                                     [this] (float v) { linked = v > 0.5f; linkBtn->on = linked; linkBtn->repaint(); }, nullptr);
    linkAtt->sendInitialUpdate();
    linkBtn->onClick = [this] { linkAtt->setValueAsCompleteGesture (linked ? 0.0f : 1.0f); };
    for (auto& it : items) if (auto* pw = dynamic_cast<ui::PowerToggle*> (it.card->power)) pw->init();
    syncDelta();
    deltaBtn->onClick = [this] { proc.setDelta (deltaVal == 1 ? 0 : 1); syncDelta(); };
    viewBtn->onClick = [this] { viewPopup->setVisible (! viewPopup->isVisible()); viewBtn->on = viewPopup->isVisible(); viewPopup->toFront (false); repaint(); };

    order = proc.getOrder();
    if (! order.has (sel)) sel = order.size() > 0 ? order[0] : -1;
    syncOrder();
    selectModule (sel);
    setViewMode (view);
    proc.analyzerWanted = true;
    setResizable (true, true);
    ready = true;
    layoutSize();
    startTimerHz (30);
}

SmplLvlEditor::~SmplLvlEditor()
{
    proc.analyzerWanted = false;
    stopTimer();
    focusBox->setFace (nullptr);
}

// ---------------------------------------------------------------- names, summaries, activity
String SmplLvlEditor::titleOf (int uid) const
{
    static const char* t[kNumUid] = { "FILTER", "GATE", "LEVEL", "SHAPE", "COMP", "DE-ESS", "EQ", "SAT", "COMP 2", "DE-ESS 2", "EQ 2", "SAT 2", "TUNE", "RES", "LIMIT",
                                      "STEREO", "DIMENSION", "DELAY", "REVERB", "DIMENSION 2" };
    return t[uid];
}

RangedAudioParameter* SmplLvlEditor::onParamOf (int uid) const
{
    return proc.apvts.getParameter (ids::moduleOn (uid));
}

String SmplLvlEditor::summaryOf (int uid) const
{
    auto& s = proc.apvts;
    const bool two = uid < smpl::kNumModules && smpl::instanceOf (uid) == 1;
    auto P = [&] (const char* id) { return s.getRawParameterValue (two ? String (id) + "2" : String (id))->load(); };
    const int base = uid < smpl::kNumModules ? smpl::baseModule (uid) : uid;
    switch (base)
    {
        case smpl::kLowCut:
        {
            const float hz = SmplLvlProcessor::lowCutHzFromNorm (P (ids::lowCut)), lp = s.getRawParameterValue (ids::hiCut)->load();
            const String h = hz <= 0 ? String() : String (roundToInt (hz)) + " Hz", l = lp >= kHiCutOff ? String() : String (lp / 1000, 1) + "k";
            return h.isEmpty() && l.isEmpty() ? String ("OFF") : h.isEmpty() ? "LP " + l : l.isEmpty() ? h : h + " / " + l;
        }
        case smpl::kLevel: { const float g = proc.engine.tele.gainDb.load(); return (g > 0 ? "+" : "") + String (g, 1) + " dB"; }
        case smpl::kRes: { int n = 0; for (int b = 0; b < 2; ++b) n += s.getRawParameterValue (ids::res (b, 3))->load() > 0.05f ? 1 : 0; return n == 0 ? String ("OFF") : String (n) + (n == 1 ? " band" : " bands"); }
        case smpl::kTune: return String (kKeys[jlimit (0, 11, roundToInt (P (ids::tuneKey)))]) + " " + styleNamesOf (base)[jlimit (0, 2, roundToInt (P (ids::tuneScale)))];
        case kStereoU: return P (ids::stereoMode) < 0.5f ? String (roundToInt (P (ids::stereo))) + "%" : "Haas " + String (roundToInt (P (ids::haasMs))) + " ms";
        default: break;
    }
    if (const char* st = styleIdOf (base)) { const auto n = styleNamesOf (base); return n[jlimit (0, n.size() - 1, roundToInt (P (st)))]; }
    return {};
}

float SmplLvlEditor::activityOf (int uid) const
{
    const auto& t = proc.engine.tele;
    auto& s = proc.apvts;
    const bool two = uid < smpl::kNumModules && smpl::instanceOf (uid) == 1;
    auto P = [&] (const char* id) { return s.getRawParameterValue (two ? String (id) + "2" : String (id))->load(); };
    const int base = uid < smpl::kNumModules ? smpl::baseModule (uid) : uid;
    switch (base)
    {
        case smpl::kLowCut: return SmplLvlProcessor::lowCutHzFromNorm (P (ids::lowCut)) > 0 ? P (ids::lowCut) : 0.0f;
        case smpl::kGate:   return t.gated.load() ? 1.0f : 0.0f;
        case smpl::kLevel:  return std::abs (t.gainDb.load()) / 14.0f;
        case smpl::kShape:  return P (ids::shape) / 100.0f;
        case smpl::kDeEss:  return (two ? t.deessGr2 : t.deessGr).load() / 12.0f;
        case smpl::kRes:    return jmax (t.resGr1.load(), t.resGr2.load()) / 12.0f;
        case smpl::kComp:   return (two ? t.compGr2 : t.compGr).load() / 20.0f;
        case smpl::kEq:     return (std::abs (P (ids::eqLow)) + std::abs (P (ids::eqMid)) + std::abs (P (ids::eqHigh))) / 24.0f + P (ids::eqAir) / 200.0f;
        case smpl::kSat:    return P (ids::sat) / 100.0f;
        case smpl::kTune:   return jmin (1.0f, std::abs (t.tuneCents.load()) / 100.0f);
        case smpl::kLimit:  return (t.limGr.load() + t.limClip.load()) / 12.0f;
        case kStereoU:      return P (ids::stereoMode) < 0.5f ? P (ids::stereo) / 100.0f : P (ids::haasMs) / 40.0f;
        case kDimU:         return P (ids::dimMix) / 100.0f;
        case kDlyU:         return P (ids::dlyMix) / 100.0f;
        case kRevU:         return P (ids::revMix) / 100.0f;
        default: return 0.0f;
    }
}

bool SmplLvlEditor::hasBack (int uid) const
{
    const int base = uid < smpl::kNumModules ? smpl::baseModule (uid) : uid;
    return base == smpl::kLowCut || base == smpl::kLevel || base == smpl::kShape || base == smpl::kRes || base == smpl::kComp || base == smpl::kEq || base == smpl::kSat
        || base == smpl::kTune || base == kDimU || base == kDlyU || base == kRevU;
}

// ---------------------------------------------------------------- the controls of one module: card front (0), card back (1), focus panel (2)
void SmplLvlEditor::buildFace (int uid, int kind, ui::Face& f)
{
    using namespace ui;
    auto& s = proc.apvts;
    const bool front = kind == 0, focus = kind == 2;
    const int base = smpl::baseModule (uid);
    const bool two = smpl::instanceOf (uid) == 1;
    auto& t = proc.engine.tele;
    auto P = [&s, two] (const char* pid) -> RangedAudioParameter& { return *s.getParameter (two ? String (pid) + "2" : String (pid)); };
    auto raw = [&s, two] (const char* pid) { return s.getRawParameterValue (two ? String (pid) + "2" : String (pid)); };
    auto txt = [] (RangedAudioParameter* p) { return [p] (float n) { return p->getText (n, 0); }; };
    auto knob = [&] (RangedAudioParameter& p, String lbl, int size, Knob::Fmt fm = {})
    {
        auto* k = f.add (std::make_unique<Knob> (*this, p, lbl, false, fm ? std::move (fm) : txt (&p)));
        k->size = size; k->showLabel = lbl.isNotEmpty(); k->labelSize = size < 50 ? 9.0f : 10.5f;
        return k;
    };
    auto fader = [&] (RangedAudioParameter& p, GateFader::Fmt fm, float dflt, float len) { auto* g = f.add (std::make_unique<GateFader> (*this, p, std::move (fm), dflt)); g->trackLen = len; return g; };
    auto meterBar = [&] (MeterBar::Mode md, float range, std::array<int, 5> sc, std::function<float()> v)
    {
        auto* m = f.add (std::make_unique<MeterBar> (*this, md, range, sc));
        f.ticks.push_back ([m, v] { m->value = v(); m->repaint(); });
        return m;
    };
    auto caption = [&] (String text) { auto* c = f.add (std::make_unique<Readout> (*this)); c->dim = true; c->plainSize = 10.0f; c->text = [text] { return text; }; return c; };
    auto liveText = [&] (std::function<String()> fn, float size) { auto* c = f.add (std::make_unique<Readout> (*this)); c->fontSize = size; c->text = std::move (fn); f.ticks.push_back ([c] { c->repaint(); }); return c; };
    auto seg = [&] (RangedAudioParameter& p, StringArray n) { return f.add (std::make_unique<SegButtons> (*this, p, std::move (n))); };
    auto showIf = [&] (std::vector<Component*> cs, std::function<bool()> cond) { f.ticks.push_back ([cs, cond] { const bool v = cond(); for (auto* c : cs) if (c->isVisible() != v) c->setVisible (v); }); };
    const auto pctF = [] (float v) { return String (roundToInt (v)); };
    const int kHero = focus ? 128 : 96, kFad = focus ? 150 : 112, kMet = focus ? 150 : 104, kSm = focus ? 52 : 44;

    // ---- shared parts: style switch (card front) or the left column (focus)
    ModeSwitch* style = nullptr;
    std::function<void (Rectangle<int>&)> left;   // focus: lays out the left column, leaves the controls' area
    const char* stId = styleIdOf (base);
    if (front && stId != nullptr)
    {
        style = f.add (std::make_unique<ModeSwitch> (*this, P (stId), styleNamesOf (base)));
        if (base == smpl::kShape) shapeColours (*style);
    }
    if (focus)
    {
        auto* pw = f.add (std::make_unique<PowerToggle> (*this, *onParamOf (uid)));
        pw->rad = 10; pw->init(); pw->onChange = [this] { refreshGrey(); };
        DeltaBtn* dl = nullptr;
        { dl = f.add (std::make_unique<DeltaBtn> (*this, [this] { return proc.effectiveDelta(); }, [this] (int v) { proc.setDelta (v); }, 2 + uid)); focusDelta = dl; }
        InstTabs* tabs = nullptr;
        if (smpl::secondOf (base) >= 0)
        {
            tabs = f.add (std::make_unique<InstTabs> (*this));
            const int other = two ? base : smpl::secondOf (base);
            tabs->labels = { "1", order.has (other) || two ? "2" : "+" };
            tabs->cur = two ? 1 : 0;
            tabs->onClick = [this, other, two] (int i)
            {
                if (i == (two ? 1 : 0)) return;
                // runs after this click: selecting rebuilds the panel (and these tabs)
                Component::SafePointer<SmplLvlEditor> sp (this);
                MessageManager::callAsync ([sp, other]
                {
                    if (sp == nullptr) return;
                    if (! sp->order.has (other))
                    {
                        const int b = smpl::baseModule (other); int pos = -1;
                        for (int k = 0; k < sp->order.size(); ++k) if (sp->order[(size_t) k] == b) pos = k + 1;
                        const int id = sp->proc.addModule (b, pos); sp->syncOrder(); if (id >= 0) sp->selectModule (id); return;
                    }
                    sp->selectModule (other);
                });
            };
        }
        StyleList* list = nullptr; ModeSwitch* keySw = nullptr;
        if (stId != nullptr)
        {
            const auto names = styleNamesOf (base);
            if (base != smpl::kShape) list = f.add (std::make_unique<StyleList> (*this, P (stId), names, names.size()));
        }
        if (base == smpl::kTune)
        {   // key + excluded notes: the same switch as on the card, opens the key picker
            keySw = f.add (std::make_unique<ModeSwitch> (*this, P (ids::tuneScale), styleNamesOf (base)));
            auto* keyP = &P (ids::tuneKey);
            keySw->setPrefixParam (*keyP);
            keySw->prefix = [keyP] { return String (kKeys[jlimit (0, 11, roundToInt (keyP->convertFrom0to1 (keyP->getValue())))]); };
            keySw->onClick = [this, keySw] { KeyPicker::open (*this, *keySw, proc.apvts); };
        }
        focusBox->title = titleOf (uid);
        float tw = 0;   // title width as FocusBox draws it (spaced)
        { const auto fnt = uiFont (14.0f, true); for (auto ch : focusBox->title) { const float w = GlyphArrangement::getStringWidth (fnt, String::charToString (ch)); tw += ch == ' ' ? w * 0.5f : w + 2.0f; } }
        const int nStyles = list != nullptr ? styleNamesOf (base).size() : 0;
        left = [pw, dl, tabs, list, keySw, tw, nStyles] (Rectangle<int>& r)
        {
            const int H = FocusBox::kBarH;
            int x = 22 + roundToInt (tw) + 14;
            if (dl) { dl->setBounds (x, (H - 16) / 2, 22, 16); x += 30; }
            pw->setBounds (x, (H - 28) / 2, 28, 28);
            int rx = r.getRight() - 16;
            if (list) { const int w = nStyles * 74; list->setBounds (r.getCentreX() - w / 2, (H - 24) / 2, w, 24); }
            if (keySw) { rx -= 150; keySw->setBounds (rx, (H - 30) / 2, 150, 30); rx -= 14; }
            if (tabs) { rx -= 64; tabs->setBounds (rx, (H - 24) / 2, 64, 24); }
            r = r.withTrimmedTop (H);
        };
    }
    // the per-module part lays out 'body'; the style row sits under it on the card front
    std::function<void (Rectangle<int>)> body;
    auto fseps = std::make_shared<std::vector<int>>();   // focus: separators (x) between control groups
    auto split = [fseps] (Rectangle<int>& r, float frac) { auto a = r.removeFromLeft (roundToInt (r.getWidth() * frac)); fseps->push_back (a.getRight()); r.removeFromLeft (12); return a; };

    switch (base)
    {
        case smpl::kLowCut:
        {
            const StringArray slopes { "6", "12", "18", "24", "36", "48" };
            auto slopeList = [&] (const char* id) { return f.add (std::make_unique<StyleList> (*this, P (id), slopes, 3)); };
            if (kind == 1)
            {   // back: the two slopes
                auto* c1 = caption ("HP SLOPE"); auto* l1 = slopeList (ids::lcSlope);
                auto* c2 = caption ("LP SLOPE"); auto* l2 = slopeList (ids::hcSlope);
                body = [c1, l1, c2, l2] (Rectangle<int> r)
                {
                    const int w = jmin (168, r.getWidth() - 24), x = r.getCentreX() - w / 2, h = l1->preferredHeight(), y = r.getCentreY() - (2 * h + 52) / 2;
                    c1->setBounds (x, y, w, 14); l1->setBounds (x, y + 18, w, h);
                    c2->setBounds (x, y + h + 34, w, 14); l2->setBounds (x, y + h + 52, w, h);
                };
                break;
            }
            auto* fd = fader (P (ids::lowCut), [] (float v) { const float hz = SmplLvlProcessor::lowCutHzFromNorm (v); return hz <= 0 ? String ("OFF") : String (roundToInt (hz)) + " Hz"; }, 0.0f, (float) kFad);
            for (float hz : { 40.0f, 60.0f, 80.0f, 100.0f, 120.0f }) fd->detents.push_back (SmplLvlProcessor::lowCutNormFromHz (hz));
            auto* lp = fader (P (ids::hiCut), [] (float v) { return v >= kHiCutOff ? String ("OFF") : String (v / 1000, 1) + " kHz"; }, 20000.0f, (float) kFad);
            for (float hz : { 5000.0f, 10000.0f, 15000.0f }) lp->detents.push_back (P (ids::hiCut).convertTo0to1 (hz));
            lp->fillTop = true;
            auto* cp = caption ("HP"); auto* cl = caption ("LP");
            if (! focus)
            {
                body = [fd, lp, cp, cl, kFad] (Rectangle<int> r)
                {
                    const int y = r.getCentreY() - (kFad + 54) / 2, cx = r.getCentreX();
                    centre (fd, cx - 42, y, 70, kFad + 40); centre (cp, cx - 42, y + kFad + 40, 60, 14);
                    centre (lp, cx + 42, y, 70, kFad + 40); centre (cl, cx + 42, y + kFad + 40, 60, 14);
                };
                break;
            }
            auto* s1 = caption ("SLOPE"); auto* l1 = slopeList (ids::lcSlope);
            auto* s2 = caption ("SLOPE"); auto* l2 = slopeList (ids::hcSlope);
            body = [fd, lp, cp, cl, s1, l1, s2, l2, split, kFad] (Rectangle<int> r) mutable
            {
                auto place = [kFad] (Rectangle<int> h, Component* fdr, Component* cap, Component* sc, StyleList* l)
                {
                    const int y = h.getCentreY() - (kFad + 54) / 2, cx = h.getCentreX(), lh = l->preferredHeight();
                    centre (fdr, cx - 90, y, 70, kFad + 40); centre (cap, cx - 90, y + kFad + 40, 60, 14);
                    sc->setBounds (cx - 20, h.getCentreY() - lh / 2 - 22, 150, 14); l->setBounds (cx - 20, h.getCentreY() - lh / 2, 150, lh);
                };
                auto a = split (r, 0.5f);
                place (a, fd, cp, s1, l1); place (r, lp, cl, s2, l2);
            };
            break;
        }
        case smpl::kGate:
        {
            auto* fd = fader (P (ids::gate), [] (float v) { return v <= -79.5f ? String ("OFF") : String (roundToInt (v)); }, -80.0f, (float) kFad);
            auto* mb = meterBar (MeterBar::level, 80.0f, { 0, -20, -40, -60, -80 }, [&t] { return t.detDb.load(); });
            f.ticks.push_back ([mb, &t] { mb->highlight = t.gated.load(); });
            auto* cp = caption ("THR");
            body = [fd, mb, cp, kFad, kMet] (Rectangle<int> r)
            {
                const int cx = r.getCentreX(), y = r.getCentreY() - (kFad + 54) / 2;
                centre (fd, cx - 22, y, 60, kFad + 40); centre (cp, cx - 22, y + kFad + 40, 60, 14);
                mb->setBounds (cx + 18, y + 20 + (kFad - kMet) / 2, 26, kMet);
            };
            break;
        }
        case smpl::kLevel:
        {
            if (kind == 1)
            {
                auto* tg = knob (*s.getParameter (ids::target), "TARGET", kSm);
                auto* in = liveText ([&t] { const float d = t.detDb.load(); return d < -100 ? String ("-inf") : String (d, 1); }, 15.0f);
                auto* ic = caption ("INPUT");
                body = [tg, in, ic] (Rectangle<int> r) { const int cx = r.getCentreX(), y = r.getCentreY() - 40; tg->setBounds (cx - 80, y, 70, 76); in->setBounds (cx + 10, y + 18, 70, 20); ic->setBounds (cx + 10, y + 44, 70, 14); };
                break;
            }
            auto* k = knob (P (ids::level), "", kHero, [] (float v) { return String (roundToInt (v * 100)); });
            auto* mb = meterBar (MeterBar::centre, 14.0f, { 14, 7, 0, -7, -14 }, [&t] { return t.gainDb.load(); });
            auto* gr = liveText ([&t] { const float g = t.gainDb.load(); return (g > 0 ? "+" : "") + String (g, 1) + " dB"; }, focus ? 16.0f : 14.0f);
            if (! focus)
            {
                body = [k, mb, gr, kHero, kMet] (Rectangle<int> r)
                {
                    const int cx = r.getCentreX() - 10, cy = r.getCentreY() - 12;
                    centre (k, cx, cy - kHero / 2 - 12, kHero + 24, kHero + 24); mb->setBounds (cx + kHero / 2 + 18, cy - kMet / 2, 26, kMet);
                    gr->setBounds (r.getX(), r.getBottom() - 26, r.getWidth(), 20);
                };
                break;
            }
            auto* tg = knob (*s.getParameter (ids::target), "TARGET", kSm);
            auto* in = liveText ([&t] { const float d = t.detDb.load(); return d < -100 ? String ("-inf") : String (d, 1); }, 15.0f);
            auto* ic = caption ("INPUT");
            body = [k, mb, gr, tg, in, ic, split, kHero, kMet] (Rectangle<int> r) mutable
            {
                auto a = split (r, 0.62f);
                const int cx = a.getCentreX() - 10, cy = a.getCentreY() - 10;
                centre (k, cx, cy - kHero / 2 - 12, kHero + 24, kHero + 24); mb->setBounds (cx + kHero / 2 + 26, cy - kMet / 2, 26, kMet);
                gr->setBounds (cx - 80, cy + kHero / 2 + 16, 160, 22);
                const int bx = r.getCentreX(), by = r.getCentreY() - 50;
                centre (tg, bx, by, 80, 86); centre (in, bx, by + 92, 90, 20); centre (ic, bx, by + 114, 90, 14);
            };
            break;
        }
        case smpl::kShape:
        {
            if (kind == 1 || focus)
            {
                std::vector<Component*> adv;
                adv.push_back (seg (P (ids::shapeDynamic), { "STATIC", "DYNAMIC" }));
                const int ks = kind == 1 ? 40 : kSm;   // card back: five knobs in two rows
                adv.push_back (knob (P (ids::shapeSpeed), "SPEED", ks));
                adv.push_back (knob (P (ids::shapeBoost), "BOOST", ks));
                adv.push_back (knob (P (ids::shapeCut), "CUT", ks));
                adv.push_back (knob (P (ids::shapeLo), "FROM", ks));
                adv.push_back (knob (P (ids::shapeHi), "TO", ks));
                if (kind == 1) { body = [adv] (Rectangle<int> r) { adv[0]->setBounds (r.getCentreX() - 70, r.getY() + 2, 140, 24); gridPlace ({ adv.begin() + 1, adv.end() }, r.withTrimmedTop (28), 3, 70, 74); }; break; }
                auto* k = knob (P (ids::shape), "", kHero, [] (float v) { return v < 0.005f ? String ("OFF") : String (roundToInt (v * 100)); });
                auto* hidden = f.add (std::make_unique<ModeSwitch> (*this, P (ids::tone), kTones), false);
                shapeColours (*hidden);
                auto* tg = f.add (std::make_unique<GroupToggle> (*this, *hidden, StringArray { "NOISE", "VOCAL" }));
                auto* gp = f.add (std::make_unique<GroupPills> (*this, P (ids::tone), kTones, std::vector<int> { 0, 3 }));
                auto* lb = f.add (std::make_unique<LearnBtn> (*this));
                lb->setComponentID ("shapeLearn");
                lb->isOn = [this] { return spectrum->learnBand == Spectrum::kShapeLearn; };
                lb->label = [this] { return String (spectrum->learnSecs(), 1) + " s"; };
                lb->onClick = [this] { if (spectrum->learnBand == Spectrum::kShapeLearn) spectrum->stopLearn(); else spectrum->startLearn (Spectrum::kShapeLearn, 0.0f); };
                f.ticks.push_back ([lb] { lb->repaint(); });
                body = [k, tg, gp, lb, adv, split, kHero] (Rectangle<int> r) mutable
                {
                    auto a = split (r, 0.42f);
                    const int ph = 2 * GroupPills::kRowH + GroupPills::kGap, top = a.getCentreY() - (kHero + 24 + 10 + ph) / 2, cx = a.getCentreX() - 30;
                    centre (k, cx, top, kHero + 24, kHero + 24); tg->setBounds (cx + kHero / 2 + 22, top + (kHero + 24) / 2 - 28, 48, 56);
                    lb->setBounds (cx + kHero / 2 + 12, top + (kHero + 24) / 2 + 34, 68, 20);
                    gp->setBounds (a.getX() + 4, top + kHero + 34, a.getWidth() - 8, ph);
                    adv[0]->setBounds (r.getCentreX() - 80, r.getY() + 34, 160, 26);
                    gridPlace ({ adv.begin() + 1, adv.end() }, r.withTrimmedTop (70).withTrimmedBottom (10), 3, 86, 96);
                };
                break;
            }
            auto* k = knob (P (ids::shape), "", kHero, [] (float v) { return v < 0.005f ? String ("OFF") : String (roundToInt (v * 100)); });
            auto* tg = f.add (std::make_unique<GroupToggle> (*this, *style, StringArray { "NOISE", "VOCAL" }));
            body = [k, tg, kHero] (Rectangle<int> r) { const int cx = r.getCentreX() - 26, cy = r.getCentreY(); centre (k, cx, cy - kHero / 2 - 12, kHero + 24, kHero + 24); tg->setBounds (cx + kHero / 2 + 16, cy - 26, 44, 50); };
            break;
        }
        case smpl::kDeEss:
        {
            auto* a = knob (P (ids::deess), "", kHero, [] (float v) { return v < 0.005f ? String ("OFF") : String (roundToInt (v * 100)); });
            auto* dtp = &P (ids::deessThresh);
            auto* th_ = knob (*dtp, "", kHero, [dtp] (float v) { return String (roundToInt (dtp->convertFrom0to1 (v))) + " dB"; });
            th_->setVisible (false);
            auto* mode = raw (ids::deessMode);
            f.ticks.push_back ([a, th_, mode] { const bool smart = mode->load() < 1.5f; if (a->isVisible() != smart) { a->setVisible (smart); th_->setVisible (! smart); } });
            auto* mb = meterBar (MeterBar::reduction, 12.0f, { 0, -3, -6, -9, -12 }, [&t, two] { return (two ? t.deessGr2 : t.deessGr).load(); });
            if (! focus)
            {
                body = [a, th_, mb, kHero, kMet] (Rectangle<int> r)
                {
                    const int cx = r.getCentreX() - 14, cy = r.getCentreY();
                    centre (a, cx, cy - kHero / 2 - 12, kHero + 24, kHero + 24); th_->setBounds (a->getBounds());
                    mb->setBounds (cx + kHero / 2 + 20, cy - kMet / 2, 26, kMet);
                };
                break;
            }
            auto* rgRaw = raw (ids::deessRange);
            f.ticks.push_back ([mb, rgRaw] { mb->mark = rgRaw->load() >= 23.95f ? -1.0f : rgRaw->load(); });
            const int kS = focus ? 56 : 44;
            auto hzF = [] (float v) { return String (v / 1000.0f, 1) + "k"; };
            auto* lo = knob (P (ids::deessLo), "FREQ LO", kS, [p = &P (ids::deessLo), hzF] (float v) { return hzF (p->convertFrom0to1 (v)); });
            auto* hi = knob (P (ids::deessHi), "FREQ HI", kS, [p = &P (ids::deessHi), hzF] (float v) { return hzF (p->convertFrom0to1 (v)); });
            auto* rg = knob (P (ids::deessRange), "RANGE", kS, [p = &P (ids::deessRange)] (float v) { return String (p->convertFrom0to1 (v), 1) + " dB"; });
            SegButtons* bs[3] = { seg (P (ids::deessBandS), { "WIDE", "SPLIT" }), seg (P (ids::deessBand2), { "WIDE", "SPLIT" }), seg (P (ids::deessBandM), { "WIDE", "SPLIT" }) };
            for (int m = 0; m < 3; ++m) showIf ({ bs[m] }, [mode, m] { return roundToInt (mode->load()) == m; });
            body = [a, th_, mb, lo, hi, rg, bs, kHero, kMet, kS] (Rectangle<int> r)
            {
                const int cx = r.getCentreX(), cy = r.getCentreY();
                const int hx = cx - 150, kx = cx + 20, rx = cx + 110, mx = cx + 175;
                centre (a, hx, cy - kHero / 2 - 24, kHero + 24, kHero + 24); th_->setBounds (a->getBounds());
                for (auto* b : bs) b->setBounds (hx - 50, cy + kHero / 2 + 8, 100, 20);
                centre (lo, kx, cy - kS - 30, kS + 20, kS + 34);
                centre (hi, kx, cy + 8, kS + 20, kS + 34);
                centre (rg, rx, cy - kS / 2 - 12, kS + 20, kS + 34);
                mb->setBounds (mx, cy - kMet / 2, 26, kMet);
            };
            break;
        }
        case smpl::kRes:
        {
            auto* tb = f.add (std::make_unique<ResTabs> (*this));
            tb->setComponentID ("resTabs");
            tb->onChange = [this] (int b) { setResTab (b); };
            static const char* lbl[6] = { "FREQ", "Q", "THR", "RANGE", "ATK", "REL" };
            const std::vector<int> ks = kind == 0 ? std::vector<int> { 0, 3 } : kind == 1 ? std::vector<int> { 1, 2, 4, 5 } : std::vector<int> { 0, 1, 2, 3, 4, 5 };
            std::vector<std::vector<Knob*>> kn (2);
            for (int b = 0; b < 2; ++b)
                for (int k : ks)
                {
                    auto* pp = s.getParameter (ids::res (b, k));
                    Knob::Fmt fm = [pp, k] (float v)
                    {
                        const float x = pp->convertFrom0to1 (v);
                        if (k == 0) return x >= 1000 ? String (x / 1000, 1) + "k" : String (roundToInt (x));
                        if (k == 4) return x < 10 ? String (x, 1) : String (roundToInt (x));
                        if (k == 5) return String (roundToInt (x));
                        return String (x, 1);
                    };
                    auto* kb = knob (*pp, lbl[k], focus ? 48 : 42, fm);
                    kb->setVisible (b == resTab);
                    kn[(size_t) b].push_back (kb);
                }
            f.resTab = [tb, kn] (int tab) { tb->tab = tab; tb->repaint(); for (int b = 0; b < 2; ++b) for (auto* k : kn[(size_t) b]) k->setVisible (b == tab); };
            tb->tab = resTab;
            MeterBar* mb = nullptr; LearnBtn* lb = nullptr;
            if (kind != 1)
            {
                mb = meterBar (MeterBar::reduction, 12.0f, { 0, -3, -6, -9, -12 }, [this, &t] { return (resTab ? t.resGr2 : t.resGr1).load(); });
                lb = f.add (std::make_unique<LearnBtn> (*this));
                lb->setComponentID ("resLearn");
                lb->isOn = [this] { return spectrum->learnBand == resTab; };
                lb->onClick = [this]
                {
                    if (spectrum->learnBand == resTab) { spectrum->stopLearn(); return; }
                    const int o = 1 - resTab;
                    const bool otherOn = proc.apvts.getRawParameterValue (ids::res (o, 3))->load() > 0.05f;
                    spectrum->startLearn (resTab, otherOn ? proc.apvts.getRawParameterValue (ids::res (o, 0))->load() : 0.0f);
                };
                f.ticks.push_back ([lb] { lb->repaint(); });
            }
            body = [tb, kn, mb, lb, kind] (Rectangle<int> r)
            {
                const int cx = r.getCentreX();
                const int n = (int) kn[0].size(), cols = n == 6 ? 3 : 2, cw = kind == 2 ? 84 : 70, ch = kind == 2 ? 86 : 78;
                const int gw = cols * cw, rows = (n + cols - 1) / cols;
                const int top = r.getY() + (kind == 2 ? 20 : 4);
                tb->setBounds (cx - 50 - (mb ? 16 : 0), top, 100, 22);
                for (int b = 0; b < 2; ++b)
                    for (int i = 0; i < n; ++i)
                        kn[(size_t) b][(size_t) i]->setBounds (cx - gw / 2 - (mb ? 16 : 0) + (i % cols) * cw, top + 30 + (i / cols) * ch, cw, ch);
                if (mb) mb->setBounds (cx + gw / 2 + 2, top + 34, 26, rows * ch - 16);
                if (lb) lb->setBounds (cx - gw / 2 - 16, top + 34 + rows * ch, gw + 32, 24);
            };
            break;
        }
        case smpl::kComp:
        {
            if (kind == 1)
            {
                auto* sg = seg (P (ids::compAuto), { "OFF", "ON" }); auto* cp = caption ("AUTO GAIN");
                body = [sg, cp] (Rectangle<int> r) { centre (cp, r.getCentreX(), r.getCentreY() - 30, 120, 14); centre (sg, r.getCentreX(), r.getCentreY() - 10, 100, 26); };
                break;
            }
            auto* fd = fader (P (ids::comp), pctF, 0.0f, (float) kFad);
            auto* mb = meterBar (MeterBar::reduction, 20.0f, { 0, -5, -10, -15, -20 }, [&t, two] { return (two ? t.compGr2 : t.compGr).load(); });
            if (! focus) { body = [fd, mb, kFad, kMet] (Rectangle<int> r) { const int cx = r.getCentreX(), y = r.getCentreY() - (kFad + 40) / 2; centre (fd, cx - 20, y, 60, kFad + 40); mb->setBounds (cx + 18, y + 20 + (kFad - kMet) / 2, 26, kMet); }; break; }
            auto* sg = seg (P (ids::compAuto), { "OFF", "ON" }); auto* cp = caption ("AUTO GAIN");
            body = [fd, mb, sg, cp, split, kFad, kMet] (Rectangle<int> r) mutable
            {
                auto a = split (r, 0.6f);
                const int cx = a.getCentreX(), y = a.getCentreY() - (kFad + 40) / 2;
                centre (fd, cx - 20, y, 60, kFad + 40); mb->setBounds (cx + 22, y + 20 + (kFad - kMet) / 2, 26, kMet);
                centre (cp, r.getCentreX(), r.getCentreY() - 30, 120, 14); centre (sg, r.getCentreX(), r.getCentreY() - 10, 110, 28);
            };
            break;
        }
        case smpl::kEq:
        {
            std::vector<Component*> adv;
            if (kind != 0)
            {
                adv.push_back (knob (P (ids::eqLoHz), "LOW FREQ", kSm));
                adv.push_back (knob (P (ids::eqMidHz), "MID FREQ", kSm));
                adv.push_back (knob (P (ids::eqHiHz), "HIGH FREQ", kSm));
                adv.push_back (seg (P (ids::airMode), { "Air 1", "Air 2", "Modern", "Vintage" }));
                if (kind == 1) { body = [adv] (Rectangle<int> r) { gridPlace ({ adv.begin(), adv.begin() + 3 }, r.withTrimmedBottom (40), 3, 74, 78); centre (adv[3], r.getCentreX(), r.getBottom() - 36, 200, 24); }; break; }
            }
            const char* fid[6] = { ids::eqCut, ids::eqLow, ids::eqMid, ids::eqHigh, ids::eqAir, ids::eqHcut };
            const char* fl[6] = { "CUT", "LOW", "MID", "HIGH", "AIR", "HCUT" };
            std::vector<BiSlider*> fs;
            for (int i = 0; i < 6; ++i) { auto* b = f.add (std::make_unique<BiSlider> (*this, P (fid[i]), fl[i], i == 0 || i == 4 || i == 5)); b->trackLen = (float) (focus ? 150 : 104); fs.push_back (b); }
            auto* rd = f.add (std::make_unique<Readout> (*this));
            rd->fontSize = 10.0f;
            auto* ap = &s; const String sfx = two ? "2" : "";
            rd->cols = [ap, sfx]
            {
                auto v = [ap, sfx] (const char* id) { return ap->getRawParameterValue (String (id) + sfx)->load(); };
                const float c = v (ids::eqCut), a = v (ids::eqAir), h = v (ids::eqHcut);
                return StringArray { c < 20 ? String ("OFF") : String (roundToInt (c)), String (roundToInt (v (ids::eqLow))), String (roundToInt (v (ids::eqMid))),
                                     String (roundToInt (v (ids::eqHigh))), a < 0.5f ? String ("OFF") : String (roundToInt (a)),
                                     h >= kHcutOff ? String ("OFF") : String (h / 1000, h >= 9950 ? 0 : 1) + "k" };
            };
            f.ticks.push_back ([rd] { rd->repaint(); });
            body = [fs, rd, adv, split, focus] (Rectangle<int> r) mutable
            {
                auto a = focus ? split (r, 0.62f) : r;
                const int sp = focus ? 44 : 34, tl = focus ? 150 : 104, cx = a.getCentreX(), y = a.getCentreY() - (tl + 34) / 2;
                rd->colX.clear(); rd->setBounds (0, y + 1, a.getRight() + 60, 12);
                for (int i = 0; i < 6; ++i)
                {
                    const int x = cx + roundToInt ((i - 2.5f) * sp);
                    fs[(size_t) i]->setBounds (x - sp / 2, y, sp, tl + 34);
                    rd->colX.push_back ((float) x);
                }
                if (! adv.empty()) { gridPlace ({ adv.begin(), adv.begin() + 3 }, r.withTrimmedBottom (50), 2, 90, 96); centre (adv[3], r.getCentreX(), r.getBottom() - 54, 220, 26); }
            };
            break;
        }
        case smpl::kSat:
        {
            std::vector<Component*> adv;
            if (kind != 0)
            {
                adv.push_back (knob (P (ids::satTrim), "TRIM", kSm));
                adv.push_back (knob (P (ids::satMix), "MIX", kSm));
                adv.push_back (knob (P (ids::satLo), "LOW LIMIT", kSm));
                adv.push_back (knob (P (ids::satHi), "HIGH LIMIT", kSm));
                adv.push_back (seg (P (ids::satQ), { "2x", "4x", "8x" }));
                if (kind == 1) { body = [adv] (Rectangle<int> r) { gridPlace ({ adv.begin(), adv.begin() + 4 }, r.withTrimmedBottom (34), 4, 60, 76); centre (adv[4], r.getCentreX(), r.getBottom() - 32, 120, 24); }; break; }
            }
            auto* fd = fader (P (ids::sat), pctF, 0.0f, (float) kFad);
            body = [fd, adv, split, focus, kFad] (Rectangle<int> r) mutable
            {
                auto a = focus ? split (r, 0.4f) : r;
                centre (fd, a.getCentreX(), a.getCentreY() - (kFad + 40) / 2, 60, kFad + 40);
                if (! adv.empty()) { gridPlace ({ adv.begin(), adv.begin() + 4 }, r.withTrimmedBottom (46), 2, 100, 96); centre (adv[4], r.getCentreX(), r.getBottom() - 48, 150, 26); }
            };
            break;
        }
        case smpl::kTune:
        {
            if (kind == 1)
            {
                auto* km = knob (P (ids::tuneMix), "MIX", kSm); auto* kh = knob (P (ids::tuneHum), "HUMANIZE", kSm);
                auto* sg = seg (P (ids::tuneFormant), { "OFF", "ON" }); auto* cp = caption ("FORMANT");
                body = [km, kh, sg, cp] (Rectangle<int> r) { gridPlace ({ km, kh }, r.withTrimmedBottom (50), 2, 80, 78); centre (cp, r.getCentreX(), r.getBottom() - 52, 100, 14); centre (sg, r.getCentreX(), r.getBottom() - 36, 100, 24); };
                break;
            }
            auto* timeP = &P (ids::tuneTime);
            auto* kt = knob (*timeP, "TIME", focus ? 96 : 76, [timeP] (float v) { return String (roundToInt (timeP->convertFrom0to1 (v))) + " ms"; });
            auto* pm = f.add (std::make_unique<PitchMeter> (*this));
            pm->hz = [&t] { return t.tuneHz.load(); }; pm->corr = [&t] { return t.tuneCents.load(); };
            f.ticks.push_back ([pm] { pm->repaint(); });
            if (front)
            {
                auto* keyP = &P (ids::tuneKey);
                style->setPrefixParam (*keyP);
                style->prefix = [keyP] { return String (kKeys[jlimit (0, 11, roundToInt (keyP->convertFrom0to1 (keyP->getValue())))]); };
                style->onClick = [this, style] { KeyPicker::open (*this, *style, proc.apvts); };
                std::array<RangedAudioParameter*, 12> noteP {};
                for (int i = 0; i < 12; ++i) { noteP[(size_t) i] = &P (ids::tuneNote (i).toRawUTF8()); style->watch (*noteP[(size_t) i]); }
                style->suffix = [noteP] { int n = 0; for (auto* q : noteP) n += q->getValue() < 0.5f ? 1 : 0; return n > 0 ? String (CharPointer_UTF8 (" \xe2\x88\x92")) + String (n) : String(); };
                body = [kt, pm] (Rectangle<int> r) { centre (kt, r.getCentreX(), r.getY() + 4, 110, 110); centre (pm, r.getCentreX(), r.getY() + 118, 150, 34); };
                break;
            }
            auto* km = knob (P (ids::tuneMix), "MIX", 64); auto* kh = knob (P (ids::tuneHum), "HUMANIZE", kSm);
            auto* sg = seg (P (ids::tuneFormant), { "OFF", "ON" }); auto* cp = caption ("FORMANT");
            body = [kt, km, pm, kh, sg, cp, split] (Rectangle<int> r) mutable
            {
                auto a = split (r, 0.62f);
                const int cx = a.getCentreX();
                kt->setBounds (cx - 150, a.getY() + 30, 140, 140); km->setBounds (cx + 10, a.getY() + 50, 110, 110);
                centre (pm, cx, a.getY() + 190, 220, 40);
                centre (kh, r.getCentreX(), r.getY() + 40, 90, 90); centre (cp, r.getCentreX(), r.getY() + 150, 100, 14); centre (sg, r.getCentreX(), r.getY() + 168, 110, 26);
            };
            break;
        }
        case smpl::kLimit:
        {
            // the 1.1.25 slot layout (111 x 114), scaled into the card / panel
            auto* inner = f.add (std::make_unique<Body>());
            auto add = [&] (auto up) { auto* c = up.get(); inner->addAndMakeVisible (*c); f.own.push_back (std::move (up)); return c; };
            auto* spd = add (std::make_unique<PillBtn> (*this, P (ids::limSpeed), false, StringArray { "FAST", "MED", "SLOW", "ULTRA" }));
            auto* au = add (std::make_unique<PillBtn> (*this, P (ids::limAuto), true));
            auto mini = [&] (const char* pid, const char* lb, Knob::Fmt fm) { auto* kb = add (std::make_unique<Knob> (*this, P (pid), lb, false, std::move (fm))); kb->size = 20; kb->showLabel = false; kb->valueInside = true; return kb; };
            auto dbF = [] (RangedAudioParameter* pp) { return [pp] (float v) { return String (pp->convertFrom0to1 (v), 1); }; };
            auto* kDrive = mini (ids::limDrive, "DRIVE", dbF (&P (ids::limDrive)));
            auto* kClip  = mini (ids::limClip, "CLIP", dbF (&P (ids::limClip)));
            auto* hp = &P (ids::limHard);
            auto* kHard  = mini (ids::limHard, "HARD", [hp] (float v) { return String (roundToInt (hp->convertFrom0to1 (v))) + "%"; });
            auto* lm = add (std::make_unique<LimitMeter> (*this, P (ids::limThr), P (ids::limCeil)));
            lm->level = [&t] { return t.limPk.load(); };
            auto* g1 = add (std::make_unique<MeterBar> (*this, MeterBar::reduction, 12.0f, std::array<int, 5> { 0, -3, -6, -9, -12 }));
            auto* g2 = add (std::make_unique<MeterBar> (*this, MeterBar::reduction, 12.0f, std::array<int, 5> { 0, -3, -6, -9, -12 }));
            g1->allLabels = g2->allLabels = true; g2->caption = "CLIP";
            auto* stP = raw (ids::limStyle);
            auto place = [spd, au, kDrive, kClip, kHard, lm, g1, g2, stP]
            {
                const int st = jlimit (0, 2, roundToInt (stP->load())), cx = 55;
                const bool two_ = st == 2;
                spd->setVisible (st != 1); au->setVisible (st != 1);
                kDrive->setVisible (st == 1); kClip->setVisible (st == 2); kHard->setVisible (st != 0);
                lm->showThr = st != 1; lm->showCeil = st != 0;
                const int leftW = st == 1 ? 26 : 40, grW = two_ ? 26 : 24, L = cx - (leftW + 1 + 42 + 1 + grW) / 2;
                spd->setBounds (L + (leftW - 38) / 2, 24, 38, 12); au->setBounds (L + (leftW - 38) / 2, 40, 38, 12);
                kClip->size = kHard->size = st == 2 ? 17 : 20; kDrive->size = 20;
                if (st == 1) { kDrive->setBounds (L, 22, 26, 36); kHard->setBounds (L, 62, 26, 36); }
                else { kClip->setBounds (L + 1, 58, 19, 36); kHard->setBounds (L + 20, 58, 19, 36); }
                const int mx = L + leftW + 1;
                lm->setBounds (mx, 20, 42, 80);
                g1->setVisible (st != 1); g1->labels = ! two_; g1->caption = "LIM";
                if (two_) { g1->setBounds (mx + 43, 21, 9, 80); g2->setBounds (mx + 52, 21, 17, 80); }
                else { g1->setBounds (mx + 43, 21, 24, 80); g2->setBounds (mx + 43, 21, 24, 80); }
                g2->setVisible (st != 0);
                lm->repaint();
            };
            f.ticks.push_back ([place, stP, g1, g2, &t, last = -1] () mutable
            {
                const int st = roundToInt (stP->load());
                if (st != last) { last = st; place(); }
                g1->value = t.limGr.load(); g2->value = t.limClip.load(); g1->repaint(); g2->repaint();
            });
            body = [inner, place, focus] (Rectangle<int> r)
            {
                const float k = focus ? 2.3f : 1.7f;
                inner->setTransform ({}); inner->setBounds (0, 0, 111, 114); place();
                inner->setTransform (AffineTransform::scale (k).translated (r.getCentreX() - 55.5f * k, r.getCentreY() - 60.0f * k));
            };
            break;
        }
        case kStereoU:
        {
            auto* kw = knob (*s.getParameter (ids::stereo), "", kHero, [p = s.getParameter (ids::stereo)] (float v) { return String (roundToInt (p->convertFrom0to1 (v))) + "%"; });
            auto* kh = knob (*s.getParameter (ids::haasMs), "", kHero);
            auto* md = s.getRawParameterValue (ids::stereoMode);
            showIf ({ kw }, [md] { return md->load() < 0.5f; }); showIf ({ kh }, [md] { return md->load() >= 0.5f; });
            body = [kw, kh, kHero] (Rectangle<int> r) { centre (kw, r.getCentreX(), r.getCentreY() - kHero / 2 - 12, kHero + 24, kHero + 24); kh->setBounds (kw->getBounds()); };
            break;
        }
        case kDimU:
        {
            auto Q = [&] (const char* id) -> RangedAudioParameter& { return P (id); };   // DIMENSION 2: its own params
            if (kind == 1) { auto* kf = knob (Q (ids::dimFb), "FDBK", kSm); body = [kf] (Rectangle<int> r) { centre (kf, r.getCentreX(), r.getCentreY() - 40, 80, 78); }; break; }
            std::vector<Component*> ks { knob (Q (ids::dimRate), "RATE", focus ? 64 : 46), knob (Q (ids::dimDepth), "DEPTH", focus ? 64 : 46), knob (Q (ids::dimMix), "MIX", focus ? 64 : 46) };
            if (focus) ks.push_back (knob (Q (ids::dimFb), "FDBK", 64));
            auto* sg = seg (Q (ids::dimMode), { "Blend", "Vintage" });
            body = [ks, sg, focus] (Rectangle<int> r) { centre (sg, r.getCentreX(), r.getY() + (focus ? 30 : 6), focus ? 160 : 130, 24); gridPlace (ks, r.withTrimmedTop (focus ? 60 : 34), 4, focus ? 100 : 74, focus ? 110 : 84); };
            break;
        }
        case kDlyU:
        case kRevU:
        {
            auto Q = [&s] (const char* id) -> RangedAudioParameter& { return *s.getParameter (id); };
            const bool dly = base == kDlyU;
            std::vector<Component*> adv;
            if (kind != 0)
            {
                if (! dly)
                {
                    adv.push_back (knob (Q (ids::revDamp), "DAMP", kSm));
                    auto* pr = knob (Q (ids::revPre), "PRE-DLY", kSm); auto* pn = knob (Q (ids::revPreNote), "PRE-DLY", kSm);
                    auto* sy = s.getRawParameterValue (ids::revSync);
                    showIf ({ pr }, [sy] { return sy->load() < 0.5f; }); showIf ({ pn }, [sy] { return sy->load() >= 0.5f; });
                    adv.push_back (pr); adv.push_back (pn);
                }
                auto* pre  = f.add (std::make_unique<FilterRange> (*this, Q (dly ? ids::dlyPreLo : ids::revPreLo), Q (dly ? ids::dlyPreHi : ids::revPreHi), "PRE"));
                auto* post = f.add (std::make_unique<FilterRange> (*this, Q (dly ? ids::dlyPostLo : ids::revPostLo), Q (dly ? ids::dlyPostHi : ids::revPostHi), "POST"));
                if (kind == 1)
                {
                    body = [adv, pre, post] (Rectangle<int> r)
                    {
                        if (! adv.empty()) { adv[0]->setBounds (r.getCentreX() - 76, r.getY() + 4, 72, 76); adv[1]->setBounds (r.getCentreX() + 4, r.getY() + 4, 72, 76); adv[2]->setBounds (adv[1]->getBounds()); }
                        const int y = adv.empty() ? r.getCentreY() - 30 : r.getY() + 94;
                        centre (pre, r.getCentreX(), y, r.getWidth() - 30, 16); centre (post, r.getCentreX(), y + 30, r.getWidth() - 30, 16);
                    };
                    break;
                }
                adv.push_back (pre); adv.push_back (post);
            }
            std::vector<Component*> ks;
            if (dly)
            {
                auto* sg = seg (Q (ids::dlySync), { "FREE", "SYNC" });
                auto* kn = knob (Q (ids::dlyNote), "TIME", focus ? 64 : 46); auto* km = knob (Q (ids::dlyMs), "TIME", focus ? 64 : 46);
                auto* sy = s.getRawParameterValue (ids::dlySync);
                showIf ({ kn }, [sy] { return sy->load() >= 0.5f; }); showIf ({ km }, [sy] { return sy->load() < 0.5f; });
                ks = { sg, kn, km, knob (Q (ids::dlyFb), "FDBK", focus ? 64 : 46), knob (Q (ids::dlyMix), "MIX", focus ? 64 : 46) };
            }
            else
            {
                auto* kd = knob (Q (ids::revDecay), "DECAY", focus ? 64 : 46); auto* kdn = knob (Q (ids::revDecayNote), "DECAY", focus ? 64 : 46);
                auto* sy = s.getRawParameterValue (ids::revSync);
                showIf ({ kd }, [sy] { return sy->load() < 0.5f; }); showIf ({ kdn }, [sy] { return sy->load() >= 0.5f; });
                ks = { nullptr, kd, kdn, knob (Q (ids::revSize), "SIZE", focus ? 64 : 46), knob (Q (ids::revMix), "MIX", focus ? 64 : 46) };
            }
            body = [ks, adv, split, focus, dly] (Rectangle<int> r) mutable
            {
                auto a = focus ? split (r, 0.55f) : r;
                const int cw = focus ? 100 : 74, ch = focus ? 110 : 84;
                if (ks[0] != nullptr) centre (ks[0], a.getCentreX(), a.getY() + (focus ? 30 : 6), focus ? 140 : 120, 24);
                const int y = a.getY() + (ks[0] != nullptr ? (focus ? 70 : 38) : (focus ? 50 : 20));
                const int x0 = a.getCentreX() - 3 * cw / 2;
                ks[1]->setBounds (x0, y, cw, ch); ks[2]->setBounds (x0, y, cw, ch); ks[3]->setBounds (x0 + cw, y, cw, ch); ks[4]->setBounds (x0 + 2 * cw, y, cw, ch);
                if (adv.empty()) return;
                const int n = (int) adv.size(), fy = r.getCentreY() + (dly ? -40 : 30);
                if (! dly) { adv[0]->setBounds (r.getCentreX() - 92, r.getY() + 24, 84, 96); adv[1]->setBounds (r.getCentreX() + 8, r.getY() + 24, 84, 96); adv[2]->setBounds (adv[1]->getBounds()); }
                centre (adv[(size_t) n - 2], r.getCentreX(), fy, r.getWidth() - 40, 16); centre (adv[(size_t) n - 1], r.getCentreX(), fy + 34, r.getWidth() - 40, 16);
            };
            break;
        }
        default: break;
    }

    const bool styleRow = style != nullptr || base == smpl::kLevel;
    f.layout = [this, body, left, style, styleRow, focus, front, fseps] (Rectangle<int> r)
    {
        if (focus) { fseps->clear(); left (r); r = r.reduced (16, 10); }
        else if (front && styleRow) { auto sr = r.removeFromBottom (36); if (style) style->setBounds (sr.withSizeKeepingCentre (jmin (sr.getWidth() - 60, 170), 30)); }
        if (body) body (r);
        if (focus) { focusBox->seps.clear(); for (int x : *fseps) focusBox->seps.push_back (x); focusBox->repaint(); }
    };
}

// ---------------------------------------------------------------- views, selection, flip state (saved with the session)
void SmplLvlEditor::saveUi()
{
    auto& st = proc.apvts.state;
    st.setProperty ("uiView", view, nullptr); st.setProperty ("uiSel", sel, nullptr); st.setProperty ("uiFlip", (int) flipMask, nullptr);
}

void SmplLvlEditor::setViewMode (int v)
{
    view = jlimit (0, 1, v);
    viewToggle->view = view; viewToggle->repaint();
    picker->hide();
    gridVp->setVisible (view == 1);
    tileBox.setVisible (view == 0); focusBox->setVisible (view == 0);
    saveUi();
    layoutContent();
    content.repaint();
}

void SmplLvlEditor::selectModule (int uid)
{
    if (uid < 0 || uid >= kNumUid) return;
    if (uid < smpl::kNumModules && ! order.has (uid)) return;
    sel = uid;
    for (int k = 0; k < kNumUid; ++k) if (items[(size_t) k].tile->selected != (k == sel)) { items[(size_t) k].tile->selected = k == sel; items[(size_t) k].tile->repaint(); }
    buildFocus();
    saveUi();
}

void SmplLvlEditor::flipAll (bool f)
{
    flipMask = 0;
    for (int k = 0; k < kNumUid; ++k) { auto& c = *items[(size_t) k].card; c.setFlipped (f, false); if (c.flipped) flipMask |= 1u << k; }
    saveUi();
}

void SmplLvlEditor::buildFocus()
{
    focusDelta = nullptr;
    focusBox->setFace (nullptr);
    if (sel < 0) { focusBox->title = {}; focusBox->repaint(); return; }
    auto f = std::make_unique<ui::Face>();
    buildFace (sel, 2, *f);
    focusBox->setFace (std::move (f));
    refreshGrey();
}

// ---------------------------------------------------------------- cells: chain modules (effects included), then "+" (-1)
std::vector<int> SmplLvlEditor::cells() const
{
    std::vector<int> v;
    for (int id : order) v.push_back (id);
    v.push_back (-1);
    return v;
}

Rectangle<int> SmplLvlEditor::gridCell (int i) const
{
    const int w = (gridVp->getWidth() - 10 - (kCols - 1) * kGap) / kCols;
    return { (i % kCols) * (w + kGap), (i / kCols) * (kCardH + kGap), w, kCardH };
}

Rectangle<int> SmplLvlEditor::tileCell (int i, int n) const
{
    const int cols = jlimit (8, kTileCols, n), rows = jmax (1, (n + cols - 1) / cols), gap = 6;
    const int w = (tileBox.getWidth() - (cols - 1) * gap) / cols, h = (tileBox.getHeight() - (rows - 1) * gap) / rows;
    return { (i % cols) * (w + gap), (i / cols) * (h + gap), w, h };
}

void SmplLvlEditor::layoutItems (bool animate)
{
    if (gridVp->getWidth() <= 0 || tileBox.getWidth() <= 0) return;
    const auto v = cells();
    const int n = (int) v.size();
    gridBox.setSize (jmax (1, gridVp->getWidth() - 10), gridCell (n - 1).getBottom());
    auto& anim = Desktop::getInstance().getAnimator();
    for (int i = 0; i < n; ++i)
    {
        const int uid = v[(size_t) i];
        Component* c = uid < 0 ? (Component*) addCard.get() : items[(size_t) uid].card.get();
        Component* t = uid < 0 ? (Component*) addTile.get() : items[(size_t) uid].tile.get();
        if (dragId >= 0 && uid == dragId) continue;
        const auto gr = gridCell (i), tr = tileCell (i, n);
        if (animate && c->isVisible()) anim.animateComponent (c, gr, 1.0f, 160, false, 1.0, 0.0); else c->setBounds (gr);
        if (animate && t->isVisible()) anim.animateComponent (t, tr, 1.0f, 160, false, 1.0, 0.0); else t->setBounds (tr);
    }
}

void SmplLvlEditor::syncOrder()
{
    order = proc.getOrder();
    picker->hide();
    for (int uid = 0; uid < kNumUid; ++uid)
    {
        const bool on = order.has (uid);
        items[(size_t) uid].card->setVisible (on);
        items[(size_t) uid].tile->setVisible (on);
    }
    bool canAdd = false;
    for (int b : { smpl::kLowCut, smpl::kGate, smpl::kTune, smpl::kLevel, smpl::kShape, smpl::kDeEss, smpl::kRes, smpl::kComp, smpl::kEq, smpl::kSat, smpl::kLimit,
                   smpl::kStereo, smpl::kDim, smpl::kDelay, smpl::kReverb })
        if (! order.has (b) || (smpl::secondOf (b) >= 0 && ! order.has (smpl::secondOf (b)))) canAdd = true;
    addCard->setVisible (canAdd); addTile->setVisible (canAdd);
    if (! order.has (sel)) { if (order.size() > 0) selectModule (order[0]); else { sel = -1; buildFocus(); } }
    else if (focusBox != nullptr && focusBox->face != nullptr && sel < smpl::kNumModules && smpl::secondOf (smpl::baseModule (sel)) >= 0) buildFocus();   // instance tabs: 1 | 2 or 1 | +
    if ((int) (cells().size() + kTileCols - 1) / kTileCols != chainRows) layoutContent(); else layoutItems (true);
    refreshGrey();
    content.repaint();
}

void SmplLvlEditor::dragItem (int uid, Point<float> pt)
{
    // the dragged card / tile follows the pointer; the chain slides to make room ("+" stays last)
    const bool grid = view == 1;
    const auto v = cells();
    const int n = (int) v.size(), chainN = order.size();
    int best = 0; float bd = 1e9f;
    for (int i = 0; i < chainN; ++i)
    {
        const auto c = (grid ? gridCell (i) : tileCell (i, n)).toFloat().getCentre();
        const float d = c.getDistanceFrom (pt);
        if (d < bd) { bd = d; best = i; }
    }
    smpl::Order rest, o;
    for (int m : order) if (m != uid) rest.push (m);
    for (int j = 0; j <= rest.size(); ++j) { if (j == best) o.push (uid); if (j < rest.size()) o.push (rest[(size_t) j]); }
    if (o != order) { order = o; proc.setOrder (order); layoutItems (true); }
    Component* c = grid ? (Component*) items[(size_t) uid].card.get() : (Component*) items[(size_t) uid].tile.get();
    Desktop::getInstance().getAnimator().cancelAnimation (c, false);
    c->setCentrePosition (pt.roundToInt());
}

void SmplLvlEditor::openPicker (Component& anchor)
{
    static const int bases[] = { smpl::kLowCut, smpl::kGate, smpl::kTune, smpl::kLevel, smpl::kShape, smpl::kDeEss, smpl::kRes, smpl::kComp, smpl::kEq, smpl::kSat, smpl::kLimit,
                                 smpl::kStereo, smpl::kDim, smpl::kDelay, smpl::kReverb };
    static const char* names[] = { "FILTER", "GATE", "TUNE", "LEVEL", "SHAPE", "DE-ESS", "RES", "COMP", "EQ", "SAT", "LIMIT", "STEREO", "DIMENSION", "DELAY", "REVERB" };
    static_assert (std::size (names) == std::size (bases));
    std::vector<ui::Picker::Item> list;
    for (int i = 0; i < (int) std::size (bases); ++i)
    {
        const int b = bases[i], second = smpl::secondOf (b);
        const int count = (order.has (b) ? 1 : 0) + (second >= 0 && order.has (second) ? 1 : 0), max = second >= 0 ? 2 : 1;
        if (count >= max) continue;
        list.push_back ({ b, names[i], max > 1 && count > 0 ? String (count) + "/2" : String() });
    }
    picker->onPick = [this] (int b)
    {
        int pos = -1;   // focus view: after the selected module
        if (view == 0 && ! smpl::isFx (b)) for (int k = 0; k < order.size(); ++k) if (order[(size_t) k] == sel) pos = k + 1;
        const int id = proc.addModule (b, pos);
        syncOrder();
        if (id >= 0) selectModule (id);
    };
    picker->show (std::move (list), content.getLocalArea (anchor.getParentComponent(), anchor.getBounds()));
}

void SmplLvlEditor::setResTab (int t)
{
    resTab = jlimit (0, 1, t);
    for (auto& it : items)
    {
        if (it.card->front.resTab) it.card->front.resTab (resTab);
        if (it.card->back && it.card->back->resTab) it.card->back->resTab (resTab);
    }
    if (focusBox->face && focusBox->face->resTab) focusBox->face->resTab (resTab);
    spectrum->repaint();
}

// ---------------------------------------------------------------- size, paint, layout
int SmplLvlEditor::baseHeight() const { return kH; }

void SmplLvlEditor::layoutSize()
{
    const int bh = baseHeight();
    const float want = scale;   // setResizeLimits may trigger resized() and clamp 'scale'
    content.setSize (kW, bh);
    setResizeLimits (roundToInt (kW * kMinScale), roundToInt (bh * kMinScale), roundToInt (kW * kMaxScale), roundToInt (bh * kMaxScale));
    if (auto* c = getConstrainer()) c->setFixedAspectRatio ((double) kW / bh);
    setSize (roundToInt (kW * want), roundToInt (bh * want));
    resized();
}

void SmplLvlEditor::setLabels (bool b)
{
    labels = b;
    if (prefs) { prefs->setValue ("labels", b); prefs->saveIfNeeded(); }
    layoutContent();
    for (auto& it : items) it.tile->repaint();
    content.repaint();
}

void SmplLvlEditor::setView (bool l, float h)
{
    light = l;
    hue = h;
    th = ui::Theme::make (light, hue, contrast, dark2);
    prefs->setValue ("light", light);
    prefs->setValue ("contrast", contrast);
    prefs->setValue ("dark2", dark2);
    prefs->setValue ("hue", (double) hue);
    prefs->saveIfNeeded();
    gridVp->getVerticalScrollBar().setColour (ScrollBar::thumbColourId, th.edge.brighter (0.4f));
    repaint();
    content.repaint();
    viewPopup->repaint();
}

void SmplLvlEditor::paint (Graphics& g) { g.fillAll (th.bg); }

void SmplLvlEditor::resized()
{
    if (! ready) return;   // ignore resizes during construction, before the saved scale is applied
    scale = jlimit (kMinScale, kMaxScale, (float) getWidth() / (float) kW);
    content.setTransform (AffineTransform::scale (scale));
    if (prefs) { prefs->setValue ("scale", (double) scale); prefs->saveIfNeeded(); }
}

void SmplLvlEditor::paintContent (Graphics& g)
{
    const int W = content.getWidth();
    g.fillAll (th.bg);
    auto r = content.getLocalBounds().toFloat().reduced (8);
    g.setColour (th.panel);
    g.fillRoundedRectangle (r, 14);
    g.setColour (th.edge);
    g.drawRoundedRectangle (r, 14, 1);

    // centred title "SMPL VOX" with VOX in the accent colour
    g.setFont (ui::uiFont (22.0f, true));
    const String a = "SMPL", d = " ", b = "VOX";
    auto spaced = [&] (const String& t) { float w = 0; for (auto ch : t) w += GlyphArrangement::getStringWidth (g.getCurrentFont(), String::charToString (ch)) + 3; return w; };
    const float total = spaced (a) + spaced (d) + spaced (b);
    float x = W / 2.0f - total / 2.0f;
    auto draw = [&] (const String& t, Colour c)
    {
        g.setColour (c);
        for (auto ch : t)
        {
            const auto s = String::charToString (ch);
            const float w = GlyphArrangement::getStringWidth (g.getCurrentFont(), s);
            g.drawText (s, Rectangle<float> (x, 18, w + 2, 30), Justification::centredLeft, false);
            x += w + 3;
        }
    };
    draw (a, th.ink); draw (d, th.ink); draw (b, th.acc);
}

void SmplLvlEditor::layoutContent()
{
    const int W = content.getWidth();
    viewBtn->setBounds (kPad, 20, 28, 28);
    presetBar->setBounds (64, 20, 220, 28);
    bypassBtn->setBounds (W - kPad - 28, 20, 28, 28);
    matchBtn->setBounds (W - kPad - 28 - 36, 20, 28, 28);
    linkBtn->setBounds (W - kPad - 28 - 72, 20, 28, 28);
    deltaBtn->setBounds (W - kPad - 28 - 108, 20, 28, 28);
    viewToggle->setBounds (W - kPad - 28 - 108 - 12 - 76, 20, 76, 28);
    viewPopup->setBounds (kPad, 54, 230, 244);

    chainRows = jmax (1, (int) (cells().size() + kTileCols - 1) / kTileCols);
    const int chainH = chainRows * tileRowH (labels) + (chainRows - 1) * 6, tileY = kH - 16 - chainH, focusY = tileY - 10 - kFocusH;
    const int sh = view == 1 ? 132 : focusY - 10 - kSpecY;
    inMeter->setBounds (18, kSpecY - 10, 44, sh + 10);
    outMeter->setBounds (W - 62, kSpecY - 10, 44, sh + 10);
    spectrum->setBounds (kPad + 38, kSpecY, W - 2 * kPad - 76, sh);

    gridVp->setBounds (kPad, kGridY, W - 2 * kPad, kGridH);
    gridVp->getVerticalScrollBar().setColour (ScrollBar::thumbColourId, th.edge.brighter (0.4f));
    tileBox.setBounds (kPad, tileY, W - 2 * kPad, chainH);
    focusBox->setBounds (kPad, focusY, W - 2 * kPad, kFocusH);
    layoutItems (false);
}

void SmplLvlEditor::refreshGrey()
{
    const bool grey = bypassed || matched;
    for (int uid = 0; uid < kNumUid; ++uid)
    {
        auto& it = items[(size_t) uid];
        const bool off = onParamOf (uid)->getValue() < 0.5f || (smpl::isFx (uid) && proc.getTotalNumOutputChannels() < 2);
        it.card->setState (off, grey);
        if (it.tile->greyAll != grey) { it.tile->greyAll = grey; it.tile->repaint(); }
        if (uid == sel && focusBox != nullptr && (focusBox->moduleOff != off || focusBox->greyAll != grey)) { focusBox->moduleOff = off; focusBox->greyAll = grey; focusBox->repaint(); }
    }
}

void SmplLvlEditor::syncDelta()
{
    const int d = proc.effectiveDelta();
    if (d != deltaVal || deltaBtn->on != (d == 1)) { deltaVal = d; deltaBtn->on = d == 1; deltaBtn->repaint(); }
    for (int uid = 0; uid < kNumUid; ++uid)
    {
        auto& it = items[(size_t) uid];
        if (it.delta != nullptr) it.delta->sync();
        const bool so = uid < smpl::kNumModules && d == 2 + uid;
        if (it.tile->soloed != so) { it.tile->soloed = so; it.tile->repaint(); }
    }
    if (focusDelta != nullptr) focusDelta->sync();
}

void SmplLvlEditor::timerCallback()
{
    if (dragId < 0 && proc.getOrder() != order) syncOrder();   // host/state changes
    syncDelta();

    auto& t = proc.engine.tele;
    auto& s = proc.apvts;
    auto P = [&] (const char* id) { return s.getRawParameterValue (id)->load(); };

    // ---- analyzer: pull the audio feed, then FFT
    {
        auto& f = proc.specFifo;
        int s1, n1, s2, n2;
        f.prepareToRead (f.getNumReady(), s1, n1, s2, n2);
        if (n1 > 0) spectrum->push (proc.specIn.data() + s1, proc.specOut.data() + s1, n1);
        if (n2 > 0) spectrum->push (proc.specIn.data() + s2, proc.specOut.data() + s2, n2);
        f.finishedRead (n1 + n2);
    }
    const double sr = proc.getSampleRateForUi();
    spectrum->sr = sr;

    // ---- one tonal-change line: low cut + shaper (its live band gains) + de-ess + EQ
    {
        const float lc = SmplLvlProcessor::lowCutHzFromNorm (P (ids::lowCut));
        smpl::Biquad hp, hp1; if (lc > 0) { hp.highPass (sr, lc, .707); hp1.highPass1 (sr, lc); }
        int lcN = 2, hcN = 2; bool lcOdd = false, hcOdd = false;
        smpl::slopeSections ((int) P (ids::lcSlope), lcN, lcOdd); smpl::slopeSections ((int) P (ids::hcSlope), hcN, hcOdd);
        const float lpHz = P (ids::hiCut); const bool lpOn = lpHz < kHiCutOff;
        smpl::Biquad lp2, lp1; if (lpOn) { const double fz = jmin ((double) lpHz, 0.45 * sr); lp2.lowPass (sr, fz, .707); lp1.lowPass1 (sr, fz); }
        std::array<smpl::Biquad, 8> bands; int nb = t.numBands.load();
        for (int b = 0; b < nb; ++b) bands[(size_t) b].peak (sr, t.bandHz[(size_t) b], t.shaperOn.load() ? t.band[(size_t) b].load() : 0.0, 1.0);
        const double de = (order.has (smpl::kDeEss) ? t.deessGr.load() : 0.0f) + (order.has (smpl::kDeEss2) ? t.deessGr2.load() : 0.0f);
        struct EqS { bool on; float el, em, eh, fl, fm, fh, ea; int es, am; smpl::Biquad cut; bool hasCut; smpl::Biquad hcut; bool hasHcut; };
        std::array<EqS, 2> eqs {};
        for (int i = 0; i < 2; ++i)
        {
            const String sx = i ? "2" : "";
            auto Q = [&] (const char* id) { return s.getRawParameterValue (String (id) + sx)->load(); };
            auto& e = eqs[(size_t) i];
            e.on = order.has (i ? smpl::kEq2 : smpl::kEq) && P (ids::moduleOn (i ? smpl::kEq2 : smpl::kEq)) > 0.5f;
            e.el = Q (ids::eqLow); e.em = Q (ids::eqMid); e.eh = Q (ids::eqHigh); e.fl = Q (ids::eqLoHz); e.fm = Q (ids::eqMidHz); e.fh = Q (ids::eqHiHz);
            e.es = (int) Q (ids::eqChar); e.ea = Q (ids::eqAir) / 100.0f; e.am = (int) Q (ids::airMode);
            const float c = Q (ids::eqCut); e.hasCut = c >= 20; if (e.hasCut) e.cut.highPass (sr, c, .7071);
            const float hc = Q (ids::eqHcut); e.hasHcut = hc < kHcutOff; if (e.hasHcut) e.hcut.lowPass (sr, hc, .7071);
        }
        const bool lcIn = order.has (smpl::kLowCut) && P (ids::moduleOn (smpl::kLowCut)) > 0.5f;
        const bool resOn = order.has (smpl::kRes) && P (ids::moduleOn (smpl::kRes)) > 0.5f;
        std::array<smpl::Biquad, 2> rq; std::array<bool, 2> rqOn {};
        {
            auto& v = spectrum->res;
            v.show = resOn; v.cur = resTab;
            for (int b = 0; b < 2; ++b)
            {
                auto R = [&] (int k) { return s.getRawParameterValue (ids::res (b, k))->load(); };
                v.hz[b] = R (0); v.q[b] = R (1); v.range[b] = R (3); v.gr[b] = (b ? t.resGr2 : t.resGr1).load();
                rqOn[(size_t) b] = resOn && v.gr[b] > 0.01f;
                if (rqOn[(size_t) b]) rq[(size_t) b].peak (sr, v.hz[b], -v.gr[b], v.q[b]);
            }
            if (! resOn && (spectrum->learnBand == 0 || spectrum->learnBand == 1)) spectrum->stopLearn();
            v.sug = spectrum->learnBand == resTab ? spectrum->learnSug : 0.0f;
        }
        {
            auto& d = spectrum->ds;
            const bool two = sel == smpl::kDeEss2;
            d.show = view == 0 && (sel == smpl::kDeEss || two) && order.has (sel);
            if (d.show) { const String sf = two ? "2" : ""; d.lo = s.getRawParameterValue (String (ids::deessLo) + sf)->load(); d.hi = s.getRawParameterValue (String (ids::deessHi) + sf)->load(); }
        }
        spectrum->tonal = [=] (double f)
        {
            double db = 0;
            for (int b = 0; b < 2; ++b) if (rqOn[(size_t) b]) db += biquadMagDb (rq[(size_t) b], f, sr);
            if (lc > 0 && lcIn) db += lcN * biquadMagDb (hp, f, sr) + (lcOdd ? biquadMagDb (hp1, f, sr) : 0.0);
            if (lpOn && lcIn) db += hcN * biquadMagDb (lp2, f, sr) + (hcOdd ? biquadMagDb (lp1, f, sr) : 0.0);
            for (int b = 0; b < nb; ++b) db += biquadMagDb (bands[(size_t) b], f, sr);
            if (de > 0.01) db -= de * jlimit (0.0, 1.0, (f - 3500) / 1500) * (f > 15000 ? jmax (0.0, 1 - (f - 15000) / 5000) : 1.0);
            for (auto& e : eqs)
            {
                if (! e.on) continue;
                if (e.hasCut) db += biquadMagDb (e.cut, f, sr);
                if (e.hasHcut) db += biquadMagDb (e.hcut, f, sr);
                if (std::abs (e.el) + std::abs (e.em) + std::abs (e.eh) > 0.05f || e.es == 2 || e.ea > 0) db += smpl::Eq3::responseDb (f, sr, e.el, e.em, e.eh, e.fl, e.fm, e.fh, e.es, e.ea, e.am);
            }
            return db;
        };
        spectrum->flatLine = bypassed;
    }
    spectrum->analyse();

    // ---- meters, cards / tiles / panel
    inMeter->levelDb = t.inDb; inMeter->targetDb = P (ids::target); inMeter->peakDb = t.inPk; if (t.inClip.exchange (false)) inMeter->clipNow = true;
    outMeter->levelDb = t.outDb; outMeter->targetDb = P (ids::target); outMeter->peakDb = t.outPk; if (t.outClip.exchange (false)) outMeter->clipNow = true;
    inMeter->repaint(); outMeter->repaint();
    for (int uid = 0; uid < kNumUid; ++uid)
    {
        auto& it = items[(size_t) uid];
        if (! it.card->isVisible()) continue;
        const float a = activityOf (uid);
        if (view == 1)
        {
            const bool hv = dragId < 0 && it.card->isMouseOver (true);
            it.card->setHoverX (hv);
            if (std::abs (a - it.card->activity) > 0.002f) { it.card->activity = a; it.card->repaint (0, 30, it.card->getWidth(), 10); }
            const auto vis = gridVp->getViewArea();
            if (vis.intersects (it.card->getBounds())) it.card->shown().tick();
        }
        else
        {
            it.tile->setHoverX (dragId < 0 && it.tile->isMouseOver (true));
            it.tile->activity = a;
            it.tile->repaint();
        }
    }
    if (view == 0 && focusBox->face != nullptr) focusBox->face->tick();
}

void SmplLvlEditor::openAddMenu() { openPicker (view == 1 ? (Component&) *addCard : (Component&) *addTile); }
