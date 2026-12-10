#include <functional>
// Renders the editor with real audio flowing through the processor and saves PNG snapshots.
// usage: editor_snapshot in.f32 out_prefix [hoverModuleId]
#include "../Source/PluginProcessor.h"
#include "../Source/PluginEditor.h"
#include <cstdio>
#include <vector>

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    std::vector<float> x;
    if (FILE* f = std::fopen (argv[1], "rb")) { float b[4096]; size_t r; while ((r = std::fread (b, 4, 4096, f)) > 0) x.insert (x.end(), b, b + r); std::fclose (f); }
    SmplLvlProcessor proc;
    proc.setPlayConfigDetails (2, 2, 48000, 512);
    proc.prepareToPlay (48000, 512);
    auto setP = [&] (const char* id, float v) { if (auto* p = proc.apvts.getParameter (id)) p->setValueNotifyingHost (p->convertTo0to1 (v)); };
    if (std::getenv ("TAILTEST"))   // prints the reported tail for a few FX settings, then exits
    {
        std::printf ("off %.2f\n", proc.getTailLengthSeconds());
        setP (ids::revOn, 1); setP (ids::revSync, 0); setP (ids::revDecay, 1.8f); setP (ids::revPre, 20); std::printf ("rev 1.8 s + 20 ms %.2f\n", proc.getTailLengthSeconds());
        setP (ids::revDecay, 10); std::printf ("rev 10 s %.2f\n", proc.getTailLengthSeconds());
        setP (ids::revOn, 0); setP (ids::dlyOn, 1); setP (ids::dlySync, 0); setP (ids::dlyMs, 500); setP (ids::dlyFb, 50); std::printf ("dly 500 ms fb 50 %.2f\n", proc.getTailLengthSeconds());
        setP (ids::dlyMs, 2000); setP (ids::dlyFb, 95); std::printf ("dly 2 s fb 95 %.2f\n", proc.getTailLengthSeconds());
        return 0;
    }
    if (std::getenv ("MIGTEST"))   // 1.1.29: old sessions' switched-on effects join the end of the chain
    {
        auto run = [&] (const char* ord, int ver, std::initializer_list<const char*> on)
        {
            auto st = proc.apvts.copyState(); st.setProperty ("order", juce::String (ord), nullptr); st.setProperty ("orderV", ver, nullptr);
            for (auto c : st)
            {
                const auto id = c.getProperty ("id").toString();
                for (auto* o : { "onStereo", "onDim", "onDly", "onRev" }) if (id == o) c.setProperty ("value", 0.0, nullptr);
                for (auto* o : on) if (id == o) c.setProperty ("value", 1.0, nullptr);
            }
            juce::MemoryBlock mb; if (auto xml = st.createXml()) juce::AudioProcessor::copyXmlToBinary (*xml, mb);
            proc.setStateInformation (mb.getData(), (int) mb.getSize());
            juce::String s; for (int id : proc.getOrder()) s << id << " ";
            std::printf ("v%d %s -> %s| tail %.2f\n", ver, ord, s.toRawUTF8(), proc.getTailLengthSeconds());
        };
        run ("0,2,3,5,13,4,6", 2, { "onDly", "onStereo" });
        run ("0,2,3,5,13,4,6", 2, {});
        run ("0,2,3,5,13,4,6", 2, { "onStereo", "onDim", "onDly", "onRev" });
        run ("0,17,2", 3, { "onRev" });
        proc.addModule (smpl::kDim); const int d2 = proc.addModule (smpl::kDim, 0);
        juce::MemoryBlock mb; proc.getStateInformation (mb); proc.setOrder (smpl::kDefaultOrder); proc.setStateInformation (mb.getData(), (int) mb.getSize());
        juce::String s; for (int id : proc.getOrder()) s << id << " ";
        std::printf ("dim2 id %d, round trip -> %s\n", d2, s.toRawUTF8());
        return 0;
    }
    setP (ids::level, 60); setP (ids::lowCut, SmplLvlProcessor::lowCutNormFromHz (80)); setP (ids::shape, 70); if (const char* am = std::getenv ("AIRMODE")) setP (ids::airMode, (float) std::atoi (am)); setP (ids::tone, std::getenv ("TONE") ? (float) std::atoi (std::getenv ("TONE")) : 3.0f);
    setP (ids::deess, 40); setP (ids::comp, 10); setP (ids::eqMid, 3); setP (ids::sat, 25); setP (ids::gate, -50);
    if (const char* ord = std::getenv ("ORDER"))   // e.g. ORDER=0,2,3,5,4,6,12 to show other modules (12 = TUNE)
    {
        auto st = proc.apvts.copyState(); st.setProperty ("order", juce::String (ord), nullptr); st.setProperty ("orderV", 2, nullptr);
        juce::MemoryBlock mb; if (auto xml = st.createXml()) juce::AudioProcessor::copyXmlToBinary (*xml, mb);
        proc.setStateInformation (mb.getData(), (int) mb.getSize());
    }
    std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());
    struct LabelsRestore { SmplLvlEditor* e = nullptr; bool was = false; ~LabelsRestore() { if (e) e->setLabels (was); } } labelsRestore;
    if (std::getenv ("LABELS")) if (auto* se = dynamic_cast<SmplLvlEditor*> (ed.get())) { labelsRestore = { se, se->getLabels() }; se->setLabels (true); }
    juce::AudioBuffer<float> buf (2, 512); juce::MidiBuffer midi;
    size_t pos = 0;
    auto feed = [&] (int ms)
    {
        for (int t = 0; t < ms; t += 10)
        {
            for (int b = 0; b < 1; ++b)   // ~10 ms of audio per 10 ms of message loop
            {
                for (int i = 0; i < 480; ++i) { const float v = x.empty() ? 0.f : x[pos++ % x.size()]; buf.setSample (0, i, v); buf.setSample (1, i, v); }
                juce::AudioBuffer<float> blk (buf.getArrayOfWritePointers(), 2, 480);
                proc.processBlock (blk, midi);
            }
            juce::Thread::sleep (10);
            juce::Timer::callPendingTimersSynchronously();
        }
    };
    feed (6000);
    auto snap = [&] (const juce::String& name)
    {
        auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f);
        juce::File out (juce::File::getCurrentWorkingDirectory().getChildFile (name));
        out.deleteFile(); juce::FileOutputStream os (out); juce::PNGImageFormat().writeImageToStream (img, os);
    };
    snap (juce::String (argv[2]) + "_main.png");
    if (std::getenv ("DELTATEST"))   // per-module delta params: button path, host automation, old Delta list fallback
    {
        auto st = [&] (const char* what) { std::printf ("%-34s effective %2d  list %d  all %d  sat %d  res %d  deess %d\n", what, proc.effectiveDelta(), (int) proc.apvts.getRawParameterValue (ids::delta)->load(),
            (int) proc.apvts.getRawParameterValue (ids::deltaAll)->load(), (int) proc.apvts.getRawParameterValue (ids::deltaOn (smpl::kSat))->load(),
            (int) proc.apvts.getRawParameterValue (ids::deltaOn (smpl::kRes))->load(), (int) proc.apvts.getRawParameterValue (ids::deltaOn (smpl::kDeEss))->load()); };
        st ("start");
        proc.setDelta (2 + smpl::kSat); feed (50); st ("button Sat (expect 9)");
        proc.setDelta (2 + smpl::kRes); feed (50); st ("button Res (expect 15, Sat off)");
        proc.setDelta (0); feed (50); st ("button off (expect 0)");
        setP ("dltDeEss", 1); feed (50); st ("host automates Delta De-Ess (expect 7)");
        setP ("dltDeEss", 0); feed (50); st ("host releases it (expect 0)");
        setP (ids::delta, 9); feed (50); st ("old list = Sat (expect 9)");
        setP ("dltAll", 1); feed (50); st ("Delta All over the list (expect 1)");
        setP ("dltAll", 0); proc.setDelta (0); feed (50); st ("cleared (expect 0)");
        std::printf ("param ids: %s %s %s\n", ids::deltaOn (smpl::kLowCut).toRawUTF8(), ids::deltaOn (smpl::kComp2).toRawUTF8(), ids::deltaOn (smpl::kRes).toRawUTF8());
        return 0;
    }
    if (std::getenv ("LIMTEST"))   // LIMIT: one snapshot per style (put 14 in ORDER), meters live
    {
        setP (ids::limThr, -20); setP (ids::limCeil, -6); setP (ids::limClip, 6); setP (ids::limDrive, 12);
        for (int st = 0; st < 3; ++st) { setP (ids::limStyle, (float) st); feed (800); snap (juce::String (argv[2]) + "_lim" + juce::String (st) + ".png"); }
        std::printf ("limit tele: pk %.1f gr %.1f clip %.1f  latency %d\n", proc.engine.tele.limPk.load(), proc.engine.tele.limGr.load(), proc.engine.tele.limClip.load(), proc.getLatencySamples());
        return 0;
    }
    if (std::getenv ("RESTEST"))   // RES: a live cut on band 1, then LEARN on band 2
    {
        std::function<juce::Component* (juce::Component&, const juce::String&)> find = [&] (juce::Component& c, const juce::String& id) -> juce::Component*
        { for (auto* k : c.getChildren()) { if (k->getComponentID() == id) return k; if (auto* r = find (*k, id)) return r; } return nullptr; };
        auto click = [&] (juce::Component* c, float fx)
        {
            if (c == nullptr) { std::printf ("component not found\n"); return; }
            const juce::Point<float> lp ((float) c->getWidth() * fx, (float) c->getHeight() * 0.5f);
            const juce::MouseEvent me (juce::Desktop::getInstance().getMainMouseSource(), lp, juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier), 1.0f, 0, 0, 0, 0,
                                       c, c, juce::Time::getCurrentTime(), lp, juce::Time::getCurrentTime(), 1, false);
            c->mouseDown (me);
        };
        ed->setVisible (true);
        setP ("res1Freq", 2500); setP ("res1Range", 6); setP ("res1Thr", 0); feed (1500);
        snap (juce::String (argv[2]) + "_res_cut.png");
        click (find (*ed, "resTabs"), 0.75f); feed (100);
        click (find (*ed, "resLearn"), 0.5f); feed (1500);
        snap (juce::String (argv[2]) + "_res_learning.png");
        feed (3500);
        snap (juce::String (argv[2]) + "_res_learned.png");
        auto v = [&] (const char* id) { return proc.apvts.getRawParameterValue (id)->load(); };
        std::printf ("res2 freq %.0f Hz, range %.1f dB; res1 freq %.0f range %.1f\n", v ("res2Freq"), v ("res2Range"), v ("res1Freq"), v ("res1Range"));
        return 0;
    }
    if (const char* kp = std::getenv ("KEYPICK"))   // KEYPICK=x,y: click there (TUNE key label), D excluded, E biased up
    {
        setP (ids::tuneNote (2).toRawUTF8(), 0); setP (ids::tuneBias (4).toRawUTF8(), 1); feed (100);
        const auto xy = juce::StringArray::fromTokens (kp, ",", "");
        const juce::Point<float> at ((float) xy[0].getIntValue(), (float) xy[1].getIntValue());
        ed->setVisible (true);
        if (auto* c = ed->getComponentAt (at.roundToInt()))
        {
            const auto lp = c->getLocalPoint (ed.get(), at);
            const juce::MouseEvent me (juce::Desktop::getInstance().getMainMouseSource(), lp, juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier), 1.0f, 0, 0, 0, 0,
                                       c, c, juce::Time::getCurrentTime(), lp, juce::Time::getCurrentTime(), 1, false);
            c->mouseDown (me);
        }
        feed (100);
        snap (juce::String (argv[2]) + "_keys.png");
        return 0;
    }
    if (auto* se = dynamic_cast<SmplLvlEditor*> (ed.get()))
    {   // 1.1.26 views: grid (front, back), then (VIEWTEST) the focus panel of every module and FX
        const juce::String pre (argv[2]);
        for (int fx : { smpl::kStereo, smpl::kDim, smpl::kDelay, smpl::kReverb, smpl::kDim }) proc.addModule (fx);   // effects + DIMENSION 2
        setP ("onDim", 0); setP ("onDim2", 0);
        if (std::getenv ("LPTEST")) { setP ("hiCut", 12000); setP ("hcSlope", 5); setP ("lcSlope", 1); }
        se->setViewMode (1); feed (300); snap (pre + "_grid.png");
        se->flipAll (true); feed (200); snap (pre + "_grid_back.png");
        se->flipAll (false);
        if (std::getenv ("VIEWTEST"))
        {
            se->setViewMode (0);
            for (int id : proc.getOrder()) { se->selectModule (id); feed (150); snap (pre + "_focus" + juce::String (id) + ".png"); }
        }
        se->setViewMode (0); se->selectModule (smpl::kLevel);
        for (int fx : { smpl::kDim2, smpl::kReverb, smpl::kDelay, smpl::kDim, smpl::kStereo }) proc.removeModule (fx);
        feed (100);
    }
    setP ("onGate", 0); setP ("onEq", 0);
    feed (200);
    snap (juce::String (argv[2]) + "_modoff.png");
    setP ("matchBypass", 1);
    feed (200);
    snap (juce::String (argv[2]) + "_byp.png");
    setP ("matchBypass", 0); setP ("onGate", 1); setP ("onEq", 1);
    feed (100);
    // modular chain: second COMP, SAT, second EQ after the first module; then the picker; then a full chain
    proc.addModule (smpl::kComp); proc.addModule (smpl::kSat); proc.addModule (smpl::kEq, 3);
    setP ("comp2", 6); setP ("compChar2", 3); setP ("eqCut2", 120); setP ("sat", 30);
    feed (300);
    snap (juce::String (argv[2]) + "_chain.png");
    if (auto* se = dynamic_cast<SmplLvlEditor*> (ed.get())) se->openAddMenu();
    feed (100);
    snap (juce::String (argv[2]) + "_picker.png");
    proc.addModule (smpl::kTune, 2);
    feed (300);
    snap (juce::String (argv[2]) + "_full.png");
    proc.removeModule (smpl::kComp);   // promotes COMP 2
    feed (300);
    snap (juce::String (argv[2]) + "_promote.png");
    proc.setOrder (smpl::kDefaultOrder);
    feed (300);
    // the theme popup (hidden child sized 230 x 244): show it for a second snapshot
    std::function<void (juce::Component&)> openPopup = [&] (juce::Component& c)
    {
        for (auto* k : c.getChildren())
        {
            if (! k->isVisible() && k->getWidth() == 230 && k->getHeight() == 244) { k->setVisible (true); k->toFront (false); }
            openPopup (*k);
        }
    };
    openPopup (*ed);
    feed (200);
    snap (juce::String (argv[2]) + "_popup.png");
    std::printf ("latency %d samples\n", proc.getLatencySamples());
    return 0;
}
