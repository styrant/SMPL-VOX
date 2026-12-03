#include <thread>
// SMPL Capture: GUI front end. Five steps: plug-in, capture type, controls, render settings, run.
// The command line still works for scripted runs:  smpl-capture --job job.json [out]   |   smpl-capture --list plugin.vst3

#include <juce_gui_extra/juce_gui_extra.h>
#include "CompareCore.h"

using namespace juce;

namespace capui
{
// ======================================================================= look
namespace col
{
    const Colour bg (0xff16171b), panel (0xff1d1f24), well (0xff121316), edge (0xff2b2d34), ink (0xffe8e8ec), dim (0xff8b8d96),
                 acc (0xffff4f6d), onAcc (0xff1b0a0f), warn (0xffffcf5a), ok (0xff6fd08c);
}

static Font font (float s, bool bold = false) { return Font (FontOptions (s, bold ? Font::bold : Font::plain)); }
static void centre (TextEditor& t) { t.setJustification (Justification::centredLeft); t.setIndents (8, 0); t.setFont (font (13.5f)); }

struct Look final : LookAndFeel_V4
{
    Look()
    {
        setColourScheme ({ col::bg, col::panel, col::panel, col::edge, col::ink, col::acc, Colours::white, col::acc, col::ink });
        setColour (TextEditor::backgroundColourId, col::well);
        setColour (TextEditor::outlineColourId, col::edge);
        setColour (TextEditor::focusedOutlineColourId, col::acc);
        setColour (ComboBox::backgroundColourId, col::well);
        setColour (ComboBox::outlineColourId, col::edge);
        setColour (ListBox::backgroundColourId, col::well);
        setColour (ListBox::outlineColourId, col::edge);
        setColour (TextButton::buttonColourId, col::panel.brighter (0.06f));
        setColour (TextButton::buttonOnColourId, col::acc);
        setColour (TextButton::textColourOnId, col::onAcc);
        setColour (ProgressBar::foregroundColourId, col::acc);
        setColour (ProgressBar::backgroundColourId, col::well);
        setColour (ToggleButton::tickColourId, col::acc);
        setColour (ScrollBar::thumbColourId, col::edge.brighter (0.2f));
    }
    Font getTextButtonFont (TextButton&, int h) override { return Font (FontOptions (jmin (14.0f, h * 0.5f), Font::bold)); }
    void drawButtonBackground (Graphics& g, Button& b, const Colour& c, bool over, bool down) override
    {
        auto r = b.getLocalBounds().toFloat().reduced (0.5f);
        auto fill = b.getToggleState() ? findColour (TextButton::buttonOnColourId) : c;
        if (! b.isEnabled()) fill = fill.withAlpha (0.4f);
        else if (down) fill = fill.brighter (0.15f); else if (over) fill = fill.brighter (0.08f);
        g.setColour (fill); g.fillRoundedRectangle (r, 6);
        g.setColour (b.getToggleState() ? fill : col::edge); g.drawRoundedRectangle (r, 6, 1);
    }
};


static void styleLabel (Label& l, float size, Colour c, bool bold = false)
{
    l.setFont (font (size, bold)); l.setColour (Label::textColourId, c); l.setJustificationType (Justification::centredLeft);
    l.setMinimumHorizontalScale (1.0f);   // wrap instead of squashing
}

// ======================================================================= the plug-in's own window
class PluginWindow final : public DocumentWindow
{
public:
    explicit PluginWindow (AudioProcessor& p) : DocumentWindow (p.getName() + "  (set your starting point, then close)", col::bg, DocumentWindow::closeButton)
    {
        setUsingNativeTitleBar (true);
        AudioProcessorEditor* ed = p.hasEditor() ? p.createEditorIfNeeded() : nullptr;
        if (ed == nullptr) ed = new GenericAudioProcessorEditor (p);
        setContentOwned (ed, true);
        setResizable (ed->isResizable(), false);
        centreWithSize (getWidth(), getHeight());
        setVisible (true);
        toFront (true);
    }
    std::function<void()> onClose;
    void closeButtonPressed() override { if (onClose) onClose(); }
};

// ======================================================================= shared state
struct State
{
    std::unique_ptr<PluginWindow> window;
    std::function<void()> windowClosed;
    void openWindow()
    {
        if (host.inst == nullptr) return;
        if (window != nullptr) { window->toFront (true); return; }
        window = std::make_unique<PluginWindow> (*host.inst);
        window->onClose = [this] { MessageManager::callAsync ([this] { closeWindow(); }); };
    }
    void closeWindow()
    {
        const bool was = window != nullptr;
        window.reset();
        if (was && windowClosed) windowClosed();
    }
    // the plug-in's full state: every take starts from it (covers settings that have no parameter)
    String stateBase64()
    {
        if (host.inst == nullptr) return {};
        MemoryBlock mb; host.inst->getStateInformation (mb);
        return mb.toBase64Encoding();
    }
    cap::Host host;               // the plug-in as loaded for the UI (parameter names, value text)
    String pluginPath, pluginName, pluginId;   // pluginName: the plug-in inside a shell file (Waves)
    // several plug-ins in one session: each keeps its own control mapping and starting state
    struct Entry
    {
        PluginDescription desc; String state; std::vector<std::pair<String, String>> rows; bool visited = false;
        bool mapped() const { return std::any_of (rows.begin(), rows.end(), [] (auto& r) { return r.first.isNotEmpty(); }); }
    };
    std::vector<Entry> chosen;
    int current = -1;
    std::function<void (int)> switchTo;   // set by the main window: save the current plug-in's setup, load another
    int type = 0;                 // 0 = not chosen yet
    std::function<void()> changed;
    bool loaded() const { return host.inst != nullptr; }
    const Array<AudioProcessorParameter*>* params() const { return loaded() ? &host.params() : nullptr; }
};

// ======================================================================= step 1: plug-in
class PluginPage final : public Component, private ListBoxModel, private Timer
{
public:
    explicit PluginPage (State& s) : st (s)
    {
        styleLabel (title, 20, col::ink, true); title.setText ("Choose a plug-in", dontSendNotification);
        styleLabel (sub, 13, col::dim);
        sub.setText ("Every scanned VST3 effect, Waves plug-ins included. The list is kept between launches; new or updated plug-ins are scanned automatically.", dontSendNotification);
        search.setTextToShowWhenEmpty ("Search by name or maker", col::dim); centre (search);
        search.onTextChange = [this] { refilter(); };
        list.setModel (this); list.setRowHeight (26);
        addFile.onClick = [this] { browseFor(); };
        rescan.onClick = [this] { startScan (true, {}); };
        styleLabel (info, 13, col::ink); info.setJustificationType (Justification::topLeft);
        styleLabel (scanText, 12, col::dim);
        styleLabel (failedText, 12, col::warn);
        styleLabel (chosenText, 12, col::ink);
        for (Component* c : std::initializer_list<Component*> { &title, &sub, &search, &list, &addFile, &rescan, &info, &scanText, &bar, &failedText, &chosenText }) addAndMakeVisible (c);
        addChildComponent (showUi);
        showUi.onClick = [this] { st.openWindow(); };
        cache.load();
        refilter();
        const bool first = ! cap::PluginCache::exists();
        startScan (first, {});   // first run: everything; later: only new or changed files
    }
    ~PluginPage() override { if (scanner) scanner->stopThread (15000); }

    void resized() override
    {
        auto r = getLocalBounds();
        title.setBounds (r.removeFromTop (30)); sub.setBounds (r.removeFromTop (36)); r.removeFromTop (6);
        auto top = r.removeFromTop (30);
        rescan.setBounds (top.removeFromRight (110)); top.removeFromRight (8);
        addFile.setBounds (top.removeFromRight (110)); top.removeFromRight (8); search.setBounds (top);
        r.removeFromTop (8);
        auto bottom = r.removeFromBottom (40);
        showUi.setBounds (bottom.removeFromRight (170).withSizeKeepingCentre (170, 30)); bottom.removeFromRight (8);
        info.setBounds (bottom);
        failedText.setBounds (r.removeFromBottom (20));
        chosenText.setBounds (r.removeFromBottom (20));
        auto sc = r.removeFromBottom (24);
        bar.setBounds (sc.removeFromRight (220).reduced (0, 4)); sc.removeFromRight (10); scanText.setBounds (sc);
        r.removeFromBottom (6);
        list.setBounds (r);
    }

    // load a plug-in by its scan identifier (used when loading a saved setup)
    bool selectById (const String& id)
    {
        if (auto d = cache.list.getTypeForIdentifierString (id)) { st.chosen.clear(); st.current = -1; st.chosen.push_back ({ *d }); if (st.switchTo) st.switchTo (0); return true; }
        return false;
    }
    void loadFile (const String& path, const String& name)   // setups saved before the scan existed
    {
        for (auto& d : all) if ((d.fileOrIdentifier == path && (name.isEmpty() || d.name.equalsIgnoreCase (name))) || (name.isNotEmpty() && d.name.equalsIgnoreCase (name)))
        { st.chosen.clear(); st.current = -1; st.chosen.push_back ({ d }); if (st.switchTo) st.switchTo (0); return; }
        status ("That plug-in isn't in the scanned list yet. Rescan, or use Add file.", col::warn);
    }

private:
    int getNumRows() override { return shown.size(); }
    void paintListBoxItem (int row, Graphics& g, int w, int h, bool sel) override
    {
        if (row >= shown.size()) return;
        const auto& d = shown.getReference (row);
        const int ci = chosenIndex (d);
        if (ci >= 0 && ci == st.current) { g.setColour (col::acc.withAlpha (0.18f)); g.fillRect (0, 0, w, h); }
        ignoreUnused (sel);
        auto box = Rectangle<float> (10, (float) h / 2 - 7, 14, 14);
        g.setColour (ci >= 0 ? col::acc : col::edge.brighter (0.3f));
        if (ci >= 0) g.fillRoundedRectangle (box, 3); else g.drawRoundedRectangle (box, 3, 1.2f);
        if (ci >= 0) { g.setColour (col::onAcc); g.setFont (font (11, true)); g.drawText (String (ci + 1), box, Justification::centred); }
        g.setColour (col::ink); g.setFont (font (13.5f));
        g.drawText (d.name, 34, 0, w / 2 - 24, h, Justification::centredLeft);
        g.setColour (col::dim); g.setFont (font (12));
        g.drawText (d.manufacturerName, w / 2, 0, w / 4, h, Justification::centredLeft);
        g.setFont (font (11));
        g.drawText (File (d.fileOrIdentifier).getFileNameWithoutExtension(), w * 3 / 4, 0, w / 4 - 10, h, Justification::centredRight);
    }
    // click: tick (and open) a plug-in, click again: untick. Ticked plug-ins are captured together.
    void listBoxItemClicked (int row, const MouseEvent&) override
    {
        if (row < 0 || row >= shown.size()) return;
        const auto d = shown[row];
        const int ci = chosenIndex (d);
        if (ci < 0) { st.chosen.push_back ({ d }); if (st.switchTo) st.switchTo ((int) st.chosen.size() - 1); }
        else
        {
            const bool wasCurrent = ci == st.current;
            st.chosen.erase (st.chosen.begin() + ci);
            if (st.current > ci) --st.current;
            if (wasCurrent) { st.current = -1; if (! st.chosen.empty() && st.switchTo) st.switchTo (0); }
        }
        list.repaint(); showChosen();
    }
    int chosenIndex (const PluginDescription& d) const
    {
        for (size_t i = 0; i < st.chosen.size(); ++i) if (st.chosen[i].desc.createIdentifierString() == d.createIdentifierString()) return (int) i;
        return -1;
    }

    void refilter()
    {
        all = cache.effects();
        const auto q = search.getText();
        shown.clear();
        for (auto& d : all) if (q.isEmpty() || d.name.containsIgnoreCase (q) || d.manufacturerName.containsIgnoreCase (q)) shown.add (d);
        list.deselectAllRows(); list.updateContent(); list.repaint();
        int nf = 0; String names;
        { ScopedLock sl (cache.lock); nf = (int) cache.failed.size(); for (auto& [p, v] : cache.failed) names << File (p).getFileName() << ": " << v.second << "\n"; }
        failedText.setText (nf > 0 ? String (nf) + " file(s) couldn't be scanned (hover for details). Rescan retries them." : String(), dontSendNotification);
        failedText.setTooltip (names.trim());
        if (! scanning && all.isEmpty()) status ("No VST3 effects found. Use Add file to scan one from anywhere.", col::dim);
        else if (info.getText().startsWith ("No VST3")) status ({}, col::dim);
    }
    void startScan (bool full, StringArray only)
    {
        if (scanning) return;
        scanning = true; progress = 0;
        rescan.setEnabled (false); addFile.setEnabled (false);
        scanText.setText (full && only.isEmpty() ? (cap::PluginCache::exists() ? "Rescanning all plug-ins..." : "First run: scanning your plug-ins. Waves shells can take a few minutes.")
                                                 : "Checking for new plug-ins...", dontSendNotification);
        scanner = std::make_unique<cap::Scanner> (cache, only, full);
        SafePointer<PluginPage> self (this);
        scanner->onProgress = [self] (int done, int total, const String& cur)
        {
            MessageManager::callAsync ([self, done, total, cur]
            {
                if (self == nullptr) return;
                self->progress = total > 0 ? (double) done / total : 1.0;
                if (cur.isNotEmpty()) self->scanText.setText ("Scanning " + String (done + 1) + " of " + String (total) + ":  " + cur, dontSendNotification);
                self->refilter();
            });
        };
        scanner->onFinished = [self] { MessageManager::callAsync ([self] { if (self != nullptr) self->scanDone(); }); };
        scanner->startThread();
        bar.setVisible (true);
    }
    void scanDone()
    {
        scanning = false;
        const int n = scanner ? scanner->scannedCount : 0, nf = scanner ? scanner->failedCount : 0;
        scanner.reset();
        cache.load();
        rescan.setEnabled (true); addFile.setEnabled (true); bar.setVisible (false);
        scanText.setText (String (cache.effects().size()) + " effects" + (n + nf > 0 ? "  (scanned " + String (n) + " file(s) just now" + (nf > 0 ? ", " + String (nf) + " failed" : String()) + ")" : String()), dontSendNotification);
        refilter();
    }
    void browseFor()
    {
        chooser = std::make_unique<FileChooser> ("Add a VST3 plug-in", File(), "*.vst3");
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::canSelectDirectories,
                              [this] (const FileChooser& fc) { if (fc.getResult() != File()) { search.setText (fc.getResult().getFileNameWithoutExtension()); startScan (false, { fc.getResult().getFullPathName() }); } });
    }
    void status (const String& t, Colour c) { info.setColour (Label::textColourId, c); info.setText (t, dontSendNotification); }
public:
    void showChosen()
    {
        StringArray n; for (auto& e : st.chosen) n.add (e.desc.name);
        chosenText.setText (st.chosen.size() > 1 ? String ((int) st.chosen.size()) + " plug-ins selected (captured together, in this order): " + n.joinIntoString (",  ")
                                                 : String ("Tick one plug-in, or several to capture them together with one setup."), dontSendNotification);
        list.repaint();
    }
    void showLoaded (const PluginDescription& d, bool ok, const String& err)
    {
        showUi.setVisible (ok);
        if (ok) status (d.name + " " + d.version + " by " + d.manufacturerName + "\n" + String (st.host.params().size()) + " parameters, " + String (st.host.numIn) + " in / "
                        + String (st.host.numOut) + " out, latency " + String (st.host.inst->getLatencySamples()) + " samples", col::ink);
        else status ("Couldn't load " + d.name + ": " + err + (d.manufacturerName.containsIgnoreCase ("waves") ? "  (check it's activated in Waves Central)" : ""), col::warn);
        showChosen();
    }
private:
    void timerCallback() override {}

    void load (const PluginDescription& d)
    {
        status ("Loading " + d.name + " ...", col::dim);
        MessageManager::callAsync ([this, d]   // let the label paint first
        {
            st.closeWindow();
            st.host.release();
            String err;
            if (st.host.loadDesc (d, 48000, 512, false, err))
            {
                st.pluginPath = d.fileOrIdentifier; st.pluginName = d.name; st.pluginId = d.createIdentifierString();
                showUi.setVisible (true);
                status (d.name + " " + d.version + " by " + d.manufacturerName + "\n"
                        + String (st.host.params().size()) + " parameters, " + String (st.host.numIn) + " in / " + String (st.host.numOut)
                        + " out, latency " + String (st.host.inst->getLatencySamples()) + " samples", col::ink);
            }
            else
            {
                st.pluginPath = {}; st.pluginName = {}; st.pluginId = {};
                showUi.setVisible (false);
                status ("Couldn't load it: " + err + (d.manufacturerName.containsIgnoreCase ("waves") ? "  (check it's activated in Waves Central)" : ""), col::warn);
            }
            if (st.changed) st.changed();
        });
    }

    State& st;
    cap::PluginCache cache;
    std::unique_ptr<cap::Scanner> scanner;
    bool scanning = false;
    double progress = 0;
    Label title, sub, info, scanText, failedText, chosenText;
    TextEditor search;
    ListBox list;
    ProgressBar bar { progress };
    TextButton addFile { "Add file..." }, rescan { "Rescan all" }, showUi { "Open plug-in window" };
    Array<PluginDescription> all, shown;
    std::unique_ptr<FileChooser> chooser;
    TooltipWindow tips { this };
};

// ======================================================================= step 2: type
class TypeCard final : public Component
{
public:
    TypeCard (String t, String d) : title (std::move (t)), desc (std::move (d)) { setMouseCursor (MouseCursor::PointingHandCursor); }
    bool selected = false;
    std::function<void()> onClick;
    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (1);
        g.setColour (selected ? col::acc.withAlpha (0.12f) : (hover ? col::panel.brighter (0.05f) : col::panel));
        g.fillRoundedRectangle (r, 10);
        g.setColour (selected ? col::acc : col::edge); g.drawRoundedRectangle (r, 10, selected ? 2.0f : 1.0f);
        g.setColour (col::ink); g.setFont (font (17, true));
        g.drawText (title, r.reduced (18, 0).withHeight (30).withY (r.getY() + 8), Justification::centredLeft);
        g.setColour (col::dim); g.setFont (font (12.5f));
        g.drawFittedText (desc, r.reduced (18, 0).withTrimmedTop (38).withTrimmedBottom (6).toNearestInt(), Justification::topLeft, 3, 1.0f);
    }
    void mouseEnter (const MouseEvent&) override { hover = true; repaint(); }
    void mouseExit (const MouseEvent&) override { hover = false; repaint(); }
    void mouseUp (const MouseEvent&) override { if (onClick) onClick(); }
private:
    String title, desc;
    bool hover = false;
};

class TypePage final : public Component
{
public:
    explicit TypePage (State& s) : st (s)
    {
        styleLabel (title, 20, col::ink, true); title.setText ("What are you capturing?", dontSendNotification);
        styleLabel (sub, 13, col::dim); sub.setText ("This picks the test signals and which controls you'll be asked about.", dontSendNotification);
        addAndMakeVisible (title); addAndMakeVisible (sub);
        for (int i = 0; i < 6; ++i)
        {
            addAndMakeVisible (cards[i]);
            cards[i].onClick = [this, i] { st.type = i + 1; for (int k = 0; k < 6; ++k) { cards[k].selected = k == i; cards[k].repaint(); } if (st.changed) st.changed(); };
        }
    }
    void select (int type) { for (int k = 0; k < 6; ++k) { cards[k].selected = k == type - 1; cards[k].repaint(); } }
    void resized() override
    {
        auto r = getLocalBounds();
        title.setBounds (r.removeFromTop (30)); sub.setBounds (r.removeFromTop (24)); r.removeFromTop (16);
        const int ch = jmin (110, (r.getHeight() - 5 * 10) / 6);
        for (auto& c : cards) { c.setBounds (r.removeFromTop (ch)); r.removeFromTop (10); }
    }
private:
    State& st;
    Label title, sub;
    TypeCard cards[6] {
        { "1   Compression / dynamics", "Static curve (output against input level), attack and release from level steps, the detector at 100 Hz and 5 kHz, program-dependent release from noise bursts, transients." },
        { "2   Saturation / tone", "Harmonics 2-10, THD and even/odd balance at four frequencies and seven levels, aliasing from high tones, frequency response by level, two-tone intermodulation, tone shift on noise." },
        { "3   Other", "EQ, filters or anything else: level staircase, tones, sweeps at two levels, pink noise, a level step, a two-tone test and transients." },
        { "4   Target (smart / matching EQ)", "Long brown, pink and white noise (16 s each) plus your vocals: where the plug-in steers each one after it settles is its tonal target. Use several plug-ins and the Consensus step." },
        { "5   De-esser", "Sibilance-like noise at 3, 4.5, 6, 8 and 10 kHz (steady and bursts, three levels), tones and a sweep it should leave alone, cut measured per band. Add vocals with real 's' sounds." },
        { "6   Stereo / modulation / space", "Width, chorus, flanger, delay, reverb. Mono in, stereo out, full audio kept: mid/side levels, L-R correlation, side delay, impulse responses per channel (echo times, decay), delay modulation depth and rate from long tones." } };
};

// ======================================================================= step 3: controls
class RoleRow final : public Component
{
public:
    RoleRow (State& s, cap::RoleDef d, bool hold) : st (s), def (std::move (d)), isHold (hold)
    {
        styleLabel (name, 13.5f, col::ink, true); name.setText (isHold ? "HOLD" : def.label, dontSendNotification);
        styleLabel (hint, 11.5f, col::dim); hint.setText (isHold ? "set another control and keep it there" : def.hint, dontSendNotification);
        styleLabel (preview, 11.5f, col::dim);
        values.setTextToShowWhenEmpty (isHold ? "value, e.g. 0 or OFF" : "values", col::dim);
        values.onTextChange = [this] { update(); };
        centre (values);
        param.onChange = [this] { suggest(); update(); };
        for (Component* c : { (Component*) &name, (Component*) &hint, (Component*) &param, (Component*) &values, (Component*) &preview }) addAndMakeVisible (c);
        refill();
    }
    void refill()
    {
        param.clear (dontSendNotification);
        param.addItem (isHold ? "-" : "skip", 1);
        if (auto* ps = st.params())
            for (int i = 0; i < ps->size(); ++i)
                param.addItem (String (i) + "   " + (*ps)[i]->getName (60) + "   (" + ((*ps)[i]->getCurrentValueAsText() + " " + (*ps)[i]->getLabel()).trim() + ")", i + 2);
        param.setSelectedId (1, dontSendNotification);
        values.clear(); update();
    }
    int paramIndex() const { return param.getSelectedId() - 2; }
    void refreshKeepingChoice() { const int id = param.getSelectedId(); const auto v = values.getText(); refill(); param.setSelectedId (id, dontSendNotification); values.setText (v, false); update(); }
    void setParam (int idx, const String& vals) { param.setSelectedId (idx + 2, dontSendNotification); values.setText (vals, false); update(); }
    String valuesText() const { return values.getText(); }
    bool resolve (std::vector<float>& out) const
    {
        auto* ps = st.params();
        const int i = paramIndex();
        if (ps == nullptr || i < 0 || i >= ps->size()) return false;
        auto* p = (*ps)[i];
        if (isHold) return cap::parseValues ("fixed " + values.getText(), p, out) || cap::parseValues (values.getText(), p, out);
        out = cap::defaultValues (def, p);
        return cap::parseValues (values.getText(), p, out);
    }
    const cap::RoleDef def;
    const bool isHold;

    void resized() override
    {
        auto r = getLocalBounds().reduced (0, 4);
        auto left = r.removeFromLeft (250);
        name.setBounds (left.removeFromTop (20)); hint.setBounds (left.withTrimmedRight (10));
        r.removeFromLeft (8);
        auto top = r.removeFromTop (26);
        param.setBounds (top.removeFromLeft (top.getWidth() * 11 / 20)); top.removeFromLeft (8); values.setBounds (top);
        preview.setBounds (r.withTrimmedLeft (2));
    }
    void paint (Graphics& g) override { g.setColour (col::edge); g.fillRect (0, getHeight() - 1, getWidth(), 1); }

private:
    void suggest()
    {
        auto* ps = st.params();
        const int i = paramIndex();
        if (ps == nullptr || i < 0) { values.clear(); return; }
        auto* p = (*ps)[i];
        if (isHold) { values.setText (p->getCurrentValueAsText(), false); return; }
        const bool choices = cap::choiceCount (p) > 0;
        values.setText (def.policy == cap::Policy::fixed ? (def.key == "quality" ? "norm: 1" : "fixed")
                        : choices ? "all" : "n=" + String (def.policy == cap::Policy::grid ? def.n : 3), false);
    }
    void update()
    {
        std::vector<float> v;
        if (paramIndex() < 0) { preview.setText ({}, dontSendNotification); return; }
        if (! resolve (v)) { preview.setColour (Label::textColourId, col::warn); preview.setText ("Couldn't read that. Try n=5, -30 dB, -20, fixed -6, norm: 0, .5, 1, all", dontSendNotification); return; }
        auto* p = (*st.params())[paramIndex()];
        StringArray t; for (auto x : v) t.add (cap::valueText (p, x));
        preview.setColour (Label::textColourId, col::dim);
        preview.setText ((v.size() == 1 ? "held at " : String ((int) v.size()) + " values: ") + t.joinIntoString (",  "), dontSendNotification);
        if (onChange) onChange();
    }
    State& st;
    Label name, hint, preview;
    ComboBox param;
    TextEditor values;
public:
    std::function<void()> onChange;
};

class ControlsPage final : public Component
{
public:
    explicit ControlsPage (State& s) : st (s)
    {
        styleLabel (title, 20, col::ink, true); title.setText ("Point to the controls", dontSendNotification);
        styleLabel (sub, 13, col::dim);
        sub.setText ("Set your starting point in the plug-in window first (presets, any setting): every take starts from it. Then pick the parameter for each role. Values: n=5, -30 dB, -20, -10, fixed -6, norm: 0, .5, 1, or all / choice names.", dontSendNotification);
        sub.setJustificationType (Justification::topLeft);
        addAndMakeVisible (title); addAndMakeVisible (sub); addAndMakeVisible (view); addAndMakeVisible (showUi);
        addChildComponent (pluginSel); addChildComponent (prevBtn); addChildComponent (nextBtn);
        showUi.onClick = [this] { st.openWindow(); };
        pluginSel.onChange = [this] { const int i = pluginSel.getSelectedId() - 1; if (i >= 0 && i != st.current && st.switchTo) st.switchTo (i); };
        prevBtn.onClick = [this] { if (st.current > 0 && st.switchTo) st.switchTo (st.current - 1); };
        nextBtn.onClick = [this] { if (st.current + 1 < (int) st.chosen.size() && st.switchTo) st.switchTo (st.current + 1); };
        view.setViewedComponent (&inner, false); view.setScrollBarsShown (true, false);
    }
    // after the plug-in window closes: show the new current values, keep the choices
    void refreshLabels() { for (auto& r : rows) r->refreshKeepingChoice(); }
    void showPlugins()
    {
        const bool many = st.chosen.size() > 1;
        pluginSel.setVisible (many); prevBtn.setVisible (many); nextBtn.setVisible (many);
        pluginSel.clear (dontSendNotification);
        for (size_t i = 0; i < st.chosen.size(); ++i)
            pluginSel.addItem (String ((int) i + 1) + ". " + st.chosen[i].desc.name + (st.chosen[i].mapped() || (int) i == st.current ? String() : String ("   (will be auto-matched)")), (int) i + 1);
        pluginSel.setSelectedId (st.current + 1, dontSendNotification);
        prevBtn.setEnabled (st.current > 0); nextBtn.setEnabled (st.current + 1 < (int) st.chosen.size());
        resized();
    }
    // what each row points at, by parameter name (so it can be carried to another plug-in)
    std::vector<std::pair<String, String>> snapshot() const
    {
        std::vector<std::pair<String, String>> v;
        auto* ps = st.params();
        for (auto& r : rows)
        {
            const int i = r->paramIndex();
            v.push_back ({ ps != nullptr && i >= 0 && i < ps->size() ? (*ps)[i]->getName (100) : String(), r->valuesText() });
        }
        return v;
    }
    // apply a mapping; fuzzy = it came from another plug-in, so match names loosely
    void applyMapping (const std::vector<std::pair<String, String>>& m, bool fuzzy)
    {
        auto* ps = st.params();
        if (ps == nullptr) return;
        auto find = [&] (const String& want) -> int
        {
            if (want.isEmpty()) return -1;
            for (int i = 0; i < ps->size(); ++i) if ((*ps)[i]->getName (100).equalsIgnoreCase (want)) return i;
            if (! fuzzy) return -1;
            const auto key = want.upToFirstOccurrenceOf (" ", false, false).upToFirstOccurrenceOf ("(", false, false).trim();
            for (int i = 0; i < ps->size(); ++i) if ((*ps)[i]->getName (100).containsIgnoreCase (want) || want.containsIgnoreCase ((*ps)[i]->getName (100))) return i;
            if (key.length() >= 3) for (int i = 0; i < ps->size(); ++i) if ((*ps)[i]->getName (100).containsIgnoreCase (key)) return i;
            return -1;
        };
        for (size_t k = 0; k < rows.size() && k < m.size(); ++k)
        {
            const int i = find (m[k].first);
            if (i >= 0) rows[k]->setParam (i, m[k].second);
        }
    }
    void rebuild()
    {
        rows.clear();
        if (st.type > 0)
        {
            for (auto& d : cap::rolesFor (st.type)) rows.push_back (std::make_unique<RoleRow> (st, d, false));
            for (int i = 0; i < 6; ++i) rows.push_back (std::make_unique<RoleRow> (st, cap::RoleDef { "hold", "HOLD", "", cap::Policy::fixed, 0, false }, true));
        }
        for (auto& r : rows) { inner.addAndMakeVisible (*r); r->onChange = [this] { if (onChange) onChange(); }; }
        resized();
    }
    void resized() override
    {
        auto r = getLocalBounds();
        { auto t = r.removeFromTop (30); showUi.setBounds (t.removeFromRight (170)); title.setBounds (t); }
        if (pluginSel.isVisible())
        { r.removeFromTop (6); auto t = r.removeFromTop (28); prevBtn.setBounds (t.removeFromLeft (36)); t.removeFromLeft (6); nextBtn.setBounds (t.removeFromRight (36)); t.removeFromRight (6); pluginSel.setBounds (t); r.removeFromTop (4); }
        sub.setBounds (r.removeFromTop (38)); r.removeFromTop (6);
        view.setBounds (r);
        const int w = r.getWidth() - 12;
        int y = 0;
        for (auto& row : rows)
        {
            if (row->isHold && (row == rows.front() || ! rows[(size_t) (&row - &rows[0]) - 1]->isHold)) y += 24;   // gap before the hold section
            row->setBounds (0, y, w, 62); y += 62;
        }
        inner.setSize (w, y + 8);
    }
    std::vector<std::unique_ptr<RoleRow>> rows;
    std::function<void()> onChange;
    TextButton showUi { "Open plug-in window" }, prevBtn { "<" }, nextBtn { ">" };
    ComboBox pluginSel;
private:
    struct Inner final : Component
    {
        void paint (Graphics& g) override
        {
            g.setColour (col::dim); g.setFont (font (12, true));
            if (auto* p = findHold()) g.drawText ("ANYTHING ELSE TO HOLD (e.g. switch off sections you aren't capturing)", 0, p->getY() - 22, getWidth(), 18, Justification::centredLeft);
        }
        Component* findHold() const { for (auto* c : getChildren()) if (auto* r = dynamic_cast<RoleRow*> (c); r != nullptr && r->isHold) return c; return nullptr; }
    };
    State& st;
    Label title, sub;
    Viewport view;
    Inner inner;
};

// ======================================================================= step 4: render settings
class RenderPage final : public Component
{
public:
    explicit RenderPage (State& s) : st (s)
    {
        styleLabel (title, 20, col::ink, true); title.setText ("Render settings", dontSendNotification);
        for (auto* l : { &lStrategy, &lRandom, &lStems, &lRates, &lOut }) styleLabel (*l, 13, col::dim);
        lStrategy.setText ("Step through", dontSendNotification); lRandom.setText ("Takes", dontSendNotification);
        lStems.setText ("Vocal stems", dontSendNotification); lRates.setText ("Sample rates", dontSendNotification); lOut.setText ("Output folder", dontSendNotification);
        styleLabel (estimate, 13, col::ink); estimate.setJustificationType (Justification::topLeft);
        strategy.addItemList ({ "Every combination", "A random selection", "One control at a time (others held in the middle)" }, 1);
        strategy.setSelectedId (1, dontSendNotification);
        strategy.onChange = [this] { randomN.setEnabled (strategy.getSelectedId() == 2); if (onChange) onChange(); };
        randomN.setText ("100"); randomN.setInputRestrictions (6, "0123456789"); randomN.setEnabled (false);
        randomN.onTextChange = [this] { if (onChange) onChange(); };
        rates.setText ("48000");
        for (auto* t : { &randomN, &stems, &rates, &out }) centre (*t);
        stems.setTextToShowWhenEmpty ("none: synthetic test signals only", col::dim);
        out.onTextChange = [this] { outEdited = true; };
        sweeps.setButtonText ("Slow sweeps of the main controls over program material (value per sample, for training)");
        sweeps.setToggleState (true, dontSendNotification);
        npy.setButtonText ("Also write float32 .npy audio");
        realtime.setButtonText ("Render in real-time mode (for plug-ins that behave differently offline)");
        adaptive.setButtonText ("Adaptive: probe for thresholds first and add fine steps around them (gates, knees)");
        longTails.setButtonText ("Long release tests, 12 s (opto compressors, slow levellers)");
        withSat.setButtonText ("Compression: include saturation / tone tests (one run for dynamics and colour)");
        styleLabel (lAudio, 13, col::dim); lAudio.setText ("Audio storage", dontSendNotification);
        audioMode.addItemList ({ "Compact (recommended): all vocals + audio around every change, rest as measurements and waveshape snapshots",
                                 "Full lossless audio of every take (largest; for training on audio)",
                                 "None: measurements only (smallest)" }, 1);
        audioMode.setSelectedId (1, dontSendNotification);
        audioMode.onChange = [this] { if (onChange) onChange(); };
        withSat.setToggleState (true, dontSendNotification);
        withSat.onClick = [this] { if (onChange) onChange(); };
        longTails.onClick = [this] { if (onChange) onChange(); };
        styleLabel (lContext, 13, col::dim); lContext.setText ("Context", dontSendNotification);
        context.setMultiLine (true, true); context.setReturnKeyStartsNewLine (true); context.setFont (font (13.5f));
        context.setTextToShowWhenEmpty ("Optional: anything useful about this plug-in or capture. What it does, how its controls behave, "
                                        "what you set in its window, what you're trying to match or listen for.", col::dim);
        browseStems.onClick = [this] { pickFolder (stems); };
        browseOut.onClick = [this] { pickFolder (out); outEdited = true; };
        for (Component* c : std::initializer_list<Component*> { &title, &lStrategy, &strategy, &lRandom, &randomN, &estimate, &sweeps, &lStems, &stems, &browseStems,
                                                                &lRates, &rates, &lOut, &out, &browseOut, &npy, &realtime, &adaptive, &longTails, &withSat, &lAudio, &audioMode, &saveJob, &loadJob, &lContext, &context })
            addAndMakeVisible (c);
    }
    void resized() override
    {
        auto r = getLocalBounds();
        title.setBounds (r.removeFromTop (30)); r.removeFromTop (14);
        auto row = [&] (Label& l, int h = 30) { auto x = r.removeFromTop (h); l.setBounds (x.removeFromLeft (120)); r.removeFromTop (10); return x; };
        { auto x = row (lStrategy); strategy.setBounds (x.removeFromLeft (380)); x.removeFromLeft (16); lRandom.setBounds (x.removeFromLeft (50)); randomN.setBounds (x.removeFromLeft (80)); }
        estimate.setBounds (r.removeFromTop (44).withTrimmedLeft (120)); r.removeFromTop (6);
        sweeps.setBounds (r.removeFromTop (26).withTrimmedLeft (116)); r.removeFromTop (14);
        { auto x = row (lStems); browseStems.setBounds (x.removeFromRight (100)); x.removeFromRight (8); stems.setBounds (x); }
        { auto x = row (lRates); rates.setBounds (x.removeFromLeft (260)); }
        { auto x = row (lOut); browseOut.setBounds (x.removeFromRight (100)); x.removeFromRight (8); out.setBounds (x); }
        npy.setBounds (r.removeFromTop (26).withTrimmedLeft (116));
        realtime.setBounds (r.removeFromTop (26).withTrimmedLeft (116));
        adaptive.setBounds (r.removeFromTop (26).withTrimmedLeft (116));
        longTails.setBounds (r.removeFromTop (26).withTrimmedLeft (116));
        withSat.setBounds (r.removeFromTop (26).withTrimmedLeft (116));
        { r.removeFromTop (4); auto x = r.removeFromTop (28); lAudio.setBounds (x.removeFromLeft (120)); audioMode.setBounds (x); }
        r.removeFromTop (8);
        { auto x = r.removeFromTop (jmax (60, r.getHeight() - 52)); lContext.setBounds (x.removeFromLeft (120).withHeight (30)); context.setBounds (x); }
        auto b = r.removeFromBottom (32);
        loadJob.setBounds (b.removeFromRight (150)); b.removeFromRight (8); saveJob.setBounds (b.removeFromRight (150));
    }
    void setDefaultOut (const String& name, int type)
    {
        if (outEdited && out.getText().isNotEmpty()) return;
        out.setText (File::getSpecialLocation (File::userDocumentsDirectory).getChildFile ("SMPL Captures")
                         .getChildFile (File::createLegalFileName (name + "_" + cap::typeName (type) + "_" + Time::getCurrentTime().formatted ("%Y%m%d_%H%M")))
                         .getFullPathName(), dontSendNotification);
        outEdited = false;
    }

    Label title, lStrategy, lRandom, lStems, lRates, lOut, estimate;
    ComboBox strategy;
    TextEditor randomN, stems, rates, out;
    TextButton browseStems { "Browse..." }, browseOut { "Browse..." }, saveJob { "Save setup..." }, loadJob { "Load setup..." };
    Label lContext;
    TextEditor context;
    ToggleButton adaptive, longTails, withSat;
    Label lAudio;
    ComboBox audioMode;
    ToggleButton sweeps, npy, realtime;
    bool outEdited = false;
    std::function<void()> onChange;
private:
    void pickFolder (TextEditor& t)
    {
        chooser = std::make_unique<FileChooser> ("Choose a folder", File (t.getText()));
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories,
                              [&t] (const FileChooser& fc) { if (fc.getResult() != File()) t.setText (fc.getResult().getFullPathName()); });
    }
    State& st;
    std::unique_ptr<FileChooser> chooser;
};

// ======================================================================= step 5: run
class RenderThread final : public Thread
{
public:
    RenderThread (std::vector<cap::Job> j) : Thread ("smpl-capture render"), jobs (std::move (j)) {}
    void run() override
    {
        int failed = 0;
        for (size_t i = 0; i < jobs.size(); ++i)
        {
            if (cap::gCancel.load()) { result = 2; return; }
            if (jobs.size() > 1) cap::say ("\n=== Capture " + String ((int) i + 1) + " of " + String ((int) jobs.size()) + ": " + File (jobs[i].out).getFileName() + " ===");
            File (jobs[i].out).createDirectory();
            File (jobs[i].out).getChildFile ("job.json").replaceWithText (JSON::toString (jobs[i].toVar()));
            const int r = cap::runJob (jobs[i]);
            if (r == 2) { result = 2; return; }
            if (r != 0) ++failed;
            done = (int) i + 1;
        }
        result = failed == 0 ? 0 : 1;
    }
    std::vector<cap::Job> jobs;
    std::atomic<int> result { -1 }, done { 0 };
};

class RunPage final : public Component, private Timer
{
public:
    explicit RunPage (State& s) : st (s)
    {
        styleLabel (title, 20, col::ink, true); title.setText ("Run", dontSendNotification);
        styleLabel (summary, 13, col::ink); summary.setJustificationType (Justification::topLeft);
        log.setMultiLine (true); log.setReadOnly (true); log.setScrollbarsShown (true);
        log.setFont (Font (FontOptions (Font::getDefaultMonospacedFontName(), 12.5f, Font::plain)));
        start.setColour (TextButton::buttonColourId, col::acc); start.setColour (TextButton::textColourOffId, col::onAcc);
        cancel.setEnabled (false); openReport.setEnabled (false); openFolder.setEnabled (false);
        cancel.onClick = [] { cap::gCancel = true; };
        openReport.onClick = [this] { reportFile().startAsProcess(); };
        openFolder.onClick = [this] { File (lastOut).startAsProcess(); };
        pack.setEnabled (false);
        pack.setTooltip ("A small zip to send for analysis: settings, measurements, 1 ms gain envelopes and the test signal");
        pack.onClick = [this]
        {
            String err;
            const auto z = cap::writeAnalysisPack (File (lastOut), packAudio.getToggleState(), err);
            if (z == File()) append ("Couldn't make the pack: " + err);
            else { append ("Analysis pack: " + z.getFullPathName() + "  (" + File::descriptionOfSizeInBytes (z.getSize()) + ")"); z.revealToUser(); }
        };
        packAny.setTooltip ("Make analysis packs for captures you already have: pick one capture folder, or a folder of captures (e.g. SMPL Captures) to pack them all");
        packAny.onClick = [this]
        {
            chooser = std::make_unique<FileChooser> ("Capture folder, or a folder of captures", File::getSpecialLocation (File::userDocumentsDirectory).getChildFile ("SMPL Captures"));
            chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories,
                                  [this] (const FileChooser& fc) { if (fc.getResult().isDirectory()) packFolders (fc.getResult()); });
        };
        for (Component* c : std::initializer_list<Component*> { &packAny, &title, &summary, &start, &cancel, &bar, &log, &openReport, &openFolder, &pack, &packAudio,
                                                                &addQueue, &runQueue, &clearQueue, &queueInfo }) addAndMakeVisible (c);
        styleLabel (queueInfo, 12, col::dim);
        addQueue.setTooltip ("Save this setup to the batch queue instead of running it now (set up the next plug-in, add it, and so on)");
        runQueue.onClick = [this] { if (! queue.empty()) { auto q = queue; queue.clear(); saveQueue(); showQueue(); begin (q); } };
        clearQueue.onClick = [this] { queue.clear(); saveQueue(); showQueue(); };
        loadQueue(); showQueue();
    }
    ~RunPage() override { stopRender(); if (packThread.joinable()) packThread.join(); }

    void resized() override
    {
        auto r = getLocalBounds();
        title.setBounds (r.removeFromTop (30)); r.removeFromTop (8);
        summary.setBounds (r.removeFromTop (140)); r.removeFromTop (8);
        auto b = r.removeFromTop (36);
        start.setBounds (b.removeFromLeft (160)); b.removeFromLeft (8); cancel.setBounds (b.removeFromLeft (100)); b.removeFromLeft (16);
        openFolder.setBounds (b.removeFromRight (120)); b.removeFromRight (8); openReport.setBounds (b.removeFromRight (130));
        r.removeFromTop (10);
        bar.setBounds (r.removeFromTop (20)); r.removeFromTop (10);
        { auto p = r.removeFromBottom (32); pack.setBounds (p.removeFromLeft (190)); p.removeFromLeft (10); packAudio.setBounds (p.removeFromLeft (200)); p.removeFromLeft (10); packAny.setBounds (p.removeFromLeft (220)); r.removeFromBottom (8); }
        { auto q = r.removeFromBottom (30); addQueue.setBounds (q.removeFromLeft (150)); q.removeFromLeft (8); runQueue.setBounds (q.removeFromLeft (130)); q.removeFromLeft (8);
          clearQueue.setBounds (q.removeFromLeft (100)); q.removeFromLeft (10); queueInfo.setBounds (q); r.removeFromBottom (8); }
        log.setBounds (r);
    }

    void begin (cap::Job job) { begin (std::vector<cap::Job> { job }); }
    void begin (std::vector<cap::Job> jobs)
    {
        if (thread != nullptr && thread->isThreadRunning()) return;
        if (jobs.empty()) return;
        log.clear(); progress = 0; cap::gCancel = false;
        const auto& job = jobs.back();
        lastOut = job.out;
        if (job.rates.size() > 1) lastOut = File (job.out).getChildFile ("sr" + String ((int) job.rates[0])).getFullPathName();
        batch = jobs.size() > 1;
        SafePointer<RunPage> self (this);
        cap::gLog = [self] (const String& s) { MessageManager::callAsync ([self, s] { if (self != nullptr) self->append (s); }); };
        cap::gProgress = [this] (double p) { progress = p; };
        thread = std::make_unique<RenderThread> (jobs);
        thread->startThread();
        start.setEnabled (false); cancel.setEnabled (true); openReport.setEnabled (false); openFolder.setEnabled (false);
        if (onBusy) onBusy (true);
        startTimerHz (10);
    }
    void stopRender()
    {
        if (thread == nullptr) return;
        cap::gCancel = true;
        thread->stopThread (60000);
        cap::gLog = nullptr; cap::gProgress = nullptr;
    }
    bool busy() const { return thread != nullptr && thread->isThreadRunning(); }

    Label summary;
    TextButton start { "Start capture" }, addQueue { "Add to batch queue" }, runQueue { "Run queue" }, clearQueue { "Clear queue" };
    // the batch queue: set up several plug-ins, then run them all unattended
    void enqueue (cap::Job j)
    {
        File o (j.out);   // every capture gets its own folder
        auto taken = [&] (const File& f) { return f.exists() || std::any_of (queue.begin(), queue.end(), [&] (auto& q) { return File (q.out) == f; }); };
        for (int k = 2; taken (o); ++k) o = File (j.out + " (" + String (k) + ")");
        j.out = o.getFullPathName();
        queue.push_back (j); saveQueue(); showQueue();
        append ("Queued: " + o.getFileName());
    }
    std::function<void (bool)> onBusy;
private:
    void append (const String& s) { log.moveCaretToEnd(); log.insertTextAtCaret (s + "\n"); }
    File reportFile() const { return File (lastOut).getChildFile ("report.html"); }
    void timerCallback() override
    {
        if (thread != nullptr && ! thread->isThreadRunning())
        {
            stopTimer();
            const int res = thread->result;
            cap::gLog = nullptr; cap::gProgress = nullptr;
            progress = res == 0 ? 1.0 : progress;
            append (res == 0 ? "\nFinished." : res == 2 ? "\nStopped." : "\nFailed (see above).");
            start.setEnabled (true); cancel.setEnabled (false);
            openReport.setEnabled (reportFile().existsAsFile()); openFolder.setEnabled (File (lastOut).isDirectory());
            pack.setEnabled (File (lastOut).getChildFile ("manifest.json").existsAsFile());
            showQueue();
            if (batch) append ("Batch done: " + String (thread->done.load()) + " capture(s). Each folder has its own report and Export analysis pack (pick it in Compare or use --pack).");
            if (onBusy) onBusy (false);
            if (res == 0 && ! batch && reportFile().existsAsFile()) reportFile().startAsProcess();
        }
    }
    State& st;
    Label title;
    TextButton cancel { "Cancel" }, openReport { "Open report" }, openFolder { "Open folder" }, pack { "Export analysis pack" };
    ToggleButton packAudio { "include take audio" };
    TextButton packAny { "Pack existing captures..." };
    std::unique_ptr<FileChooser> chooser;
    std::thread packThread;
    std::atomic<bool> packing { false };

    void packFolders (const File& root)
    {
        if (packing.exchange (true)) { append ("Already packing."); return; }
        Array<File> caps;
        auto addIf = [&] (const File& d) { if (d.getChildFile ("manifest.json").existsAsFile()) caps.add (d); };
        addIf (root);
        if (caps.isEmpty())
            for (auto& d : root.findChildFiles (File::findDirectories, false))
            {
                addIf (d);
                for (auto& s2 : d.findChildFiles (File::findDirectories, false)) if (s2.getFileName().startsWith ("sr")) addIf (s2);
            }
        if (caps.isEmpty()) { append ("No captures found in " + root.getFullPathName()); packing = false; return; }
        const bool full = packAudio.getToggleState();
        packAny.setEnabled (false);
        append ("Packing " + String (caps.size()) + " capture(s)...");
        if (packThread.joinable()) packThread.join();
        SafePointer<RunPage> self (this);
        packThread = std::thread ([self, caps, full]
        {
            int ok = 0; int64 bytes = 0;
            for (int i = 0; i < caps.size(); ++i)
            {
                String err; const auto z = cap::writeAnalysisPack (caps[i], full, err);
                String msg = "[" + String (i + 1) + "/" + String (caps.size()) + "] " + caps[i].getFileName() + ": "
                           + (z == File() ? "failed: " + err : File::descriptionOfSizeInBytes (z.getSize()));
                if (z != File()) { ++ok; bytes += z.getSize(); }
                MessageManager::callAsync ([self, msg] { if (self) self->append (msg); });
            }
            MessageManager::callAsync ([self, ok, bytes, n = caps.size()]
            {
                if (! self) return;
                self->append ("Packed " + String (ok) + " of " + String (n) + ", " + File::descriptionOfSizeInBytes (bytes) + " in all. Each zip is next to its capture folder.");
                self->packAny.setEnabled (true); self->packing = false;
            });
        });
    }
    double progress = 0;
    ProgressBar bar { progress };
    TextEditor log;
    std::unique_ptr<RenderThread> thread;
    String lastOut;
    bool batch = false;
    std::vector<cap::Job> queue;
    Label queueInfo;
    static File queueFile() { return File::getSpecialLocation (File::userDocumentsDirectory).getChildFile ("SMPL Captures").getChildFile ("queue.json"); }
    void saveQueue()
    {
        Array<var> a; for (auto& j : queue) a.add (j.toVar());
        queueFile().getParentDirectory().createDirectory();
        queueFile().replaceWithText (JSON::toString (var (a)));
    }
    void loadQueue()
    {
        queue.clear();
        if (auto* a = JSON::parse (queueFile()).getArray()) for (auto& v : *a) queue.push_back (cap::Job::fromVar (v));
    }
    void showQueue()
    {
        StringArray n; for (auto& j : queue) n.add (File (j.out).getFileName());
        queueInfo.setText (queue.empty() ? String ("Batch queue empty") : "Queue (" + String ((int) queue.size()) + "): " + n.joinIntoString (",  "), dontSendNotification);
        runQueue.setEnabled (! queue.empty() && ! busy()); clearQueue.setEnabled (! queue.empty());
    }
};

// ======================================================================= step 6: compare
class CompareRow final : public Component
{
public:
    CompareRow (var refRole, const cap::Capture& A) : role (std::move (refRole)), ref (A)
    {
        styleLabel (name, 13, col::ink, true);
        const auto* vals = role["values"].getArray();
        name.setText (role["role"].toString().toUpperCase() + "   (reference: " + role["paramName"].toString() + ", " + String (vals ? vals->size() : 0) + " values)", dontSendNotification);
        mode.addItemList ({ "Same displayed number", "Same knob position", "Spread over a range" }, 1);
        mode.setSelectedId (1, dontSendNotification);
        flip.setButtonText ("flip sign");
        from.setTextToShowWhenEmpty ("from", col::dim); to.setTextToShowWhenEmpty ("to", col::dim);
        centre (from); centre (to);
        styleLabel (preview, 11.5f, col::dim);
        for (Component* c : std::initializer_list<Component*> { &name, &param, &mode, &flip, &from, &to, &preview }) addAndMakeVisible (c);
        auto upd = [this] { update(); };
        param.onChange = upd; mode.onChange = upd; flip.onClick = upd; from.onTextChange = upd; to.onTextChange = upd;
    }
    void setParams (const Array<AudioProcessorParameter*>* p)
    {
        ps = p; param.clear (dontSendNotification);
        param.addItem ("choose the matching parameter", 1);
        if (ps) for (int i = 0; i < ps->size(); ++i) param.addItem (String (i) + "   " + (*ps)[i]->getName (60), i + 2);
        param.setSelectedId (1, dontSendNotification);
        // guess: same name
        if (ps) for (int i = 0; i < ps->size(); ++i) if ((*ps)[i]->getName (100).equalsIgnoreCase (role["paramName"].toString())) param.setSelectedId (i + 2, dontSendNotification);
        update();
    }
    bool mapping (cap::RoleMap& m, std::vector<float>& vals) const
    {
        const int i = param.getSelectedId() - 2;
        if (ps == nullptr || i < 0 || i >= ps->size()) return false;
        m.key = role["role"].toString(); m.param = i; m.paramName = (*ps)[i]->getName (100);
        m.mode = (cap::MapMode) (mode.getSelectedId() - 1); m.flip = flip.getToggleState(); m.from = from.getText(); m.to = to.getText();
        vals = cap::mapValues (role, ref, m, (*ps)[i]);
        return ! vals.empty();
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced (0, 4);
        name.setBounds (r.removeFromTop (20));
        auto row = r.removeFromTop (26);
        param.setBounds (row.removeFromLeft (row.getWidth() * 2 / 5)); row.removeFromLeft (8);
        mode.setBounds (row.removeFromLeft (190)); row.removeFromLeft (8);
        flip.setBounds (row.removeFromLeft (90)); row.removeFromLeft (4);
        from.setBounds (row.removeFromLeft (row.getWidth() / 2 - 4)); row.removeFromLeft (8); to.setBounds (row);
        preview.setBounds (r);
    }
    void paint (Graphics& g) override { g.setColour (col::edge); g.fillRect (0, getHeight() - 1, getWidth(), 1); }
private:
    void update()
    {
        const bool range = mode.getSelectedId() == 3;
        from.setVisible (range); to.setVisible (range); flip.setVisible (mode.getSelectedId() == 1);
        cap::RoleMap m; std::vector<float> v;
        if (! mapping (m, v)) { preview.setText ("Pick the candidate's matching parameter.", dontSendNotification); return; }
        auto* p = (*ps)[m.param];
        StringArray pairs;
        const auto* vals = role["values"].getArray();
        for (size_t k = 0; k < v.size(); k += std::max<size_t> (1, v.size() / 5))
        {
            String rt;
            for (auto& t : ref.takes) { const var pv = t["params"][Identifier (m.key)]; if (std::abs ((double) pv["norm"] - (double) (*vals)[(int) k]) < 1e-5) { rt = pv["text"].toString(); break; } }
            pairs.add (rt + " -> " + cap::valueText (p, v[k]));
        }
        preview.setText (pairs.joinIntoString ("   |   "), dontSendNotification);
    }
    var role;
    const cap::Capture& ref;
    const Array<AudioProcessorParameter*>* ps = nullptr;
    Label name, preview;
    ComboBox param, mode;
    ToggleButton flip;
    TextEditor from, to;
};

class CompareThread final : public Thread
{
public:
    CompareThread() : Thread ("smpl-capture compare") {}
    std::function<int()> work;
    std::atomic<int> result { -1 };
    void run() override { result = work ? work() : 1; }
};

class ComparePage final : public Component, private Timer
{
public:
    ComparePage()
    {
        styleLabel (title, 20, col::ink, true); title.setText ("Compare two plug-ins", dontSendNotification);
        styleLabel (sub, 13, col::dim); sub.setJustificationType (Justification::topLeft);
        sub.setText ("Pick a reference capture (the sound you're matching). Then render a candidate plug-in on the same test signals, pointing each stepped control at its match, or pick a second capture made from the same test signals.", dontSendNotification);
        for (auto* l : { &lRef, &lCand, &lStems }) styleLabel (*l, 13, col::dim);
        lRef.setText ("Reference", dontSendNotification); lCand.setText ("Candidate", dontSendNotification); lStems.setText ("Stems folder", dontSendNotification);
        styleLabel (refInfo, 12, col::ink);
        for (auto* t : { &refPath, &candPath, &stems }) centre (*t);
        refPath.setTextToShowWhenEmpty ("capture folder", col::dim); candPath.setTextToShowWhenEmpty ("second capture folder", col::dim);
        stems.setTextToShowWhenEmpty ("only if the reference used vocal stems", col::dim);
        candPlugin.setTextWhenNothingSelected ("choose a plug-in");
        candMode.addItemList ({ "Render a plug-in now", "Use an existing capture" }, 1);
        candMode.setSelectedId (1, dontSendNotification);
        candMode.onChange = [this] { layoutMode(); };
        candPlugin.onChange = [this] { loadCandidate(); };
        browseRef.onClick = [this] { pick (refPath, true); };
        browseCand.onClick = [this] { pick (candPath, false); };
        browseStems.onClick = [this] { pick (stems, false); };
        showUi.onClick = [this] { openWindow(); };
        go.setColour (TextButton::buttonColourId, col::acc); go.setColour (TextButton::textColourOffId, col::onAcc);
        go.onClick = [this] { start(); };
        openReport.setEnabled (false);
        openReport.onClick = [this] { outDir.getChildFile ("compare.html").startAsProcess(); };
        log.setMultiLine (true); log.setReadOnly (true); log.setFont (Font (FontOptions (Font::getDefaultMonospacedFontName(), 12.5f, Font::plain)));
        rowsView.setViewedComponent (&rowsInner, false); rowsView.setScrollBarsShown (true, false);
        for (Component* c : std::initializer_list<Component*> { &title, &sub, &lRef, &refPath, &browseRef, &refInfo, &lCand, &candMode, &candPlugin, &showUi, &candPath, &browseCand,
                                                                &rowsView, &go, &openReport, &log })
            addAndMakeVisible (c);
        refPath.onReturnKey = [this] { loadRef(); };
        refPath.onFocusLost = [this] { loadRef(); };
        cache.load();
        for (auto& d : cache.effects()) { effects.add (d); candPlugin.addItem (d.name + "   (" + d.manufacturerName + ")", effects.size()); }
        layoutMode();
    }
    ~ComparePage() override { if (thread) thread->stopThread (60000); closeWindow(); candHost.release(); }
    bool busy() const { return thread != nullptr && thread->isThreadRunning(); }

    void resized() override
    {
        auto r = getLocalBounds();
        title.setBounds (r.removeFromTop (30)); sub.setBounds (r.removeFromTop (38)); r.removeFromTop (8);
        auto row = [&] (Label& l) { auto x = r.removeFromTop (30); l.setBounds (x.removeFromLeft (100)); r.removeFromTop (6); return x; };
        { auto x = row (lRef); browseRef.setBounds (x.removeFromRight (100)); x.removeFromRight (8); refPath.setBounds (x); }
        refInfo.setBounds (r.removeFromTop (20).withTrimmedLeft (100)); r.removeFromTop (6);
        { auto x = row (lCand); candMode.setBounds (x.removeFromLeft (210)); x.removeFromLeft (8);
          if (candMode.getSelectedId() == 1) { showUi.setBounds (x.removeFromRight (170)); x.removeFromRight (8); candPlugin.setBounds (x); }
          else { browseCand.setBounds (x.removeFromRight (100)); x.removeFromRight (8); candPath.setBounds (x); } }
        auto b = r.removeFromBottom (36);
        go.setBounds (b.removeFromLeft (160)); b.removeFromLeft (8); openReport.setBounds (b.removeFromLeft (140));
        r.removeFromBottom (8);
        log.setBounds (r.removeFromBottom (jmax (120, r.getHeight() / 2 - 20))); r.removeFromBottom (8);
        rowsView.setBounds (r);
        const int w = r.getWidth() - 12; int y = 0;
        for (auto& c : rows) { c->setBounds (0, y, w, 78); y += 78; }
        rowsInner.setSize (w, y);
    }

private:
    void layoutMode()
    {
        const bool render = candMode.getSelectedId() == 1;
        candPlugin.setVisible (render); showUi.setVisible (render); rowsView.setVisible (render);
        candPath.setVisible (! render); browseCand.setVisible (! render);
        resized();
    }
    void pick (TextEditor& t, bool isRef)
    {
        chooser = std::make_unique<FileChooser> ("Choose a folder", File (t.getText()));
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories,
                              [this, &t, isRef] (const FileChooser& fc) { if (fc.getResult() != File()) { t.setText (fc.getResult().getFullPathName()); if (isRef) loadRef(); } });
    }
    void loadRef()
    {
        if (refPath.isEmpty() || File (refPath.getText()) == ref.dir) return;
        ref = cap::Capture();
        rows.clear();
        if (! ref.load (File (refPath.getText().trim())))
        { refInfo.setColour (Label::textColourId, col::warn); refInfo.setText (ref.error, dontSendNotification); resized(); return; }
        refInfo.setColour (Label::textColourId, col::ink);
        refInfo.setText (ref.pluginName() + ", " + ref.type() + " capture, " + String ((int) ref.takes.size()) + " takes", dontSendNotification);
        for (auto& rr : ref.steppedRoles()) { rows.push_back (std::make_unique<CompareRow> (rr, ref)); rowsInner.addAndMakeVisible (*rows.back()); }
        if (candHost.inst) for (auto& c : rows) c->setParams (&candHost.params());
        resized();
    }
    void loadCandidate()
    {
        const int i = candPlugin.getSelectedId() - 1;
        if (i < 0 || i >= effects.size()) return;
        closeWindow(); candHost.release();
        String err;
        if (! candHost.loadDesc (effects[i], 48000, 512, false, err)) { append ("Couldn't load the candidate: " + err); return; }
        for (auto& c : rows) c->setParams (&candHost.params());
    }
    void openWindow()
    {
        if (candHost.inst == nullptr) return;
        if (window == nullptr) { window = std::make_unique<PluginWindow> (*candHost.inst); window->onClose = [this] { MessageManager::callAsync ([this] { closeWindow(); }); }; }
        window->toFront (true);
    }
    void closeWindow() { window.reset(); }
    void append (const String& s) { log.moveCaretToEnd(); log.insertTextAtCaret (s + "\n"); }

    void start()
    {
        if (busy()) return;
        log.clear(); openReport.setEnabled (false);
        if (ref.takes.empty()) { append ("Choose the reference capture first."); return; }
        const bool render = candMode.getSelectedId() == 1;
        cap::Job jb;
        std::vector<cap::ComparePair> pairs;
        File candDir;
        if (render)
        {
            const int pi = candPlugin.getSelectedId() - 1;
            if (pi < 0 || candHost.inst == nullptr) { append ("Choose the candidate plug-in."); return; }
            jb = cap::Job::fromVar (ref.job);
            const auto& d = effects[pi];
            jb.plugin = d.fileOrIdentifier; jb.pluginName = d.name; jb.pluginId = d.createIdentifierString();
            { MemoryBlock mb; candHost.inst->getStateInformation (mb); jb.pluginState = mb.toBase64Encoding(); }
            jb.roles.clear();
            for (auto& c : rows)
            {
                cap::RoleMap m; std::vector<float> v;
                if (! c->mapping (m, v)) { append ("Match every stepped control to a candidate parameter (or the takes can't be paired)."); return; }
                cap::RoleSel rs; rs.key = m.key; rs.label = m.key.toUpperCase(); rs.param = m.param; rs.paramName = m.paramName; rs.values = v;
                for (auto& rr : ref.steppedRoles()) if (rr["role"].toString() == m.key) rs.sweep = (bool) rr["sweep"];
                jb.roles.push_back (rs);
            }
            jb.stimulusFrom = ref.dir.getFullPathName();   // replay the reference's own test signal (any tool version, stems included)
            jb.stems = {};
            jb.rates = { (double) ref.manifest["host"]["sample_rate"] };
            candDir = ref.dir.getSiblingFile (File::createLegalFileName (ref.dir.getFileName() + " vs " + d.name));
            jb.out = candDir.getFullPathName();
            for (auto& t : ref.takes) pairs.push_back ({ t["take"].toString(), t["take"].toString() });
        }
        else
        {
            candDir = File (candPath.getText().trim());
            cap::Capture B;
            if (! B.load (candDir)) { append (B.error); return; }
            if (B.takes.size() != ref.takes.size()) { append ("The two captures have different numbers of takes; they're paired in order, so they must match."); return; }
            for (size_t i = 0; i < ref.takes.size(); ++i) pairs.push_back ({ ref.takes[i]["take"].toString(), B.takes[i]["take"].toString() });
        }
        outDir = render ? candDir.getChildFile ("compare") : ref.dir.getSiblingFile (File::createLegalFileName (ref.dir.getFileName() + " vs " + candDir.getFileName()));
        closeWindow();
        SafePointer<ComparePage> self (this);
        cap::gLog = [self] (const String& s) { MessageManager::callAsync ([self, s] { if (self != nullptr) self->append (s); }); };
        cap::gProgress = nullptr; cap::gCancel = false;
        const cap::Capture A = ref;
        const File od = outDir;
        thread = std::make_unique<CompareThread>();
        thread->work = [render, jb, A, candDir, pairs, od]
        {
            if (render && cap::runJob (jb) != 0) return 1;
            cap::Capture B;
            if (! B.load (candDir)) { cap::say (B.error); return 1; }
            String err;
            const auto summary = cap::compareCaptures (A, B, pairs, od, err);
            if (err.isNotEmpty()) { cap::say ("Can't compare: " + err); return 1; }
            cap::say ("\n" + summary + "\nSaved " + od.getChildFile ("compare.json").getFullPathName());
            return 0;
        };
        thread->startThread();
        go.setEnabled (false);
        append (render ? "Rendering the candidate on the reference's test signals, then comparing..." : "Comparing...");
        startTimerHz (5);
    }
    void timerCallback() override
    {
        if (thread == nullptr || thread->isThreadRunning()) return;
        stopTimer();
        cap::gLog = nullptr;
        go.setEnabled (true);
        openReport.setEnabled (thread->result == 0 && outDir.getChildFile ("compare.html").existsAsFile());
    }

    cap::Capture ref;
    cap::Host candHost;
    cap::PluginCache cache;
    Array<PluginDescription> effects;
    std::unique_ptr<PluginWindow> window;
    std::vector<std::unique_ptr<CompareRow>> rows;
    Label title, sub, lRef, lCand, lStems, refInfo;
    TextEditor refPath, candPath, stems, log;
    ComboBox candMode, candPlugin;
    TextButton browseRef { "Browse..." }, browseCand { "Browse..." }, browseStems { "Browse..." }, showUi { "Open plug-in window" }, go { "Compare" }, openReport { "Open report" };
    Viewport rowsView;
    Component rowsInner;
    std::unique_ptr<CompareThread> thread;
    std::unique_ptr<FileChooser> chooser;
    File outDir;
};

// ======================================================================= step 7: consensus target
class ConsensusPage final : public Component
{
public:
    ConsensusPage()
    {
        styleLabel (title, 20, col::ink, true); title.setText ("Consensus target", dontSendNotification);
        styleLabel (sub, 13, col::dim); sub.setJustificationType (Justification::topLeft);
        sub.setText ("Add the Target captures of several smart / matching EQs. You get each one's landing curve, how strongly it imposes it, "
                     "and the median across them. Optionally add a candidate (e.g. SMPL VOX's shaper) to see how far it lands from the consensus.", dontSendNotification);
        for (auto* l : { &lRefs, &lCand }) styleLabel (*l, 13, col::dim);
        lRefs.setText ("Captures", dontSendNotification); lCand.setText ("Candidate", dontSendNotification);
        refs.setMultiLine (true); refs.setReturnKeyStartsNewLine (true); refs.setFont (font (12.5f));
        refs.setTextToShowWhenEmpty ("one capture folder per line (or use Add...)", col::dim);
        centre (cand); cand.setTextToShowWhenEmpty ("optional: a capture folder of the plug-in you're checking", col::dim);
        log.setMultiLine (true); log.setReadOnly (true); log.setFont (Font (FontOptions (Font::getDefaultMonospacedFontName(), 12.5f, Font::plain)));
        add.onClick = [this] { pick (true); };
        browseCand.onClick = [this] { pick (false); };
        go.setColour (TextButton::buttonColourId, col::acc); go.setColour (TextButton::textColourOffId, col::onAcc);
        go.onClick = [this] { run(); };
        openReport.setEnabled (false);
        openReport.onClick = [this] { outDir.getChildFile ("consensus_target.html").startAsProcess(); };
        for (Component* c : std::initializer_list<Component*> { &title, &sub, &lRefs, &refs, &add, &lCand, &cand, &browseCand, &go, &openReport, &log }) addAndMakeVisible (c);
    }
    void resized() override
    {
        auto r = getLocalBounds();
        title.setBounds (r.removeFromTop (30)); sub.setBounds (r.removeFromTop (40)); r.removeFromTop (8);
        { auto x = r.removeFromTop (130); auto lc = x.removeFromLeft (100); lRefs.setBounds (lc.removeFromTop (24)); add.setBounds (lc.removeFromTop (30).reduced (0, 2).withWidth (90)); refs.setBounds (x); }
        r.removeFromTop (8);
        { auto x = r.removeFromTop (30); lCand.setBounds (x.removeFromLeft (100)); browseCand.setBounds (x.removeFromRight (100)); x.removeFromRight (8); cand.setBounds (x); }
        r.removeFromTop (10);
        { auto b = r.removeFromTop (36); go.setBounds (b.removeFromLeft (180)); b.removeFromLeft (8); openReport.setBounds (b.removeFromLeft (140)); }
        r.removeFromTop (10);
        log.setBounds (r);
    }
private:
    void pick (bool many)
    {
        chooser = std::make_unique<FileChooser> ("Choose capture folder(s)", File::getSpecialLocation (File::userDocumentsDirectory).getChildFile ("SMPL Captures"));
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories | (many ? FileBrowserComponent::canSelectMultipleItems : 0),
                              [this, many] (const FileChooser& fc)
                              {
                                  for (auto& f : fc.getResults())
                                      if (many) refs.setText ((refs.getText().trim() + "\n" + f.getFullPathName()).trim());
                                      else cand.setText (f.getFullPathName());
                              });
    }
    void run()
    {
        log.clear(); openReport.setEnabled (false);
        std::vector<cap::Capture> R;
        StringArray lines; lines.addLines (refs.getText());
        for (auto l : lines)
        {
            l = cap::unquote (l);
            if (l.isEmpty()) continue;
            cap::Capture c;
            if (! c.load (File (l))) { log.insertTextAtCaret (c.error + "\n"); continue; }
            R.push_back (c);
        }
        if (R.empty()) { log.insertTextAtCaret ("Add at least one Target capture.\n"); return; }
        cap::Capture C; const bool hasC = cand.getText().trim().isNotEmpty() && C.load (File (cap::unquote (cand.getText())));
        outDir = R.front().dir.getSiblingFile ("Consensus target " + Time::getCurrentTime().formatted ("%Y%m%d_%H%M"));
        String err;
        const auto s = cap::consensusTarget (R, hasC ? &C : nullptr, outDir, err);
        if (err.isNotEmpty()) { log.insertTextAtCaret ("Can't: " + err + "\n"); return; }
        log.insertTextAtCaret (s + "\nSaved " + outDir.getChildFile ("consensus_target.json").getFullPathName() + "\n");
        openReport.setEnabled (true);
        outDir.getChildFile ("consensus_target.html").startAsProcess();
    }
    Label title, sub, lRefs, lCand;
    TextEditor refs, cand, log;
    TextButton add { "Add..." }, browseCand { "Browse..." }, go { "Build consensus" }, openReport { "Open report" };
    std::unique_ptr<FileChooser> chooser;
    File outDir;
};

// ======================================================================= main window
class Main final : public Component
{
public:
    Main()
    {
        st.changed = [this] { onStateChanged(); };
        st.switchTo = [this] (int i) { switchEntry (i); };
        st.windowClosed = [this] { controls.refreshLabels(); updateEstimate(); };
        static const char* names[] = { "1   Plug-in", "2   Type", "3   Controls", "4   Render", "5   Run", "6   Compare", "7   Consensus" };
        for (int i = 0; i < 7; ++i)
        {
            steps[i].setButtonText (names[i]);
            steps[i].setClickingTogglesState (false);
            steps[i].onClick = [this, i] { show (i); };
            addAndMakeVisible (steps[i]);
        }
        back.onClick = [this] { show (page - 1); };
        next.onClick = [this] { show (page + 1); };
        addAndMakeVisible (back); addAndMakeVisible (next);
        styleLabel (status, 12, col::warn);
        addAndMakeVisible (status);
        pages = { &plugin, &type, &controls, &render, &runP, &compare, &consensus };
        for (auto* p : pages) addChildComponent (p);
        controls.onChange = [this] { updateEstimate(); };
        render.onChange = [this] { updateEstimate(); };
        render.saveJob.onClick = [this] { saveJob(); };
        render.loadJob.onClick = [this] { loadJob(); };
        runP.start.onClick = [this] { startAll (false); };
        runP.addQueue.onClick = [this] { startAll (true); };
        runP.onBusy = [this] (bool b) { for (auto& s : steps) s.setEnabled (! b); back.setEnabled (! b && page > 0); };
        setSize (980, 680);
        show (0);
    }
    ~Main() override { runP.stopRender(); st.closeWindow(); }

    bool canClose()
    {
        if (! runP.busy()) return true;
        return AlertWindow::showOkCancelBox (MessageBoxIconType::QuestionIcon, "Capture running", "Stop the capture and quit?", "Stop and quit", "Keep running", this, nullptr);
    }

    void paint (Graphics& g) override
    {
        g.fillAll (col::bg);
        g.setColour (col::panel); g.fillRect (0, 0, 220, getHeight());
        g.setColour (col::edge); g.fillRect (220, 0, 1, getHeight());
        g.setFont (font (18, true));
        g.setColour (col::ink); g.drawText ("SMPL", 24, 22, 60, 26, Justification::centredLeft);
        g.setColour (col::acc); g.drawText ("CAPTURE", 80, 22, 120, 26, Justification::centredLeft);
        g.setColour (col::dim); g.setFont (font (11));
        g.drawText (String ("v") + cap::kToolVersion, 24, 46, 160, 16, Justification::centredLeft);
    }
    void resized() override
    {
        int y = 86;
        for (auto& s : steps) { s.setBounds (16, y, 188, 34); y += 42; }
        auto r = getLocalBounds().withTrimmedLeft (221).reduced (28, 22);
        auto bottom = r.removeFromBottom (36);
        next.setBounds (bottom.removeFromRight (120)); bottom.removeFromRight (8); back.setBounds (bottom.removeFromRight (100));
        status.setBounds (bottom);
        r.removeFromBottom (14);
        for (auto* p : pages) p->setBounds (r);
    }

private:
    void show (int i)
    {
        i = jlimit (0, 6, i);
        if (i >= 5) { status.setText ({}, dontSendNotification); page = i; for (int k = 0; k < 7; ++k) { pages[(size_t) k]->setVisible (k == i); steps[k].setToggleState (k == i, dontSendNotification); } back.setEnabled (false); next.setVisible (false); return; }
        if (i > 0 && ! st.loaded()) { status.setText ("Choose a plug-in first.", dontSendNotification); i = 0; }
        else if (i > 1 && st.type == 0) { status.setText ("Choose what you're capturing.", dontSendNotification); i = 1; }
        else status.setText ({}, dontSendNotification);
        page = i;
        for (int k = 0; k < 7; ++k) { pages[(size_t) k]->setVisible (k == i); steps[k].setToggleState (k == i, dontSendNotification); }
        back.setEnabled (i > 0 && ! runP.busy()); next.setVisible (i < 4);
        if (i == 4) runP.summary.setText (describe(), dontSendNotification);
        updateEstimate();
    }
    // save the current plug-in's mapping and state, then load plug-in i with its own (or carried-over) setup
    void switchEntry (int i)
    {
        if (i < 0 || i >= (int) st.chosen.size()) return;
        if (st.current >= 0 && st.current < (int) st.chosen.size() && st.loaded())
        {
            auto& cur = st.chosen[(size_t) st.current];
            cur.rows = controls.snapshot(); cur.state = st.stateBase64(); cur.visited = true;
        }
        st.closeWindow();
        st.host.release();
        auto& e = st.chosen[(size_t) i];
        String err;
        const bool ok = st.host.loadDesc (e.desc, 48000, 512, false, err);
        st.current = i;
        st.pluginPath = ok ? e.desc.fileOrIdentifier : String(); st.pluginName = ok ? e.desc.name : String(); st.pluginId = ok ? e.desc.createIdentifierString() : String();
        if (ok && e.state.isNotEmpty()) { MemoryBlock mb; if (mb.fromBase64Encoding (e.state)) st.host.inst->setStateInformation (mb.getData(), (int) mb.getSize()); }
        plugin.showLoaded (e.desc, ok, err);
        controls.rebuild(); lastType = st.type; lastPlugin = st.pluginPath + "|" + st.pluginName;
        if (ok)
        {
            if (e.mapped()) controls.applyMapping (e.rows, false);
            else for (auto& o : st.chosen) if (&o != &e && o.mapped()) { controls.applyMapping (o.rows, true); break; }   // carry the first mapped plug-in's setup over
        }
        controls.showPlugins();
        if (st.loaded() && st.type > 0) render.setDefaultOut (st.host.desc.name, st.type);
        updateEstimate();
    }
    // Start / Add to queue: one job per selected plug-in
    void startAll (bool toQueue)
    {
        std::vector<cap::Job> jobs;
        StringArray problems;
        const int keep = st.current;
        const bool many = st.chosen.size() > 1;
        // The field holds either the auto-generated per-capture path (captures go next to it) or a folder the user picked
        // (captures go inside it). A picked folder that is itself a capture (has a manifest) is treated like the generated path.
        const File field (render.out.getText().trim());
        const bool pickedFolder = render.outEdited && field.isDirectory() && ! field.getChildFile ("manifest.json").existsAsFile();
        const File base = pickedFolder ? field : field.getParentDirectory();
        for (int i = 0; i < (many ? (int) st.chosen.size() : 1); ++i)
        {
            if (many) switchEntry (i);
            String err; auto j = buildJob (err);
            if (err.isNotEmpty()) { problems.add ((many ? st.chosen[(size_t) i].desc.name + ": " : String()) + err); continue; }
            if (many)
            {
                j.out = base.getChildFile (File::createLegalFileName (st.chosen[(size_t) i].desc.name + "_" + cap::typeName (st.type) + "_" + Time::getCurrentTime().formatted ("%Y%m%d_%H%M"))).getFullPathName();
                for (int k = 2; File (j.out).exists() || std::any_of (jobs.begin(), jobs.end(), [&] (auto& q) { return q.out == j.out; }); ++k) j.out = j.out.upToLastOccurrenceOf (" (", false, false) + " (" + String (k) + ")";
                j.context = (j.context + "\nPlug-in: " + st.chosen[(size_t) i].desc.name).trim();
            }
            jobs.push_back (j);
        }
        if (many && keep >= 0) switchEntry (keep);
        if (! problems.isEmpty()) { status.setText (problems.joinIntoString ("  |  "), dontSendNotification); if (jobs.empty()) return; }
        st.closeWindow();
        if (toQueue) for (auto& j : jobs) runP.enqueue (j);
        else runP.begin (jobs);
    }
    void onStateChanged()
    {
        if (lastType != st.type || lastPlugin != st.pluginPath + "|" + st.pluginName) { controls.rebuild(); lastType = st.type; lastPlugin = st.pluginPath + "|" + st.pluginName; }
        if (st.loaded() && st.type > 0) render.setDefaultOut (st.host.desc.name, st.type);
        updateEstimate();
    }

    // ---- job from the UI
    cap::Job buildJob (String& err)
    {
        cap::Job j;
        if (! st.loaded()) { err = "Choose a plug-in first."; return j; }
        if (st.type == 0) { err = "Choose what you're capturing."; return j; }
        j.plugin = st.pluginPath; j.pluginName = st.pluginName; j.pluginId = st.pluginId; j.type = st.type;
        j.pluginState = st.stateBase64();
        auto* ps = st.params();
        for (auto& row : controls.rows)
        {
            const int pi = row->paramIndex();
            if (pi < 0) continue;
            std::vector<float> v;
            if (! row->resolve (v) || v.empty()) { err = "Check the values for " + (row->isHold ? String ("a HOLD row") : row->def.label) + "."; return j; }
            cap::RoleSel r;
            r.key = row->isHold ? "hold_" + String (pi) : row->def.key;
            r.label = row->isHold ? String ("HOLD") : row->def.label;
            r.param = pi; r.paramName = (*ps)[pi]->getName (100);
            r.values = row->isHold ? std::vector<float> { v[0] } : v;
            r.sweep = ! row->isHold && row->def.sweep && cap::choiceCount ((*ps)[pi]) == 0 && v.size() > 1;
            j.roles.erase (std::remove_if (j.roles.begin(), j.roles.end(), [&] (auto& x) { return x.key == r.key; }), j.roles.end());
            j.roles.push_back (r);
        }
        const int s = render.strategy.getSelectedId();
        j.strategy = s == 2 ? "random" : s == 3 ? "oneAtATime" : "grid";
        j.randomN = jmax (1, render.randomN.getText().getIntValue());
        j.sweeps = render.sweeps.getToggleState();
        j.npy = render.npy.getToggleState();
        j.realtime = render.realtime.getToggleState();
        j.context = render.context.getText().trim();
        j.adaptive = render.adaptive.getToggleState(); j.longTails = render.longTails.getToggleState(); j.withSat = render.withSat.getToggleState(); j.audioMode = render.audioMode.getSelectedId() - 1;
        j.stems = render.stems.getText().trim();
        if (j.stems.isNotEmpty() && ! File (j.stems).isDirectory()) { err = "The stems folder doesn't exist."; return j; }
        j.rates.clear();
        StringArray t; t.addTokens (render.rates.getText(), ",; ", "");
        for (auto& x : t) if (x.getDoubleValue() >= 8000) j.rates.push_back (x.getDoubleValue());
        if (j.rates.empty()) j.rates = { 48000 };
        j.out = render.out.getText().trim();
        if (j.out.isEmpty() || ! File::isAbsolutePath (j.out)) { err = "Choose an output folder."; return j; }
        return j;
    }
    size_t countTakes (const cap::Job& j) const
    {
        size_t grid = 1, oaat = 1;
        for (auto& r : j.roles) { grid *= r.values.size(); oaat += r.values.size() > 1 ? r.values.size() - 1 : 0; }
        return j.strategy == "oneAtATime" ? oaat : j.strategy == "random" ? std::min (grid, (size_t) j.randomN) : grid;
    }
    double takeSeconds (int type)
    {
        cap::BatteryOpts o; o.withSat = render.withSat.getToggleState() && type == cap::compression; o.longTails = render.longTails.getToggleState();
        const int key = type * 4 + (o.withSat ? 1 : 0) + (o.longTails ? 2 : 0);
        if (secsByKey.count (key) == 0) { const auto b = cap::makeBattery (type, 48000, 1, {}, o); secsByKey[key] = (double) b.x.size() / 48000; }
        return secsByKey[key];
    }
    void updateEstimate()
    {
        if (! st.loaded() || st.type == 0) { render.estimate.setText ({}, dontSendNotification); return; }
        String err; auto j = buildJob (err);
        const size_t n = countTakes (j);
        const double sec = (double) n * takeSeconds (st.type) * (double) j.rates.size();
        int sweepsN = 0; for (auto& r : j.roles) if (r.sweep) ++sweepsN;
        render.estimate.setText (String ((int) n) + " takes of " + String (takeSeconds (st.type), 1) + " s" + (j.rates.size() > 1 ? " at " + String ((int) j.rates.size()) + " sample rates" : String())
                                 + (j.sweeps && sweepsN > 0 ? " + " + String (sweepsN) + " sweeps of 30 s" : String()) + "\n"
                                 + String (sec / 60, 1) + " min of audio, about " + String (roundToInt (sec * 48000 * 3 * jmax (1, st.host.numOut) * 0.6 / 1e6 * (render.audioMode.getSelectedId() == 2 ? 1.0 : render.audioMode.getSelectedId() == 3 ? 0.01 : (render.stems.isEmpty() ? 0.12 : 0.35))))
                                 + " MB" + (render.audioMode.getSelectedId() == 1 ? String (" (compact)") : render.audioMode.getSelectedId() == 3 ? String (" (no audio)") : String()),
                                 dontSendNotification);
    }
    String describe()
    {
        String err; auto j = buildJob (err);
        if (err.isNotEmpty()) return err;
        String s = st.host.desc.name + ", " + cap::typeName (j.type) + " capture.\n";
        if (st.chosen.size() > 1)
        {
            StringArray n; for (auto& e : st.chosen) n.add (e.desc.name + (e.mapped() || &e == &st.chosen[(size_t) st.current] ? String() : String (" (auto-matched)")));
            s << "Batch of " << (int) st.chosen.size() << " plug-ins, same type and render settings: " << n.joinIntoString (",  ") << "\n";
        }
        StringArray varied, held;
        for (auto& r : j.roles) (r.values.size() > 1 ? varied : held).add (r.paramName + (r.values.size() > 1 ? " (" + String ((int) r.values.size()) + ")" : String()));
        s << "Stepping: " << (varied.isEmpty() ? String ("nothing (one take at the current settings)") : varied.joinIntoString (", ")) << "\n";
        if (! held.isEmpty()) s << "Held: " << held.joinIntoString (", ") << "\n";
        if (j.type == cap::compression && std::none_of (j.roles.begin(), j.roles.end(), [] (auto& r) { return r.key == "threshold" || r.key == "amount"; }))
            s << "No threshold or amount picked: the compressor is only captured at its current setting.\n";
        // the plug-in's starting state as it reports it: every switch, plus anything moved from its default
        if (auto* ps = st.params())
        {
            StringArray sw, moved;
            for (int i = 0; i < ps->size(); ++i)
            {
                auto* p = (*ps)[i];
                const auto name = p->getName (40);
                if (name.startsWithIgnoreCase ("MIDI CC") || name.startsWithIgnoreCase ("Control ")) continue;
                const auto txt = (p->getCurrentValueAsText() + " " + p->getLabel()).trim();
                if (cap::choiceCount (p) > 0 && cap::choiceCount (p) <= 4) sw.add (name + ": " + txt + " (value " + String (p->getValue(), 2) + ")");
                else if (std::abs (p->getValue() - p->getDefaultValue()) > 1e-3) moved.add (name + ": " + txt);
            }
            if (! sw.isEmpty()) s << "Switches as the plug-in reports them: " << sw.joinIntoString (",  ") << "\n";
            if (! moved.isEmpty()) s << "Moved from default: " << moved.joinIntoString (",  ") << "\n";
        }
        s << render.estimate.getText().replace ("\n", ", ") << "\nTo: " << j.out;
        return s;
    }

    // ---- save / load the setup
    void saveJob()
    {
        String err; auto j = buildJob (err);
        if (err.isNotEmpty()) { status.setText (err, dontSendNotification); return; }
        chooser = std::make_unique<FileChooser> ("Save setup", File (j.out).getSiblingFile ("job.json"), "*.json");
        chooser->launchAsync (FileBrowserComponent::saveMode | FileBrowserComponent::warnAboutOverwriting,
                              [j] (const FileChooser& fc) { if (fc.getResult() != File()) fc.getResult().withFileExtension ("json").replaceWithText (JSON::toString (j.toVar())); });
    }
    void loadJob()
    {
        chooser = std::make_unique<FileChooser> ("Load setup", File(), "*.json");
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles, [this] (const FileChooser& fc)
        {
            const auto v = JSON::parse (fc.getResult());
            if (! v.isObject()) return;
            pending = cap::Job::fromVar (v);
            if (! plugin.selectById (pending.pluginId)) plugin.loadFile (pending.plugin, pending.pluginName);
            MessageManager::callAsync ([this] { MessageManager::callAsync ([this] { applyPending(); }); });   // after the plug-in has loaded
        });
    }
    void applyPending()
    {
        if (! st.loaded()) { status.setText ("Couldn't load the plug-in in that setup.", dontSendNotification); return; }
        st.type = pending.type; type.select (st.type); onStateChanged();
        auto* ps = st.params();
        int holdRow = 0;
        for (auto& r : pending.roles)
        {
            int pi = r.param;
            if (pi < 0 || pi >= ps->size() || (*ps)[pi]->getName (100) != r.paramName)
                for (int i = 0; i < ps->size(); ++i) if ((*ps)[i]->getName (100) == r.paramName) pi = i;
            StringArray vs; for (auto x : r.values) vs.add (String (x, 6));
            if (r.key.startsWith ("hold_"))
            {
                int k = 0;
                for (auto& row : controls.rows) if (row->isHold && k++ == holdRow) { row->setParam (pi, (*ps)[pi]->getText (r.values[0], 32)); break; }
                ++holdRow;
            }
            else for (auto& row : controls.rows) if (! row->isHold && row->def.key == r.key) row->setParam (pi, "norm: " + vs.joinIntoString (", "));
        }
        render.strategy.setSelectedId (pending.strategy == "random" ? 2 : pending.strategy == "oneAtATime" ? 3 : 1);
        render.randomN.setText (String (jmax (1, pending.randomN)));
        render.sweeps.setToggleState (pending.sweeps, dontSendNotification);
        render.npy.setToggleState (pending.npy, dontSendNotification);
        render.realtime.setToggleState (pending.realtime, dontSendNotification);
        render.context.setText (pending.context);
        render.adaptive.setToggleState (pending.adaptive, dontSendNotification); render.longTails.setToggleState (pending.longTails, dontSendNotification); render.withSat.setToggleState (pending.withSat, dontSendNotification); render.audioMode.setSelectedId (pending.audioMode + 1, dontSendNotification);
        render.stems.setText (pending.stems);
        StringArray rs; for (auto x : pending.rates) rs.add (String ((int) x));
        render.rates.setText (rs.joinIntoString (", "));
        render.out.setText (pending.out); render.outEdited = true;
        status.setText ({}, dontSendNotification);
        show (2);
    }

    State st;
    PluginPage plugin { st };
    TypePage type { st };
    ControlsPage controls { st };
    RenderPage render { st };
    RunPage runP { st };
    ComparePage compare;
    ConsensusPage consensus;
    std::vector<Component*> pages;
    TextButton steps[7], back { "Back" }, next { "Next" };
    Label status;
    int page = 0, lastType = -1;
    String lastPlugin;
    std::map<int, double> secsByKey;
    cap::Job pending;
    std::unique_ptr<FileChooser> chooser;
};

class Window final : public DocumentWindow
{
public:
    Window() : DocumentWindow ("SMPL Capture", col::bg, DocumentWindow::allButtons)
    {
        setUsingNativeTitleBar (true);
        setContentOwned (main = new Main(), true);
        setResizable (true, true);
        setResizeLimits (860, 600, 2400, 1600);
        centreWithSize (getWidth(), getHeight());
        setVisible (true);
    }
    void closeButtonPressed() override { if (main->canClose()) JUCEApplication::getInstance()->systemRequestedQuit(); }
private:
    Main* main = nullptr;
};
} // namespace capui

class CaptureApplication final : public JUCEApplication
{
public:
    const String getApplicationName() override { return "SMPL Capture"; }
    const String getApplicationVersion() override { return cap::kToolVersion; }
    bool moreThanOneInstanceAllowed() override { return true; }

    void initialise (const String& cmd) override
    {
        StringArray args = getCommandLineParameterArray();
        // scripted use (CI): run a saved setup or list parameters, then quit
        if (const int sc = args.indexOf ("--scan-one"); sc >= 0 && sc + 2 < args.size())   // child process of the plug-in scan
        {
            setApplicationReturnValue (cap::scanOneFile (args[sc + 1], File (args[sc + 2])));
            quit();
            return;
        }
        if (const int ci = args.indexOf ("--compare"); ci >= 0 && ci + 2 < args.size())   // --compare <reference> <candidate> [out]: pair takes in order
        {
            cap::Capture A, B; String err; int rc = 0;
            if (! A.load (File (cap::unquote (args[ci + 1])))) { cap::say (A.error); rc = 1; }
            else if (! B.load (File (cap::unquote (args[ci + 2])))) { cap::say (B.error); rc = 1; }
            else if (A.takes.size() != B.takes.size()) { cap::say ("different numbers of takes"); rc = 1; }
            else
            {
                std::vector<cap::ComparePair> pairs;
                for (size_t i = 0; i < A.takes.size(); ++i) pairs.push_back ({ A.takes[i]["take"].toString(), B.takes[i]["take"].toString() });
                const File out = ci + 3 < args.size() ? File (cap::unquote (args[ci + 3])) : B.dir.getChildFile ("compare");
                const auto sum = cap::compareCaptures (A, B, pairs, out, err);
                if (err.isNotEmpty()) { cap::say ("Can't compare: " + err); rc = 1; } else cap::say (sum);
            }
            setApplicationReturnValue (rc); quit(); return;
        }
        if (const int ri = args.indexOf ("--reanalyse"); ri >= 0 && ri + 1 < args.size()) { setApplicationReturnValue (cap::reanalyseCapture (File (cap::unquote (args[ri + 1])))); quit(); return; }
        if (const int ei = args.indexOf ("--expand"); ei >= 0 && ei + 1 < args.size()) { setApplicationReturnValue (cap::expandCapture (File (cap::unquote (args[ei + 1])))); quit(); return; }
        if (const int pi = args.indexOf ("--pack"); pi >= 0 && pi + 1 < args.size())   // --pack <capture folder> [--full]
        {
            String err; const auto z = cap::writeAnalysisPack (File (cap::unquote (args[pi + 1])), args.contains ("--full"), err);
            cap::say (z == File() ? "Couldn't make the pack: " + err : z.getFullPathName() + "  (" + File::descriptionOfSizeInBytes (z.getSize()) + ")");
            setApplicationReturnValue (z == File() ? 1 : 0); quit(); return;
        }
        if (const int ci = args.indexOf ("--consensus"); ci >= 0 && ci + 2 < args.size())   // --consensus <out> <capture>... [--candidate <capture>]
        {
            std::vector<cap::Capture> R; cap::Capture C; bool hasC = false; int rc = 0;
            for (int k = ci + 2; k < args.size(); ++k)
            {
                if (args[k] == "--candidate" && k + 1 < args.size()) { hasC = C.load (File (cap::unquote (args[++k]))); continue; }
                cap::Capture c; if (c.load (File (cap::unquote (args[k])))) R.push_back (c); else cap::say (c.error);
            }
            String err; const auto s = cap::consensusTarget (R, hasC ? &C : nullptr, File (cap::unquote (args[ci + 1])), err);
            if (err.isNotEmpty()) { cap::say ("Can't: " + err); rc = 1; } else cap::say (s);
            setApplicationReturnValue (rc); quit(); return;
        }
        if (const int bi = args.indexOf ("--batch"); bi >= 0 && bi + 1 < args.size())   // --batch job1.json job2.json ...  (or one file holding an array)
        {
            std::vector<cap::Job> jobs;
            for (int k = bi + 1; k < args.size() && ! args[k].startsWith ("--"); ++k)
            {
                const auto v = JSON::parse (File (cap::unquote (args[k])));
                if (auto* a = v.getArray()) for (auto& x : *a) jobs.push_back (cap::Job::fromVar (x));
                else if (v.isObject()) jobs.push_back (cap::Job::fromVar (v));
            }
            runOffThread ([jobs] { int failed = 0;
                for (size_t k = 0; k < jobs.size(); ++k) { cap::say ("=== Capture " + String ((int) k + 1) + " of " + String ((int) jobs.size()) + " ==="); if (cap::runJob (jobs[k]) != 0) ++failed; }
                return failed ? 1 : 0; });
            return;
        }
        if (args.contains ("--job") || args.contains ("--list"))
        {
            int rc = 0;
            const int i = args.indexOf ("--job"), l = args.indexOf ("--list");
            if (l >= 0 && l + 1 < args.size())
            {
                cap::Host h; String err;
                if (h.load (cap::unquote (args[l + 1]), 48000, 512, false, err, l + 2 < args.size() ? cap::unquote (args[l + 2]) : String())) cap::listParams (h);
                else if (auto t = h.typesIn (cap::unquote (args[l + 1])); t.size() > 1) { for (auto& d : t) cap::say (d.name); rc = 1; } else { cap::say ("Could not load: " + err); rc = 1; }
            }
            else if (i >= 0 && i + 1 < args.size())
            {
                const auto v = JSON::parse (File (cap::unquote (args[i + 1])));
                if (! v.isObject()) { cap::say ("Could not read " + args[i + 1]); rc = 1; }
                else
                {
                    auto job = cap::Job::fromVar (v);
                    if (args.contains ("--npy")) job.npy = true;
                    if (args.contains ("--realtime")) job.realtime = true;
                    if (i + 2 < args.size() && ! args[i + 2].startsWith ("--")) job.out = cap::unquote (args[i + 2]);
                    runOffThread ([job] { return cap::runJob (job); });
                    return;
                }
            }
            setApplicationReturnValue (rc);
            quit();
            return;
        }
        ignoreUnused (cmd);
        LookAndFeel::setDefaultLookAndFeel (&look);
        window = std::make_unique<capui::Window>();
    }
    void shutdown() override { window.reset(); LookAndFeel::setDefaultLookAndFeel (nullptr); }
    void systemRequestedQuit() override { quit(); }

private:
    // Command-line captures run on a worker thread so the message thread stays free: plug-ins are created on it
    // (callSync) and some post to it while rendering, which would deadlock if the render ran on it.
    void runOffThread (std::function<int()> fn)
    {
        std::thread ([this, fn] { const int rc = fn(); MessageManager::callAsync ([this, rc] { setApplicationReturnValue (rc); quit(); }); }).detach();
    }
    capui::Look look;
    std::unique_ptr<capui::Window> window;
};

START_JUCE_APPLICATION (CaptureApplication)
