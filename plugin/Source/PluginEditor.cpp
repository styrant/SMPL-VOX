#include "PluginEditor.h"
#include <juce_dsp/juce_dsp.h>

using namespace juce;

namespace ui
{

// ---------------------------------------------------------------- theme
Theme Theme::make (bool light, float hue)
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
    int knobSize() const { return size > 0 ? size : (big ? 128 : 74); }

    void paint (Graphics& g) override
    {
        const float s = (float) knobSize();
        const auto r = Rectangle<float> ((getWidth() - s) / 2.0f, showLabel ? 9.0f : (getHeight() - s) / 2.0f, s, s);
        const auto c = r.getCentre();
        const float stroke = big ? 6.0f : (s < 40 ? 2.5f : s < 60 ? 3.5f : 4.0f), rad = s / 2 + (s < 40 ? 2.5f : s < 60 ? 3 : 4);

        // body
        g.setGradientFill (ColourGradient (th().knobA, c.x, r.getY() + s * 0.35f, th().knobB, c.x, r.getBottom() + s * 0.2f, true));
        g.fillEllipse (r);
        g.setColour (th().edge);
        g.drawEllipse (r, 1.0f);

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

        if (s < 40)   // mini knob: no number inside; the caption shows the value while hovered or dragged
        {
            const bool show = dragging || isMouseOverOrDragging();
            g.setFont (uiFont (10.0f, show)); g.setColour (show ? th().ink : th().dim);
            g.drawText (show ? fmt (norm) : label.toUpperCase(), Rectangle<float> (0, r.getBottom() + 6, (float) getWidth(), 14), Justification::centred);
            return;
        }
        // value
        g.setColour (th().ink);
        g.setFont (uiFont (big ? 26.0f : (s < 40 ? 11.0f : s < 60 ? 12.0f : 13.0f), true));
        g.drawText (fmt (norm), r, Justification::centred);
        if (! showLabel) return;

        // label (+ optional LED)
        auto lr = Rectangle<float> (0, r.getBottom() + 10, (float) getWidth(), 14);
        g.setFont (uiFont (11.0f));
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
        att.beginGesture();
        dragging = true;
        y0 = e.position.y;
        raw0 = toRaw (norm);
    }

    void mouseDrag (const MouseEvent& e) override
    {
        if (! dragging) return;
        const float sens = e.mods.isShiftDown() ? 600.0f : 200.0f;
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

    void mouseWheelMove (const MouseEvent&, const MouseWheelDetails& w) override
    {
        setNorm (norm + (w.deltaY > 0 ? 0.01f : -0.01f) * (w.isReversed ? -1.0f : 1.0f), true);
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
    SegButtons (SmplLvlEditor& e, RangedAudioParameter& p, StringArray opts)
        : Themed (e), options (std::move (opts)),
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
        g.drawRoundedRectangle (r, 6.0f, 1.0f);
    }

    void mouseDown (const MouseEvent& e) override
    {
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
        g.setColour (th().edge); g.drawRoundedRectangle (well.reduced (0.5f), 6, 1);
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
        if (e.position.y < kTop) { clipUntil = 0; peak = -90; repaint(); return; }   // clip light: reset
        att.beginGesture(); y0 = e.position.y; v0 = gainDb; dragging = true;
    }
    void mouseDrag (const MouseEvent& e) override
    {
        if (! dragging) return;
        float v = v0 + (y0 - e.position.y) * (e.mods.isShiftDown() ? 0.05f : 0.2f);
        if (std::abs (v) < 0.3f) v = 0;   // small snap at 0 dB
        att.setValueAsPartOfGesture (jlimit (-24.0f, 24.0f, std::round (v * 10) / 10));
    }
    void mouseUp (const MouseEvent&) override { if (dragging) att.endGesture(); dragging = false; }
    void mouseDoubleClick (const MouseEvent&) override { att.setValueAsCompleteGesture (0.0f); }
    void mouseWheelMove (const MouseEvent&, const MouseWheelDetails& w) override
    {
        att.setValueAsCompleteGesture (jlimit (-24.0f, 24.0f, gainDb + (w.deltaY > 0 ? 0.5f : -0.5f)));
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
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (0.5f), 8.0f, 1.0f);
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
        g.drawRoundedRectangle (r, 8.0f, 1.0f);
    }
};

// ---------------------------------------------------------------- round icon button
class IconButton final : public Component, Themed
{
public:
    enum Kind { power, palette, cog, match, delta };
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
        g.drawEllipse (r, 1.0f);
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

    void paint (Graphics& g) override
    {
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

    void mouseDown (const MouseEvent& e) override { att.beginGesture(); set (e, false); }
    void mouseDrag (const MouseEvent& e) override { set (e, false); }
    void mouseUp (const MouseEvent&) override { att.endGesture(); }
    void mouseDoubleClick (const MouseEvent&) override { att.setValueAsCompleteGesture (param.convertFrom0to1 (param.getDefaultValue())); }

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
        (dragHi ? ah : al).beginGesture(); set (e);
    }
    void mouseDrag (const MouseEvent& e) override { set (e); }
    void mouseUp (const MouseEvent&) override { (dragHi ? ah : al).endGesture(); }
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
          tabs (e)
    {
        for (Component* c : std::initializer_list<Component*> { &target, &speed, &range, &cut, &mode, &lo, &hi })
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
        g.setColour (th().edge); g.drawRoundedRectangle (r, 10, 1);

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
        g.setColour (th().edge);
        for (int c : { 1, 3, 4 }) g.fillRect ((float) cell (c, 0).getX() - kGap / 2.0f, (float) cell (c, 0).getY(), 1.0f, (float) (cell (c, 2).getBottom() - cell (c, 0).getY()));

        // LEVEL status (read-only), set apart from the controls
        auto st = cell (0, 1).toFloat().withTrimmedTop (4);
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
    }

    void resized() override
    {
        target.setBounds (cell (0, 0));
        mode.setBounds (cell (1, 0).withTrimmedTop (19).withHeight (20));
        speed.setBounds (cell (2, 0));
        range.setBounds (cell (1, 1)); cut.setBounds (cell (2, 1));
        lo.setBounds (cell (1, 2)); hi.setBounds (cell (2, 2));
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
    ToggleBtn (SmplLvlEditor& e, RangedAudioParameter& p, String onText, String offText)
        : Themed (e), on (std::move (onText)), off (std::move (offText)),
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
        g.drawRoundedRectangle (r, 6.0f, 1.0f);
        g.setColour (state ? th().onAcc : th().dim);
        g.setFont (uiFont (10.0f, true));
        g.drawText (state ? on : off, r, Justification::centred);
    }

    void mouseDown (const MouseEvent&) override { att.setValueAsCompleteGesture (state ? 0.0f : 1.0f); }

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
        g.drawRoundedRectangle (cap, 4, 1);
        g.setColour (th().ink);
        g.fillRoundedRectangle (cx - 1, cap.getY() + 5, 2, 10, 1);

    }

    void mouseDown (const MouseEvent& e) override { att.beginGesture(); x0 = e.position.x; raw0 = toRaw (norm); }
    void mouseDrag (const MouseEvent& e) override
    {
        const float v = toVal (raw0 + (e.position.x - x0) / (track().getWidth() * (e.mods.isShiftDown() ? 4.0f : 1.0f)));
        att.setValueAsPartOfGesture (param.convertFrom0to1 (jlimit (0.0f, 1.0f, v)));
    }
    void mouseUp (const MouseEvent&) override { att.endGesture(); }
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
        g.fillRoundedRectangle (tr.withTop (tr.getBottom() - tr.getHeight() * n), 3);

        const float cy = tr.getBottom() - tr.getHeight() * n;
        auto cap = Rectangle<float> (tr.getCentreX() - 12, cy - 6, 24, 12);
        g.setGradientFill (ColourGradient (th().knobA, 0, cap.getY(), th().knobB, 0, cap.getBottom(), false));
        g.fillRoundedRectangle (cap, 4);
        g.setColour (th().edge);
        g.drawRoundedRectangle (cap, 4, 1);
        g.setColour (th().ink);
        g.fillRoundedRectangle (cap.getX() + 6, cy - 1, cap.getWidth() - 12, 2, 1);

    }

    void mouseDown (const MouseEvent& e) override { att.beginGesture(); y0 = e.position.y; n0 = param.convertTo0to1 (db); }
    void mouseDrag (const MouseEvent& e) override
    {
        float n = n0 + (y0 - e.position.y) / (track().getHeight() * (e.mods.isShiftDown() ? 4.0f : 1.0f));
        if (! e.mods.isShiftDown()) for (float d : detents) if (std::abs (n - d) < 0.025f) { n = d; break; }
        att.setValueAsPartOfGesture (param.convertFrom0to1 (jlimit (0.0f, 1.0f, n)));
    }
    void mouseUp (const MouseEvent&) override { att.endGesture(); }
    void mouseDoubleClick (const MouseEvent&) override { att.setValueAsCompleteGesture (def); }

private:
    Rectangle<float> track() const { return { getWidth() / 2.0f - 2.5f, getHeight() / 2.0f - 28, 5, 56 }; }   // 56 px = dial incl. arc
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
    static constexpr int kTitleY = 1, kBodyY = 36, kStyleY = 147;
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
        scaleK = jlimit (1.0f, 1.2f, (half ? 2.0f * w : (float) w) / 116.5f);
        if (power != nullptr && delta != nullptr) { const int x0 = w / 2 - 20; delta->setBounds (x0, 21, 18, 13); power->setBounds (x0 + 20, 15, 24, 24); }
        else if (power != nullptr) power->setBounds (w / 2 - 12, 15, 24, 24);
        if (body != nullptr)
        {
            const int bw = roundToInt (w / scaleK);
            body->setTransform ({});
            body->setBounds (0, kBodyY, bw, 114);
            body->setTransform (AffineTransform::scale (scaleK, scaleK, 0, 90));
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
    float value = 0; bool highlight = false;
    static constexpr int kBarW = 5;

    void paint (Graphics& g) override
    {
        auto r = Rectangle<float> (0, 0, (float) kBarW, (float) getHeight());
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
        // labels to the right
        g.setColour (th().dim); g.setFont (uiFont (7.5f));
        for (int i = 0; i < 5; i += 2)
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
    ModeSwitch (SmplLvlEditor& e, RangedAudioParameter& p, StringArray n, StringArray d = {})
        : Themed (e), names (std::move (n)), desc (std::move (d)), att (p, [this] (float v) { idx = roundToInt (v); repaint(); }, nullptr)
    { att.sendInitialUpdate(); setMouseCursor (MouseCursor::PointingHandCursor); }
    std::vector<Colour> bg, fg;
    bool labelStyle = false;
    String fixedText;   // labelStyle: show this instead of the current style's name
    std::vector<Colour> textDark, textLight;   // optional per-style name colour
    bool hover = false; int hoverSide = 0;
    void mouseEnter (const MouseEvent& e) override { mouseMove (e); }
    void mouseMove (const MouseEvent& e) override
    {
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
            g.setColour (fixedText.isNotEmpty() ? th().dim : th().ink); g.setFont (uiFont (fixedText.isNotEmpty() ? 7.0f : 8.0f));
            const float tw = GlyphArrangement::getStringWidth (g.getCurrentFont(), txt) + 1;
            const float x0 = r.getCentreX() - (tw + 8) / 2;
            g.drawFittedText (txt, Rectangle<float> (x0, r.getY(), jmin (tw, r.getWidth() - 8), r.getHeight()).toNearestInt(), Justification::centredLeft, 1, 0.8f);
            Path tri; const float cx = jmin (x0 + tw + 5, r.getRight() - 3), cy = r.getCentreY();
            tri.addTriangle (cx - 2.5f, cy - 1, cx + 2.5f, cy - 1, cx, cy + 2);
            g.setColour (th().dim); g.fillPath (tri);
            return;
        }
        auto body = r;   // no box: name + dots only
        // name + one dot per style (the current one lit), centred together
        const int n = names.size();
        const float dotW = n * 9.0f, gap = 6;
        g.setFont (uiFont (12.0f));
        const float nameW = GlyphArrangement::getStringWidth (g.getCurrentFont(), names[idx]) + 1;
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
            g.drawFittedText (names[idx], body.withTrimmedBottom (9).reduced (3, 0).toNearestInt(), Justification::centred, 1, 0.8f);
            dx = dotX0(); dy = dotY();
        }
        for (int i = 0; i < n; ++i) { g.setColour (i == idx ? th().acc : th().edge.brighter (0.25f)); g.fillEllipse (dx + i * 9.0f, dy, 4, 4); }
        if (hover)   // < and > beside the name: left half steps back, right half steps on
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
        if (labelStyle || e.mods.isPopupMenu()) { showList(); return; }
        if (const int d = dotAt (e.position); d >= 0) { att.setValueAsCompleteGesture ((float) d); return; }   // click a dot = pick that style
        step (e.position.x < getWidth() / 2.0f || e.mods.isShiftDown() ? -1 : 1);
    }
    void mouseWheelMove (const MouseEvent&, const MouseWheelDetails& w) override { if (w.deltaY != 0) step (w.deltaY < 0 ? 1 : -1); }
private:
    static constexpr float kArrow = 14.0f;
    static constexpr float kDot = 9.0f;
    float dotX0() const { return getWidth() / 2.0f - names.size() * kDot / 2 + 2.5f; }
    float dotY() const { return getHeight() - 6.5f; }
    int dotAt (Point<float> p) const
    {
        if (p.y < dotY() - 6) return -1;   // dot row: from just above the dots to the bottom edge
        const int i = (int) std::floor ((p.x - dotX0() + (kDot - 4) / 2) / kDot);
        return i >= 0 && i < names.size() ? i : -1;
    }
    void step (int d) { const int n = names.size(); att.setValueAsCompleteGesture ((float) ((idx + d + n) % n)); }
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

// ---------------------------------------------------------------- per-module delta button (one choice parameter for all)
class DeltaBtn final : public Component, Themed
{
public:
    DeltaBtn (SmplLvlEditor& e, RangedAudioParameter& p, int value)
        : Themed (e), mine (value), att (p, [this] (float v) { on = roundToInt (v) == mine; repaint(); }, nullptr)
    { att.sendInitialUpdate(); setMouseCursor (MouseCursor::PointingHandCursor); }
    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (on ? th().acc : th().seg); g.fillRoundedRectangle (r, 5);
        g.setColour (on ? th().acc : th().edge); g.drawRoundedRectangle (r, 5, 1);
        g.setColour (on ? th().onAcc : th().dim); g.setFont (uiFont (10.5f, true));
        g.drawText (String::fromUTF8 ("\xce\x94"), r, Justification::centred);
    }
    void mouseDown (const MouseEvent&) override { att.setValueAsCompleteGesture (on ? 0.0f : (float) mine); }
private:
    int mine; ParameterAttachment att; bool on = false;
};

// ---------------------------------------------------------------- module power: round toggle under the title (lit = on)
class PowerToggle final : public Component, Themed
{
public:
    PowerToggle (SmplLvlEditor& e, RangedAudioParameter& p)
        : Themed (e), att (p, [this] (float v) { on = v > 0.5f; repaint(); if (onChange) onChange(); }, nullptr)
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
        g.setColour (on ? th().acc : th().edge); g.drawEllipse (c.x - rad + 0.5f, c.y - rad + 0.5f, 2 * rad - 1, 2 * rad - 1, 1);
        Path p;   // power symbol
        p.addCentredArc (c.x, c.y + 0.5f * k, 5 * k, 5 * k, 0, MathConstants<float>::pi * 0.22f, MathConstants<float>::pi * 1.78f, true);
        p.startNewSubPath (c.x, c.y - 6 * k); p.lineTo (c.x, c.y - 0.5f * k);
        g.setColour (on ? th().onAcc : th().dim);
        g.strokePath (p, PathStrokeType (1.8f * jmax (0.8f, k), PathStrokeType::curved, PathStrokeType::rounded));
    }
    void mouseDown (const MouseEvent&) override
    {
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
        g.fillRoundedRectangle (cap, 3); g.setColour (th().edge); g.drawRoundedRectangle (cap, 3, 1);
        g.setColour (th().dim); g.setFont (uiFont (7.0f));
        g.drawText (label, Rectangle<float> (0, tr.getBottom() + 6, (float) getWidth(), 10), Justification::centred);
    }
    void mouseDown (const MouseEvent& e) override { att.beginGesture(); y0 = e.position.y; n0 = param.convertTo0to1 (db); }
    void mouseDrag (const MouseEvent& e) override
    {
        float n = n0 + (y0 - e.position.y) / (track().getHeight() * (e.mods.isShiftDown() ? 4.0f : 1.0f));
        if (! uni && std::abs (n - 0.5f) < 0.015f) n = 0.5f;   // gentle snap at 0 dB
        att.setValueAsPartOfGesture (param.convertFrom0to1 (jlimit (0.0f, 1.0f, n)));
    }
    void mouseUp (const MouseEvent&) override { att.endGesture(); }
    void mouseDoubleClick (const MouseEvent&) override { att.setValueAsCompleteGesture (param.convertFrom0to1 (param.getDefaultValue())); }
    void mouseWheelMove (const MouseEvent&, const MouseWheelDetails& w) override
    { const auto& r = param.getNormalisableRange(); att.setValueAsCompleteGesture (jlimit (r.start, r.end, db + (w.deltaY > 0 ? 1.0f : -1.0f) * (uni ? 2.5f : 0.5f))); }

private:
    Rectangle<float> track() const { return { getWidth() / 2.0f - 2, getHeight() / 2.0f - 28, 4, 56 }; }
    RangedAudioParameter& param; String label; bool uni; ParameterAttachment att; float db = 0, y0 = 0, n0 = 0;
public:
    float capW = 18;
};

// ---------------------------------------------------------------- small text readout (LEVEL gain, EQ bands)
class Readout final : public Component, Themed
{
public:
    explicit Readout (SmplLvlEditor& e) : Themed (e) { setInterceptsMouseClicks (false, false); }
    std::function<String()> text;
    std::function<StringArray()> cols; std::vector<float> colX;   // optional: one value centred over each x (EQ: one per fader)
    bool dim = false, style = false;   // style: same look as a module's style name
    float fontSize = 0;                // > 0: bold at this size
    void paint (Graphics& g) override
    {
        g.setColour (dim ? th().dim : th().ink); g.setFont (fontSize > 0 ? uiFont (fontSize, true) : style ? uiFont (15.0f) : uiFont (dim ? 11.0f : 12.0f, ! dim));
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
        setInterceptsMouseClicks (false, false);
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
        g.setColour (th().ink.withAlpha (0.11f)); g.fillPath (fill);
        g.setColour (th().ink); g.strokePath (out, PathStrokeType (1.3f));
        Path tf (tl); tf.lineTo (x0 + W, Yc (0)); tf.lineTo (x0, Yc (0)); tf.closeSubPath();
        g.setColour (th().acc.withAlpha (0.08f)); g.fillPath (tf);
        g.setColour (th().acc); g.strokePath (tl, PathStrokeType (2.0f, PathStrokeType::curved, PathStrokeType::rounded));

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
        g.drawRoundedRectangle (r, 10, 1);

        g.setFont (uiFont (12.0f));
        g.setColour (th().dim);
        g.drawText ("Theme", Rectangle<float> (12, 12, 80, 20), Justification::centredLeft);
        g.drawText ("Accent hue", Rectangle<float> (12, 44, 120, 16), Justification::centredLeft);

        // theme seg
        const auto seg = segRect();
        for (int i = 0; i < 2; ++i)
        {
            auto b = seg.withWidth (seg.getWidth() / 2).translated (i * seg.getWidth() / 2, 0);
            const bool sel = (i == 1) == ed.isLight();
            g.setColour (sel ? th().acc : th().seg);
            g.fillRect (b);
            g.setColour (sel ? th().onAcc : th().dim);
            g.setFont (uiFont (10.0f, true));
            g.drawText (i == 0 ? "DARK" : "LIGHT", b, Justification::centred);
        }
        g.setColour (th().edge);
        g.drawRect (seg, 1.0f);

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
        g.fillRect (12.0f, 94.0f, (float) getWidth() - 24, 1.0f);
        g.setColour (th().dim);
        g.setFont (uiFont (11.0f));
        g.drawText ("Version " + UpdateCheck::installedVersion(), Rectangle<float> (12, 102, (float) getWidth() - 24, 16), Justification::centredLeft);
        const auto b = updRect();
        const auto st = upd.getState();
        const bool hot = st == UpdateCheck::available;
        g.setColour (hot ? th().acc : th().seg);
        g.fillRoundedRectangle (b, 5);
        g.setColour (hot ? th().acc : th().edge);
        g.drawRoundedRectangle (b, 5, 1);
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
        if (seg.contains (e.position)) { ed.setView (e.position.x > seg.getCentreX(), ed.getHue()); return; }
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
    Rectangle<float> segRect() const { return { (float) getWidth() - 12 - 100, 12, 100, 20 }; }
    Rectangle<float> hueRect() const { return { 14, 68, (float) getWidth() - 28, 10 }; }
    Rectangle<float> updRect() const { return { 12, 124, (float) getWidth() - 24, 22 }; }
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
        g.setColour (th().edge); g.drawRoundedRectangle (r.reduced (0.5f), 8, 1);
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
        g.setColour (th().edge); g.drawRoundedRectangle (r, 8, 1);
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
        g.setColour (th().edge); g.drawRoundedRectangle (r, 8, 1);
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
        g.setColour (isMouseOverOrDragging() ? th().edge.brighter (0.3f) : th().edge); g.drawRoundedRectangle (r, 5, 1);
        const String v = fmt (val);
        g.setFont (uiFont (8.0f)); const float lw = GlyphArrangement::getStringWidth (g.getCurrentFont(), label);
        g.setFont (uiFont (10.0f, true)); const float vw = GlyphArrangement::getStringWidth (g.getCurrentFont(), v);
        const float x = r.getCentreX() - (lw + 3 + vw) / 2;
        g.setColour (th().dim); g.setFont (uiFont (8.0f)); g.drawText (label, Rectangle<float> (x, r.getY(), lw + 1, r.getHeight()), Justification::centredLeft, false);
        g.setColour (th().ink); g.setFont (uiFont (10.0f, true)); g.drawText (v, Rectangle<float> (x + lw + 3, r.getY(), vw + 2, r.getHeight()), Justification::centredLeft, false);
    }
    void mouseDown (const MouseEvent& e) override { att.beginGesture(); y0 = e.position.y; n0 = param.convertTo0to1 (val); }
    void mouseDrag (const MouseEvent& e) override
    {
        const float n = n0 + (y0 - e.position.y) / (120.0f * (e.mods.isShiftDown() ? 4.0f : 1.0f));
        att.setValueAsPartOfGesture (param.convertFrom0to1 (jlimit (0.0f, 1.0f, n)));
    }
    void mouseUp (const MouseEvent&) override { att.endGesture(); }
    void mouseDoubleClick (const MouseEvent&) override { att.setValueAsCompleteGesture (param.convertFrom0to1 (param.getDefaultValue())); }
    void mouseWheelMove (const MouseEvent&, const MouseWheelDetails& w) override
    {
        const int steps = param.getNumSteps();
        const float st = steps > 1 && steps <= 64 ? 1.0f / (float) (steps - 1) : 0.02f;   // a choice moves one item per notch
        att.setValueAsCompleteGesture (param.convertFrom0to1 (jlimit (0.0f, 1.0f, param.convertTo0to1 (val) + (w.deltaY > 0 ? st : -st))));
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
    static constexpr int kW = 96, kRowH = 20;

    void show (std::vector<Item> it, Rectangle<int> anchor)
    {
        items = std::move (it); hoverI = -1;
        if (items.empty()) return;
        const int h = (int) items.size() * kRowH + 8, pw = getParentWidth();
        setBounds (jlimit (12, pw - 12 - kW, anchor.getCentreX() - kW / 2), jmax (12, anchor.getY() - h - 4), kW, h);
        setVisible (true); toFront (false);
        Desktop::getInstance().addGlobalMouseListener (&outside);
    }
    void hide() { setVisible (false); Desktop::getInstance().removeGlobalMouseListener (&outside); }

    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (th().well); g.fillRoundedRectangle (r, 8);
        g.setColour (th().edge.brighter (0.25f)); g.drawRoundedRectangle (r, 8, 1);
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

} // namespace ui

// ================================================================ editor
// Layout D: shared spectrum on top, eight equal chain slots below. Every slot has the same rows:
// grip (0-16) / control area (18-106, centred) / buttons or readout (110-130) / delta (136-152) / title (162).
static constexpr int kW = 980, kH = 484, kAdvH = 184;
static constexpr float kMinScale = 0.6f, kMaxScale = 2.0f;
static constexpr int kPad = 24, kSlotY = 234, kSlotH = 173, kSpecH = 166, kSendY = 428, kSendH = 34;
static constexpr int kKnob = 50;   // + 3 px arc each side = 56, the fader height
static constexpr int kRowW = kW - 2 * kPad;                  // 932
static constexpr int kMaxHalves = 18, kPlusW = 44;           // 9 slots; LOW CUT and GATE are half
static constexpr float kMaxSlotW = 160.0f;
static int gridX (int k) { return kPad + roundToInt (k * kRowW / 8.0f); }   // FX page and send strip: eight equal columns
static bool isHalf (int id) { return id == smpl::kLowCut || id == smpl::kGate; }
static int halves (const smpl::Order& o) { int h = 0; for (int id : o) h += isHalf (id) ? 1 : 2; return h; }

namespace
{
double biquadMagDb (const smpl::Biquad& c, double f, double sr)
{
    const double w = 2 * MathConstants<double>::pi * f / sr, cw = std::cos (w), c2 = std::cos (2 * w), sw = std::sin (w), s2 = std::sin (2 * w);
    const double nr = c.b0 + c.b1 * cw + c.b2 * c2, ni = -(c.b1 * sw + c.b2 * s2);
    const double dr = 1 + c.a1 * cw + c.a2 * c2, di = -(c.a1 * sw + c.a2 * s2);
    return 10 * std::log10 ((nr * nr + ni * ni) / (dr * dr + di * di) + 1e-30);
}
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
    th = ui::Theme::make (light, hue);

    auto& s = proc.apvts;
    using ui::Knob;

    viewBtn = std::make_unique<ui::IconButton> (*this, ui::IconButton::palette);
    presetBar = std::make_unique<ui::PresetBar> (*this);
    bypassBtn = std::make_unique<ui::IconButton> (*this, ui::IconButton::power);
    cogBtn = std::make_unique<ui::IconButton> (*this, ui::IconButton::cog);
    bypassBtn->accentWhenOn = true;
    matchBtn = std::make_unique<ui::IconButton> (*this, ui::IconButton::match);
    matchBtn->accentWhenOn = true;
    deltaBtn = std::make_unique<ui::IconButton> (*this, ui::IconButton::delta);
    deltaBtn->accentWhenOn = true;

    inMeter = std::make_unique<ui::TrimMeter> (*this, *s.getParameter (ids::inGain), "IN", false);
    outMeter = std::make_unique<ui::TrimMeter> (*this, *s.getParameter (ids::outGain), "OUT", true);
    spectrum = std::make_unique<ui::Spectrum> (*this);

    // ---- chain modules: one slot per module id; second instances use the "2" parameters
    static const char* titles[smpl::kNumModules] = { "LOW CUT", "GATE", "LEVEL", "SHAPE", "COMP", "DE-ESS", "EQ", "SAT", "COMP 2", "DE-ESS 2", "EQ 2", "SAT 2", "TUNE" };
    const auto intFmt = [] (float v) { return v < 0.05f ? String ("OFF") : String (roundToInt (v)); };
    for (int id = 0; id < smpl::kNumModules; ++id)
    {
        auto& m = mods[(size_t) id];
        const int base = smpl::baseModule (id);
        const bool two = smpl::instanceOf (id) == 1;
        auto prm = [&s, two] (const char* pid) -> RangedAudioParameter& { return *s.getParameter (two ? String (pid) + "2" : String (pid)); };
        m.slot = std::make_unique<ui::Slot> (*this);
        m.body = std::make_unique<ui::Body>();
        auto& sl = *m.slot;
        sl.title = titles[id];
        sl.half = isHalf (id);
        sl.addAndMakeVisible (*m.body);
        sl.body = m.body.get();
        sl.onDragStart = [this, id] { dragId = id; };
        sl.onDrag = [this, id] (float x, float y)
        {
            dragSlot (id, x);
            dragOut = y < kSlotY - 30 || y > kSlotY + kSlotH + 30;
            mods[(size_t) id].slot->setAlpha (dragOut ? 0.35f : 1.0f);
        };
        sl.onDragEnd = [this, id]
        {
            dragId = -1; mods[(size_t) id].slot->setAlpha (1.0f);
            if (dragOut) { dragOut = false; proc.removeModule (id); syncOrder(); return; }
            layoutSlots (true); content.repaint();
        };
        sl.onRemove = [this, id] { picker->hide(); proc.removeModule (id); syncOrder(); };
        auto own = [&m] (auto p) { auto* r = p.get(); m.own.push_back (std::move (p)); return r; };
        auto inBody = [&m, own] (auto p) { auto* c = own (std::move (p)); m.body->addAndMakeVisible (*c); return c; };
        auto inSlot = [&sl, own] (auto p) { auto* c = own (std::move (p)); sl.addAndMakeVisible (*c); return c; };

        m.delta = inSlot (std::make_unique<ui::DeltaBtn> (*this, *s.getParameter (ids::delta), 2 + id));
        m.power = inSlot (std::make_unique<ui::PowerToggle> (*this, *s.getParameter (ids::moduleOn (id))));
        m.power->rad = 8;
        sl.power = m.power; sl.delta = m.delta;
        m.power->onChange = [this] { refreshGrey(); };
        m.power->onTurnedOff = [this, id]   // its delta has nothing left to play
        {
            auto* d = proc.apvts.getParameter (ids::delta);
            if (roundToInt (d->convertFrom0to1 (d->getValue())) == 2 + id) d->setValueNotifyingHost (0.0f);
        };
        auto mode = [&] (const char* pid, StringArray names) { auto* w = inSlot (std::make_unique<ui::ModeSwitch> (*this, prm (pid), std::move (names))); sl.style = w; return w; };
        auto knob = [&] (const char* pid, Knob::Fmt f) { auto* k = inBody (std::make_unique<Knob> (*this, prm (pid), "", false, std::move (f))); k->size = kKnob; k->showLabel = false; return k; };
        auto meter = [&] (ui::MeterBar::Mode md, float range, std::array<int, 5> sc) { auto* b = inBody (std::make_unique<ui::MeterBar> (*this, md, range, sc)); m.meter = b; return b; };

        switch (base)
        {
            case smpl::kLowCut:
            {
                auto* f = inBody (std::make_unique<ui::GateFader> (*this, prm (ids::lowCut),
                                  [] (float v) { const float hz = SmplLvlProcessor::lowCutHzFromNorm (v); return hz <= 0 ? String ("OFF") : String (roundToInt (hz)) + " Hz"; }, 0.0f));
                for (float hz : { 40.0f, 60.0f, 80.0f, 100.0f, 120.0f }) f->detents.push_back (SmplLvlProcessor::lowCutNormFromHz (hz));
                sl.layout = [f] (Rectangle<int> r) { f->setBounds (r.getX(), 10, r.getWidth(), 88); };
                break;
            }
            case smpl::kGate:
            {
                auto* f = inBody (std::make_unique<ui::GateFader> (*this, prm (ids::gate), [] (float v) { return v <= -79.5f ? String ("OFF") : String (roundToInt (v)); }));
                auto* mb = meter (ui::MeterBar::level, 80.0f, { 0, -20, -40, -60, -80 });
                mode (ids::gateMode, { "Smooth", "Hard" });
                sl.ledOn = [this] { return proc.engine.tele.gated.load(); };
                auto* slp = &sl;
                sl.layout = [f, mb, slp] (Rectangle<int> r)
                {
                    const int cx = r.getCentreX();
                    f->setBounds (cx - 22, 10, 32, 88); mb->setBounds (cx + 6, 26, 22, 56);
                    slp->ledRect = Rectangle<float> ((float) cx + 5.5f, 88, 6, 6);
                };
                break;
            }
            case smpl::kLevel:
            {
                auto* k = knob (ids::level, [] (float v) { return String (roundToInt (v * 100)); });
                auto* mb = meter (ui::MeterBar::centre, 14.0f, { 14, 7, 0, -7, -14 });
                auto* rd = inSlot (std::make_unique<ui::Readout> (*this));
                rd->text = [this] { const float g = proc.engine.tele.gainDb.load(); return (g > 0 ? "+" : "") + String (g, 1) + " dB"; };
                sl.style = rd; m.live = rd;
                sl.layout = [k, mb] (Rectangle<int> r) { const int cx = r.getCentreX() - 6; k->setBounds (cx - 33, 10, 66, 88); mb->setBounds (cx + 34, 26, 22, 56); };
                break;
            }
            case smpl::kShape:
            {
                auto* k = knob (ids::shape, [] (float v) { return v < 0.005f ? String ("OFF") : String (roundToInt (v * 100)); });
                auto* ts = mode (ids::tone, { "Brown", "Pink", "White", "Vocal" });
                ts->bg = { Colour (0xff8a5a34), Colour (0xffff8fb3), Colour (0xfff4f4f6), Colour (0xff9887ef) };
                ts->fg = { Colours::white, Colour (0xff3a0d1c), Colour (0xff1b1d22), Colours::white };
                ts->textDark  = { Colour (0xffc98a5a), Colour (0xffff8fb3), Colour (0xffffffff), Colour() };
                ts->textLight = { Colour (0xff8a5228), Colour (0xffd2477a), Colour (0xff7d8696), Colour() };
                sl.layout = [k] (Rectangle<int> r) { k->setBounds (r.getCentreX() - 33, 10, 66, 88); };
                break;
            }
            case smpl::kDeEss:
            {
                m.deAmt = knob (ids::deess, [] (float v) { return v < 0.005f ? String ("OFF") : String (roundToInt (v * 100)); });
                auto* dtp = &prm (ids::deessThresh);
                m.deThr = knob (ids::deessThresh, [dtp] (float v) { return String (roundToInt (dtp->convertFrom0to1 (v))) + " dB"; });
                m.deThr->setVisible (false);
                auto* mb = meter (ui::MeterBar::reduction, 12.0f, { 0, -3, -6, -9, -12 });
                mode (ids::deessMode, { "Smart", "Smart 2", "Manual" });
                auto* a = m.deAmt; auto* t = m.deThr;
                sl.layout = [a, t, mb] (Rectangle<int> r) { const int cx = r.getCentreX() - 6; a->setBounds (cx - 33, 10, 66, 88); t->setBounds (cx - 33, 10, 66, 88); mb->setBounds (cx + 34, 26, 22, 56); };
                break;
            }
            case smpl::kComp:
            {
                auto* f = inBody (std::make_unique<ui::GateFader> (*this, prm (ids::comp), intFmt, 0.0f));
                auto* mb = meter (ui::MeterBar::reduction, 20.0f, { 0, -5, -10, -15, -20 });
                mode (ids::compChar, { "Classic", "76", "1B", "2B", "XV" });
                sl.ledOn = [this, two] { return (two ? proc.engine.tele.compGr2 : proc.engine.tele.compGr).load() > 1.0f; };
                auto* slp = &sl;
                sl.layout = [f, mb, slp] (Rectangle<int> r)
                {
                    const int cx = r.getCentreX();
                    f->setBounds (cx - 26, 10, 40, 88); mb->setBounds (cx + 10, 26, 22, 56);
                    slp->ledRect = Rectangle<float> ((float) cx + 9.5f, 88, 6, 6);
                };
                break;
            }
            case smpl::kEq:
            {
                auto* cutS = inBody (std::make_unique<ui::BiSlider> (*this, prm (ids::eqCut), "CUT", true));
                auto* lo = inBody (std::make_unique<ui::BiSlider> (*this, prm (ids::eqLow), "LOW"));
                auto* mi = inBody (std::make_unique<ui::BiSlider> (*this, prm (ids::eqMid), "MID"));
                auto* hi = inBody (std::make_unique<ui::BiSlider> (*this, prm (ids::eqHigh), "HIGH"));
                auto* air = inBody (std::make_unique<ui::BiSlider> (*this, prm (ids::eqAir), "", true));
                auto* as = inBody (std::make_unique<ui::ModeSwitch> (*this, prm (ids::airMode), StringArray { "Air 1", "Air 2", "Modern", "Vintage" }));
                as->labelStyle = true; as->fixedText = "AIR";
                as->itemCurve = [this] (Graphics& g, Rectangle<float> r, int md, bool cur)
                {
                    g.setColour (theme().edge); g.fillRect (r.getX(), r.getBottom() - r.getHeight() * 3.0f / 18.0f - 0.5f, r.getWidth(), 1.0f);   // 0 dB line (scale -3..+15 dB)
                    Path p; const int n = 40; const double sr = 48000;
                    for (int k = 0; k <= n; ++k)
                    {
                        const double f = 1000.0 * std::pow (20.0, k / (double) n);
                        const double db = smpl::Eq3::responseDb (f, sr, 0, 0, 0, 120, 1500, 5500, 0, 1.0f, md);
                        const float x = r.getX() + r.getWidth() * k / n, y = r.getBottom() - (float) jlimit (0.0, 1.0, (db + 3.0) / 18.0) * r.getHeight();
                        if (k == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
                    }
                    g.setColour (cur ? theme().acc : theme().dim); g.strokePath (p, PathStrokeType (1.5f));
                };
                auto* rd = inBody (std::make_unique<ui::Readout> (*this));
                rd->fontSize = 9.0f; m.live = rd;
                auto* ap = &s;
                const String sfx = two ? "2" : "";
                rd->cols = [ap, sfx]
                {
                    auto v = [ap, sfx] (const char* id) { return ap->getRawParameterValue (String (id) + sfx)->load(); };
                    const float c = v (ids::eqCut), a = v (ids::eqAir);
                    return StringArray { c < 20 ? String ("OFF") : String (roundToInt (c)), String (roundToInt (v (ids::eqLow))), String (roundToInt (v (ids::eqMid))),
                                         String (roundToInt (v (ids::eqHigh))), a < 0.5f ? String ("OFF") : String (roundToInt (a)) };
                };
                mode (ids::eqChar, { "Clean", "Smooth", "Vintage" });
                sl.layout = [cutS, lo, mi, hi, air, as, rd] (Rectangle<int> r)
                {
                    const int cx = r.getCentreX();
                    const int xs[] = { cx - 41, cx - 20, cx, cx + 20, cx + 41 };
                    ui::BiSlider* f[] = { cutS, lo, mi, hi, air };
                    rd->colX.clear();
                    for (int i = 0; i < 5; ++i) { f[i]->capW = 15; f[i]->setBounds (xs[i] - 10, 10, 20, 88); rd->colX.push_back ((float) xs[i]); }
                    rd->setBounds (0, 11, r.getWidth(), 12);
                    as->setBounds (xs[4] - 14, 87, 30, 12);
                };
                break;
            }
            case smpl::kSat:
            {
                auto* f = inBody (std::make_unique<ui::GateFader> (*this, prm (ids::sat), intFmt, 0.0f));
                auto* tr = inBody (std::make_unique<ui::Chip> (*this, prm (ids::satTrim), "TRIM", [] (float v) { return (v > 0.05f ? "+" : "") + String (v, 1); }));
                auto* mx = inBody (std::make_unique<ui::Chip> (*this, prm (ids::satMix), "MIX", [] (float v) { return String (roundToInt (v)); }));
                mode (ids::satMode, { "Clean", "Even", "Odd", "Crush", "Tube", "Class A", "Model B" });
                sl.layout = [f, tr, mx] (Rectangle<int> r)
                {
                    const int cx = r.getCentreX();
                    f->setBounds (cx - 20, 0, 40, 96);
                    tr->setBounds (cx - 50, 81, 52, 18); mx->setBounds (cx + 6, 81, 44, 18);
                };
                break;
            }
            case smpl::kTune:
            {
                auto* k = knob (ids::tuneSpeed, [] (float v) { return String (roundToInt (v * 100)); });
                static const char* keys[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
                auto* ky = inBody (std::make_unique<ui::Chip> (*this, prm (ids::tuneKey), "KEY", [] (float v) { return String (keys[jlimit (0, 11, roundToInt (v))]); }));
                auto* hm = inBody (std::make_unique<ui::Chip> (*this, prm (ids::tuneHum), "HUM", [] (float v) { return String (roundToInt (v)); }));
                auto* rd = inBody (std::make_unique<ui::Readout> (*this));
                rd->fontSize = 11.0f; m.live = rd;
                rd->text = [this]
                {
                    const float hz = proc.engine.tele.tuneHz.load();
                    if (hz <= 0) return String (CharPointer_UTF8 ("\xe2\x80\x93"));
                    const double mi = 69 + 12 * std::log2 (hz / 440.0); const int nn = (int) std::lround (mi);
                    const int c = (int) std::lround ((mi - nn) * 100), co = (int) std::lround ((mi - nn) * 100 + proc.engine.tele.tuneCents.load());
                    auto sg = [] (int v) { return (v > 0 ? "+" : "") + String (v); };
                    return String (keys[(nn % 12 + 12) % 12]) + String (nn / 12 - 1) + " " + sg (c) + String (CharPointer_UTF8 (" \xe2\x86\x92 ")) + sg (co);
                };
                mode (ids::tuneScale, { "Chromatic", "Major", "Minor" });
                sl.layout = [k, ky, hm, rd] (Rectangle<int> r)
                {
                    const int cx = r.getCentreX();
                    rd->setBounds (0, 1, r.getWidth(), 14);
                    k->setBounds (cx - 33, 3, 66, 88);
                    ky->setBounds (cx - 46, 81, 44, 18); hm->setBounds (cx + 2, 81, 44, 18);
                };
                break;
            }
            default: break;
        }
    }
    order = proc.getOrder();
    addSlot = std::make_unique<ui::AddSlot> (*this);
    addSlot->onClick = [this] { openPicker (*addSlot, -1); };
    insBtn = std::make_unique<ui::PlusBtn> (*this);
    insBtn->onClick = [this] { openPicker (*insBtn, insertPos); };
    picker = std::make_unique<ui::Picker> (*this);

    // ---- FX page: four slots, each two modules wide
    pageTabs = std::make_unique<ui::PageTabs> (*this);
    pageTabs->onChange = [this] (int pg) { setPage (pg); };
    pageTabs->fxActive = [this] { for (auto* p : fxPow) if (p != nullptr && p->on) return true; return false; };
    static const char* fxTitles[kNumFx] = { "STEREO", "DIMENSION", "DELAY", "REVERB" };
    for (int k = 0; k < kNumFx; ++k)
    {
        auto sl = std::make_unique<ui::Slot> (*this);
        sl->title = fxTitles[k]; sl->draggable = false;
        fxSlots[(size_t) k] = std::move (sl);
    }
    stereoF = std::make_unique<ui::GateFader> (*this, *s.getParameter (ids::stereo), [] (float v) { return String (roundToInt (v)); }, 50.0f);
    stereoPower = std::make_unique<ui::PowerToggle> (*this, *s.getParameter (ids::stereoOn));
    stereoPower->onChange = [this] { refreshGrey(); };
    auto mkLabel = [this] (String t, bool dim) { auto r = std::make_unique<ui::Readout> (*this); r->text = [t] { return t; }; r->dim = dim; fxLabels.push_back (std::move (r)); return fxLabels.back().get(); };
    {
        auto& st = *fxSlots[0];
        ignoreUnused (mkLabel);
        auto sw = std::make_unique<ui::ModeSwitch> (*this, *s.getParameter (ids::stereoMode), StringArray { "Width", "Haas" });
        auto* style = sw.get(); fxOwned.push_back (std::move (sw));
        auto tc = std::make_unique<ui::Chip> (*this, *s.getParameter (ids::haasMs), "TIME", [] (float v) { return String (v, 1); });
        auto* time = tc.get(); fxOwned.push_back (std::move (tc));
        st.addAndMakeVisible (*stereoF); st.addAndMakeVisible (*style); st.addAndMakeVisible (*stereoPower); st.addAndMakeVisible (*time);
        st.power = stereoPower.get();
        stereoPower->rad = 8;
        st.style = style;
        st.layout = [this, time] (Rectangle<int> r) { stereoF->setBounds (r.getCentreX() - 20, 46, 40, 88); time->setBounds (r.getCentreX() + 32, 108, 64, 18); };
        fxPow[0] = stereoPower.get();
    }
    {   // DIMENSION, DELAY, REVERB: mix fader in the middle, settings as chips either side
        auto own = [this] (auto up) { auto* r = up.get(); fxOwned.push_back (std::move (up)); return r; };
        auto num = [] (float v) { return String (roundToInt (v)); };
        auto hz = [] (float v) { return v >= 1000 ? String (v / 1000, v >= 10000 ? 0 : 1) + "k" : String (roundToInt (v)); };
        std::vector<ui::Chip*> fxLeft;
        auto build = [&] (int k, const char* mixId, const char* onId, const char* styleId, StringArray styles,
                          std::vector<std::tuple<const char*, String, ui::Chip::Fmt>> left, std::vector<std::tuple<const char*, String, ui::Chip::Fmt>> right)
        {
            auto& sl = *fxSlots[(size_t) k];
            auto* f = own (std::make_unique<ui::GateFader> (*this, *s.getParameter (mixId), num, 0.0f));
            auto* pw = own (std::make_unique<ui::PowerToggle> (*this, *s.getParameter (onId)));
            pw->onChange = [this] { refreshGrey(); }; pw->rad = 8;
            sl.addAndMakeVisible (*f); sl.addAndMakeVisible (*pw); sl.power = pw; fxPow[(size_t) k] = pw;
            if (styleId != nullptr) { auto* st = own (std::make_unique<ui::ModeSwitch> (*this, *s.getParameter (styleId), styles)); sl.addAndMakeVisible (*st); sl.style = st; }
            std::vector<ui::Chip*> L, R;
            for (auto& [id, lbl, fm] : left)  { auto* c = own (std::make_unique<ui::Chip> (*this, *s.getParameter (id), lbl, fm)); sl.addAndMakeVisible (*c); L.push_back (c); }
            for (auto& [id, lbl, fm] : right) { auto* c = own (std::make_unique<ui::Chip> (*this, *s.getParameter (id), lbl, fm)); sl.addAndMakeVisible (*c); R.push_back (c); }
            fxLeft = L;
            sl.layout = [f, L, R] (Rectangle<int> r)
            {
                const int cx = r.getCentreX();
                f->setBounds (cx - 20, 46, 40, 88);
                for (size_t i = 0; i < L.size(); ++i) L[i]->setBounds (cx - 104, 40 + 24 * (int) i, 78, 18);
                for (size_t i = 0; i < R.size(); ++i) R[i]->setBounds (cx + 26, 40 + 24 * (int) i, 78, 18);
            };
        };
        auto pick = [] (StringArray n) { return [n] (float v) { return n[jlimit (0, n.size() - 1, roundToInt (v))]; }; };
        StringArray notes; for (int i = 0; i < smpl::fx::kNumNotes; ++i) notes.add (smpl::fx::noteName (i));
        build (1, ids::dimMix, ids::dimOn, ids::dimType, { "Chorus", "Flanger", "Phaser" },
               { { ids::dimMode, "MODE", pick ({ "Blend", "Vintage" }) }, { ids::dimRate, "RATE", [] (float v) { return String (v, v < 1 ? 2 : 1); } } },
               { { ids::dimDepth, "DEPTH", num }, { ids::dimFb, "FDBK", num } });
        build (2, ids::dlyMix, ids::dlyOn, ids::dlyPing, { "Stereo", "Ping-pong" },
               { { ids::dlySync, "SYNC", pick ({ "Off", "On" }) }, { ids::dlyNote, "NOTE", pick (notes) }, { ids::dlyMs, "MS", num }, { ids::dlyFb, "FDBK", num } },
               { { ids::dlyPreLo, "PRE LO", hz }, { ids::dlyPreHi, "PRE HI", hz }, { ids::dlyPostLo, "POST LO", hz }, { ids::dlyPostHi, "POST HI", hz } });
        build (3, ids::revMix, ids::revOn, ids::revSync, { "Free", "Sync" },
               { { ids::revSize, "SIZE", num }, { ids::revDecay, "DECAY", [] (float v) { return String (v, 1); } }, { ids::revPre, "PRE-DLY", num }, { ids::revDamp, "DAMP", num } },
               { { ids::revPreLo, "PRE LO", hz }, { ids::revPreHi, "PRE HI", hz }, { ids::revPostLo, "POST LO", hz }, { ids::revPostHi, "POST HI", hz } });
        {   // REVERB Sync: DECAY and PRE-DLY show note values in the same places
            StringArray dn, pn; for (int i = 0; i < smpl::fx::kNumDecayNotes; ++i) dn.add (smpl::fx::decayNoteName (i)); for (int i = 0; i < smpl::fx::kNumPreNotes; ++i) pn.add (smpl::fx::preNoteName (i));
            auto& sl = *fxSlots[3]; auto freeC = fxLeft;
            auto* dc = own (std::make_unique<ui::Chip> (*this, *s.getParameter (ids::revDecayNote), "DECAY", pick (dn)));
            auto* pc = own (std::make_unique<ui::Chip> (*this, *s.getParameter (ids::revPreNote), "PRE-DLY", pick (pn)));
            sl.addChildComponent (*dc); sl.addChildComponent (*pc);
            auto inner = sl.layout;
            sl.layout = [inner, dc, pc, freeC] (Rectangle<int> r) { inner (r); dc->setBounds (freeC[1]->getBounds()); pc->setBounds (freeC[2]->getBounds()); };
            fxAtts.push_back (std::make_unique<ParameterAttachment> (*s.getParameter (ids::revSync), [dc, pc, freeC] (float v)
            {
                const bool sy = v > 0.5f; dc->setVisible (sy); pc->setVisible (sy); freeC[1]->setVisible (! sy); freeC[2]->setVisible (! sy);
            }, nullptr));
            fxAtts.back()->sendInitialUpdate();
        }
    }
    {
        static const char* sendAmt[kNumFx] = { ids::stereo, ids::dimMix, ids::dlyMix, ids::revMix };
        static const char* sendOn[kNumFx]  = { ids::stereoOn, ids::dimOn, ids::dlyOn, ids::revOn };
        for (int k = 0; k < kNumFx; ++k)
            fxSends[(size_t) k] = std::make_unique<ui::FxSend> (*this, fxTitles[k], s.getParameter (sendAmt[k]), s.getParameter (sendOn[k]));
    }

    advanced = std::make_unique<ui::AdvancedPanel> (*this, s);
    viewPopup = std::make_unique<ui::ViewPopup> (*this);

    for (Component* c : std::initializer_list<Component*> { viewBtn.get(), presetBar.get(), bypassBtn.get(), matchBtn.get(), deltaBtn.get(), cogBtn.get(), inMeter.get(), outMeter.get(), spectrum.get() })
        content.addAndMakeVisible (c);
    for (auto& m : mods) content.addChildComponent (*m.slot);
    content.addChildComponent (*addSlot);
    content.addChildComponent (*insBtn);
    content.addAndMakeVisible (*pageTabs);
    for (auto& sl : fxSlots) content.addChildComponent (*sl);
    for (auto& sd : fxSends) content.addAndMakeVisible (*sd);
    content.addChildComponent (advanced.get());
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
    for (auto& m : mods) m.power->init();
    stereoPower->init();
    refreshGrey();
    matchBtn->onClick = [this] { matchAtt->setValueAsCompleteGesture (matched ? 0.0f : 1.0f); };
    deltaAtt = std::make_unique<ParameterAttachment> (*s.getParameter (ids::delta),
                                                      [this] (float v) { deltaVal = roundToInt (v); deltaBtn->on = deltaVal == 1; deltaBtn->repaint(); }, nullptr);
    deltaAtt->sendInitialUpdate();
    deltaBtn->onClick = [this] { deltaAtt->setValueAsCompleteGesture (deltaVal == 1 ? 0.0f : 1.0f); };
    cogBtn->onClick = [this] { advanced->setVisible (! advanced->isVisible()); cogBtn->on = advanced->isVisible(); layoutSize(); };
    viewBtn->onClick = [this] { viewPopup->setVisible (! viewPopup->isVisible()); viewBtn->on = viewPopup->isVisible(); viewPopup->toFront (false); repaint(); };

    syncOrder();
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
}

int SmplLvlEditor::baseHeight() const { return kH + (advanced->isVisible() ? kAdvH : 0); }

// Keeps the aspect ratio of the logical layout; the advanced panel changes the base height.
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

void SmplLvlEditor::setView (bool l, float h)
{
    light = l;
    hue = h;
    th = ui::Theme::make (light, hue);
    prefs->setValue ("light", light);
    prefs->setValue ("hue", (double) hue);
    prefs->saveIfNeeded();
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

    // thin separators between the modules
    g.setColour (th.edge);
    if (page == 0) for (int x : sepX) g.fillRect ((float) x, (float) kSlotY + 10, 1.0f, (float) kSlotH - 20);
    else for (int k : { 2, 4, 6 }) g.fillRect ((float) gridX (k), (float) kSlotY + 10, 1.0f, (float) kSlotH - 20);
}

void SmplLvlEditor::layoutContent()
{
    const int W = content.getWidth();
    viewBtn->setBounds (kPad, 20, 28, 28);
    bypassBtn->setBounds (W - kPad - 28, 20, 28, 28);
    matchBtn->setBounds (W - kPad - 28 - 36, 20, 28, 28);
    deltaBtn->setBounds (W - kPad - 28 - 72, 20, 28, 28);
    cogBtn->setBounds (W - kPad - 28 - 108, 20, 28, 28);
    viewPopup->setBounds (kPad, 54, 230, 158);
    presetBar->setBounds (136, 20, 200, 28);   // centred between View and the title
    pageTabs->setBounds (640, 20, 98, 28);     // centred between the title and the settings cog

    inMeter->setBounds (18, 48, 44, kSpecH + 10);           // well centred under the view button (x 38)
    outMeter->setBounds (W - 62, 48, 44, kSpecH + 10);     // ... and under the bypass button (x 942)
    spectrum->setBounds (kPad + 38, 58, W - 2 * kPad - 76, kSpecH);

    layoutSlots (false);
    for (int k = 0; k < kNumFx; ++k)
    {
        fxSlots[(size_t) k]->setBounds (gridX (2 * k), kSlotY, gridX (2 * k + 2) - gridX (2 * k), kSlotH);
        fxSends[(size_t) k]->setBounds (gridX (2 * k) + 8, kSendY, gridX (2 * k + 2) - gridX (2 * k) - 16, kSendH);
    }
    advanced->setBounds (kPad, kH - 6, W - 2 * kPad, kAdvH - 10);
}

SmplLvlEditor::Geo SmplLvlEditor::geo() const
{
    const int h = halves (order);
    const bool full = h < kMaxHalves;
    const float u = jmax (1.0f, h / 2.0f), avail = (float) kRowW - (full ? kPlusW : 0);
    const float w = jmin (kMaxSlotW, avail / u);
    const float total = (h / 2.0f) * w + (full ? kPlusW : 0);
    return { w, kPad + (kRowW - total) / 2, full };
}

void SmplLvlEditor::layoutSlots (bool animate)
{
    const auto g = geo();
    float x = g.x0;
    sepX.clear();
    for (int k = 0; k < order.size(); ++k)
    {
        const int id = order[(size_t) k];
        const float ww = (isHalf (id) ? 0.5f : 1.0f) * g.w;
        if (k > 0) sepX.push_back (roundToInt (x));
        const Rectangle<int> r (roundToInt (x), kSlotY, roundToInt (x + ww) - roundToInt (x), kSlotH);
        x += ww;
        if (id == dragId) continue;
        auto& sl = *mods[(size_t) id].slot;
        if (animate && sl.isVisible()) Desktop::getInstance().getAnimator().animateComponent (&sl, r, 1.0f, 160, false, 1.0, 0.0);
        else sl.setBounds (r);
    }
    addSlot->setBounds (roundToInt (x), kSlotY + 30, kPlusW, 110);
    addSlot->setVisible (page == 0 && g.full);
}

void SmplLvlEditor::syncOrder()
{
    order = proc.getOrder();
    picker->hide();
    for (int id = 0; id < smpl::kNumModules; ++id) mods[(size_t) id].slot->setVisible (page == 0 && order.has (id));
    insBtn->setVisible (false);
    layoutSlots (true);
    refreshGrey();
    content.repaint();
}

void SmplLvlEditor::openPicker (Component& anchor, int pos)
{
    insertPos = pos;
    static const int bases[] = { smpl::kLowCut, smpl::kGate, smpl::kTune, smpl::kLevel, smpl::kShape, smpl::kDeEss, smpl::kComp, smpl::kEq, smpl::kSat };
    static const char* names[] = { "LOW CUT", "GATE", "TUNE", "LEVEL", "SHAPE", "DE-ESS", "COMP", "EQ", "SAT" };
    std::vector<ui::Picker::Item> items;
    const int h = halves (order);
    for (int i = 0; i < 9; ++i)
    {
        const int b = bases[i], second = smpl::secondOf (b);
        const int count = (order.has (b) ? 1 : 0) + (second >= 0 && order.has (second) ? 1 : 0), max = second >= 0 ? 2 : 1;
        if (count >= max || h + (isHalf (b) ? 1 : 2) > kMaxHalves) continue;
        items.push_back ({ b, names[i], max > 1 ? String (count) + "/2" : String() });
    }
    picker->onPick = [this] (int b) { proc.addModule (b, insertPos); syncOrder(); };
    picker->show (std::move (items), anchor.getBoundsInParent());
}

void SmplLvlEditor::dragSlot (int id, float x)
{
    // the dragged slot follows the pointer; the others slide to make room
    const auto g = geo();
    smpl::Order rest;
    for (int m : order) if (m != id) rest.push (m);
    float p = g.x0; int k = 0;
    for (; k < rest.size(); ++k) { const float ww = (isHalf (rest[(size_t) k]) ? 0.5f : 1.0f) * g.w; if (x < p + ww / 2) break; p += ww; }
    smpl::Order o;
    for (int j = 0; j <= rest.size(); ++j) { if (j == k) o.push (id); if (j < rest.size()) o.push (rest[(size_t) j]); }
    if (o != order) { order = o; proc.setOrder (order); layoutSlots (true); content.repaint(); }
    auto& sl = *mods[(size_t) id].slot;
    Desktop::getInstance().getAnimator().cancelAnimation (&sl, false);
    sl.setBounds (jlimit (kPad - 20, kPad + kRowW - sl.getWidth() + 20, roundToInt (x) - sl.getWidth() / 2), kSlotY, sl.getWidth(), kSlotH);
}

int SmplLvlEditor::focusModule() const
{
    if (dragId >= 0) return -1;
    for (int id : order)
        if (mods[(size_t) id].slot->isMouseOverOrDragging (true)) return id;
    return -1;
}

void SmplLvlEditor::refreshGrey()
{
    for (auto& m : mods)
        if (m.slot != nullptr && m.power != nullptr)
            m.slot->setState (! m.power->on, bypassed || matched);
    for (int k = 0; k < kNumFx; ++k) if (fxSlots[(size_t) k] != nullptr && fxPow[(size_t) k] != nullptr) fxSlots[(size_t) k]->setState (! fxPow[(size_t) k]->on, bypassed || matched);
    if (pageTabs != nullptr) pageTabs->repaint();
}

void SmplLvlEditor::setPage (int p)
{
    page = p;
    picker->hide();
    for (int id = 0; id < smpl::kNumModules; ++id) mods[(size_t) id].slot->setVisible (page == 0 && order.has (id));
    addSlot->setVisible (page == 0 && geo().full);
    insBtn->setVisible (false);
    for (auto& sl : fxSlots) sl->setVisible (page == 1);
    for (auto& s : fxSends) s->setVisible (page == 0);
    content.repaint();
}

void SmplLvlEditor::timerCallback()
{
    if (dragId < 0 && proc.getOrder() != order) syncOrder();   // host/state changes

    // hover: x on the module under the mouse; "+" on a divider near the bottom of the row
    for (int id : order) mods[(size_t) id].slot->setHoverX (page == 0 && dragId < 0 && mods[(size_t) id].slot->isMouseOver (true));
    {
        const auto mp = content.getMouseXYRelative();
        int best = -1, bx = 0;
        if (page == 0 && dragId < 0 && ! picker->isVisible() && geo().full && content.isMouseOver (true) && mp.y > kSlotY + 128 && mp.y < kSlotY + kSlotH)
            for (int k = 0; k < (int) sepX.size(); ++k) if (std::abs (mp.x - sepX[(size_t) k]) < 14) { best = k + 1; bx = sepX[(size_t) k]; }
        if (best > 0) { insertPos = best; insBtn->setBounds (bx - 12, kSlotY + 147, 24, 24); insBtn->setVisible (true); insBtn->toFront (false); }
        else if (insBtn->isVisible() && ! picker->isVisible()) insBtn->setVisible (false);
    }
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
        smpl::Biquad hp; if (lc > 0) hp.highPass (sr, lc, .707);
        std::array<smpl::Biquad, 8> bands; int nb = t.numBands.load();
        for (int b = 0; b < nb; ++b) bands[(size_t) b].peak (sr, t.bandHz[(size_t) b], t.shaperOn.load() ? t.band[(size_t) b].load() : 0.0, 1.0);
        const double de = (order.has (smpl::kDeEss) ? t.deessGr.load() : 0.0f) + (order.has (smpl::kDeEss2) ? t.deessGr2.load() : 0.0f);
        struct EqS { bool on; float el, em, eh, fl, fm, fh, ea; int es, am; smpl::Biquad cut; bool hasCut; };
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
        }
        const bool lcIn = order.has (smpl::kLowCut);
        spectrum->tonal = [=] (double f)
        {
            double db = 0;
            if (lc > 0 && lcIn) db += 2 * biquadMagDb (hp, f, sr);
            for (int b = 0; b < nb; ++b) db += biquadMagDb (bands[(size_t) b], f, sr);
            if (de > 0.01) db -= de * jlimit (0.0, 1.0, (f - 3500) / 1500) * (f > 15000 ? jmax (0.0, 1 - (f - 15000) / 5000) : 1.0);
            for (auto& e : eqs)
            {
                if (! e.on) continue;
                if (e.hasCut) db += biquadMagDb (e.cut, f, sr);
                if (std::abs (e.el) + std::abs (e.em) + std::abs (e.eh) > 0.05f || e.es == 2 || e.ea > 0) db += smpl::Eq3::responseDb (f, sr, e.el, e.em, e.eh, e.fl, e.fm, e.fh, e.es, e.ea, e.am);
            }
            return db;
        };
        spectrum->flatLine = bypassed;
    }
    spectrum->analyse();

    // ---- meters and readouts
    inMeter->levelDb = t.inDb; inMeter->targetDb = P (ids::target); inMeter->peakDb = t.inPk; if (t.inClip.exchange (false)) inMeter->clipNow = true;
    outMeter->levelDb = t.outDb; outMeter->targetDb = P (ids::target); outMeter->peakDb = t.outPk; if (t.outClip.exchange (false)) outMeter->clipNow = true;
    advanced->setHasSecond (order.has (smpl::kComp2) || order.has (smpl::kEq2) || order.has (smpl::kSat2));
    advanced->gainDb = t.gainDb; advanced->inputDb = t.detDb;
    inMeter->repaint(); outMeter->repaint();
    for (int id : order)
    {
        auto& m = mods[(size_t) id];
        const int b = smpl::baseModule (id); const bool two = smpl::instanceOf (id) == 1;
        if (m.meter != nullptr)
        {
            m.meter->value = b == smpl::kGate ? t.detDb.load() : b == smpl::kLevel ? t.gainDb.load()
                           : b == smpl::kDeEss ? (two ? t.deessGr2 : t.deessGr).load() : b == smpl::kComp ? (two ? t.compGr2 : t.compGr).load() : 0.0f;
            m.meter->highlight = b == smpl::kGate && t.gated.load();
            m.meter->repaint();
        }
        if (m.deAmt != nullptr)
        {
            const bool smartDe = s.getRawParameterValue (two ? String (ids::deessMode) + "2" : String (ids::deessMode))->load() < 1.5f;   // Smart / Smart 2: % knob, Manual: threshold
            if (m.deAmt->isVisible() != smartDe) { m.deAmt->setVisible (smartDe); m.deThr->setVisible (! smartDe); }
        }
        if (m.live != nullptr) m.live->repaint();
        if (b == smpl::kGate || b == smpl::kComp) m.slot->repaint();
        if (b == smpl::kTune) m.live->repaint();
    }
    if (advanced->isVisible()) advanced->repaint();
}

void SmplLvlEditor::openAddMenu() { openPicker (*addSlot, -1); }
