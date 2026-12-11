// Prueft Umrechnung alter Presets und die FX-Kette am echten Prozessor (ohne Fenster).
#include "PluginProcessor.h"
#include "PluginEditor.h"
using namespace tk;
static int fails = 0;
#define CHECK(c, msg) do { if (! (c)) { ++fails; std::printf ("FEHLER: %s\n", msg); } else std::printf ("ok: %s\n", msg); } while (0)

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;
    TekkforgeProcessor p;
    p.prepareToPlay (44100, 512);

    // 1) Preset im Format 4 (3 Slots je Ebene, 6 Regler)
    juce::XmlElement x ("TEKKFORGE");
    x.setAttribute ("format", 4);
    const auto add = [&] (const juce::String& id, double v) { auto* c = x.createNewChildElement ("PARAM"); c->setAttribute ("id", id); c->setAttribute ("value", v); };
    add ("s8_type", FX_DELAY);  add ("s8_p1", 0.3);
    add ("s11_type", FX_REVERB); add ("s11_p1", 0.77);
    const int oldS11P1 = SLOT_BASE + 11 * legacy::S_COUNT + 3;
    const int oldLfoHz = SLOT_BASE + legacy::NUM_SLOTS * legacy::S_COUNT + 1;
    add ("mod0_target", oldS11P1); add ("mod1_target", oldLfoHz); add ("mod2_target", 10);
    juce::MemoryBlock mb; juce::AudioProcessor::copyXmlToBinary (x, mb);
    // vorher Muell in die neuen Slots, der beim Laden verschwinden muss
    p.param (slotParam (11, S_TYPE))->setValueNotifyingHost (p.param (slotParam (11, S_TYPE))->convertTo0to1 (FX_GATE));
    p.setStateInformation (mb.getData(), (int) mb.getSize());

    CHECK ((int) p.rawValue (slotParam (14, S_TYPE)) == FX_REVERB, "alter Slot s11 liegt jetzt auf Ebene 2 Slot 1 (s14)");
    CHECK (std::fabs (p.rawValue (slotParam (14, S_P1)) - 0.77f) < 1e-4f, "Reglerwert wandert mit");
    CHECK ((int) p.rawValue (slotParam (11, S_TYPE)) == FX_OFF, "neuer Slot s11 ist leer");
    CHECK ((int) p.rawValue (slotParam (8, S_TYPE)) == FX_DELAY, "Delay bleibt auf Ebene 1");
    CHECK (p.rawValue (slotParam (8, S_P1 + 6)) < 0.5f, "altes Delay laeuft weiter frei (kein Sync)");
    CHECK (p.rawValue (slotParam (14, S_P1 + 6)) < 1e-4f, "alter Hall bekommt kein Pre-Delay");
    CHECK ((int) p.rawValue (modSlot (0, MD_TARGET)) == slotParam (14, S_P1), "Modulation auf FX-Regler zeigt auf den neuen Slot");
    CHECK ((int) p.rawValue (modSlot (1, MD_TARGET)) == lfoParam (0, LF_HZ), "Modulation hinter den Slots verschiebt sich mit");
    CHECK ((int) p.rawValue (modSlot (2, MD_TARGET)) == 10, "Modulation vor den Slots bleibt");

    // 2) Kette: hinzufuegen, sortieren, speichern, laden
    p.resetToDefaults();
    p.param (G_MODE)->setValueNotifyingHost (p.param (G_MODE)->convertTo0to1 (KICK));
    const int a = p.addFx (0, FX_DIST), b = p.addFx (0, FX_CLIP), c = p.addFx (0, FX_REVERB);
    CHECK (p.fxChain (0) == std::vector<int> ({ a, b, c }), "drei Effekte in Reihenfolge");
    juce::String msg;
    auto r1 = p.renderSound (29, msg);
    p.moveFx (c, 0);
    CHECK (p.fxChain (0) == std::vector<int> ({ c, a, b }), "Hall nach vorn gezogen");
    auto r2 = p.renderSound (29, msg);
    double diff = 0; for (size_t i = 0; i < std::min (r1->l.size(), r2->l.size()); ++i) diff += std::fabs (r1->l[i] - r2->l[i]);
    CHECK (diff > 1.0, "andere Reihenfolge klingt anders");
    p.removeFx (a);
    CHECK (p.fxChain (0) == std::vector<int> ({ c, b }), "Entfernen schliesst die Luecke");
    const int dup = p.duplicateFx (b);
    CHECK (p.fxChain (0).size() == 3 && p.fxChain (0)[2] == dup, "Duplikat steht direkt dahinter");
    juce::MemoryBlock st; p.getStateInformation (st);
    p.resetToDefaults();
    CHECK (p.fxChain (0).empty(), "nach Reset leer");
    p.setStateInformation (st.getData(), (int) st.getSize());
    CHECK (p.fxChain (0) == std::vector<int> ({ c, b, dup }), "Reihenfolge ueberlebt Speichern und Laden");
    for (int i = 0; i < 9; ++i) p.addFx (1, FX_TAPE);
    CHECK ((int) p.fxChain (1).size() == SLOTS_PER_LAYER, "Ebene fasst 6 Effekte");
    // 3) Bild der FX-Seite fuer die Sichtpruefung
    if (auto* shotDir = std::getenv ("TK_SHOT"))
    {
        p.resetToDefaults();
        p.param (G_MODE)->setValueNotifyingHost (p.param (G_MODE)->convertTo0to1 (KICK));
        p.addFx (0, FX_DIST); const int dl = p.addFx (0, FX_DELAY); p.addFx (0, FX_REVERB); p.addFx (0, FX_CLIP);
        std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
        auto* te = dynamic_cast<TekkforgeEditor*> (ed.get());
        if (auto* fnt = std::getenv ("TK_FONT")) ed->getLookAndFeel().setDefaultSansSerifTypefaceName (fnt);
        if (std::getenv ("TK_SYNTH")) { te->showPage (0); te->rebuild(); auto im = ed->createComponentSnapshot (ed->getLocalBounds());
            juce::File f0 (juce::String (shotDir) + "/synth.png"); f0.deleteFile(); juce::FileOutputStream o0 (f0); juce::PNGImageFormat().writeImageToStream (im, o0); }
        te->fxScope = 0; te->selectedSlot = dl; te->showPage (2);
        te->rebuild(); te->tickNow(); te->tickNow();
        auto img = ed->createComponentSnapshot (ed->getLocalBounds());
        juce::File f (juce::String (shotDir) + "/fx_delay.png"); f.deleteFile();
        juce::FileOutputStream os (f); juce::PNGImageFormat().writeImageToStream (img, os);
        te->selectedSlot = p.fxChain (0)[0]; te->showPage (2);
        te->rebuild(); te->tickNow(); te->tickNow();
        auto img2 = ed->createComponentSnapshot (ed->getLocalBounds());
        juce::File f2 (juce::String (shotDir) + "/fx_dist.png"); f2.deleteFile();
        juce::FileOutputStream os2 (f2); juce::PNGImageFormat().writeImageToStream (img2, os2);
        te->fxScope = 2; te->showPage (2);
        te->rebuild(); te->tickNow(); te->tickNow();
        auto img3 = ed->createComponentSnapshot (ed->getLocalBounds());
        juce::File f3 (juce::String (shotDir) + "/fx_empty.png"); f3.deleteFile();
        juce::FileOutputStream os3 (f3); juce::PNGImageFormat().writeImageToStream (img3, os3);
    }
    std::printf ("%s (%d Fehler)\n", fails == 0 ? "alles ok" : "FEHLER", fails);
    return fails == 0 ? 0 : 1;
}
