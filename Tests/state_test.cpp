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

    // 1b) Preset aus 0.5 (16 Regler) und alter 3-Band-EQ aus 0.4
    {
        juce::XmlElement y ("TEKKFORGE"); y.setAttribute ("format", 5);
        const auto ad = [&] (const juce::String& id, double v) { auto* c = y.createNewChildElement ("PARAM"); c->setAttribute ("id", id); c->setAttribute ("value", v); };
        ad ("s0_type", FX_SIDECHAIN); ad ("s0_p1", 2.0 / 3.0);              // Quelle Audio
        ad ("s1_type", FX_PHASER); ad ("s1_p5", 0.4);                       // 6 Stufen
        const int v5S1P5 = SLOT_BASE + 1 * legacy::V5_S_COUNT + S_P1 + 4, v5Lfo = SLOT_BASE + legacy::V5_NUM_SLOTS * legacy::V5_S_COUNT + 1;
        ad ("mod0_target", v5S1P5); ad ("mod1_target", v5Lfo);
        juce::MemoryBlock m5; juce::AudioProcessor::copyXmlToBinary (y, m5);
        p.setStateInformation (m5.getData(), (int) m5.getSize());
        CHECK ((int) std::round (fxReal (fxInfo (FX_SIDECHAIN)[0], p.rawValue (slotParam (0, S_P1)))) == 2, "0.5: Sidechain-Quelle bleibt Audio");
        CHECK ((int) std::round (fxReal (fxInfo (FX_PHASER)[4], p.rawValue (slotParam (1, S_P1 + 4)))) == 6, "0.5: Phaser behaelt 6 Stufen");
        CHECK ((int) p.rawValue (modSlot (0, MD_TARGET)) == slotParam (1, S_P1 + 4), "0.5: Modulation auf FX-Regler bleibt am Regler");
        CHECK ((int) p.rawValue (modSlot (1, MD_TARGET)) == lfoParam (0, LF_HZ), "0.5: Modulation hinter den Slots verschiebt sich mit");

        juce::XmlElement z ("TEKKFORGE"); z.setAttribute ("format", 4);
        const auto az = [&] (const juce::String& id, double v) { auto* c = z.createNewChildElement ("PARAM"); c->setAttribute ("id", id); c->setAttribute ("value", v); };
        az ("s2_type", FX_EQ); az ("s2_p1", 0.75); az ("s2_p3", 0.25); az ("s2_p4", 0.5); az ("s2_p5", 0.5); az ("s2_p6", 0.5);
        juce::MemoryBlock m4; juce::AudioProcessor::copyXmlToBinary (z, m4);
        p.setStateInformation (m4.getData(), (int) m4.getSize());
        const auto eqv = [&] (int k) { return fxReal (fxInfo (FX_EQ)[k], p.rawValue (slotParam (2, S_P1 + k))); };
        CHECK (eqv (0) > 0.5f && (int) eqv (1) == EQ_LOWSHELF && std::fabs (eqv (3) - 12.0f) < 0.2f, "0.4-EQ: Low Shelf +12 dB uebernommen");
        CHECK (eqv (5) > 0.5f && std::fabs (eqv (8) + 12.0f) < 0.2f, "0.4-EQ: Mitte -12 dB uebernommen");
        CHECK (eqv (10) < 0.5f && eqv (25) > 0.5f && (int) eqv (26) == EQ_HIGHSHELF, "0.4-EQ: High Shelf auf Band 6, Rest aus");
    }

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
    // 2b) Rueckgaengig und A/B
    {
        juce::MemoryBlock st0; p.getStateInformation (st0); p.setStateInformation (st0.getData(), (int) st0.getSize());
        auto* drive = p.param (G_MASTER);
        const float before = drive->getValue();
        drive->setValueNotifyingHost (0.123f);
        CHECK (p.undo() && std::fabs (drive->getValue() - before) < 1e-4f, "Rueckgaengig holt den alten Wert");
        CHECK (p.redo() && std::fabs (drive->getValue() - 0.123f) < 1e-3f, "Wiederholen setzt ihn wieder");
        p.abMatch = false;
        p.abSwitch();                                   // nach B, B ist noch eine Kopie
        drive->setValueNotifyingHost (0.9f);
        p.abSwitch();                                   // zurueck nach A
        CHECK (std::fabs (drive->getValue() - 0.123f) < 1e-3f, "A behaelt seinen Stand");
        p.abSwitch();
        CHECK (std::fabs (drive->getValue() - 0.9f) < 1e-3f, "B behaelt seinen Stand");
        p.abSwitch();
    }

    // 2c) MIDI-Learn, Ketten als Datei, Zufall
    {
        p.learnTarget.store (G_MASTER);
        juce::AudioBuffer<float> buf (2, 256); juce::MidiBuffer mid;
        mid.addEvent (juce::MidiMessage::controllerEvent (1, 16, 64), 0);
        p.processBlock (buf, mid);
        CHECK (p.ccMap[16].load() == G_MASTER, "MIDI-Learn merkt sich CC 16");
        mid.clear(); mid.addEvent (juce::MidiMessage::controllerEvent (1, 16, 127), 0); p.processBlock (buf, mid);
        CHECK (std::fabs (p.param (G_MASTER)->getValue() - 1.0f) < 1e-3f, "CC 16 dreht den Regler");
        p.clearCc (G_MASTER);
        p.resetToDefaults();
        const int a1 = p.addFx (0, FX_FORGE), a2 = p.addFx (0, FX_DELAY);
        p.param (slotParam (a2, S_P1))->setValueNotifyingHost (0.77f);
        auto f = juce::File::createTempFile ("tkchain");
        CHECK (p.saveChain (0, f), "Kette gespeichert");
        p.resetToDefaults();
        CHECK (p.loadChain (1, f) && p.fxChain (1).size() == 2, "Kette auf Ebene 1 geladen");
        CHECK ((int) p.rawValue (slotParam (p.fxChain (1)[0], S_TYPE)) == FX_FORGE && std::fabs (p.rawValue (slotParam (p.fxChain (1)[1], S_P1)) - 0.77f) < 1e-3f, "Reihenfolge und Werte stimmen");
        (void) a1;
        p.randomize (0);
        CHECK (! p.fxChain (0).empty(), "Zufall baut eine Master-Kette");
        const float keep = p.param (modeParam (KICK, Y (1, LY_CUT)))->getValue();
        p.randomize (1 << TekkforgeProcessor::RG_LAYER1);
        CHECK (std::fabs (p.param (modeParam (KICK, Y (1, LY_CUT)))->getValue() - keep) < 1e-6f, "gesperrte Ebene bleibt");
    }

    // Eigenes Sample mit "Sample Laenge: Ganz": Laenge drehen schaltet auf Huellkurve
    {
        p.resetToDefaults();
        const auto setR = [&] (int i, float v) { auto* q = p.param (i); q->setValueNotifyingHost (q->convertTo0to1 (v)); };
        const int b = modeParam (KICK, Y (1, 0));
        setR (b + LY_SRC, 1); setR (b + LY_FREE, 1);
        p.freeSwitch.handleUpdateNowIfNeeded();
        const bool before = p.rawValue (b + LY_FREE) > 0.5f;
        setR (b + LY_LEN, 300);
        p.freeSwitch.handleUpdateNowIfNeeded();
        std::printf ("Sample-Laenge vorher %s, nach Laenge drehen %s\n", before ? "Ganz" : "Huellkurve", p.rawValue (b + LY_FREE) > 0.5f ? "Ganz" : "Huellkurve");
        CHECK (before && p.rawValue (b + LY_FREE) < 0.5f, "Laenge drehen schaltet Sample auf Huellkurve");
    }

    // Werks-Presets der Effekte: jeder Wert gueltig und kommt an
    {
        p.resetToDefaults(); int count = 0; bool ok = true;
        for (int t = 1; t < FX_TYPES; ++t)
        {
            const FxP* info = fxInfo (t);
            for (size_t i = 0; i < fxPresets (t).size(); ++i)
            {
                const auto& pr = fxPresets (t)[i];
                for (auto [k, v] : pr.values)
                    if (k < 0 || k >= FX_PARAMS || v < info[k].min - 1e-4f || v > info[k].max + 1e-4f || info[k].label == nullptr)
                    { ok = false; std::printf ("Preset %s: Regler %d Wert %.2f ungueltig\n", pr.name, k, v); }
                const int sl = p.addFx (0, t);
                p.applyFxPreset (sl, t, (int) i);
                for (auto [k, v] : pr.values)
                {
                    const float got = fxReal (info[k], p.param (slotParam (sl, S_P1 + k))->getValue());
                    if (std::fabs (got - v) > 0.02f * (info[k].max - info[k].min) + 1e-3f) { ok = false; std::printf ("Preset %s: Regler %d %.3f statt %.3f\n", pr.name, k, got, v); }
                }
                p.removeFx (sl); ++count;
            }
        }
        std::printf ("Effekt-Presets geprueft: %d\n", count);
        CHECK (ok && count >= 50, "Werks-Presets der Effekte");
    }

    // 3) Bilder der Seiten fuer die Sichtpruefung
    if (auto* shotDir = std::getenv ("TK_SHOT"))
    {
        p.resetToDefaults();
        p.param (G_MODE)->setValueNotifyingHost (p.param (G_MODE)->convertTo0to1 (KICK));
        std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
        auto* te = dynamic_cast<TekkforgeEditor*> (ed.get());
        if (auto* fnt = std::getenv ("TK_FONT")) ed->getLookAndFeel().setDefaultSansSerifTypefaceName (fnt);
        const auto shot = [&] (const char* name, int page)
        {
            te->showPage (page); te->rebuild(); te->tickNow(); te->tickNow();
            auto img = ed->createComponentSnapshot (ed->getLocalBounds());
            juce::File f (juce::String (shotDir) + "/" + name + ".png"); f.deleteFile();
            juce::FileOutputStream os (f); juce::PNGImageFormat().writeImageToStream (img, os);
        };
        const auto setP = [&] (int idx, float real) { auto* q = p.param (idx); q->setValueNotifyingHost (q->convertTo0to1 (real)); };
        const auto setFx = [&] (int slot, int k, float real) { setP (slotParam (slot, S_P1 + k), fxNorm (fxInfo ((int) p.rawValue (slotParam (slot, S_TYPE)))[k], real)); };
        p.addFx (0, FX_DIST); const int dl = p.addFx (0, FX_DELAY);
        const int eq = p.addFx (0, FX_EQ), fo = p.addFx (0, FX_FORGE), sh = p.addFx (0, FX_SHAPER), sc = p.addFx (0, FX_SIDECHAIN);
        te->fxScope = 0;
        te->selectedSlot = dl; shot ("fx_delay", 2);
        setFx (eq, 0, 1); setFx (eq, 3, -6); setFx (eq, 5, 1); setFx (eq, 7, 400); setFx (eq, 8, 5); setFx (eq, 9, 2);
        te->selectedSlot = eq; te->fxBand = 1; shot ("fx_eq", 2);
        te->selectedSlot = fo; te->fxBand = 0; shot ("fx_forge", 2);
        setFx (sh, 1, 9); te->selectedSlot = sh; shot ("fx_shaper_kurve", 2);
        setFx (sh, 6, 1); te->selectedSlot = sh; shot ("fx_shaper", 2);
        {
            const int ds = (int) p.fxChain (0)[0]; setFx (ds, 1, 12); setFx (ds, 0, 18); setFx (ds, 8, 1); te->selectedSlot = ds; shot ("fx_dist", 2);
            const int cl = p.addFx (0, FX_CLIP); setFx (cl, 0, 12); setFx (cl, 7, 3); te->selectedSlot = cl; shot ("fx_clip", 2);
            const int de = p.addFx (0, FX_DESTRUCTOR); setFx (de, 6, 1); te->selectedSlot = de; shot ("fx_destructor", 2);
        }
        setFx (sc, 6, 1); te->selectedSlot = sc; shot ("fx_sidechain", 2);
        setP (eqParam (0, 0, E_ON), 1); setP (eqParam (0, 1, E_ON), 1); setP (eqParam (0, 1, E_GAIN), 8);
        te->eqScope = 0; te->eqBand = 1; shot ("eq_page", 6);
        p.shapeFromClassic (KICK, 0, 0); p.envShapes[(size_t) envShapeIndex (KICK, 0, 0)].on = 1; p.roll.on = 1;
        te->phaseResult = p.phaseCheck (KICK, 0, 1);
        std::printf ("Phasen-Check Standard-Kick: %.2f\n", te->phaseResult);
        te->kickLayer = 0; shot ("kick_page", 7);
        p.savePresetFile (p.presetFolder().getChildFile ("Test Hardtekk.tkf"));
        shot ("presets_neu", 5);
        for (const auto& [nm, th, pg] : std::vector<std::tuple<const char*, int, int>> { { "live_darkmatter", 8, 0 }, { "live_nordlicht", 9, 3 }, { "live_neon", 12, 7 }, { "designer", 10, 8 }, { "presets", 8, 5 } })
        {
            te->selectTheme (th);
            for (int k = 0; k < 20; ++k) te->tickNow();
            shot (nm, pg);
        }
        te->selectTheme (0);
        p.prepareToPlay (44100, 512);
        const auto play = [&] (int blocks)
        {
            // Kicks im Viertel spielen, nach jedem Block die Anzeige weiterlaufen lassen
            juce::AudioBuffer<float> buf (2, 512);
            for (int bI = 0; bI < blocks; ++bI)
            {
                juce::MidiBuffer midi; if (bI % 20 == 0) midi.addEvent (juce::MidiMessage::noteOn (1, 33, (juce::uint8) 120), 0);
                if (bI % 20 == 12) midi.addEvent (juce::MidiMessage::noteOff (1, 33), 0);
                buf.clear(); p.processBlock (buf, midi); te->tickNow();
            }
        };
        const auto liveShot = [&] (const char* nm) { te->showPage (2); te->rebuild(); play (62);
            auto img = ed->createComponentSnapshot (ed->getLocalBounds());
            juce::File f (juce::String (shotDir) + "/" + nm + ".png"); f.deleteFile(); juce::FileOutputStream os (f); juce::PNGImageFormat().writeImageToStream (img, os); };
        for (const auto& [nm, ty] : std::vector<std::pair<const char*, int>> { { "fx_resonator", FX_RESONATOR }, { "fx_limiter", FX_LIMITER }, { "fx_utility", FX_UTILITY },
                                                                              { "fx_comp", FX_COMP }, { "fx_ott", FX_OTT }, { "fx_transient", FX_TRANSIENT }, { "fx_dimension", FX_DIMENSION } })
        {
            const int sl = p.addFx (1, ty); te->fxScope = 1; te->selectedSlot = sl;
            if (ty == FX_RESONATOR) setFx (sl, 2, 3);
            if (ty == FX_LIMITER) setFx (sl, 0, 10);
            if (ty == FX_COMP) p.applyFxPreset (sl, FX_COMP, 3);
            if (ty == FX_OTT) setFx (sl, 0, 0.8f);
            if (ty == FX_UTILITY) setFx (sl, 2, 1.6f);
            liveShot (nm);
            p.removeFx (sl);
        }
        { const int fl = p.addFx (1, FX_FILTER); setFx (fl, 0, 7); setFx (fl, 1, 600); setFx (fl, 2, 0.85f); te->fxScope = 1; te->selectedSlot = fl; shot ("fx_ladder", 2);
          setFx (fl, 0, 8); shot ("fx_comb", 2); setFx (fl, 0, 10); setFx (fl, 10, 1.5f); shot ("fx_formant", 2); p.removeFx (fl); }
        { te->fxBrowser = true; shot ("fx_browser", 2); te->fxBrowser = false; }
        for (const auto& [nm, ty] : std::vector<std::pair<const char*, int>> { { "fx_chorus", FX_CHORUS }, { "fx_flanger", FX_FLANGER }, { "fx_phaser", FX_PHASER }, { "fx_reverb", FX_REVERB },
                                                                              { "fx_tape", FX_TAPE }, { "fx_gate2", FX_GATE }, { "fx_shift", FX_SHIFT }, { "fx_ring", FX_RING }, { "fx_rumble", FX_RUMBLE } })
        {
            const int sl = p.addFx (1, ty); te->fxScope = 1; te->selectedSlot = sl;
            if (ty == FX_CHORUS) setFx (sl, 8, 3);
            if (ty == FX_TAPE) { setFx (sl, 8, 4); setFx (sl, 0, 0.8f); }
            if (ty == FX_SHIFT) setFx (sl, 0, 120);
            shot (nm, 2); p.removeFx (sl);
        }
        const int gt = p.addFx (1, FX_GATE); setFx (gt, 0, 6); te->fxScope = 1; te->selectedSlot = gt; shot ("fx_gate", 2);
    }
    std::printf ("%s (%d Fehler)\n", fails == 0 ? "alles ok" : "FEHLER", fails);
    return fails == 0 ? 0 : 1;
}
