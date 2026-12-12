#include "PluginEditor.h"
#include "ui/GuideData.h"
#include "ui/Themes.h"
#include "ui/Live.h"
#include "dsp/SampleAnalysis.h"
#include "dsp/KickAnalysis.h"
#include "dsp/KickMatch.h"
#include <thread>
#include <mutex>
using namespace tk;
using juce::Colour; using juce::Graphics; using juce::Rectangle; using juce::String; using juce::Path;

// ---------------- Farben und Schrift ---------------------------------------
namespace theme
{
    /** Ein Design: 12 Farben plus Live-Hintergrund. Reihenfolge der Farben wie in slotName. */
    struct Pal { juce::uint32 c[12] {}; tk::LiveDef live {}; };
    constexpr int NUM_SLOTS = 12;
    inline const char* slotName (int i)
    {
        static const char* n[NUM_SLOTS] = { "Hintergrund", "Flächen", "Vertiefungen", "Linien", "Schrift", "Schrift leise", "Warnung",
                                            "Akzent Melo", "Akzent Stab", "Akzent Topkick", "Akzent Kickbass", "Akzent Kick" };
        return n[juce::jlimit (0, NUM_SLOTS - 1, i)];
    }
    inline Colour plate, plateHi, well, line, ink, dim, hot;
    inline Colour accents[5];
    inline int current = -1;                      // fertiges Design, -1 = eigenes Design
    inline juce::String currentName;              // Name des eigenen Designs
    inline Pal pal;
    inline int version = 0;                       // zaehlt jede Farbaenderung, die Fenster bauen dann neu
    inline int liveFps = 30;
    inline float uiScale = 1.0f;                  // Fenstergroesse: 0.75 bis 1.25                      // 0 = Hintergrund steht still (spart Rechenzeit), 15 oder 30
    inline juce::File baseDir() { return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Tekkforge"); }
    inline juce::File choiceFile() { return baseDir().getChildFile ("design.txt"); }
    inline juce::File userDir() { auto d = baseDir().getChildFile ("Designs"); d.createDirectory(); return d; }
    inline Pal fromDef (const tk::ThemeDef& t)
    {
        Pal p; const juce::uint32 v[7] = { t.plate, t.plateHi, t.well, t.line, t.ink, t.dim, t.hot };
        for (int i = 0; i < 7; ++i) p.c[i] = v[i];
        for (int a = 0; a < 5; ++a) p.c[7 + a] = t.accent[a];
        p.live = t.live; return p;
    }
    inline void applyPal (const Pal& p)
    {
        pal = p;
        plate = Colour (p.c[0]); plateHi = Colour (p.c[1]); well = Colour (p.c[2]); line = Colour (p.c[3]);
        ink = Colour (p.c[4]); dim = Colour (p.c[5]); hot = Colour (p.c[6]);
        for (int a = 0; a < 5; ++a) accents[a] = Colour (p.c[7 + a]);
        ++version;
    }
    inline void apply (int i)
    {
        i = juce::jlimit (0, NUM_THEMES - 1, i);
        current = i; currentName = {};
        applyPal (fromDef (themeDef (i)));
    }
    // Eigene Designs: eine kleine XML-Datei je Design im Ordner Designs
    inline std::unique_ptr<juce::XmlElement> toXml (const Pal& p, const juce::String& name)
    {
        auto x = std::make_unique<juce::XmlElement> ("TKDESIGN");
        x->setAttribute ("name", name);
        for (int i = 0; i < NUM_SLOTS; ++i) x->setAttribute ("c" + juce::String (i), juce::String::toHexString ((int) p.c[i]).paddedLeft ('0', 8));
        x->setAttribute ("style", p.live.style); x->setAttribute ("speed", p.live.speed); x->setAttribute ("react", p.live.react);
        x->setAttribute ("amount", p.live.amount); x->setAttribute ("seed", p.live.seed);
        return x;
    }
    inline bool fromXml (const juce::XmlElement& x, Pal& p, juce::String& name)
    {
        if (! x.hasTagName ("TKDESIGN")) return false;
        name = x.getStringAttribute ("name");
        for (int i = 0; i < NUM_SLOTS; ++i) p.c[i] = (juce::uint32) x.getStringAttribute ("c" + juce::String (i), "ff000000").getHexValue64();
        p.live.style = juce::jlimit (0, tk::live::NUM_STYLES - 1, x.getIntAttribute ("style", 0));
        p.live.speed = (float) x.getDoubleAttribute ("speed", 1.0); p.live.react = (float) x.getDoubleAttribute ("react", 0.7);
        p.live.amount = (float) x.getDoubleAttribute ("amount", 0.55); p.live.seed = x.getIntAttribute ("seed", 7);
        return true;
    }
    inline juce::File userFile (const juce::String& name) { return userDir().getChildFile (juce::File::createLegalFileName (name) + ".tkdesign"); }
    inline juce::Array<juce::File> userFiles() { auto a = userDir().findChildFiles (juce::File::findFiles, false, "*.tkdesign"); a.sort(); return a; }
    inline bool saveUser (const Pal& p, const juce::String& name) { auto x = toXml (p, name); return x->writeTo (userFile (name)); }
    inline bool applyUser (const juce::File& f)
    {
        auto x = juce::XmlDocument::parse (f); Pal p; juce::String n;
        if (x == nullptr || ! fromXml (*x, p, n)) return false;
        current = -1; currentName = n.isNotEmpty() ? n : f.getFileNameWithoutExtension();
        applyPal (p); return true;
    }
    inline void saveChoice()
    {
        choiceFile().getParentDirectory().createDirectory();
        choiceFile().replaceWithText ((current >= 0 ? "b:" + juce::String (current) : "u:" + currentName) + "\nfps:" + juce::String (liveFps) + "\nscale:" + juce::String (uiScale, 2));
    }
    inline void loadChoice()
    {
        if (version > 0) return;                  // gilt fuer alle offenen Instanzen
        const auto lines = juce::StringArray::fromLines (choiceFile().loadFileAsString());
        const auto first = lines[0].trim();
        for (auto& l : lines) if (l.startsWith ("fps:")) liveFps = juce::jlimit (0, 30, l.substring (4).getIntValue());
        for (auto& l : lines) if (l.startsWith ("scale:")) uiScale = juce::jlimit (0.75f, 1.25f, l.substring (6).getFloatValue());
        if (first.startsWith ("u:") && applyUser (userFile (first.substring (2)))) return;
        apply (first.startsWith ("b:") ? first.substring (2).getIntValue() : first.getIntValue());
    }
    inline Colour accent (int mode) { static const int map[3] = { 0, 1, 4 }; return accents[map[juce::jlimit (0, 2, mode)]]; }
    inline juce::Font font (float h, bool bold = false)
    {
        return juce::Font (juce::FontOptions (h, bold ? juce::Font::bold : juce::Font::plain));
    }
    /** WCAG-Kontrast zweier Farben, ab 4.5 gut lesbar */
    inline float contrast (Colour a, Colour b)
    {
        const auto lum = [] (Colour c)
        {
            const auto ch = [] (float v) { return v <= 0.03928f ? v / 12.92f : std::pow ((v + 0.055f) / 1.055f, 2.4f); };
            return 0.2126f * ch (c.getFloatRed()) + 0.7152f * ch (c.getFloatGreen()) + 0.0722f * ch (c.getFloatBlue());
        };
        const float x = lum (a), y = lum (b);
        return (juce::jmax (x, y) + 0.05f) / (juce::jmin (x, y) + 0.05f);
    }
}
static String U (const char* s) { return String::fromUTF8 (s); }
static String U (const std::string& s) { return String::fromUTF8 (s.c_str()); }

static String noteName (int note)
{
    static const char* n[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    return String (n[note % 12]) + String (note / 12);     // Schreibweise wie in FL Studio: Note 60 = C5
}

struct Ed { TekkforgeEditor& e; TekkforgeProcessor& p; int mode; Colour acc; };

class TkLook : public juce::LookAndFeel_V4
{
public:
    TkLook() { setDefaultSansSerifTypefaceName ("Bahnschrift"); }
    Colour accent = theme::accent (2);

    /** Farben fuer Menues, Tooltips und Laufleisten aus dem aktuellen Design */
    void refresh()
    {
        setColour (juce::PopupMenu::backgroundColourId, theme::plate);
        setColour (juce::PopupMenu::textColourId, theme::ink);
        setColour (juce::PopupMenu::headerTextColourId, theme::dim);
        setColour (juce::PopupMenu::highlightedBackgroundColourId, accent.withAlpha (0.32f));
        setColour (juce::PopupMenu::highlightedTextColourId, theme::ink);
        setColour (juce::TooltipWindow::backgroundColourId, theme::plate);
        setColour (juce::TooltipWindow::textColourId, theme::ink);
        setColour (juce::TooltipWindow::outlineColourId, theme::line);
        setColour (juce::ScrollBar::thumbColourId, theme::line);
        setColour (juce::TextEditor::highlightColourId, accent.withAlpha (0.35f));
        setColour (juce::CaretComponent::caretColourId, accent);
    }

    // Neuer Look: Regler mit leuchtendem Bogen und plastischem Knopf
    void drawRotarySlider (Graphics& g, int x, int y, int w, int h, float pos, float a0, float a1, juce::Slider& s) override
    {
        const auto b = Rectangle<int> (x, y, w, h).toFloat().reduced (3.0f);
        const float r = juce::jmin (b.getWidth(), b.getHeight()) * 0.5f;
        const auto c = b.getCentre();
        const float ang = a0 + pos * (a1 - a0);
        const auto arc = [&] (float from, float to, float rad, float t, Colour col)
        {
            Path p; p.addCentredArc (c.x, c.y, rad, rad, 0, from, to, true);
            g.setColour (col); g.strokePath (p, juce::PathStrokeType (t, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        };
        arc (a0, a1, r - 2, 3.0f, theme::well.brighter (0.05f));
        if (pos > 0.002f)
        {
            arc (a0, ang, r - 2, 8.0f, accent.withAlpha (0.16f));                 // Leuchten
            arc (a0, ang, r - 2, 3.5f, accent);
        }
        // Knopf: Schatten, Verlauf von oben links, feiner Rand
        const float kr = r - 8.0f;
        g.setColour (Colour (0x66000000)); g.fillEllipse (c.x - kr, c.y - kr + 2.0f, kr * 2, kr * 2);
        g.setGradientFill (juce::ColourGradient (theme::plateHi.brighter (0.28f), c.x - kr * 0.6f, c.y - kr * 0.7f, theme::plate.darker (0.25f), c.x + kr * 0.7f, c.y + kr, true));
        g.fillEllipse (c.x - kr, c.y - kr, kr * 2, kr * 2);
        g.setColour (Colour (0x16ffffff)); g.drawEllipse (c.x - kr + 0.5f, c.y - kr + 0.5f, kr * 2 - 1, kr * 2 - 1, 1.0f);
        // Zeiger mit Punkt in der Akzentfarbe
        const float sx = std::sin (ang), cy = -std::cos (ang);
        g.setColour (theme::ink.withAlpha (0.9f));
        g.drawLine (c.x + sx * kr * 0.25f, c.y + cy * kr * 0.25f, c.x + sx * (kr - 3.0f), c.y + cy * (kr - 3.0f), 2.4f);
        g.setColour (accent); g.fillEllipse (c.x + sx * (kr - 3.0f) - 2.2f, c.y + cy * (kr - 3.0f) - 2.2f, 4.4f, 4.4f);

        const float range = (float) s.getProperties().getWithDefault ("range", -1.0f);
        if (range >= 0.0f) arc (ang, a0 + range * (a1 - a0), r - 2, 3.5f, theme::ink.withAlpha (0.45f));
        const float mod = (float) s.getProperties().getWithDefault ("mod", -1.0f);
        if (mod >= 0.0f) { const float m = a0 + mod * (a1 - a0); g.setColour (theme::ink); g.fillEllipse (c.x + (r - 2) * std::sin (m) - 2.5f, c.y - (r - 2) * std::cos (m) - 2.5f, 5.0f, 5.0f); }
    }
    // Knoepfe: weicher Verlauf, feine Kante, kraeftige Farben leuchten leicht
    void drawButtonBackground (Graphics& g, juce::Button& b, const Colour& bg, bool over, bool down) override
    {
        auto r = b.getLocalBounds().toFloat().reduced (0.5f);
        Colour base = bg;
        if (! b.isEnabled()) base = base.withMultipliedAlpha (0.5f);
        if (down) base = base.darker (0.15f); else if (over) base = base.brighter (0.1f);
        const bool strong = base.getSaturation() > 0.35f && base.getBrightness() > 0.4f;
        if (strong) { g.setColour (base.withAlpha (0.22f)); g.fillRoundedRectangle (r.expanded (1.5f), 9.0f); }
        g.setGradientFill (juce::ColourGradient (base.brighter (0.1f), 0, r.getY(), base.darker (0.12f), 0, r.getBottom(), false));
        g.fillRoundedRectangle (r, 7.0f);
        g.setColour (Colour (0xffffffff).withAlpha (strong ? 0.2f : 0.06f));
        g.fillRoundedRectangle (r.reduced (6.0f, 0).withHeight (1.0f).translated (0, 1.0f), 0.5f);
        g.setColour (b.findColour (juce::ComboBox::outlineColourId).withAlpha (over ? 0.95f : 0.55f));
        g.drawRoundedRectangle (r, 7.0f, 1.0f);
    }
    juce::Font getTextButtonFont (juce::TextButton&, int h) override { return theme::font (juce::jlimit (12.5f, 15.0f, (float) h * 0.48f)); }
    void drawLinearSlider (Graphics& g, int x, int y, int w, int h, float pos, float, float, juce::Slider::SliderStyle st, juce::Slider& s) override
    {
        if (st != juce::Slider::LinearHorizontal) { LookAndFeel_V4::drawLinearSlider (g, x, y, w, h, pos, 0, 0, st, s); return; }
        const float cy = (float) y + (float) h * 0.5f;
        Rectangle<float> track ((float) x, cy - 2.5f, (float) w, 5.0f);
        g.setColour (theme::well); g.fillRoundedRectangle (track, 2.5f);
        g.setColour (accent); g.fillRoundedRectangle (track.withRight (pos), 2.5f);
        g.setColour (accent.withAlpha (0.25f)); g.fillEllipse (pos - 10.0f, cy - 10.0f, 20.0f, 20.0f);
        g.setColour (theme::ink); g.fillEllipse (pos - 6.5f, cy - 6.5f, 13.0f, 13.0f);
        g.setColour (accent); g.drawEllipse (pos - 6.5f, cy - 6.5f, 13.0f, 13.0f, 2.0f);
    }
    void drawPopupMenuBackground (Graphics& g, int w, int h) override
    {
        g.fillAll (theme::plate);
        g.setColour (theme::line); g.drawRect (0, 0, w, h, 1);
    }
};

// Wertzugriff mit Gesten, damit FL Studio Bewegungen als Automation aufnehmen kann
struct PRef
{
    juce::RangedAudioParameter* p = nullptr;
    float norm() const { return p->getValue(); }
    float real() const { return p->convertFrom0to1 (p->getValue()); }
    void setNorm (float n) { p->setValueNotifyingHost (juce::jlimit (0.0f, 1.0f, n)); }
    void setReal (float v) { setNorm (p->convertTo0to1 (v)); }
    void begin() { p->beginChangeGesture(); }
    void end() { p->endChangeGesture(); }
};

// ---------------- Grundbausteine -------------------------------------------
class Ticking : public juce::Component
{
public:
    virtual void tick() { for (auto* c : getChildren()) if (auto* t = dynamic_cast<Ticking*> (c)) t->tick(); }
};

/** Kleiner Punkt am Regler fuer eine Verbindung: Ziehen stellt die Staerke ein, Rechtsklick entfernt sie. */
class ModDot : public juce::Component
{
public:
    ModDot (Ed& ed, int slotIndex, std::function<void (const String&)> show) : d (ed), slot (slotIndex), report (std::move (show)) {}
    PRef amount() const { return { d.p.param (modSlot (slot, MD_AMOUNT)) }; }
    void paint (Graphics& g) override
    {
        auto b = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (d.acc); g.fillEllipse (b);
        g.setColour (theme::ink); g.drawEllipse (b, 1.0f);
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu()) { d.p.disconnect (slot); return; }
        amount().begin(); start = amount().norm(); mouseDrag (e);
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu()) return;
        amount().setNorm (start - (float) e.getDistanceFromDragStartY() / 160.0f);
        report (U (sourceName ((int) d.p.rawValue (modSlot (slot, MD_SOURCE)))) + " " + String (amount().real(), 2));
    }
    void mouseUp (const juce::MouseEvent& e) override { if (! e.mods.isPopupMenu()) { amount().end(); report ({}); } }
    juce::MouseCursor getMouseCursor() override { return juce::MouseCursor::UpDownResizeCursor; }
private:
    Ed& d; int slot; float start = 0; std::function<void (const String&)> report;
};

/** Regler-Slider, der Rechtsklick nicht als Drehen nimmt, sondern ein Menue oeffnet */
struct KSlider : juce::Slider
{
    std::function<void()> onRight;
    void mouseDown (const juce::MouseEvent& e) override { if (e.mods.isPopupMenu()) { if (onRight) onRight(); return; } juce::Slider::mouseDown (e); }
    void mouseDrag (const juce::MouseEvent& e) override { if (! e.mods.isPopupMenu()) juce::Slider::mouseDrag (e); }
    void mouseUp (const juce::MouseEvent& e) override { if (! e.mods.isPopupMenu()) juce::Slider::mouseUp (e); }
};
class Knob : public Ticking, public juce::DragAndDropTarget
{
public:
    Knob (Ed& ed, int index, String title) : d (ed), idx (index), name (std::move (title))
    {
        s.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        s.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
        s.setRotaryParameters (juce::degreesToRadians (-135.0f) + juce::MathConstants<float>::twoPi,
                               juce::degreesToRadians (135.0f) + juce::MathConstants<float>::twoPi, true);
        s.setMouseDragSensitivity (160);
        addAndMakeVisible (s);
        auto* p = d.p.param (idx);
        att = std::make_unique<juce::SliderParameterAttachment> (*p, s, nullptr);
        s.setDoubleClickReturnValue (true, p->convertFrom0to1 (p->getDefaultValue()));
        s.onRight = [this] { menu(); };
    }
    void menu()
    {
        juce::PopupMenu m;
        const int cc = d.p.ccFor (idx);
        m.addItem (1, d.p.learnTarget.load() == idx ? U ("MIDI-Learn abbrechen") : U ("MIDI-Learn: Regler am Controller bewegen"));
        if (cc >= 0) m.addItem (2, U ("MIDI-Zuweisung löschen (CC ") + String (cc) + ")");
        m.addSeparator();
        m.addItem (3, U ("Auf Standard zurücksetzen"));
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this), [sp = SafePointer<Knob> (this)] (int r)
        {
            if (sp == nullptr) return;
            auto& p = sp->d.p;
            if (r == 1) p.learnTarget.store (p.learnTarget.load() == sp->idx ? -1 : sp->idx);
            if (r == 2) p.clearCc (sp->idx);
            if (r == 3) { auto* q = p.param (sp->idx); q->beginChangeGesture(); q->setValueNotifyingHost (q->getDefaultValue()); q->endChangeGesture(); }
            sp->repaint();
        });
    }
    void resized() override
    {
        auto b = getLocalBounds().removeFromTop (getHeight() - 30); const int z = juce::jmin (46, b.getHeight());
        s.setBounds (b.withSizeKeepingCentre (z, z));
        layoutDots();
    }
    void layoutDots()
    {
        for (size_t i = 0; i < dots.size(); ++i) dots[i]->setBounds (getWidth() - 12, 1 + (int) i * 12, 11, 11);
    }
    void paint (Graphics& g) override
    {
        auto b = getLocalBounds().removeFromBottom (30);
        g.setColour (theme::dim); g.setFont (theme::font (12.0f));
        g.drawFittedText (name, b.removeFromTop (14), juce::Justification::centred, 1, 0.7f);
        g.setColour (override_.isNotEmpty() ? d.acc : theme::ink); g.setFont (theme::font (12.0f));
        g.drawFittedText (override_.isNotEmpty() ? override_ : shown, b, juce::Justification::centred, 1, 0.7f);
        if (ccShown >= 0) { g.setColour (d.acc); g.setFont (theme::font (10.0f, true)); g.drawText ("CC" + String (ccShown), 0, 0, 34, 12, juce::Justification::centredLeft, false); }
    }
    void tick() override
    {
        if (const int v = d.p.ccVersion.load(); v != ccSeen) { ccSeen = v; ccShown = d.p.ccFor (idx); repaint(); }
        if (const bool l = d.p.learnTarget.load() == idx; l != learning) { learning = l; repaint(); }
        auto* p = d.p.param (idx);
        const String raw = p->getCurrentValueAsText(), tail = raw.fromFirstOccurrenceOf (name + " ", false, false);
        const String v = tail.isNotEmpty() ? tail : raw;
        if (v != shown) { shown = v; repaint(); }

        // Verbindungen dieses Reglers
        std::vector<int> now; float sum = 0;
        for (int m = 0; m < NUM_MODS; ++m)
            if ((int) d.p.rawValue (modSlot (m, MD_TARGET)) == idx) { now.push_back (m); sum += d.p.rawValue (modSlot (m, MD_AMOUNT)); }
        if (now != slots)
        {
            slots = now; dots.clear();
            for (int m : slots)
            {
                auto dot = std::make_unique<ModDot> (d, m, [this] (const String& t) { override_ = t; repaint(); });
                addAndMakeVisible (*dot); dots.push_back (std::move (dot));
            }
            layoutDots();
        }
        const float range = slots.empty() ? -1.0f : juce::jlimit (0.0f, 1.0f, p->getValue() + sum);
        const float mod = slots.empty() ? -1.0f : d.p.modView[(size_t) idx].load (std::memory_order_relaxed);
        if (std::fabs (range - lastRange) > 0.002f || std::fabs (mod - lastMod) > 0.002f)
        {
            lastRange = range; lastMod = mod;
            s.getProperties().set ("range", range); s.getProperties().set ("mod", mod); s.repaint();
        }
    }
    bool isInterestedInDragSource (const SourceDetails& e) override { return e.description.toString().startsWith ("tkmod:"); }
    void itemDragEnter (const SourceDetails&) override { dropHover = true; repaint(); }
    void itemDragExit (const SourceDetails&) override { dropHover = false; repaint(); }
    void itemDropped (const SourceDetails& e) override
    {
        dropHover = false; repaint();
        d.p.connect (e.description.toString().fromFirstOccurrenceOf (":", false, false).getIntValue(), idx);
    }
    void paintOverChildren (Graphics& g) override
    {
        if (dropHover || learning) { g.setColour (learning ? theme::hot : d.acc); g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (1.0f), 6.0f, 2.0f); }
    }
    KSlider s;
private:
    int ccSeen = -1, ccShown = -1; bool learning = false;
    Ed& d; int idx; String name, shown, override_; float lastMod = -2.0f, lastRange = -2.0f; bool dropHover = false;
    std::unique_ptr<juce::SliderParameterAttachment> att;
    std::vector<int> slots; std::vector<std::unique_ptr<ModDot>> dots;
};

/** Knopfleiste fuer Auswahl-Parameter, zeigt alle Optionen gleichzeitig. */
class Strip : public Ticking
{
public:
    Strip (Ed& ed, int index, int cols = 0) : d (ed), ref { ed.p.param (index) }, columns (cols)
    {
        auto* c = dynamic_cast<juce::AudioParameterChoice*> (ref.p);
        items = c->choices;
    }
    int cell (juce::Point<int> pt) const
    {
        const int cols = columns > 0 ? columns : items.size(), rows = (items.size() + cols - 1) / cols;
        const int cx = juce::jlimit (0, cols - 1, pt.x * cols / juce::jmax (1, getWidth()));
        const int cy = juce::jlimit (0, rows - 1, pt.y * rows / juce::jmax (1, getHeight()));
        return juce::jmin (items.size() - 1, cy * cols + cx);
    }
    void paint (Graphics& g) override
    {
        const int cols = columns > 0 ? columns : items.size(), rows = (items.size() + cols - 1) / cols;
        const float w = (float) getWidth() / (float) cols, h = (float) getHeight() / (float) rows;
        const int cur = (int) ref.real();
        for (int i = 0; i < items.size(); ++i)
        {
            Rectangle<float> r ((float) (i % cols) * w, (float) (i / cols) * h, w, h); r.reduce (1.5f, 1.5f);
            g.setColour (i == cur ? d.acc : theme::well); g.fillRoundedRectangle (r, 4.0f);
            g.setColour (i == cur ? theme::well : theme::ink); g.setFont (theme::font (12.5f, i == cur));
            g.drawFittedText (items[i], r.toNearestInt().reduced (2, 0), juce::Justification::centred, 1, 0.75f);
        }
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        ref.begin(); ref.setReal ((float) cell (e.getPosition())); ref.end(); repaint();
    }
    void tick() override { const int v = (int) ref.real(); if (v != last) { last = v; repaint(); } }
private:
    Ed& d; PRef ref; int columns, last = -1; juce::StringArray items;
};

/** Auswahl mit vielen Eintraegen: Klick oeffnet die Liste, Pfeile und Mausrad schalten durch. */
class ChoiceBtn : public Ticking
{
public:
    ChoiceBtn (Ed& ed, int index, std::function<String (int)> groupOf = {}) : d (ed), ref { ed.p.param (index) }, group (std::move (groupOf))
    {
        items = dynamic_cast<juce::AudioParameterChoice*> (ref.p)->choices;
    }
    void step (int by) { const int n = juce::jlimit (0, items.size() - 1, (int) ref.real() + by); ref.begin(); ref.setReal ((float) n); ref.end(); repaint(); }
    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (1.0f);
        g.setColour (theme::well); g.fillRoundedRectangle (r, 4.0f);
        g.setColour (theme::dim); g.setFont (theme::font (13.0f, true));
        g.drawText ("<", r.removeFromLeft (16.0f), juce::Justification::centred, false);
        g.drawText (">", r.removeFromRight (16.0f), juce::Justification::centred, false);
        g.setColour (d.acc); g.setFont (theme::font (12.5f, true));
        g.drawFittedText (items[(int) ref.real()], r.toNearestInt(), juce::Justification::centred, 1, 0.75f);
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (e.x < 17) { step (-1); return; }
        if (e.x > getWidth() - 17) { step (1); return; }
        const int cur = (int) ref.real();
        juce::PopupMenu menu;
        if (group)
        {
            String open; juce::PopupMenu sub;
            for (int i = 0; i < items.size(); ++i)
            {
                if (group (i) != open) { if (open.isNotEmpty()) menu.addSubMenu (open, sub); sub = {}; open = group (i); }
                sub.addItem (i + 1, items[i], true, i == cur);
            }
            menu.addSubMenu (open, sub);
        }
        else for (int i = 0; i < items.size(); ++i) menu.addItem (i + 1, items[i], true, i == cur);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this),
                            [sp = SafePointer<ChoiceBtn> (this)] (int r) { if (sp != nullptr && r > 0) { sp->ref.begin(); sp->ref.setReal ((float) (r - 1)); sp->ref.end(); sp->repaint(); } });
    }
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& w) override { if (w.deltaY != 0) step (w.deltaY > 0 ? -1 : 1); }
    void tick() override { const int v = (int) ref.real(); if (v != last) { last = v; repaint(); } }
private:
    Ed& d; PRef ref; std::function<String (int)> group; juce::StringArray items; int last = -1;
};

/** Laedt einen fertigen Charakter in die Ebene. */
class PatchBtn : public Ticking
{
public:
    PatchBtn (Ed& ed, int layerIndex) : d (ed), l (layerIndex) {}
    /** Kategorie, die zur Ebene passt, steht oben */
    int nativeGroup() const { return d.mode == KICK && l == 0 ? 2 : 1; }
    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (1.0f);
        g.setColour (d.acc); g.fillRoundedRectangle (r, 4.0f);
        g.setColour (theme::well); g.setFont (theme::font (12.5f, true));
        g.drawFittedText (U ("Charakter laden"), r.toNearestInt(), juce::Justification::centred, 1, 0.75f);
    }
    void mouseDown (const juce::MouseEvent&) override
    {
        juce::PopupMenu menu; const auto& gs = patchGroups();
        std::vector<int> order { nativeGroup() }; for (int i = 0; i < (int) gs.size(); ++i) if (i != nativeGroup()) order.push_back (i);
        for (int gi : order)
        {
            const auto& p = gs[(size_t) gi].list();
            menu.addSectionHeader (U (gs[(size_t) gi].name));
            for (int i = 0; i < (int) p.size(); ++i) menu.addItem (gi * 100 + i + 1, U (p[(size_t) i].name));
        }
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this), [sp = SafePointer<PatchBtn> (this)] (int r)
        {
            if (sp == nullptr || r <= 0) return;
            const auto& list = patchGroups()[(size_t) (r / 100)].list();
            const int idx = r % 100 - 1;
            if (idx < 0 || idx >= (int) list.size()) return;
            for (const auto& e : patchValues (list[(size_t) idx]))
            {
                PRef x { sp->d.p.param (modeParam (sp->d.mode, Y (sp->l, e.first))) };
                x.begin(); x.setReal (e.second); x.end();
            }
        });
    }
private:
    Ed& d; int l;
};

/** Anzeigefenster: wiederholt nur, wenn sich ein beobachteter Wert geaendert hat. */
class Disp : public Ticking
{
public:
    Disp (Ed& ed, std::vector<int> watch) : d (ed), watched (std::move (watch)) {}
    void tick() override
    {
        float sum = 0; for (int i = 0; i < (int) watched.size(); ++i) sum += d.p.param (watched[(size_t) i])->getValue() * (float) (i + 1);
        if (sum != lastSum) { lastSum = sum; repaint(); }
    }
    void paint (Graphics& g) override
    {
        auto b = getLocalBounds().toFloat();
        g.setColour (theme::well); g.fillRoundedRectangle (b, 6.0f);
        { Graphics::ScopedSaveState ss (g); g.reduceClipRegion (getLocalBounds().reduced (1)); draw (g, b.reduced (6.0f)); }
    }
    virtual void draw (Graphics&, Rectangle<float>) = 0;
protected:
    float val (int mp) const { return d.p.rawValue (modeParam (d.mode, mp)); }
    PRef ref (int mp) const { return { d.p.param (modeParam (d.mode, mp)) }; }
    void stroke (Graphics& g, const Path& p, float t = 2.0f) const
    {
        g.setColour (d.acc); g.strokePath (p, juce::PathStrokeType (t, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
    void fillUnder (Graphics& g, Path p, Rectangle<float> b) const
    {
        p.lineTo (b.getRight(), b.getBottom()); p.lineTo (b.getX(), b.getBottom()); p.closeSubPath();
        g.setColour (d.acc.withAlpha (0.16f)); g.fillPath (p);
    }
    void dot (Graphics& g, float x, float y) const
    {
        g.setColour (theme::ink); g.fillEllipse (x - 4.5f, y - 4.5f, 9.0f, 9.0f);
        g.setColour (d.acc); g.fillEllipse (x - 2.5f, y - 2.5f, 5.0f, 5.0f);
    }
    Ed& d;
private:
    std::vector<int> watched; float lastSum = -1;
};

/** Zweiachsiges Ziehen: x und y steuern je einen Parameter. */
class XYDisp : public Disp
{
public:
    XYDisp (Ed& ed, std::vector<int> watch, int xParam, int yParam) : Disp (ed, std::move (watch)), xp (xParam), yp (yParam) {}
    void mouseDown (const juce::MouseEvent&) override
    {
        if (xp >= 0) { auto r = ref (xp); r.begin(); sx = r.norm(); }
        if (yp >= 0) { auto r = ref (yp); r.begin(); sy = r.norm(); }
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (xp >= 0) ref (xp).setNorm (sx + (float) e.getDistanceFromDragStartX() / (float) getWidth());
        if (yp >= 0) ref (yp).setNorm (sy - (float) e.getDistanceFromDragStartY() / (float) getHeight());
    }
    void mouseUp (const juce::MouseEvent&) override { if (xp >= 0) ref (xp).end(); if (yp >= 0) ref (yp).end(); }
protected:
    int xp, yp; float sx = 0, sy = 0;
};

class WaveDisp : public XYDisp
{
public:
    WaveDisp (Ed& ed, int layerIndex) : XYDisp (ed, { modeParam (ed.mode, Y (layerIndex, LY_WAVE)), modeParam (ed.mode, Y (layerIndex, LY_UNI)), modeParam (ed.mode, Y (layerIndex, LY_DETUNE)),
                                                      modeParam (ed.mode, Y (layerIndex, LY_SRC)), modeParam (ed.mode, Y (layerIndex, LY_TABLE)), modeParam (ed.mode, Y (layerIndex, LY_WARP)),
                                                      modeParam (ed.mode, Y (layerIndex, LY_WARPAMT)) }, Y (layerIndex, LY_WAVE), Y (layerIndex, LY_WARPAMT)), layer (layerIndex) {}
    const SampleData* sample() const { return d.p.samples[sampleSlot (d.mode, layer)].load(); }
    bool isSample() const { return val (Y (layer, LY_SRC)) > 0.5f; }
    void draw (Graphics& g, Rectangle<float> b) override
    {
        if (isSample())
        {
            const auto* s = sample();
            if (s == nullptr)
            {
                g.setColour (theme::dim); g.setFont (theme::font (13.0f));
                g.drawText (U ("Sample hierher ziehen oder klicken"), b, juce::Justification::centred, false);
                return;
            }
            const int cols = (int) b.getWidth(), n = s->length();
            g.setColour (d.acc);
            for (int x = 0; x < cols; ++x)
            {
                float top = 0;
                const int from = (int) ((juce::int64) x * n / cols), to = juce::jmax (from + 1, (int) ((juce::int64) (x + 1) * n / cols));
                for (int i = from; i < to; i += juce::jmax (1, (to - from) / 24)) top = juce::jmax (top, std::fabs (s->l[(size_t) i]));
                g.fillRect (b.getX() + (float) x, b.getCentreY() - top * b.getHeight() * 0.46f, 1.0f, top * b.getHeight() * 0.92f);
            }
            g.setColour (theme::ink); g.setFont (theme::font (11.5f));
            g.drawText (U (s->name), b.removeFromTop (13.0f), juce::Justification::centredLeft, true);
            return;
        }
        const float pos = val (Y (layer, LY_WAVE)), amt = val (Y (layer, LY_WARPAMT)); Path p; const int N = 300;
        const int table = (int) val (Y (layer, LY_TABLE)), warp = (int) val (Y (layer, LY_WARP));
        const auto& bank = WavetableBank::get();
        juce::Random r (5); float last = 0;
        for (int i = 0; i <= N; ++i)
        {
            const float ph = std::fmod ((float) i / (float) N * 2.0f, 1.0f), rp = warpPhase (ph, warp, amt, last);
            last = table == WT_NOISE_INDEX ? r.nextFloat() * 2.0f - 1.0f : bank.ready (table) ? bank.shape (table, pos, rp) : std::sin (6.2831853f * rp);
            const float y = b.getCentreY() - last * b.getHeight() * 0.42f;
            const float x = b.getX() + b.getWidth() * (float) i / (float) N;
            if (i == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
        }
        const int uni = (int) std::round (val (Y (layer, LY_UNI)));
        for (int u = 1; u < uni; ++u)
        {
            const float o = (float) (u - uni / 2) * juce::jmin (5.0f, val (Y (layer, LY_DETUNE)) * 0.25f);
            g.setColour (d.acc.withAlpha (0.25f));
            g.strokePath (p, juce::PathStrokeType (1.0f), juce::AffineTransform::translation (o, 0));
        }
        stroke (g, p);
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (isSample()) { if (sample() == nullptr) d.e.chooseSample (layer); return; }
        XYDisp::mouseDown (e);
    }
    void mouseDrag (const juce::MouseEvent& e) override { if (! isSample()) XYDisp::mouseDrag (e); }
    void mouseUp (const juce::MouseEvent& e) override { if (! isSample()) XYDisp::mouseUp (e); }
    void tick() override
    {
        Disp::tick();
        const int v = d.p.sampleVersion.load();
        if (v != seen) { seen = v; repaint(); }
    }
private:
    int layer, seen = -1;
};

class PitchDisp : public XYDisp
{
public:
    PitchDisp (Ed& ed, int l) : XYDisp (ed, { modeParam (ed.mode, Y (l, LY_PAMT)), modeParam (ed.mode, Y (l, LY_PTIME)), modeParam (ed.mode, Y (l, LY_PCURVE)) }, Y (l, LY_PTIME), Y (l, LY_PAMT)), layer (l) {}
    void draw (Graphics& g, Rectangle<float> b) override
    {
        const float nx = ref (Y (layer, LY_PTIME)).norm(), ny = ref (Y (layer, LY_PAMT)).norm(), c = 1.0f + val (Y (layer, LY_PCURVE)) * 9.0f;
        const float zero = b.getY() + b.getHeight() * (1.0f - params()[(size_t) modeParam (0, Y (0, LY_PAMT))].toNorm (0));
        g.setColour (theme::line); g.drawHorizontalLine ((int) zero, b.getX(), b.getRight());
        const float top = b.getBottom() - ny * b.getHeight(), endX = b.getX() + nx * b.getWidth();
        Path p; p.startNewSubPath (b.getX(), top);
        for (int i = 1; i <= 80; ++i)
        {
            const float t = (float) i / 80.0f;
            p.lineTo (b.getX() + t * (endX - b.getX()), zero + (top - zero) * std::pow (1.0f - t, c));
        }
        p.lineTo (b.getRight(), zero);
        stroke (g, p); dot (g, endX, zero);
    }
private:
    int layer;
};

class AmpDisp : public XYDisp
{
public:
    AmpDisp (Ed& ed, int l) : XYDisp (ed, { modeParam (ed.mode, Y (l, LY_ATT)), modeParam (ed.mode, Y (l, LY_LEN)), modeParam (ed.mode, Y (l, LY_SUS)), modeParam (ed.mode, Y (l, LY_REL)),
                                            modeParam (ed.mode, Y (l, LY_CURVE)), modeParam (ed.mode, Y (l, LY_HOLD)) }, Y (l, LY_LEN), Y (l, LY_SUS)), layer (l) {}
    void draw (Graphics& g, Rectangle<float> b) override
    {
        const bool hold = val (Y (layer, LY_HOLD)) > 0.5f;
        const float sus = hold ? val (Y (layer, LY_SUS)) : 0.0f, c = 0.6f + val (Y (layer, LY_CURVE)) * 5.4f;
        const float a = b.getX() + ref (Y (layer, LY_ATT)).norm() * b.getWidth() * 0.2f;
        const float e = a + ref (Y (layer, LY_LEN)).norm() * (b.getRight() - a);
        const auto Yv = [&] (float v) { return b.getBottom() - v * b.getHeight(); };
        Path p; p.startNewSubPath (b.getX(), Yv (0)); p.lineTo (a, Yv (1));
        for (int i = 1; i <= 60; ++i) { const float t = (float) i / 60.0f; p.lineTo (a + (e - a) * t, Yv (sus + (1 - sus) * std::pow (1 - t, c))); }
        if (hold && sus > 0.0f) p.lineTo (b.getRight(), Yv (sus));
        fillUnder (g, p, b); stroke (g, p); dot (g, e, Yv (sus));
    }
private:
    int layer;
};

/** Betrag eines Biquads in dB, stabil auch bei tiefen Frequenzen (sin^2-Form in double) */
static float biquadDb (const tk::Biquad& q, float hz, float sr)
{
    const double ph = std::pow (std::sin (3.14159265358979 * (double) hz / (double) sr), 2.0);
    const double b0 = q.b0, b1 = q.b1, b2 = q.b2, a1 = q.a1, a2 = q.a2;
    const double n = (b0 + b1 + b2) * (b0 + b1 + b2) - 4.0 * (b0 * b1 + 4.0 * b0 * b2 + b1 * b2) * ph + 16.0 * b0 * b2 * ph * ph;
    const double e = (1.0 + a1 + a2) * (1.0 + a1 + a2) - 4.0 * (a1 + 4.0 * a2 + a1 * a2) * ph + 16.0 * a2 * ph * ph;
    return (float) (10.0 * std::log10 (std::max (n, 1e-20) / std::max (e, 1e-20)));
}
static float svfMag (int type, float f, float fc, float res)
{
    const float k = 2.0f - 1.96f * res, w = f / fc, a = 1 - w * w, den = std::sqrt (a * a + k * k * w * w);
    switch (type) { case 0: return 1 / den; case 1: return w * w / den; case 2: return w / den; default: return std::fabs (a) / den; }
}
static Colour heat (float v, Colour acc)
{
    v = juce::jlimit (0.0f, 1.0f, v);
    return v < 0.6f ? theme::well.interpolatedWith (acc, v / 0.6f) : acc.interpolatedWith (theme::ink, (v - 0.6f) / 0.4f);
}
static String hzText (float hz)
{
    const int midi = (int) std::round (69.0f + 12.0f * std::log2 (juce::jmax (hz, 1.0f) / 440.0f));
    return (hz >= 1000.0f ? String (hz / 1000.0f, 2) + " kHz" : String (hz, 1) + " Hz") + "   " + (midi >= 0 ? noteName (midi) : String());
}
static float logX (float hz, float l = 20.0f, float h = 20000.0f) { return std::log (hz / l) / std::log (h / l); }
static float xHz (float x, float l = 20.0f, float h = 20000.0f) { return l * std::pow (h / l, x); }

class FilterDisp : public XYDisp
{
public:
    FilterDisp (Ed& ed, int l) : XYDisp (ed, { modeParam (ed.mode, Y (l, LY_CUT)), modeParam (ed.mode, Y (l, LY_RES)), modeParam (ed.mode, Y (l, LY_FTYPE)), modeParam (ed.mode, Y (l, LY_FAMT)) }, Y (l, LY_CUT), Y (l, LY_RES)), layer (l) {}
    void draw (Graphics& g, Rectangle<float> b) override
    {
        const auto curve = [&] (float fc)
        {
            Path p; const int type = (int) val (Y (layer, LY_FTYPE)); const float res = val (Y (layer, LY_RES));
            const auto mag = [&] (float hz)
            {
                switch (type)
                {
                    case 0: return svfMag (0, hz, fc, res);
                    case 1: return std::pow (svfMag (0, hz, fc, res), 2.0f);
                    case 2: return svfMag (1, hz, fc, res);
                    case 3: return std::pow (svfMag (1, hz, fc, res), 2.0f);
                    case 4: return svfMag (2, hz, fc, res);
                    case 5: return svfMag (3, hz, fc, res);
                    case 6: return 0.08f + std::fabs (std::cos (3.14159265f * hz / fc));
                    case 7: return 0.08f + std::fabs (std::sin (3.14159265f * hz / fc));
                    case 8: { float m = 0; for (int k = 0; k < 3; ++k) m = juce::jmax (m, svfMag (2, hz, formantHz (fc, k), 0.7f + res * 0.28f) * (k == 0 ? 1.0f : 0.7f)); return m; }
                    default: return 1.0f;
                }
            };
            const int steps = type == 6 || type == 7 ? 400 : 120;
            for (int i = 0; i <= steps; ++i)
            {
                const float x = (float) i / (float) steps, db = 20.0f * std::log10 (mag (xHz (x)) + 1e-4f);
                const float y = b.getY() + b.getHeight() * (0.3f - db / 60.0f);
                if (i == 0) p.startNewSubPath (b.getX() + x * b.getWidth(), y); else p.lineTo (b.getX() + x * b.getWidth(), juce::jlimit (b.getY(), b.getBottom() + 2, y));
            }
            return p;
        };
        const float fc = val (Y (layer, LY_CUT));
        if (std::fabs (val (Y (layer, LY_FAMT))) > 0.01f)
        {
            g.setColour (theme::dim.withAlpha (0.6f));
            g.strokePath (curve (juce::jlimit (20.0f, 20000.0f, fc * std::pow (2.0f, val (Y (layer, LY_FAMT))))), juce::PathStrokeType (1.0f));
        }
        auto p = curve (fc); fillUnder (g, p, b); stroke (g, p);
    }
private:
    int layer;
};

class DriveDisp : public XYDisp
{
public:
    DriveDisp (Ed& ed, int l) : XYDisp (ed, { modeParam (ed.mode, Y (l, LY_DRV)), modeParam (ed.mode, Y (l, LY_DRVTYPE)), modeParam (ed.mode, Y (l, LY_DRV2)), modeParam (ed.mode, Y (l, LY_DRV2TYPE)) }, -1, Y (l, LY_DRV)), layer (l) {}
    void draw (Graphics& g, Rectangle<float> b) override
    {
        const float gain = std::pow (10.0f, val (Y (layer, LY_DRV)) * 2.0f); const int t = (int) val (Y (layer, LY_DRVTYPE)), t2 = (int) val (Y (layer, LY_DRV2TYPE));
        const float g2 = val (Y (layer, LY_DRV2)), gain2 = std::pow (10.0f, g2 * 1.8f);
        g.setColour (theme::line); g.drawHorizontalLine ((int) b.getCentreY(), b.getX(), b.getRight());
        g.drawVerticalLine ((int) b.getCentreX(), b.getY(), b.getBottom());
        Path p;
        for (int i = 0; i <= 200; ++i)
        {
            const float x = (float) i / 200.0f * 2 - 1, y0 = shape (x * gain, t), y = g2 > 0.0001f ? shape (y0 * gain2, t2) : y0;
            const float px = b.getCentreX() + x * b.getWidth() * 0.5f, py = b.getCentreY() - y * b.getHeight() * 0.46f;
            if (i == 0) p.startNewSubPath (px, py); else p.lineTo (px, py);
        }
        stroke (g, p);
    }
private:
    int layer;
};

class ChordDisp : public Disp
{
public:
    ChordDisp (Ed& ed) : Disp (ed, { modeParam (ed.mode, M_CHORD) }) {}
    void draw (Graphics& g, Rectangle<float> b) override
    {
        int iv[5]; const int n = chordIntervals ((int) val (M_CHORD), iv);
        static const int whites[7] = { 0, 2, 4, 5, 7, 9, 11 }, blacks[5] = { 1, 3, 6, 8, 10 }, bpos[5] = { 0, 1, 3, 4, 5 };
        const float w = b.getWidth() / 14.0f;
        const auto on = [&] (int s) { for (int i = 0; i < n; ++i) if (iv[i] == s) return true; return false; };
        for (int o = 0; o < 2; ++o) for (int i = 0; i < 7; ++i)
        {
            Rectangle<float> r (b.getX() + (float) (o * 7 + i) * w, b.getY(), w - 1, b.getHeight());
            g.setColour (on (o * 12 + whites[i]) ? d.acc : theme::plateHi); g.fillRoundedRectangle (r, 2.0f);
        }
        for (int o = 0; o < 2; ++o) for (int i = 0; i < 5; ++i)
        {
            Rectangle<float> r (b.getX() + ((float) (o * 7 + bpos[i]) + 0.68f) * w, b.getY(), w * 0.62f, b.getHeight() * 0.6f);
            g.setColour (on (o * 12 + blacks[i]) ? d.acc : theme::well); g.fillRoundedRectangle (r, 2.0f);
        }
    }
};

// ---------------- Vorschau des Klangs --------------------------------------
struct TekkforgeEditor::Preview : public juce::Thread
{
    explicit Preview (TekkforgeProcessor& pr) : juce::Thread ("Tekkforge Vorschau"), p (pr)
    {
        engine = std::make_unique<Engine>();
        engine->allocate (44100.0f); engine->setSampleRate (44100.0f); engine->curves = &p.curves; engine->samples = p.samples; engine->fxOrder = p.fxOrder.data(); engine->fxCurves = &p.fxCurves; engine->envShapes = &p.envShapes; engine->fxBranch = p.fxBranch.data(); engine->branchMix = p.branchMix.data();
        startThread (juce::Thread::Priority::low);
    }
    ~Preview() override { stopThread (2000); }
    void request (const float* v, int note)
    {
        { std::lock_guard<std::mutex> l (m); std::copy (v, v + NUM_PARAMS, want.begin()); wantNote = note; pending = true; }
        notify();
    }
    void run() override
    {
        std::vector<float> L, R;
        juce::dsp::FFT fft (13); std::vector<float> fftData (1 << 14);
        while (! threadShouldExit())
        {
            wait (-1);
            std::array<float, NUM_PARAMS> v; int note;
            { std::lock_guard<std::mutex> l (m); if (! pending) continue; v = want; note = wantNote; pending = false; }
            const int mode = (int) v[G_MODE]; const float* q = v.data() + modeParam (mode, 0);
            float body = 0.02f, wanted = 0.05f;
            for (int l = 0; l < NUM_LAYERS; ++l)
            {
                const float* y = q + Y (l, 0);
                if (y[LY_MUTE] > 0.5f) continue;
                const float len = (y[LY_ATT] + y[LY_LEN]) * 0.001f;
                body = juce::jmax (body, len);
                wanted = juce::jmax (wanted, len * 1.05f + y[LY_REL] * 0.001f + 0.02f);
            }
            for (int l = 0; l < NUM_LAYERS; ++l)
                if (const auto* smp = p.samples[sampleSlot (mode, l)].load(); smp != nullptr && q[Y (l, LY_SRC)] > 0.5f && q[Y (l, LY_FREE)] > 0.5f)
                    wanted = juce::jmax (wanted, (float) smp->length() / smp->rate);
            const float secs = juce::jlimit (0.08f, 3.0f, wanted);
            const int n = (int) (secs * 44100.0f); L.assign ((size_t) n, 0); R.assign ((size_t) n, 0);
            engine->reset(); engine->noteOn (note, 1.0f, v.data());
            const int off = (int) (body * 44100.0f); bool sent = false;
            for (int i = 0; i < n; i += 256)
            {
                if (! sent && i >= off) { engine->noteOff (note, v.data()); sent = true; }
                engine->process (L.data() + i, R.data() + i, juce::jmin (256, n - i), v.data(), 170.0, -1.0);
            }
            std::vector<float> lo (600), hi (600);
            for (int i = 0; i < n; ++i)
            {
                const auto c = (size_t) (i * 600 / n);
                lo[c] = juce::jmin (lo[c], L[(size_t) i]); hi[c] = juce::jmax (hi[c], L[(size_t) i]);
            }
            std::fill (fftData.begin(), fftData.end(), 0.0f);
            const int fftN = 1 << 13, use = juce::jmin (fftN, n);
            for (int i = 0; i < use; ++i)
                fftData[(size_t) i] = (L[(size_t) i] + R[(size_t) i]) * 0.5f * (0.5f + 0.5f * std::cos (kPi * (float) i / (float) use));
            fft.performFrequencyOnlyForwardTransform (fftData.data());
            std::vector<float> spec (fftData.begin(), fftData.begin() + fftN / 2);
            // Punch-Messung: Spitze der ersten 15 ms gegen den Koerper (40 bis 150 ms), Anteile aus dem Spektrum
            float pk = 0, bodySum = 0; int bodySumN = 0, lastLoud = 0; float allPk = 0;
            for (int i = 0; i < n; ++i)
            {
                const float a = std::fabs (L[(size_t) i]); allPk = juce::jmax (allPk, a);
                if (i < (int) (0.015f * 44100.0f)) pk = juce::jmax (pk, a);
                if (i >= (int) (0.04f * 44100.0f) && i < (int) (0.15f * 44100.0f)) { bodySum += a * a; ++bodySumN; }
            }
            for (int i = 0; i < n; ++i) if (std::fabs (L[(size_t) i]) > allPk * 0.01f) lastLoud = i;
            const float rms = bodySumN > 0 ? std::sqrt (bodySum / (float) bodySumN) : 0.0f;
            double eAll = 0, eSub = 0, eClick = 0;
            for (int k = 1; k < fftN / 2; ++k)
            {
                const double hz = (double) k * 44100.0 / fftN, e2 = (double) spec[(size_t) k] * spec[(size_t) k];
                eAll += e2; if (hz < 100.0) eSub += e2; if (hz > 2000.0) eClick += e2;
            }
            std::lock_guard<std::mutex> l (m);
            stats.punch = rms > 1e-5f ? juce::jlimit (-24.0f, 40.0f, 20.0f * std::log10 (pk / rms + 1e-6f)) : 0.0f;
            stats.sub = eAll > 0 ? (float) (eSub / eAll) : 0.0f; stats.click = eAll > 0 ? (float) (eClick / eAll) : 0.0f;
            stats.length = (float) lastLoud / 44.1f;
            {
                // Tonhoehe des Tails: Nulldurchgaenge zwischen 40 und 85 Prozent der hoerbaren Laenge, nach Tiefpass
                const int a0 = (int) (lastLoud * 0.4f), a1 = (int) (lastLoud * 0.85f);
                float lp1 = 0, lp2 = 0, prev = 0; const float k = 1.0f - std::exp (-2.0f * 3.14159265f * 300.0f / 44100.0f);
                double firstX = -1, lastX = -1; int cycles = 0;
                for (int i = 0; i < a1 && i < n; ++i)
                {
                    lp1 += k * (L[(size_t) i] - lp1); lp2 += k * (lp1 - lp2);
                    if (i > a0 && prev <= 0 && lp2 > 0) { const double xc = i - 1 + (-prev) / (lp2 - prev + 1e-12f); if (firstX < 0) firstX = xc; else ++cycles; lastX = xc; }
                    prev = lp2;
                }
                stats.tailHz = cycles >= 2 ? (float) (cycles * 44100.0 / (lastX - firstX)) : 0.0f;
            }
            waveLo = std::move (lo); waveHi = std::move (hi); staticSpec = std::move (spec); duration = secs; ++version;
        }
    }
    TekkforgeProcessor& p;
    std::unique_ptr<Engine> engine;
    std::mutex m;
    std::array<float, NUM_PARAMS> want {}; int wantNote = 29; bool pending = false;
    std::vector<float> waveLo, waveHi, staticSpec; float duration = 0.3f; std::atomic<int> version { 0 };
    TekkforgeEditor::KickStats stats;
};
TekkforgeEditor::KickStats TekkforgeEditor::kickStats() { std::lock_guard<std::mutex> l (preview->m); return preview->stats; }

// Live-Spektrum mit den Zonen des aktuellen Modus
class Spectrum : public Ticking
{
public:
    Spectrum (Ed& ed, std::function<void (std::vector<float>&)> staticSource)
        : d (ed), fft (12), source (std::move (staticSource)), data (1 << 13), smooth (256, -90.0f), now (256, -90.0f),
          sonogram (juce::Image::RGB, 320, 160, true)
    {
        juce::Graphics g (sonogram); g.fillAll (theme::well);
    }
    bool probeMode = false;        // true: Ein- und Ausgang des sichtbaren Effekts statt der Summe
    void tick() override
    {
        const int N = 1 << 12;
        const auto win = [N] (int i) { return 0.5f - 0.5f * std::cos (6.2831853f * (float) i / (float) N); };
        if (probeMode)
        {
            auto& pr = d.p.fxProbe; const int w = pr.write.load (std::memory_order_acquire), S = tk::FxProbe::SIZE;
            for (int i = 0; i < N; ++i)
            {
                const int k = (w - N + i + S) % S;
                data[(size_t) i] = pr.out[(size_t) k].load (std::memory_order_relaxed) * win (i);
                dataIn[(size_t) i] = pr.in[(size_t) k].load (std::memory_order_relaxed) * win (i);
            }
            std::fill (dataIn.begin() + N, dataIn.end(), 0.0f);
            fft.performFrequencyOnlyForwardTransform (dataIn.data());
        }
        else
        {
            const int w = d.p.scopeWrite.load (std::memory_order_acquire);
            for (int i = 0; i < N; ++i)
            {
                const int k = (w - N + i + TekkforgeProcessor::SCOPE) % TekkforgeProcessor::SCOPE;
                data[(size_t) i] = d.p.scope[(size_t) k].load (std::memory_order_relaxed) * win (i);
            }
        }
        std::fill (data.begin() + N, data.end(), 0.0f);
        fft.performFrequencyOnlyForwardTransform (data.data());
        const float sr = probeMode ? d.p.fxProbe.rate.load() : (float) d.p.currentSampleRate();
        if (probeMode)
            for (int i = 0; i < 256; ++i)
            {
                const float bin = xHz ((float) i / 255.0f) / sr * (float) N;
                const int a = juce::jlimit (1, N / 2 - 2, (int) bin);
                const float db = 20.0f * std::log10 (juce::jmax (dataIn[(size_t) a], dataIn[(size_t) a + 1]) * 4.0f / (float) N + 1e-5f);
                inSmooth[(size_t) i] = juce::jmax (db, inSmooth[(size_t) i] - 2.5f);
            }
        for (int i = 0; i < 256; ++i)
        {
            const float hz = xHz ((float) i / 255.0f), bin = hz / sr * (float) N;
            const int a = juce::jlimit (1, N / 2 - 2, (int) bin);
            const float db = 20.0f * std::log10 (juce::jmax (data[(size_t) a], data[(size_t) a + 1]) * 4.0f / (float) N + 1e-5f);
            now[(size_t) i] = db;
            smooth[(size_t) i] = juce::jmax (db, smooth[(size_t) i] - 2.5f);
        }
        // Spektrogramm: Bild eine Spalte nach links, neue Spalte rechts
        const int iw = sonogram.getWidth(), ih = sonogram.getHeight();
        sonogram.moveImageSection (0, 0, 1, 0, iw - 1, ih);
        for (int y = 0; y < ih; ++y)
        {
            const int idx = (int) ((1.0f - (float) y / (float) (ih - 1)) * 255.0f);
            sonogram.setPixelAt (iw - 1, y, heat (std::pow (juce::jlimit (0.0f, 1.0f, (now[(size_t) idx] + 66.0f) / 66.0f), 1.6f), d.acc));
        }
        source (stat);
        repaint();
    }
    Rectangle<float> plot() const { auto b = getLocalBounds().toFloat().reduced (6.0f); b.removeFromBottom (14.0f); return b; }
    Rectangle<int> tabs() const { return { getWidth() - 236, 8, 228, 20 }; }
    void setHover (juce::Point<int> p) { hover = p; repaint(); }
    void clearHover() { hover = { -1, -1 }; repaint(); }
    void paint (Graphics& g) override
    {
        auto o = getLocalBounds().toFloat();
        g.setColour (theme::well); g.fillRoundedRectangle (o, 6.0f);
        auto b = plot();
        const auto X = [&] (float hz) { return b.getX() + logX (hz) * b.getWidth(); };
        const auto Y = [&] (float db) { return juce::jlimit (b.getY(), b.getBottom(), b.getY() + b.getHeight() * (-db / 72.0f)); };
        const int mode = curveOnly && d.e.specMode == 2 ? 0 : d.e.specMode;
        if (mode == 2)
        {
            g.setImageResamplingQuality (Graphics::mediumResamplingQuality);
            g.drawImage (sonogram, b);
            g.setColour (theme::ink.withAlpha (0.8f)); g.setFont (theme::font (11.5f));
            for (float hz : { 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 5000.0f })
            {
                const float y = b.getBottom() - logX (hz) * b.getHeight();
                g.setColour (theme::well.withAlpha (0.75f)); g.fillRoundedRectangle (b.getX() + 2, y - 7, 32, 14, 3.0f);
                g.setColour (theme::ink);
                g.drawText (hz >= 1000 ? String ((int) (hz / 1000)) + "k" : String ((int) hz), Rectangle<float> (b.getX() + 5, y - 7, 28, 14), juce::Justification::centredLeft, false);
            }
        }
        else
        {
            const auto& gd = guideFor (d.mode);
            for (size_t i = 0; i < gd.zones.size(); ++i)
            {
                const auto& z = gd.zones[i]; const bool keepOut = z.lo < 25.0f;
                Rectangle<float> r (X (z.lo), b.getY(), X (z.hi) - X (z.lo), b.getHeight());
                g.setColour ((keepOut ? theme::hot : d.acc).withAlpha (keepOut ? 0.14f : 0.09f + 0.05f * (float) (i % 2))); g.fillRect (r);
                g.setColour (keepOut ? theme::hot : theme::ink); g.setFont (theme::font (11.5f));
                g.drawText (U (z.name), r.withHeight (15.0f).reduced (2, 0), juce::Justification::centredLeft, true);
            }
            if (! stat.empty() && mode == 0)
            {
                float maxV = 1e-6f; for (auto v : stat) maxV = juce::jmax (maxV, v);
                Path p; const float n = (float) stat.size() * 2.0f;
                for (int i = 0; i < 300; ++i)
                {
                    const float x = (float) i / 299.0f, hz = xHz (x); const int bin = juce::jlimit (1, (int) stat.size() - 1, (int) (hz / 44100.0f * n));
                    const float y = Y (20.0f * std::log10 (stat[(size_t) bin] / maxV + 1e-5f) - 6.0f);
                    if (i == 0) p.startNewSubPath (b.getX(), y); else p.lineTo (b.getX() + x * b.getWidth(), y);
                }
                Path f (p); f.lineTo (b.getRight(), b.getBottom()); f.lineTo (b.getX(), b.getBottom()); f.closeSubPath();
                g.setColour (d.acc.withAlpha (0.28f)); g.fillPath (f);
                g.setColour (d.acc.withAlpha (0.8f)); g.strokePath (p, juce::PathStrokeType (1.4f));
            }
            if (mode == 1)
            {
                constexpr int bars = 56;
                const float w = b.getWidth() / (float) bars;
                for (int i = 0; i < bars; ++i)
                {
                    float top = -90.0f;
                    for (int k = i * 256 / bars; k < (i + 1) * 256 / bars; ++k) top = juce::jmax (top, smooth[(size_t) k]);
                    const float y = Y (top);
                    g.setColour (heat ((top + 72.0f) / 72.0f, d.acc));
                    g.fillRect (b.getX() + (float) i * w + 1.0f, y, w - 2.0f, b.getBottom() - y);
                }
            }
            else
            {
                if (probeMode)
                {
                    // Eingang des Effekts: graue Flaeche, Ausgang darueber als helle Linie (wie Pro-Q Pre/Post)
                    Path pin; bool anyIn = false;
                    for (int i = 0; i < 256; ++i)
                    {
                        const float x = b.getX() + (float) i / 255.0f * b.getWidth(), y = Y (inSmooth[(size_t) i]);
                        if (inSmooth[(size_t) i] > -70.0f) anyIn = true;
                        if (i == 0) pin.startNewSubPath (x, y); else pin.lineTo (x, y);
                    }
                    if (anyIn)
                    {
                        Path f (pin); f.lineTo (b.getRight(), b.getBottom()); f.lineTo (b.getX(), b.getBottom()); f.closeSubPath();
                        g.setColour (theme::dim.withAlpha (0.22f)); g.fillPath (f);
                        g.setColour (theme::dim.withAlpha (0.6f)); g.strokePath (pin, juce::PathStrokeType (1.0f));
                    }
                }
                Path live; bool any = false;
                for (int i = 0; i < 256; ++i)
                {
                    const float x = b.getX() + (float) i / 255.0f * b.getWidth(), y = Y (smooth[(size_t) i]);
                    if (smooth[(size_t) i] > -70.0f) any = true;
                    if (i == 0) live.startNewSubPath (x, y); else live.lineTo (x, y);
                }
                if (any) { g.setColour (theme::ink); g.strokePath (live, juce::PathStrokeType (1.6f)); }
            }
            g.setColour (theme::dim); g.setFont (theme::font (11.5f));
            for (float hz : { 30.0f, 60.0f, 120.0f, 250.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f })
                g.drawText (hz >= 1000 ? String ((int) (hz / 1000)) + "k" : String ((int) hz), Rectangle<float> (X (hz) - 18, b.getBottom() + 1, 36, 13), juce::Justification::centred, false);
        }

        static const char* names[] = { "Kurve", "Balken", "Spektrogramm" };
        static const int widths[] = { 56, 62, 110 };
        auto t = tabs();
        for (int i = 0; i < 3; ++i)
        {
            auto r = t.removeFromLeft (widths[i]).reduced (1, 0).toFloat();
            g.setColour (i == mode ? d.acc : theme::plateHi); g.fillRoundedRectangle (r, 4.0f);
            g.setColour (i == mode ? theme::well : theme::ink); g.setFont (theme::font (12.0f, i == mode));
            g.drawText (names[i], r, juce::Justification::centred, false);
        }
        if (hover.x >= 0)
        {
            const float hz = mode == 2 ? xHz (juce::jlimit (0.0f, 1.0f, (b.getBottom() - (float) hover.y) / b.getHeight()))
                                       : xHz (juce::jlimit (0.0f, 1.0f, ((float) hover.x - b.getX()) / b.getWidth()));
            g.setColour (theme::ink.withAlpha (0.5f));
            if (mode == 2) g.fillRect (b.getX(), (float) hover.y, b.getWidth(), 1.0f); else g.fillRect ((float) hover.x, b.getY(), 1.0f, b.getHeight());
            Rectangle<float> tag (juce::jmin ((float) hover.x + 8.0f, b.getRight() - 124.0f), juce::jmax (b.getY() + 24.0f, (float) hover.y - 24.0f), 120.0f, 20.0f);
            g.setColour (theme::well); g.fillRoundedRectangle (tag, 4.0f);
            g.setColour (theme::ink); g.setFont (theme::font (12.5f, true));
            g.drawText (hzText (hz), tag, juce::Justification::centred, false);
        }
    }
    void mouseMove (const juce::MouseEvent& e) override { setHover (e.getPosition()); }
    void mouseExit (const juce::MouseEvent&) override { clearHover(); }
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (! tabs().contains (e.getPosition())) return;
        const int x = e.x - tabs().getX();
        d.e.specMode = x < 56 ? 0 : x < 118 ? 1 : 2;
        if (curveOnly && d.e.specMode == 2) d.e.specMode = 0;     // Spektrogramm hat die Frequenz senkrecht, passt nicht unter EQ-Punkte
        repaint();
    }
private:
    Ed& d; juce::dsp::FFT fft; std::function<void (std::vector<float>&)> source;
    std::vector<float> data, smooth, now, stat, dataIn = std::vector<float> (1 << 13), inSmooth = std::vector<float> (256, -90.0f);
    juce::Image sonogram; juce::Point<int> hover { -1, -1 };
public:
    bool curveOnly = false;
};

class WaveShapeView : public Ticking
{
public:
    WaveShapeView (Ed& ed, std::function<int (std::vector<float>&, std::vector<float>&, float&)> src) : d (ed), source (std::move (src)) {}
    void tick() override { int v = source (lo, hi, len); if (v != seen) { seen = v; repaint(); } }
    void paint (Graphics& g) override
    {
        auto o = getLocalBounds().toFloat();
        g.setColour (theme::well); g.fillRoundedRectangle (o, 6.0f);
        auto b = o.reduced (8.0f);
        if (lo.empty()) return;
        g.setColour (theme::line); g.drawHorizontalLine ((int) b.getCentreY(), b.getX(), b.getRight());
        const float top = b.getCentreY(), h = b.getHeight() * 0.48f;
        const int N = (int) lo.size(); Path p;
        p.startNewSubPath (b.getX(), top);
        for (int i = 0; i < N; ++i) p.lineTo (b.getX() + b.getWidth() * (float) i / (float) N, top - juce::jmin (hi[(size_t) i], 1.0f) * h);
        for (int i = N - 1; i >= 0; --i) p.lineTo (b.getX() + b.getWidth() * (float) i / (float) N, top - juce::jmax (lo[(size_t) i], -1.0f) * h);
        p.closeSubPath();
        g.setGradientFill (juce::ColourGradient (theme::ink, b.getX(), 0, d.acc, b.getX() + b.getWidth() * 0.35f, 0, false));
        g.fillPath (p);
        g.setColour (theme::dim); g.setFont (theme::font (12.0f));
        g.drawText (String (juce::roundToInt (len * 1000.0f)) + " ms", b.removeFromBottom (14.0f), juce::Justification::bottomRight, false);
        g.drawText (U ("Ziehen = WAV"), b.removeFromBottom (14.0f).translated (0, 14), juce::Justification::bottomLeft, false);
    }
    // Ziehen: der Sound wird fertig gerendert und als WAV-Datei mitgenommen, z. B. direkt in die FL-Playlist
    juce::MouseCursor getMouseCursor() override { return juce::MouseCursor::DraggingHandCursor; }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (dragging || e.getDistanceFromDragStart() < 6) return;
        dragging = true;
        juce::String msg;
        auto s = d.p.renderSound (d.p.lastNote.load() >= 0 ? d.p.lastNote.load() : (modeIsMono (d.mode) ? 29 : 60), msg);
        if (s != nullptr && ! s->l.empty())
        {
            auto f = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("Tekkforge " + U (modeName (d.mode)) + " " + juce::Time::getCurrentTime().formatted ("%H%M%S") + ".wav");
            juce::AudioBuffer<float> buf (2, (int) s->l.size());
            buf.copyFrom (0, 0, s->l.data(), (int) s->l.size()); buf.copyFrom (1, 0, s->r.data(), (int) s->r.size());
            if (auto os = std::unique_ptr<juce::FileOutputStream> (f.createOutputStream()))
            {
                juce::WavAudioFormat wav;
                if (auto w = std::unique_ptr<juce::AudioFormatWriter> (wav.createWriterFor (os.get(), (double) s->rate, 2, 24, {}, 0)))
                {
                    os.release(); w->writeFromAudioSampleBuffer (buf, 0, buf.getNumSamples()); w.reset();
                    juce::DragAndDropContainer::performExternalDragDropOfFiles ({ f.getFullPathName() }, false, this, [this] { dragging = false; });
                    return;
                }
            }
        }
        dragging = false;
    }
    void mouseUp (const juce::MouseEvent&) override { dragging = false; }
private:
    Ed& d; std::function<int (std::vector<float>&, std::vector<float>&, float&)> source;
    std::vector<float> lo, hi; float len = 0; int seen = -1; bool dragging = false;
};

// Baugruppe mit Titel; Inhalte werden per lay() platziert
class Panel : public Ticking
{
public:
    Panel (Ed& ed, String t) : d (ed), title (std::move (t)) {}
    void paint (Graphics& g) override
    {
        // Neuer Look: Glasflaeche mit Verlauf, feine Lichtkante, Akzentstrich vor dem Titel
        const auto r = getLocalBounds().toFloat();
        g.setGradientFill (juce::ColourGradient (theme::plateHi.withAlpha (0.66f), 0, 0, theme::plateHi.withAlpha (0.36f), 0, r.getHeight(), false));
        g.fillRoundedRectangle (r, 10.0f);
        g.setColour (Colour (0xffffffff).withAlpha (0.06f)); g.drawRoundedRectangle (r.reduced (0.5f), 10.0f, 1.0f);
        g.setColour (d.acc); g.fillRoundedRectangle (10.0f, 9.0f, 3.0f, 13.0f, 1.5f);
        g.setColour (theme::ink); g.setFont (theme::font (14.0f, true));
        g.drawText (title, 19, 6, getWidth() - 28, 18, juce::Justification::centredLeft, false);
    }
    template <class T> T* own (std::unique_ptr<T> c) { auto* r = c.get(); addAndMakeVisible (r); keep.push_back (std::move (c)); return r; }
    Knob* knob (int mp, const char* name) { auto* k = own (std::make_unique<Knob> (d, modeParam (d.mode, mp), U (name))); knobs.push_back (k); return k; }
    void tick() override { Ticking::tick(); tickChoices(); }
    Knob* knobAbs (int index, const char* name) { auto* k = own (std::make_unique<Knob> (d, index, U (name))); knobs.push_back (k); return k; }
    void resized() override
    {
        auto b = getLocalBounds().reduced (8, 6);
        auto head = b.removeFromTop (22);
        if (headStrip != nullptr) headStrip->setBounds (head.removeFromRight (headWidth).reduced (0, 1));
        for (auto& h : headItems) { h.first->setBounds (head.removeFromRight (h.second).reduced (1, 1)); }
        b.removeFromTop (3);
        if (! knobs.empty())
        {
            auto row = b.removeFromBottom (78);
            const int w = row.getWidth() / (int) knobs.size();
            for (auto* k : knobs) k->setBounds (row.removeFromLeft (w));
        }
        if (fill != nullptr) fill->setBounds (b.reduced (0, 2));
    }
    juce::Component* fill = nullptr; Strip* headStrip = nullptr; int headWidth = 120, oscIndex = -1;
    std::vector<std::pair<juce::Component*, int>> headItems;
    ChoiceBtn* choice (int mp, int width, std::function<String (int)> grp = {})
    {
        auto* c = own (std::make_unique<ChoiceBtn> (d, modeParam (d.mode, mp), std::move (grp))); headItems.push_back ({ c, width }); choices.push_back (c); return c;
    }
    void tickChoices() { for (auto* c : choices) c->tick(); }
private:
    Ed& d; String title; std::vector<std::unique_ptr<juce::Component>> keep; std::vector<Knob*> knobs; std::vector<ChoiceBtn*> choices;
};

class CurveEdit : public Ticking
{
public:
    CurveEdit (Ed& ed, int laneIndex) : d (ed), lane (laneIndex) {}
    void tick() override
    {
        const float p = d.p.engine.lfoPos[lane].load (std::memory_order_relaxed);
        if (p != lastPos) { lastPos = p; repaint(); }
    }
    void paint (Graphics& g) override
    {
        auto o = getLocalBounds().toFloat();
        g.setColour (theme::well); g.fillRoundedRectangle (o, 6.0f);
        auto b = o.reduced (6.0f);
        g.setColour (theme::line);
        for (int i = 1; i < 16; ++i) { const float x = b.getX() + b.getWidth() * (float) i / 16.0f; g.drawVerticalLine ((int) x, b.getY(), b.getBottom()); }
        const auto& c = d.p.curves[(size_t) lane];
        Path p;
        for (int i = 0; i < LFO_POINTS; ++i)
        {
            const float x = b.getX() + b.getWidth() * (float) i / (float) (LFO_POINTS - 1), y = b.getBottom() - c[(size_t) i].load() * b.getHeight();
            if (i == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
        }
        Path f (p); f.lineTo (b.getRight(), b.getBottom()); f.lineTo (b.getX(), b.getBottom()); f.closeSubPath();
        g.setColour (d.acc.withAlpha (0.18f)); g.fillPath (f);
        g.setColour (d.acc); g.strokePath (p, juce::PathStrokeType (2.0f));
        g.setColour (theme::ink);
        g.drawVerticalLine ((int) (b.getX() + b.getWidth() * lastPos), b.getY(), b.getBottom());
    }
    void paintAt (const juce::MouseEvent& e)
    {
        auto b = getLocalBounds().toFloat().reduced (6.0f);
        const int i = juce::jlimit (0, LFO_POINTS - 1, (int) std::round (((float) e.x - b.getX()) / b.getWidth() * (float) (LFO_POINTS - 1)));
        const float y = juce::jlimit (0.0f, 1.0f, (b.getBottom() - (float) e.y) / b.getHeight());
        const int a = prev < 0 ? i : prev;
        const int lo = juce::jmin (a, i), hi = juce::jmax (a, i);
        for (int k = lo; k <= hi; ++k)
        {
            const float t = hi == lo ? 1.0f : (float) (k - a) / (float) (i - a);
            d.p.curves[(size_t) lane][(size_t) k].store (prevY + (y - prevY) * t);
        }
        prev = i; prevY = y; repaint();
    }
    void mouseDown (const juce::MouseEvent& e) override { prev = -1; paintAt (e); }
    void mouseDrag (const juce::MouseEvent& e) override { paintAt (e); }
private:
    Ed& d; int lane, prev = -1; float prevY = 0, lastPos = -1;
};

// ---------------- Env und LFO wie in Vital --------------------------------
/** Reiter einer Quelle: Klick waehlt sie aus, Ziehen auf einen Regler verbindet sie. */
class SourceChip : public Ticking
{
public:
    SourceChip (Ed& ed, int sourceIndex) : d (ed), src (sourceIndex) {}
    bool selected() const { return src < NUM_LFOS ? d.e.lfoTab == src : d.e.envTab == src - NUM_LFOS; }
    void paint (Graphics& g) override
    {
        auto b = getLocalBounds().toFloat();
        const bool sel = selected();
        g.setColour (sel ? d.acc : theme::well); g.fillRoundedRectangle (b, 5.0f);
        const float v = juce::jlimit (0.0f, 1.0f, val);
        g.setColour ((sel ? theme::well : d.acc).withAlpha (0.35f)); g.fillRoundedRectangle (b.withWidth (b.getWidth() * v), 5.0f);
        g.setColour (sel ? theme::well : theme::ink); g.setFont (theme::font (13.0f, true));
        g.drawText (U (sourceName (src)), b, juce::Justification::centred, false);
    }
    void tick() override
    {
        const float v = d.p.engine.sourceView[src].load (std::memory_order_relaxed);
        if (std::fabs (v - val) > 0.01f) { val = v; repaint(); }
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (e.getDistanceFromDragStart() < 4) return;
        if (auto* c = juce::DragAndDropContainer::findParentDragContainerFor (this))
            if (! c->isDragAndDropActive())
                c->startDragging ("tkmod:" + String (src), this);
    }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (e.mouseWasDraggedSinceMouseDown()) return;
        if (src < NUM_LFOS) d.e.lfoTab = src; else d.e.envTab = src - NUM_LFOS;
        d.e.requestRebuild();
    }
    juce::MouseCursor getMouseCursor() override { return juce::MouseCursor::DraggingHandCursor; }
private:
    Ed& d; int src; float val = 0;
};

/** Env-Anzeige mit ziehbaren Punkten: Attack, Decay und Sustain, Release. */
class EnvEdit : public Disp
{
public:
    EnvEdit (Ed& ed, int index) : Disp (ed, { envParam (index, EV_ATT), envParam (index, EV_DEC), envParam (index, EV_SUS), envParam (index, EV_REL), envParam (index, EV_CURVE) }), env (index) {}
    PRef at (int k) const { return { d.p.param (envParam (env, k)) }; }
    juce::Point<float> handle (int i, Rectangle<float> b) const
    {
        const float a = at (EV_ATT).norm() * 0.3f, de = a + at (EV_DEC).norm() * 0.3f, su = at (EV_SUS).norm(), r = de + 0.1f + at (EV_REL).norm() * 0.3f;
        const float x = i == 0 ? a : i == 1 ? de : r, y = i == 0 ? 1.0f : i == 1 ? su : 0.0f;
        return { b.getX() + x * b.getWidth(), b.getBottom() - y * b.getHeight() };
    }
    void draw (Graphics& g, Rectangle<float> b) override
    {
        const float c = 0.6f + d.p.rawValue (envParam (env, EV_CURVE)) * 5.4f, su = at (EV_SUS).norm();
        const auto a = handle (0, b), de = handle (1, b), r = handle (2, b);
        Path p; p.startNewSubPath (b.getX(), b.getBottom()); p.lineTo (a);
        for (int i = 1; i <= 50; ++i) { const float t = (float) i / 50.0f; p.lineTo (a.x + (de.x - a.x) * t, b.getBottom() - (su + (1 - su) * std::pow (1 - t, c)) * b.getHeight()); }
        p.lineTo (de.x + b.getWidth() * 0.1f, de.y);
        for (int i = 1; i <= 30; ++i) { const float t = (float) i / 30.0f; const float x0 = de.x + b.getWidth() * 0.1f; p.lineTo (x0 + (r.x - x0) * t, b.getBottom() - su * std::pow (1 - t, 3.0f) * b.getHeight()); }
        fillUnder (g, p, b); stroke (g, p);
        for (int i = 0; i < 3; ++i) { const auto c2 = handle (i, b); dot (g, c2.x, c2.y); }
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        const auto b = getLocalBounds().toFloat().reduced (6.0f);
        float best = 1.0e9f; grabbed = 0;
        for (int i = 0; i < 3; ++i) if (const float dist = handle (i, b).getDistanceFrom (e.position); dist < best) { best = dist; grabbed = i; }
        static const int xp[3] = { EV_ATT, EV_DEC, EV_REL };
        auto x = at (xp[grabbed]); x.begin(); sx = x.norm();
        auto y = at (EV_SUS); y.begin(); sy = y.norm();
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        static const int xp[3] = { EV_ATT, EV_DEC, EV_REL };
        at (xp[grabbed]).setNorm (sx + 3.3f * (float) e.getDistanceFromDragStartX() / (float) getWidth());
        if (grabbed == 1) at (EV_SUS).setNorm (sy - (float) e.getDistanceFromDragStartY() / (float) getHeight());
    }
    void mouseUp (const juce::MouseEvent&) override
    {
        static const int xp[3] = { EV_ATT, EV_DEC, EV_REL };
        at (xp[grabbed]).end(); at (EV_SUS).end();
    }
private:
    int env, grabbed = 0; float sx = 0, sy = 0;
};

class EnvPanel : public Ticking
{
public:
    explicit EnvPanel (Ed& ed) : d (ed), edit (ed, ed.e.envTab)
    {
        addAndMakeVisible (edit);
        for (int i = 0; i < NUM_ENVS; ++i) { chips.push_back (std::make_unique<SourceChip> (d, NUM_LFOS + i)); addAndMakeVisible (*chips.back()); }
        const std::pair<int, const char*> ks[] = { { EV_ATT, "Attack" }, { EV_DEC, "Decay" }, { EV_SUS, "Sustain" }, { EV_REL, "Release" }, { EV_CURVE, "Kurve" } };
        for (auto& k : ks) { knobs.push_back (std::make_unique<Knob> (d, envParam (d.e.envTab, k.first), U (k.second))); addAndMakeVisible (*knobs.back()); }
    }
    void paint (Graphics& g) override { g.setColour (theme::plateHi.withAlpha (0.5f)); g.fillRoundedRectangle (getLocalBounds().toFloat(), 8.0f); }
    void resized() override
    {
        auto b = getLocalBounds().reduced (8);
        auto tabs = b.removeFromTop (28); const int w = tabs.getWidth() / NUM_ENVS;
        for (auto& c : chips) c->setBounds (tabs.removeFromLeft (w).withTrimmedRight (4));
        auto row = b.removeFromBottom (78); const int kw = row.getWidth() / (int) knobs.size();
        for (auto& k : knobs) k->setBounds (row.removeFromLeft (kw));
        b.reduce (0, 4); edit.setBounds (b);
    }
    void tick() override { edit.tick(); for (auto& c : chips) c->tick(); for (auto& k : knobs) k->tick(); }
private:
    Ed& d; EnvEdit edit;
    std::vector<std::unique_ptr<SourceChip>> chips;
    std::vector<std::unique_ptr<Knob>> knobs;
};

class LfoPanel : public Ticking
{
public:
    explicit LfoPanel (Ed& ed) : d (ed), lfo (ed.e.lfoTab), curve (ed, lfo), sync (ed, lfoParam (lfo, LF_SYNC)), trig (ed, lfoParam (lfo, LF_TRIG)),
                                 div (ed, lfoParam (lfo, LF_DIV), 4), rate (ed, lfoParam (lfo, LF_HZ), "Tempo")
    {
        for (juce::Component* c : std::initializer_list<juce::Component*> { &curve, &sync, &trig, &div, &rate }) addAndMakeVisible (c);
        for (int i = 0; i < NUM_LFOS; ++i) { chips.push_back (std::make_unique<SourceChip> (d, i)); addAndMakeVisible (*chips.back()); }
        static const char* shapes[] = { "Runter", "Hoch", "Dreieck", "Sinus", "Gate", "Zufall", "Leer" };
        for (int i = 0; i < 7; ++i)
        {
            auto b = std::make_unique<juce::TextButton> (U (shapes[i]));
            b->setColour (juce::TextButton::buttonColourId, theme::well); b->setColour (juce::TextButton::textColourOffId, theme::ink);
            b->setColour (juce::ComboBox::outlineColourId, theme::line);
            b->onClick = [this, i] { d.p.shapeLane (lfo, i); curve.repaint(); };
            addAndMakeVisible (*b); shapeBtns.push_back (std::move (b));
        }
    }
    void paint (Graphics& g) override { g.setColour (theme::plateHi.withAlpha (0.5f)); g.fillRoundedRectangle (getLocalBounds().toFloat(), 8.0f); }
    void resized() override
    {
        auto b = getLocalBounds().reduced (8);
        auto tabs = b.removeFromTop (28); const int w = tabs.getWidth() / NUM_LFOS;
        for (auto& c : chips) c->setBounds (tabs.removeFromLeft (w).withTrimmedRight (4));
        b.removeFromTop (6);
        auto side = b.removeFromRight (152); b.removeFromRight (6);
        sync.setBounds (side.removeFromTop (24)); side.removeFromTop (3);
        trig.setBounds (side.removeFromTop (24)); side.removeFromTop (3);
        rate.setBounds (side.removeFromBottom (76)); side.removeFromBottom (3);
        div.setBounds (side);
        auto row = b.removeFromBottom (24); const int sw = row.getWidth() / 7;
        for (auto& s : shapeBtns) s->setBounds (row.removeFromLeft (sw).reduced (1, 0));
        b.removeFromBottom (4); curve.setBounds (b);
    }
    void tick() override
    {
        curve.tick(); sync.tick(); trig.tick(); div.tick(); rate.tick();
        for (auto& c : chips) c->tick();
        const bool synced = d.p.rawValue (lfoParam (lfo, LF_SYNC)) > 0.5f;
        div.setAlpha (synced ? 1.0f : 0.35f); rate.setAlpha (synced ? 0.35f : 1.0f);
    }
private:
    Ed& d; int lfo; CurveEdit curve; Strip sync, trig, div; Knob rate;
    std::vector<std::unique_ptr<SourceChip>> chips;
    std::vector<std::unique_ptr<juce::TextButton>> shapeBtns;
};

/** Eine Ebene als Zeile: alles, was den Klang dieser Ebene formt. */
class ToggleBtn : public Ticking
{
public:
    ToggleBtn (Ed& ed, int index, String label, Colour on) : d (ed), ref { ed.p.param (index) }, text (std::move (label)), onColour (on) {}
    void paint (Graphics& g) override
    {
        const bool on = ref.norm() > 0.5f;
        g.setColour (on ? onColour : theme::well); g.fillRoundedRectangle (getLocalBounds().toFloat(), 4.0f);
        g.setColour (on ? theme::well : theme::ink); g.setFont (theme::font (13.0f, true));
        g.drawText (text, getLocalBounds(), juce::Justification::centred, false);
    }
    void mouseDown (const juce::MouseEvent&) override { ref.begin(); ref.setNorm (ref.norm() > 0.5f ? 0.0f : 1.0f); ref.end(); repaint(); }
    void tick() override { const float v = ref.norm(); if (v != last) { last = v; repaint(); } }
private:
    Ed& d; PRef ref; String text; Colour onColour; float last = -1;
};

/** Eine Ebene in der Mischleiste: Klick waehlt sie zum Bearbeiten aus. */
class LayerStrip : public Ticking
{
public:
    LayerStrip (Ed& ed, int layerIndex) : d (ed), l (layerIndex),
        mute (ed, modeParam (ed.mode, Y (l, LY_MUTE)), "M", theme::hot), solo (ed, modeParam (ed.mode, Y (l, LY_SOLO)), "S", ed.acc),
        level (ed, modeParam (ed.mode, Y (l, LY_LVL)), U ("Pegel"))
    {
        addAndMakeVisible (mute); addAndMakeVisible (solo); addAndMakeVisible (level);
        fxBtn.setButtonText ("FX");
        fxBtn.setColour (juce::TextButton::buttonColourId, theme::well); fxBtn.setColour (juce::TextButton::textColourOffId, theme::ink);
        fxBtn.setColour (juce::ComboBox::outlineColourId, theme::line);
        fxBtn.onClick = [this] { d.e.fxScope = l + 1; d.e.selectedSlot = -1; d.e.showPage (2); };
        eqBtn.setButtonText ("EQ");
        eqBtn.setColour (juce::TextButton::buttonColourId, theme::well); eqBtn.setColour (juce::TextButton::textColourOffId, theme::ink);
        eqBtn.setColour (juce::ComboBox::outlineColourId, theme::line);
        eqBtn.onClick = [this] { d.e.eqScope = l + 1; d.e.showPage (6); };
        addAndMakeVisible (fxBtn); addAndMakeVisible (eqBtn);
    }
    bool selected() const { return d.e.layerTab == l; }
    void paint (Graphics& g) override
    {
        auto b = getLocalBounds().toFloat();
        g.setColour (selected() ? d.acc.withAlpha (0.22f) : theme::plateHi.withAlpha (0.5f)); g.fillRoundedRectangle (b, 8.0f);
        if (selected()) { g.setColour (d.acc); g.drawRoundedRectangle (b.reduced (1.0f), 8.0f, 2.0f); }
        const auto v = [&] (int p) { return d.p.rawValue (modeParam (d.mode, Y (l, p))); };
        g.setColour (theme::ink); g.setFont (theme::font (16.0f, true));
        g.drawText (U (layerName (d.mode, l)), 12, 8, 150, 22, juce::Justification::centredLeft, false);
        const auto* smp = d.p.samples[sampleSlot (d.mode, l)].load();
        const String what = v (LY_SRC) > 0.5f ? (smp != nullptr ? U (smp->name) : U ("Sample fehlt")) : U (waveInfos()[juce::jlimit (0, NUM_TABLES - 1, (int) v (LY_TABLE))].name);
        g.setColour (theme::dim); g.setFont (theme::font (12.5f));
        g.drawText (what, 12, 32, 170, 18, juce::Justification::centredLeft, true);
    }
    void resized() override
    {
        auto b = getLocalBounds().reduced (6);
        level.setBounds (b.removeFromRight (70)); b.removeFromRight (4);
        auto r = b.removeFromRight (150).withSizeKeepingCentre (150, 26);
        mute.setBounds (r.removeFromLeft (30)); r.removeFromLeft (2); solo.setBounds (r.removeFromLeft (30)); r.removeFromLeft (4);
        fxBtn.setBounds (r.removeFromLeft (40)); r.removeFromLeft (2); eqBtn.setBounds (r);
    }
    void mouseDown (const juce::MouseEvent&) override { if (! selected()) { d.e.layerTab = l; d.e.requestRebuild(); } }
    void tick() override { mute.tick(); solo.tick(); level.tick(); repaintIfChanged(); }
    void repaintIfChanged()
    {
        const int t = (int) d.p.rawValue (modeParam (d.mode, Y (l, LY_TABLE))) * 2 + (int) d.p.rawValue (modeParam (d.mode, Y (l, LY_SRC)));
        if (t != shown) { shown = t; repaint(); }
    }
private:
    Ed& d; int l, shown = -1; ToggleBtn mute, solo; Knob level; juce::TextButton fxBtn, eqBtn;
};

/** Alle Werkzeuge der gewaehlten Ebene auf einmal: Quelle bis Ausgang in Signalrichtung. */
class LayerEditor : public Ticking
{
public:
    LayerEditor (Ed& ed, int layerIndex) : d (ed), l (layerIndex)
    {
        const auto add = [&] (const char* t) { panels.push_back (std::make_unique<Panel> (d, U (t))); addAndMakeVisible (*panels.back()); return panels.back().get(); };
        const auto strip = [&] (Panel* p, int param, int w) { p->headStrip = p->own (std::make_unique<Strip> (d, modeParam (d.mode, Y (l, param)))); p->headWidth = w; };

        auto* src = add ("Quelle"); src->oscIndex = l; src->fill = src->own (std::make_unique<WaveDisp> (d, l)); strip (src, LY_SRC, 130);
        src->choice (Y (l, LY_WARP), 120);
        src->choice (Y (l, LY_TABLE), 160, [] (int i) { return U (waveInfos()[i].group); });
        waveKnobs[0] = src->knob (Y (l, LY_WAVE), "Position"); waveKnobs[1] = src->knob (Y (l, LY_WARPAMT), "Warp");
        src->knob (Y (l, LY_TUNE), "Tune"); src->knob (Y (l, LY_FINE), "Fein");
        waveKnobs[2] = src->knob (Y (l, LY_UNI), "Stimmen"); waveKnobs[3] = src->knob (Y (l, LY_DETUNE), "Verst."); waveKnobs[4] = src->knob (Y (l, LY_WIDTH), "Breite");

        auto* amp = add ("Hüllkurve"); amp->fill = amp->own (std::make_unique<AmpDisp> (d, l)); strip (amp, LY_HOLD, 150);
        amp->knob (Y (l, LY_LEN), "Länge"); amp->knob (Y (l, LY_ATT), "Attack"); amp->knob (Y (l, LY_CURVE), "Kurve");
        susKnob = amp->knob (Y (l, LY_SUS), "Sustain"); amp->knob (Y (l, LY_REL), "Release");

        auto* pit = add ("Pitch"); pit->fill = pit->own (std::make_unique<PitchDisp> (d, l));
        pit->knob (Y (l, LY_PAMT), "Menge"); pit->knob (Y (l, LY_PTIME), "Zeit"); pit->knob (Y (l, LY_PCURVE), "Kurve"); pit->knob (Y (l, LY_GLIDE), "Tail Pitch");

        auto* fil = add ("Filter"); fil->fill = fil->own (std::make_unique<FilterDisp> (d, l)); fil->choice (Y (l, LY_FTYPE), 110);
        filterKnobs[0] = fil->knob (Y (l, LY_CUT), "Cutoff"); filterKnobs[1] = fil->knob (Y (l, LY_RES), "Reso");
        filterKnobs[2] = fil->knob (Y (l, LY_FAMT), "Env"); filterKnobs[3] = fil->knob (Y (l, LY_FDEC), "Zeit");

        auto* drv = add ("Drive"); drv->fill = drv->own (std::make_unique<DriveDisp> (d, l));
        drv->choice (Y (l, LY_DRV2TYPE), 96); drv->choice (Y (l, LY_DRVTYPE), 96);
        drv->knob (Y (l, LY_PREAMT), "Boost"); boostKnob = drv->knob (Y (l, LY_PREF), "Boost Hz");
        drv->knob (Y (l, LY_DRV), "Stufe 1"); toneKnob = drv->knob (Y (l, LY_DRVTONE), "Ton"); drv->knob (Y (l, LY_DRV2), "Stufe 2");

        auto* bas = add ("Bass"); strip (bas, LY_SUBOCT, 66);
        bas->headItems.push_back ({ bas->own (std::make_unique<PatchBtn> (d, l)), 112 });
        bas->choice (Y (l, LY_KEY), 100);
        bas->fill = bas->own (std::make_unique<KeyHint> (d, l));
        bas->knob (Y (l, LY_SUB), "Sub"); bas->knob (Y (l, LY_H2), "Oberton 2"); bas->knob (Y (l, LY_H3), "Oberton 3"); bas->knob (Y (l, LY_H5), "Oberton 5");
        bas->knob (Y (l, LY_MONO), "Mono bis");

        auto* mix = add ("Ausgang"); mix->headStrip = mix->own (std::make_unique<Strip> (d, modeParam (d.mode, Y (l, LY_PHASE)))); mix->headWidth = 100;
        mix->knob (Y (l, LY_LOWCUT), "Lowcut"); mix->knob (Y (l, LY_PAN), "Pan");
    }
    /** Zeigt, welche Frequenz die letzte Taste auf dieser Ebene wirklich spielt. */
    struct KeyHint : public Ticking
    {
        KeyHint (Ed& ed, int layerIndex) : d (ed), l (layerIndex) {}
        void paint (Graphics& g) override
        {
            auto b = getLocalBounds().toFloat();
            g.setColour (theme::well); g.fillRoundedRectangle (b, 6.0f);
            const int key = (int) d.p.rawValue (modeParam (d.mode, Y (l, LY_KEY)));
            const int n = d.p.lastNote.load();
            float hz = 440.0f * std::pow (2.0f, ((float) (n >= 0 ? n : 60) - 69.0f) / 12.0f);
            if (key == 1) { while (hz >= 80.0f) hz *= 0.5f; while (hz < 40.0f) hz *= 2.0f; }
            if (key == 2) hz = 440.0f * std::pow (2.0f, (d.p.rawValue (modeParam (d.mode, Y (l, LY_ROOT))) - 69.0f) / 12.0f);
            const char* t = key == 1 ? "Bass-Lage: Jede Taste landet zwischen 40 und 80 Hz" : key == 2 ? "Fest: Spielt immer dieselbe Tonhöhe" : "Normal: Spielt die echte Tonhöhe der Taste";
            g.setColour (theme::ink); g.setFont (theme::font (16.0f, true));
            g.drawText (hzText (hz), b.withTrimmedBottom (b.getHeight() * 0.42f), juce::Justification::centred, false);
            g.setColour (theme::dim); g.setFont (theme::font (12.5f));
            g.drawFittedText (U (t), b.withTrimmedTop (b.getHeight() * 0.58f).toNearestInt().reduced (6, 0), juce::Justification::centred, 2, 0.8f);
        }
        void tick() override { repaint(); }
        Ed& d; int l;
    };
    void resized() override
    {
        auto b = getLocalBounds();
        auto row1 = b.removeFromTop (b.getHeight() / 2); b.removeFromTop (4); row1.removeFromBottom (0);
        const auto place = [] (Panel& p, juce::Rectangle<int>& r, int w) { p.setBounds (w > 0 ? r.removeFromLeft (w).withTrimmedRight (4) : r); };
        place (*panels[0], row1, 560); place (*panels[1], row1, 380); place (*panels[2], row1, 0);
        place (*panels[3], b, 300); place (*panels[4], b, 390); place (*panels[5], b, 400); place (*panels[6], b, 0);
    }
    void tick() override
    {
        for (auto& p : panels) p->tick();
        for (auto& p : panels) for (auto* c : p->getChildren()) if (auto* k = dynamic_cast<KeyHint*> (c)) k->tick();
        const auto v = [&] (int p) { return d.p.rawValue (modeParam (d.mode, Y (l, p))); };
        const bool off = v (LY_MUTE) > 0.5f;
        for (auto& p : panels) p->setAlpha (off ? 0.45f : 1.0f);
        const bool sample = v (LY_SRC) > 0.5f;
        for (auto* k : waveKnobs) k->setAlpha (sample ? 0.3f : 1.0f);
        waveKnobs[1]->setAlpha (sample || (int) v (LY_WARP) == 0 ? 0.3f : 1.0f);
        const bool fOff = (int) v (LY_FTYPE) == 9;
        for (auto* k : filterKnobs) k->setAlpha (fOff ? 0.3f : 1.0f);
        toneKnob->setAlpha (v (LY_DRV) <= 0.0f ? 0.3f : 1.0f);
        boostKnob->setAlpha (v (LY_PREAMT) <= 0.0f ? 0.3f : 1.0f);
        susKnob->setAlpha (v (LY_HOLD) > 0.5f ? 1.0f : 0.3f);
    }
private:
    Ed& d; int l;
    std::vector<std::unique_ptr<Panel>> panels;
    Knob* waveKnobs[5] {}; Knob* filterKnobs[4] {}; Knob* toneKnob = nullptr; Knob* susKnob = nullptr; Knob* boostKnob = nullptr;
};

// ---------------- Seite: Synth ---------------------------------------------
class SynthPage : public Ticking
{
public:
    SynthPage (Ed& ed, std::function<int (std::vector<float>&, std::vector<float>&, float&)> src, std::function<void (std::vector<float>&)> spec)
        : d (ed), wave (d, src), spectrum (d, spec), env (d), lfo (d)
    {
        for (int l = 0; l < NUM_LAYERS; ++l) { rows.push_back (std::make_unique<LayerStrip> (d, l)); addAndMakeVisible (*rows.back()); }
        layer = std::make_unique<LayerEditor> (d, juce::jlimit (0, NUM_LAYERS - 1, d.e.layerTab)); addAndMakeVisible (*layer);
        addAndMakeVisible (env); addAndMakeVisible (lfo); addAndMakeVisible (spectrum);
        if (modeIsMono (d.mode)) addAndMakeVisible (wave);
        else { chord = std::make_unique<ChordBox> (d); addAndMakeVisible (*chord); }
    }
    struct ChordBox : public Ticking
    {
        explicit ChordBox (Ed& ed) : disp (ed), strip (ed, modeParam (ed.mode, M_CHORD), 5) { addAndMakeVisible (disp); addAndMakeVisible (strip); }
        void resized() override { auto b = getLocalBounds(); strip.setBounds (b.removeFromBottom (44)); b.removeFromBottom (3); disp.setBounds (b); }
        void tick() override { disp.tick(); strip.tick(); }
        ChordDisp disp; Strip strip;
    };
    void resized() override
    {
        auto b = getLocalBounds();
        auto bottom = b.removeFromBottom (268); b.removeFromBottom (6);
        auto mix = b.removeFromTop (70); b.removeFromTop (4);
        const int w = mix.getWidth() / NUM_LAYERS;
        for (auto& r : rows) r->setBounds (mix.removeFromLeft (w).withTrimmedRight (4));
        layer->setBounds (b);
        env.setBounds (bottom.removeFromLeft (380)); bottom.removeFromLeft (6);
        lfo.setBounds (bottom.removeFromLeft (500)); bottom.removeFromLeft (6);
        auto top = bottom.removeFromTop (bottom.getHeight() / 2 - 3); bottom.removeFromTop (6);
        wave.setBounds (top); if (chord != nullptr) chord->setBounds (top);
        spectrum.setBounds (bottom);
    }
    void tick() override
    {
        for (auto& r : rows) r->tick();
        layer->tick(); env.tick(); lfo.tick(); spectrum.tick();
        if (chord != nullptr) chord->tick(); else wave.tick();
    }
private:
    Ed& d; WaveShapeView wave; Spectrum spectrum; EnvPanel env; LfoPanel lfo;
    std::vector<std::unique_ptr<LayerStrip>> rows; std::unique_ptr<LayerEditor> layer; std::unique_ptr<ChordBox> chord;
};

// ---------------- Seite: EQ ------------------------------------------------
static const char* const eqKindNames[8] = { "Glocke", "Low Shelf", "High Shelf", "Low Cut", "High Cut", "Notch", "Bandpass", "Tilt" };

/** Zugriff auf die Baender eines EQ: der grosse EQ je Bereich oder ein EQ in der FX-Kette. Werte sind echte Werte (Hz, dB). */
struct EqAccess
{
    int bands = EQ_BANDS;
    std::function<float (int band, int field)> get;
    std::function<void (int band, int field, float real)> set;
    std::function<void (int band, int field, bool start)> gesture;
    std::function<int&()> selected;
    std::function<bool (int field)> has;
    static EqAccess pageEq (Ed& d, int eq)
    {
        EqAccess a;
        a.get = [&d, eq] (int b, int f) { return d.p.rawValue (eqParam (eq, b, f)); };
        a.set = [&d, eq] (int b, int f, float v) { PRef r { d.p.param (eqParam (eq, b, f)) }; r.setReal (v); };
        a.gesture = [&d, eq] (int b, int f, bool st) { PRef r { d.p.param (eqParam (eq, b, f)) }; if (st) r.begin(); else r.end(); };
        a.selected = [&d]() -> int& { return d.e.eqBand; };
        a.has = [] (int) { return true; };
        return a;
    }
    static EqAccess slotEq (Ed& d, int slot)
    {
        EqAccess a; a.bands = FX_EQ_BANDS;
        const auto idx = [] (int b, int f)
        {
            switch (f) { case E_ON: return b * FX_EQ_STRIDE; case E_TYPE: return b * FX_EQ_STRIDE + 1; case E_FREQ: return b * FX_EQ_STRIDE + 2;
                         case E_GAIN: return b * FX_EQ_STRIDE + 3; case E_Q: return b * FX_EQ_STRIDE + 4; case E_SLOPE: return 30; default: return -1; }
        };
        const FxP* info = fxInfo (FX_EQ);
        a.get = [&d, slot, idx, info] (int b, int f) -> float
        {
            const int k = idx (b, f);
            if (k < 0) return f == E_THR ? -24.0f : 0.0f;
            return fxReal (info[k], d.p.rawValue (slotParam (slot, S_P1 + k)));
        };
        a.set = [&d, slot, idx, info] (int b, int f, float v) { const int k = idx (b, f); if (k >= 0) d.p.param (slotParam (slot, S_P1 + k))->setValueNotifyingHost (fxNorm (info[k], v)); };
        a.gesture = [&d, slot, idx] (int b, int f, bool st) { const int k = idx (b, f); if (k < 0) return; auto* p = d.p.param (slotParam (slot, S_P1 + k)); if (st) p->beginChangeGesture(); else p->endChangeGesture(); };
        a.selected = [&d]() -> int& { return d.e.fxBand; };
        a.has = [] (int f) { return f != E_DYN && f != E_THR && f != E_STEREO; };
        return a;
    }
};

/** Kurve und Punkte ueber dem Analyzer wie in Pro-Q: Ziehen = Frequenz und Gain (Shift fein), Mausrad = Q,
    Doppelklick leer = neues Band, Doppelklick auf Punkt = aus, Rechtsklick = Form. Die Punkte haengen nur an ihren Werten. */
class EqGraph : public Ticking
{
public:
    EqGraph (Ed& ed, Spectrum& s, EqAccess access) : d (ed), spec (s), a (std::move (access)) { setOpaque (false); }
    bool hitTest (int x, int y) override { return ! spec.tabs().contains (x, y); }
    float val (int band, int f) const { return a.get (band, f); }
    void read (int band, float* out) const { for (int k = 0; k < E_COUNT; ++k) out[k] = a.get (band, k); }
    void put (int band, int f, float v) { a.gesture (band, f, true); a.set (band, f, v); a.gesture (band, f, false); }
    int& sel() const { return a.selected(); }
    float range() const { return d.e.eqRange == 0 ? 15.0f : 30.0f; }
    Rectangle<float> area() const { return spec.plot(); }
    float yOf (float db) const { const auto b = area(); return juce::jlimit (b.getY(), b.getBottom(), b.getCentreY() - db / range() * b.getHeight() * 0.48f); }
    static bool flat (int kind) { return kind == EQ_LOWCUT || kind == EQ_HIGHCUT || kind == EQ_NOTCH || kind == EQ_BANDPASS; }
    static Colour bandColour (int i) { static const juce::uint32 c[8] = { 0xffff5a5a, 0xffffa33a, 0xffffe04a, 0xff7be36a, 0xff3fd6c8, 0xff4aa3ff, 0xff9d7bff, 0xffff6fd0 }; return Colour (c[i & 7]); }
    juce::Point<float> node (int band) const
    {
        float q[E_COUNT]; read (band, q); const auto b = area();
        return { b.getX() + logX (juce::jlimit (20.0f, 20000.0f, q[E_FREQ])) * b.getWidth(), yOf (flat ((int) q[E_TYPE]) ? 0.0f : q[E_GAIN]) };
    }
    int nodeAt (juce::Point<int> p) const
    {
        int best = -1; float dist = 14.0f;
        for (int i = 0; i < a.bands; ++i)
        {
            if (val (i, E_ON) < 0.5f) continue;
            const float r = node (i).getDistanceFrom (p.toFloat());
            if (r < dist) { dist = r; best = i; }
        }
        return best;
    }
    void paint (Graphics& g) override
    {
        // Die Kurve wird mit der echten Rechen-Abtastrate gezeichnet (inklusive Oversampling), so liegt jede Glocke genau unter ihrem Punkt
        const auto b = area();
        const float sr = juce::jmax (22050.0f, (float) d.p.currentSampleRate()) * (float) (1 << juce::jlimit (0, 2, (int) d.p.rawValue (G_QUALITY)));
        g.setColour (theme::ink.withAlpha (0.35f)); g.fillRect (b.getX(), yOf (0.0f), b.getWidth(), 1.0f);
        g.setFont (theme::font (11.5f));
        for (float db : { -0.66f, -0.33f, 0.33f, 0.66f })
        {
            const float v = db * range();
            g.setColour (theme::line.withAlpha (0.5f)); g.fillRect (b.getX(), yOf (v), b.getWidth(), 1.0f);
            g.setColour (theme::dim); g.drawText (String ((int) std::round (v)), Rectangle<float> (b.getRight() - 30, yOf (v) - 13, 28, 13), juce::Justification::centredRight, false);
        }
        float q[EQ_BANDS][E_COUNT]; for (int i = 0; i < a.bands; ++i) read (i, q[i]);
        const auto curve = [&] (int only)
        {
            Path p;
            for (int i = 0; i <= 360; ++i)
            {
                const float x = (float) i / 360.0f, hz = xHz (x); float db = 0;
                for (int k = 0; k < a.bands; ++k)
                    if (q[k][E_ON] > 0.5f && (only < 0 || only == k)) db += bandDb (q[k], juce::jmin (hz, sr * 0.49f), sr);
                const float px = b.getX() + x * b.getWidth();
                if (i == 0) p.startNewSubPath (px, yOf (db)); else p.lineTo (px, yOf (db));
            }
            return p;
        };
        // Jedes Band als eigene, farbige Flaeche, die Summe als helle Linie
        for (int k = 0; k < a.bands; ++k)
        {
            if (q[k][E_ON] < 0.5f) continue;
            auto p = curve (k), f = p;
            f.lineTo (b.getRight(), yOf (0)); f.lineTo (b.getX(), yOf (0)); f.closeSubPath();
            const bool on = k == sel();
            g.setColour (bandColour (k).withAlpha (on ? 0.22f : 0.08f)); g.fillPath (f);
            if (on) { g.setColour (bandColour (k).withAlpha (0.7f)); g.strokePath (p, juce::PathStrokeType (1.2f)); }
        }
        g.setColour (theme::ink); g.strokePath (curve (-1), juce::PathStrokeType (2.4f));
        for (int i = 0; i < a.bands; ++i)
        {
            if (q[i][E_ON] < 0.5f) continue;
            const auto c = node (i);
            if (a.has (E_DYN) && std::fabs (q[i][E_DYN]) > 0.01f)
            {   // Dynamik: Strich zeigt, wie weit das Band fahren kann
                g.setColour (theme::hot); g.fillRect (c.x - 1.5f, juce::jmin (c.y, yOf (q[i][E_GAIN] + q[i][E_DYN])), 3.0f, std::fabs (yOf (q[i][E_GAIN] + q[i][E_DYN]) - c.y));
            }
            const bool on = i == sel(), over = i == hoverNode;
            const float r = on || over ? 10.5f : 9.0f;
            g.setColour (bandColour (i)); g.fillEllipse (c.x - r, c.y - r, r * 2, r * 2);
            if (on) { g.setColour (theme::ink); g.drawEllipse (c.x - r - 2, c.y - r - 2, r * 2 + 4, r * 2 + 4, 1.6f); }
            g.setColour (Colour (0xff15121c)); g.setFont (theme::font (12.5f, true));
            g.drawText (String (i + 1), Rectangle<float> (c.x - 9.0f, c.y - 9.0f, 18.0f, 18.0f), juce::Justification::centred, false);
        }
        const int show = hoverNode >= 0 ? hoverNode : sel();
        if (show >= 0 && show < a.bands && q[show][E_ON] > 0.5f)
        {
            const auto* s = q[show];
            g.setColour (theme::ink); g.setFont (theme::font (13.0f, true));
            g.drawText (String (show + 1) + "  " + U (eqKindNames[(int) s[E_TYPE]]) + "  " + hzText (s[E_FREQ]) + "  " + String (s[E_GAIN], 1) + " dB  Q " + String (s[E_Q], 2),
                        Rectangle<float> (b.getX() + 8, b.getBottom() - 22, 460, 18), juce::Justification::centredLeft, false);
        }
        else if (std::none_of (q, q + a.bands, [] (const float* x) { return x[E_ON] > 0.5f; }))
        {
            g.setColour (theme::dim); g.setFont (theme::font (15.0f));
            g.drawText (U ("Doppelklick in die Fläche setzt ein Band."), b, juce::Justification::centred, false);
        }
    }
    void select (int band) { if (band != sel()) { sel() = band; bandChanged = true; } }
    void mouseDown (const juce::MouseEvent& e) override
    {
        const int n = nodeAt (e.getPosition());
        spec.clearHover();
        if (n < 0) return;
        select (n);
        if (e.mods.isPopupMenu()) { menu (n); return; }
        grabbed = n; startPos = node (n); a.gesture (n, E_FREQ, true); a.gesture (n, E_GAIN, true);
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (grabbed < 0) return;
        const auto b = area();
        // Shift: zehnmal feiner, so lassen sich Glocken genau setzen
        const float k = e.mods.isShiftDown() ? 0.1f : 1.0f;
        const float px = startPos.x + (float) e.getDistanceFromDragStartX() * k, py = startPos.y + (float) e.getDistanceFromDragStartY() * k;
        a.set (grabbed, E_FREQ, juce::jlimit (20.0f, 20000.0f, xHz (juce::jlimit (0.0f, 1.0f, (px - b.getX()) / b.getWidth()))));
        if (! flat ((int) val (grabbed, E_TYPE)))
            a.set (grabbed, E_GAIN, juce::jlimit (-30.0f, 30.0f, (b.getCentreY() - py) / (b.getHeight() * 0.48f) * range()));
        repaint();
    }
    void mouseUp (const juce::MouseEvent&) override
    {
        if (grabbed >= 0) { a.gesture (grabbed, E_FREQ, false); a.gesture (grabbed, E_GAIN, false); grabbed = -1; }
        if (bandChanged) { bandChanged = false; d.e.requestRebuild(); }
    }
    void mouseMove (const juce::MouseEvent& e) override
    {
        spec.setHover (e.getPosition());
        const int n = nodeAt (e.getPosition());
        if (n != hoverNode) { hoverNode = n; repaint(); }
    }
    void mouseExit (const juce::MouseEvent&) override { spec.clearHover(); hoverNode = -1; repaint(); }
    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
    {
        const int n = nodeAt (e.getPosition()), t = n >= 0 ? n : sel();
        if (t < 0 || t >= a.bands) return;
        put (t, E_Q, juce::jlimit (0.1f, 18.0f, val (t, E_Q) * std::exp (w.deltaY * 1.2f)));
        repaint();
    }
    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        const int n = nodeAt (e.getPosition());
        if (n >= 0) { put (n, E_ON, 0); d.e.requestRebuild(); return; }
        for (int i = 0; i < a.bands; ++i)
            if (val (i, E_ON) < 0.5f)
            {
                const auto b = area(); const float hz = xHz (juce::jlimit (0.0f, 1.0f, ((float) e.x - b.getX()) / b.getWidth()));
                const float db = juce::jlimit (-30.0f, 30.0f, (b.getCentreY() - (float) e.y) / (b.getHeight() * 0.48f) * range());
                const int kind = hz < 45.0f ? EQ_LOWCUT : hz > 13000.0f ? EQ_HIGHCUT : EQ_BELL;
                put (i, E_TYPE, (float) kind); put (i, E_FREQ, hz); put (i, E_GAIN, kind == EQ_BELL ? std::round (db * 2.0f) / 2.0f : 0.0f); put (i, E_Q, 1); put (i, E_ON, 1);
                sel() = i; d.e.requestRebuild();
                return;
            }
    }
    void menu (int band)
    {
        juce::PopupMenu m;
        const int kind = (int) val (band, E_TYPE);
        for (int i = 0; i < 8; ++i) m.addItem (1 + i, U (eqKindNames[i]), true, i == kind);
        m.addSeparator();
        if (a.has (E_SLOPE) && a.bands == EQ_BANDS)
            for (int i = 0; i < 3; ++i) m.addItem (30 + i, U (i == 0 ? "Flanke 12 dB" : i == 1 ? "Flanke 24 dB" : "Flanke 48 dB"), true, (int) val (band, E_SLOPE) == i);
        m.addItem (21, U ("Gain auf 0"));
        m.addItem (20, U ("Band ausschalten"));
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this), [sp = SafePointer<EqGraph> (this), band] (int r)
        {
            if (sp == nullptr || r <= 0) return;
            if (r == 20) sp->put (band, E_ON, 0);
            else if (r == 21) sp->put (band, E_GAIN, 0);
            else if (r >= 30) sp->put (band, E_SLOPE, (float) (r - 30));
            else sp->put (band, E_TYPE, (float) (r - 1));
            sp->d.e.requestRebuild();
        });
    }
private:
    Ed& d; Spectrum& spec; EqAccess a; int grabbed = -1, hoverNode = -1; bool bandChanged = false; juce::Point<float> startPos;
};
// ---------------- Seite: FX ------------------------------------------------
class FxVisual : public Ticking
{
public:
    FxVisual (Ed& ed, int slotIndex) : d (ed), slot (slotIndex) { for (int k = 1; k < 3; ++k) hist[(size_t) k].fill (-100.0f); ottSmooth.fill (0.0f); ottSmooth[1] = ottSmooth[2] = -100.0f; }
    /** Liegt die Anzeige ueber dem Spektrum, entfaellt der Hintergrund und Baender lassen sich ziehen. */
    void attachTo (Spectrum* s) { link = s; setOpaque (false); }
    bool hitTest (int x, int y) override { return link == nullptr || ! link->tabs().contains (x, y); }
    Rectangle<float> area() const
    {
        if (link != nullptr) return link->plot();
        return getLocalBounds().toFloat().reduced (10.0f);
    }
    juce::Point<float> handle (int band) const
    {
        const auto b = area();
        if (type() == FX_FILTER) return { b.getX() + logX (v (1)) * b.getWidth(), b.getY() + (1.0f - v (2)) * b.getHeight() };
        const int fi = band * 2 + 1, gi = band * 2;
        return { b.getX() + logX (v (fi)) * b.getWidth(), b.getBottom() - (0.5f + v (gi) / 60.0f) * b.getHeight() };
    }
    int handles() const { return type() == FX_EQ ? 3 : type() == FX_FILTER ? 1 : 0; }
    void setReal (int k, float value)
    {
        d.p.param (slotParam (slot, S_P1 + k))->setValueNotifyingHost (fxNorm (fxInfo (type())[k], value));
    }
    void mouseMove (const juce::MouseEvent& e) override { if (link != nullptr) link->setHover (e.getPosition()); }
    void mouseExit (const juce::MouseEvent&) override { if (link != nullptr) link->clearHover(); }
    void mouseDown (const juce::MouseEvent& e) override
    {
        grabbed = -1; float best = 18.0f;
        for (int i = 0; i < handles(); ++i)
            if (const float dist = handle (i).getDistanceFrom (e.position); dist < best) { best = dist; grabbed = i; }
        if (grabbed < 0) return;
        for (int k = 0; k < FX_PARAMS; ++k) d.p.param (slotParam (slot, S_P1 + k))->beginChangeGesture();
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (grabbed < 0) return;
        const auto b = area();
        const float nx = juce::jlimit (0.0f, 1.0f, (e.position.x - b.getX()) / b.getWidth());
        const float ny = juce::jlimit (0.0f, 1.0f, (b.getBottom() - e.position.y) / b.getHeight());
        if (type() == FX_FILTER) { setReal (1, xHz (nx)); setReal (2, ny); }
        else { setReal (grabbed * 2 + 1, xHz (nx)); setReal (grabbed * 2, (ny - 0.5f) * 60.0f); }
        if (link != nullptr) link->setHover (e.getPosition());
    }
    void mouseUp (const juce::MouseEvent&) override
    {
        if (grabbed < 0) return;
        for (int k = 0; k < FX_PARAMS; ++k) d.p.param (slotParam (slot, S_P1 + k))->endChangeGesture();
        grabbed = -1;
    }
    float v (int k) const { return fxReal (fxInfo (type())[k], d.p.rawValue (slotParam (slot, S_P1 + k))); }
    int type() const { return (int) d.p.rawValue (slotParam (slot, S_TYPE)); }
    void tick() override
    {
        float sum = (float) type();
        for (int k = 0; k < FX_PARAMS; ++k) sum += d.p.rawValue (slotParam (slot, S_P1 + k)) * (float) (k + 2);
        const int ty = type();
        const bool moving = ty == FX_CHORUS || ty == FX_FLANGER || ty == FX_PHASER || ty == FX_FILTER;   // LFO laeuft sichtbar mit
        const bool live = ty == FX_LIMITER || ty == FX_DIMENSION || ty == FX_UTILITY || ty == FX_STEREO || ty == FX_COMP || ty == FX_OTT || ty == FX_TRANSIENT;
        if (ty == FX_COMP || ty == FX_TRANSIENT || ty == FX_OTT)
        {
            const auto& m = d.p.engine.slotMeters (slot);
            for (int k = 0; k < 6; ++k) { const float x = m[(size_t) k].load (std::memory_order_relaxed); hist[(size_t) k][(size_t) hPos] = x; ottSmooth[(size_t) k] += (x - ottSmooth[(size_t) k]) * 0.35f; }
            hPos = (hPos + 1) % (int) hist[0].size();
        }
        if (moving) phase += 0.033f * v (ty == FX_FILTER ? 4 : 0);
        if (ty == FX_LIMITER)
        {
            const float gr = d.p.engine.slotMeters (slot)[0].load (std::memory_order_relaxed);
            grHist[(size_t) grPos] = gr; grPos = (grPos + 1) % (int) grHist.size();
        }
        if (sum != last || moving || live) { last = sum; repaint(); }
    }
    void paint (Graphics& g) override
    {
        auto o = getLocalBounds().toFloat();
        if (link == nullptr) { g.setColour (theme::well); g.fillRoundedRectangle (o, 6.0f); }
        auto b = area(); const int t = type();
        Path p;
        const auto curve = [&] (std::function<float (float)> fn)   // fn: x 0..1 -> y 0..1
        {
            for (int i = 0; i <= 240; ++i)
            {
                const float x = (float) i / 240.0f, y = b.getBottom() - juce::jlimit (-0.02f, 1.02f, fn (x)) * b.getHeight();
                if (i == 0) p.startNewSubPath (b.getX() + x * b.getWidth(), y); else p.lineTo (b.getX() + x * b.getWidth(), y);
            }
        };
        if (link == nullptr) { g.setColour (theme::line); g.drawHorizontalLine ((int) b.getCentreY(), b.getX(), b.getRight()); }
        switch (t)
        {
            case FX_DIST:       { const float gn = dbToGain (v (0)); const int ty = (int) v (1); const float base = FxSlot::distShape (v (3) * 0.3f, ty, v (3));
                                  curve ([&] (float x) { return 0.5f + 0.46f * (FxSlot::distShape ((x * 2 - 1) * gn + v (3) * 0.3f, ty, v (3)) - base); }); break; }
            case FX_SHAPER:     { const float gn = dbToGain (v (1)), bias = v (2) * 0.5f; const int ty = (int) v (0);
                                  if (v (6) > 0.5f) { g.setColour (theme::dim); g.setFont (theme::font (14.0f)); g.drawText (U ("Gezeichnete Kurve: unten bearbeiten"), b, juce::Justification::centred, false); return; }
                                  // Eingang waagrecht, Ausgang senkrecht, mit Gitter wie bei Kilohearts Shaper
                                  g.setColour (theme::line.withAlpha (0.5f));
                                  for (int i = 1; i < 4; ++i) { g.drawVerticalLine ((int) (b.getX() + b.getWidth() * i / 4.0f), b.getY(), b.getBottom()); g.drawHorizontalLine ((int) (b.getY() + b.getHeight() * i / 4.0f), b.getX(), b.getRight()); }
                                  g.setColour (theme::dim.withAlpha (0.4f)); g.drawLine (b.getX(), b.getBottom(), b.getRight(), b.getY(), 1.0f);
                                  curve ([&] (float x) { return 0.5f + 0.46f * FxSlot::shaperCurve ((x * 2 - 1) * gn + bias, ty); }); break; }
            case FX_DESTRUCTOR: { const float gn = dbToGain (v (0) + (v (7) > 0.5f ? 20.0f : 0.0f)), fo = v (1); const int ch = (int) v (6);
                                  const auto chr = [ch] (float x) { switch (ch) { case 1: return shape (x, 4); case 2: return x > 0 ? softClip (x * 1.5f) : softClip (x * 0.8f) * 0.9f;
                                      case 3: return softClip (x + 0.12f * x * x); case 4: return x >= 0 ? 1.0f - std::exp (-x * 1.6f) : -0.25f * (1.0f - std::exp (x * 1.6f)); default: return softClip (x); } };
                                  curve ([&] (float x) { const float i = (x * 2 - 1) * gn, s = chr (i); return 0.5f + 0.46f * (s + fo * (std::sin (i * 2.2f) - s)); }); break; }
            case FX_CLIP:       { const float gn = dbToGain (v (0)), ce = dbToGain (v (1)), s = v (2); const int art = (int) v (7);
                                  // Clip-Grenze als Linie, wie bei StandardCLIP
                                  g.setColour (juce::Colours::red.withAlpha (0.35f));
                                  for (float yy : { 0.5f + 0.46f * ce, 0.5f - 0.46f * ce }) g.drawHorizontalLine ((int) (b.getBottom() - yy * b.getHeight()), b.getX(), b.getRight());
                                  curve ([&] (float x) { const float i = (x * 2 - 1) * gn / ce; float y;
                                      switch (art) { case 1: y = softClip (i * (1.0f + s)); break; case 2: y = std::tanh (i * 1.1f + 0.08f * i * i); break;
                                          case 3: { const float h = juce::jlimit (-1.0f, 1.0f, i); y = h + 0.12f * std::sin (juce::jlimit (-3.0f, 3.0f, i - h) * 3.0f); break; }
                                          default: y = juce::jlimit (-1.0f, 1.0f, i) * (1 - s) + softClip (i) * s; }
                                      return 0.5f + 0.46f * ce * y; }); break; }
            case FX_CRUSH:      { const float st = std::pow (2.0f, v (0) - 1); curve ([&] (float x) { return 0.5f + 0.46f * std::round ((x * 2 - 1) * st) / st; }); break; }
            case FX_FILTER:     { const float fc = v (1) * std::pow (2.0f, std::sin (phase * 6.283f) * v (5) * 3.0f); const int ft = (int) v (0);
                                  const auto mag = [&] (float hz) -> float
                                  {
                                      if (ft == 4) { const float m = svfMag (0, hz, fc, v (2) * 0.75f); return m * m; }
                                      if (ft == 5) { const float m = svfMag (1, hz, fc, v (2) * 0.75f); return m * m; }
                                      if (ft == 6) return 1.0f + 2.0f * v (2) * svfMag (2, hz, fc, v (2));
                                      if (ft == 7) { const float w = hz / fc, k = v (2) * 4.1f, aa = 1 - w * w, bb = 2 * w;   // Moog: 1 / ((1 + jw)^4 + k)
                                                     const float re = aa * aa - bb * bb + k, im = 2 * aa * bb; return (1.0f + k * 0.35f) / std::sqrt (re * re + im * im + 1e-6f); }
                                      if (ft == 8 || ft == 9) { const float fb = (ft == 9 ? -1.0f : 1.0f) * v (2) * 0.97f, ph = 6.2831853f * hz / fc;
                                                                const float re = 1 - fb * std::cos (ph), im = fb * std::sin (ph); return (1.0f - std::fabs (fb) * 0.5f) / std::sqrt (re * re + im * im); }
                                      if (ft == 10) { static const float vw[5][3] = { { 800, 1150, 2900 }, { 350, 2000, 2800 }, { 270, 2140, 2950 }, { 450, 800, 2830 }, { 325, 700, 2530 } };
                                                      const int a = std::min ((int) v (10), 3); const float mm = v (10) - (float) a; float sum = 0; const float gk[3] = { 1, 0.7f, 0.4f };
                                                      for (int k = 0; k < 3; ++k) sum += gk[k] * svfMag (2, hz, (vw[a][k] + (vw[a + 1][k] - vw[a][k]) * mm) * std::sqrt (fc / 2500.0f), 0.75f + v (2) * 0.23f);
                                                      return sum * 0.6f; }
                                      return svfMag (ft, hz, fc, v (2));
                                  };
                                  curve ([&] (float x) { return 0.72f + 20.0f * std::log10 (mag (xHz (x)) + 1e-4f) / 60.0f; }); break; }
            case FX_EQ:         { Biquad a, m, h; const float sr = 44100; a.set (Biquad::LOWSHELF, v (1), v (0), 0.7f, sr); m.set (Biquad::PEAK, v (3), v (2), 1, sr); h.set (Biquad::HIGHSHELF, v (5), v (4), 0.7f, sr);
                                  const auto mag = [&] (const Biquad& q, float f) { return biquadDb (q, f, sr); };
                                  curve ([&] (float x) { const float f = xHz (x); return 0.5f + (mag (a, f) + mag (m, f) + mag (h, f)) / 60.0f; }); break; }
            case FX_CHORUS:     { const int vc = juce::jlimit (1, 4, (int) v (8)); const float dp = juce::jlimit (0.05f, 1.0f, v (1));
                                  for (int k = vc - 1; k >= 0; --k)
                                  {
                                      Path q; const float off = (float) k / (float) vc;
                                      for (int i = 0; i <= 200; ++i) { const float x = (float) i / 200.0f, y = b.getBottom() - (0.5f + 0.4f * dp * std::sin (6.283f * (x * 2 + phase + off))) * b.getHeight();
                                          if (i == 0) q.startNewSubPath (b.getX(), y); else q.lineTo (b.getX() + x * b.getWidth(), y); }
                                      g.setColour ((k == 0 ? d.acc : EqGraph::bandColour (k)).withAlpha (0.85f)); g.strokePath (q, juce::PathStrokeType (k == 0 ? 2.2f : 1.4f));
                                  }
                                  g.setColour (theme::dim); g.setFont (theme::font (13.0f));
                                  g.drawText (String (vc) + (vc == 1 ? " Stimme" : " Stimmen") + U ("   Verzögerung ") + String (v (2), 1) + " ms", b.reduced (10).removeFromTop (18), juce::Justification::topLeft, false);
                                  return; }
            case FX_FLANGER:    { // Kammfilter, der wandert: Kerben bei Vielfachen von 1 / Verzoegerung
                                  const float tau = 0.001f * (v (2) + v (2) * v (1) * 0.5f * (1 + std::sin (phase * 6.283f))), fb = v (3);
                                  curve ([&] (float x) { const float w = 6.2831853f * xHz (x) * tau, re = 1 - fb * std::cos (w), im = fb * std::sin (w);
                                                         const float mag = 0.5f * std::sqrt ((1 + std::cos (w)) * (1 + std::cos (w)) + std::sin (w) * std::sin (w)) / std::sqrt (re * re + im * im) * (1 - std::fabs (fb) * 0.5f);
                                                         return 0.6f + 20.0f * std::log10 (mag + 1e-3f) / 48.0f; }); break; }
            case FX_PHASER:     { // Kerben einer Allpass-Kette: |cos (N * phi / 2)|, Mitte wandert mit dem LFO
                                  const float fc = v (2) * std::pow (2.0f, std::sin (phase * 6.283f) * v (1) * 2.0f); const int st = juce::jmax (2, (int) std::round (v (4)));
                                  curve ([&] (float x) { const float f = xHz (x), ph = -2.0f * std::atan (f / fc), mag = std::fabs (std::cos ((float) st * ph * 0.25f));
                                                         return 0.12f + 0.8f * mag; }); break; }
            case FX_DELAY:      { // Echos links nach oben, rechts nach unten, Ping-Pong wechselt die Seite
                                  const float fb = v (1), pp = v (4);
                                  const float ms = v (6) > 0.5f ? (float) (fxDivBeats ((int) v (7)) * 60000.0 / juce::jmax (20.0, d.p.lastBpm.load())) : v (0);
                                  const float span = juce::jmax (ms * 6.5f, 800.0f), cy = b.getCentreY();
                                  g.setColour (theme::line); g.drawHorizontalLine ((int) cy, b.getX(), b.getRight());
                                  for (float t = 0; t < span; t += ms) g.drawVerticalLine ((int) (b.getX() + t / span * b.getWidth()), b.getY(), b.getBottom());
                                  float lvL = 1, lvR = 0;
                                  for (int i = 1; i < 40; ++i)
                                  {
                                      const float nL = (1 - pp) * lvL * fb + pp * lvR * fb + (i == 1 ? 0.0f : 0.0f), nR = (1 - pp) * lvR * fb + pp * lvL * fb;
                                      if (i == 1) { lvL = 1 - pp * 0.5f; lvR = pp * 0.5f + (1 - pp); }
                                      const float tL = ms * (float) i, tR = tL + v (11);
                                      if (tL > span) break;
                                      const float xl = b.getX() + tL / span * b.getWidth(), xr = b.getX() + tR / span * b.getWidth();
                                      g.setColour (d.acc); g.fillRoundedRectangle (xl - 3, cy - lvL * b.getHeight() * 0.46f, 6, lvL * b.getHeight() * 0.46f, 2.0f);
                                      g.setColour (EqGraph::bandColour (2)); g.fillRoundedRectangle (xr - 3, cy, 6, lvR * b.getHeight() * 0.46f, 2.0f);
                                      if (i > 1) { lvL = nL; lvR = nR; }
                                      if (lvL < 0.01f && lvR < 0.01f) break;
                                  }
                                  static const char* sty[] = { "Digital", "Tape", "BBD" };
                                  g.setColour (theme::ink); g.setFont (theme::font (13.0f, true));
                                  g.drawText ("L", b.reduced (8).removeFromTop (16), juce::Justification::topLeft, false);
                                  g.drawText ("R", b.reduced (8).removeFromBottom (16), juce::Justification::bottomLeft, false);
                                  g.setColour (theme::dim); g.setFont (theme::font (13.0f));
                                  g.drawText (String (ms, 0) + " ms   " + sty[juce::jlimit (0, 2, (int) v (12))], b.reduced (10).removeFromTop (18), juce::Justification::topRight, false);
                                  return; }
            case FX_REVERB:     { // Wie Valhalla: Zeitachse mit Pre-Delay, fruehe Reflexionen, Fahne; Hoehen verschwinden zuerst
                                  const float fb = v (8) > 0.5f ? 0.9999f : 0.7f + v (0) * 0.28f, rt = juce::jmin (12.0f, -3.0f * 0.031f / std::log10 (fb));
                                  const float pre = v (6) * 0.001f, span = juce::jmax (1.0f, juce::jmin (12.0f, pre + rt * 1.15f));
                                  const auto X = [&] (float t) { return b.getX() + t / span * b.getWidth(); };
                                  for (int band = 0; band < 2; ++band)
                                  {
                                      // band 0: tiefe Frequenzen, band 1: hohe, die schneller abklingen (Daempfung)
                                      const float r = band == 0 ? rt : rt * (1.0f - 0.75f * v (1));
                                      Path q; q.startNewSubPath (X (pre), b.getBottom());
                                      for (int i = 0; i <= 200; ++i) { const float t = (float) i / 200.0f * (span - pre);
                                          q.lineTo (X (pre + t), b.getBottom() - std::pow (10.0f, -3.0f * t / r) * b.getHeight() * (band == 0 ? 0.85f : 0.65f)); }
                                      q.lineTo (b.getRight(), b.getBottom()); q.closeSubPath();
                                      g.setColour ((band == 0 ? d.acc : EqGraph::bandColour (2)).withAlpha (band == 0 ? 0.35f : 0.4f)); g.fillPath (q);
                                  }
                                  juce::Random rnd (7);
                                  g.setColour (theme::ink.withAlpha (0.8f));
                                  for (int i = 0; i < 18; ++i) { const float t = pre + 0.004f + 0.08f * (float) i / 18.0f * (0.4f + v (0)), h = (0.5f + 0.4f * rnd.nextFloat()) * std::pow (10.0f, -3.0f * (t - pre) / rt);
                                      g.fillRect (X (t), b.getBottom() - h * b.getHeight() * 0.85f, 1.5f, h * b.getHeight() * 0.85f); }
                                  g.setColour (theme::dim); g.setFont (theme::font (13.0f));
                                  g.drawText ((v (8) > 0.5f ? String ("Freeze") : String (rt, 1) + " s") + "   Pre " + String (v (6), 0) + " ms", b.reduced (10).removeFromTop (18), juce::Justification::topRight, false);
                                  if (pre > 0.001f) { g.setColour (theme::line); g.drawVerticalLine ((int) X (pre), b.getY(), b.getBottom()); }
                                  return; }
            case FX_TAPE:       { // links Saettigung, rechts Frequenzgang mit Bass, Head Bump und Hoehen
                                  auto lb = b.removeFromLeft (juce::jmin (b.getHeight(), b.getWidth() * 0.35f)).reduced (4); b.removeFromLeft (12);
                                  const float dr = 1.0f + v (0) * 4.0f;
                                  Path q;
                                  for (int i = 0; i <= 120; ++i) { const float x = (float) i / 120.0f * 2 - 1, y = softClip (x * dr) / softClip (dr);
                                      const float px = lb.getX() + (x * 0.5f + 0.5f) * lb.getWidth(), py = lb.getCentreY() - y * lb.getHeight() * 0.46f;
                                      if (i == 0) q.startNewSubPath (px, py); else q.lineTo (px, py); }
                                  g.setColour (theme::line); g.drawRect (lb, 1.0f); g.drawLine (lb.getX(), lb.getBottom(), lb.getRight(), lb.getY(), 1.0f);
                                  g.setColour (d.acc); g.strokePath (q, juce::PathStrokeType (2.2f));
                                  Biquad sh, bump; const float sr = 44100; sh.set (Biquad::LOWSHELF, 90, v (4), 0.7f, sr); bump.set (Biquad::PEAK, v (9), v (8), 1.4f, sr);
                                  const auto mag = [&] (const Biquad& f, float hz) { return biquadDb (f, hz, sr); };
                                  const float hf = v (3) * (1.0f - 0.75f * v (10));
                                  Path fr;
                                  for (int i = 0; i <= 240; ++i) { const float x = (float) i / 240.0f, hz = xHz (x);
                                      const float db = mag (sh, hz) + (v (8) > 0.01f ? mag (bump, hz) : 0.0f) - 10.0f * std::log10 (1 + std::pow (hz / hf, 2.0f));
                                      const float y = b.getCentreY() - db / 24.0f * b.getHeight();
                                      if (i == 0) fr.startNewSubPath (b.getX(), y); else fr.lineTo (b.getX() + x * b.getWidth(), y); }
                                  g.setColour (theme::line); g.drawHorizontalLine ((int) b.getCentreY(), b.getX(), b.getRight());
                                  g.setColour (d.acc); g.strokePath (fr, juce::PathStrokeType (2.2f));
                                  return; }
            case FX_GATE:       { // Schritte des Musters, Hoehe = Pegel, Laenge = Anteil des Schritts
                                  static const unsigned pat[6] = { 0xAAAA, 0xFFFF, 0x9249, 0xB6DB, 0x4444, 0xCCCC };
                                  const int mu = (int) v (0); const float w = b.getWidth() / 16.0f, dep = v (1);
                                  for (int st = 0; st < 16; ++st)
                                  {
                                      const float lv = mu == 6 ? 1.0f : ((pat[juce::jmin (mu, 5)] >> st) & 1u) ? 1.0f : 0.0f;
                                      const float h = (1.0f - dep * (1.0f - lv)) * b.getHeight() * 0.9f;
                                      auto r = Rectangle<float> (b.getX() + w * (float) st + 2, b.getBottom() - h, (w - 4) * (lv > 0 ? v (3) : 1.0f), h);
                                      g.setColour ((lv > 0 ? d.acc : theme::dim).withAlpha (lv > 0 ? 0.85f : 0.35f)); g.fillRoundedRectangle (r, 3.0f);
                                      if (st % 4 == 0) { g.setColour (theme::line); g.drawVerticalLine ((int) (b.getX() + w * (float) st), b.getY(), b.getBottom()); }
                                  }
                                  return; }
            case FX_SHIFT:      { // Teiltoene vorher (grau) und nachher (hell): alles rutscht um die gleichen Hz
                                  const float sh = v (0);
                                  g.setColour (theme::dim); g.setFont (theme::font (11.0f));
                                  for (float hz : { 30.0f, 60.0f, 120.0f, 250.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f })
                                      g.drawText (hz >= 1000 ? String ((int) (hz / 1000)) + "k" : String ((int) hz), Rectangle<float> (b.getX() + logX (hz) * b.getWidth() - 18, b.getBottom() - 14, 36, 13), juce::Justification::centred, false);
                                  for (int k = 1; k <= 12; ++k)
                                  {
                                      const float f = 55.0f * (float) k, f2 = f + sh;
                                      const float x0 = b.getX() + logX (f) * b.getWidth(), h = b.getHeight() * 0.8f / std::sqrt ((float) k);
                                      g.setColour (theme::dim.withAlpha (0.6f)); g.fillRect (x0 - 1, b.getBottom() - 16 - h, 2.0f, h);
                                      if (f2 > 20.0f) { const float x1 = b.getX() + logX (f2) * b.getWidth(); g.setColour (d.acc); g.fillRect (x1 - 1.5f, b.getBottom() - 16 - h, 3.0f, h);
                                                        g.setColour (d.acc.withAlpha (0.4f)); g.drawLine (x0, b.getBottom() - 16 - h, x1, b.getBottom() - 16 - h, 1.0f); }
                                  }
                                  g.setColour (theme::ink); g.setFont (theme::font (13.0f, true));
                                  g.drawText ((sh >= 0 ? "+" : "") + String (sh, 0) + " Hz", b.reduced (10).removeFromTop (18), juce::Justification::topRight, false);
                                  return; }
            case FX_RING:       { // Eingang mal Traeger: Huelle (grau) und Produkt (hell)
                                  const float fr = v (0) / 220.0f;
                                  curve ([&] (float x) { const float in = std::sin (6.283f * x * 3.0f), car = v (1) < 0.5f ? std::sin (6.283f * x * 3.0f * fr * 4.0f)
                                                                                                   : (std::sin (6.283f * x * 3.0f * fr * 4.0f) > 0 ? 1.0f : -1.0f) * v (1) + std::sin (6.283f * x * 3.0f * fr * 4.0f) * (1 - v (1));
                                                         return 0.5f + 0.44f * in * car; });
                                  Path env; for (int i = 0; i <= 200; ++i) { const float x = (float) i / 200.0f, y = b.getBottom() - (0.5f + 0.44f * std::sin (6.283f * x * 3.0f)) * b.getHeight();
                                      if (i == 0) env.startNewSubPath (b.getX(), y); else env.lineTo (b.getX() + x * b.getWidth(), y); }
                                  g.setColour (theme::dim.withAlpha (0.6f)); g.strokePath (env, juce::PathStrokeType (1.2f)); break; }
            case FX_RUMBLE:     { // Kick (hell) und die Rumble-Fahne dahinter, die von der Kick weggeduckt wird
                                  const float pre = v (6) / 1000.0f, size = 0.15f + v (0 + 1) * 0.6f, span = 0.8f;
                                  Path k, r; k.startNewSubPath (b.getX(), b.getBottom()); r.startNewSubPath (b.getX(), b.getBottom());
                                  for (int i = 0; i <= 240; ++i)
                                  {
                                      const float t = (float) i / 240.0f * span, kick = std::exp (-t / 0.09f);
                                      const float tail = t < pre ? 0.0f : (1.0f - std::exp (-(t - pre) / 0.02f)) * std::exp (-(t - pre) / size) * v (0) * (1.0f - v (4) * kick);
                                      const float x = b.getX() + (float) i / 240.0f * b.getWidth();
                                      k.lineTo (x, b.getBottom() - kick * b.getHeight() * 0.9f); r.lineTo (x, b.getBottom() - tail * b.getHeight() * 0.9f);
                                  }
                                  for (auto* q : { &k, &r }) { q->lineTo (b.getRight(), b.getBottom()); q->closeSubPath(); }
                                  g.setColour (theme::ink.withAlpha (0.25f)); g.fillPath (k);
                                  g.setColour (d.acc.withAlpha (0.55f)); g.fillPath (r); g.setColour (d.acc); g.strokePath (r, juce::PathStrokeType (1.6f));
                                  g.setColour (theme::dim); g.setFont (theme::font (13.0f));
                                  g.drawText (U ("Kick"), b.reduced (10).removeFromTop (18), juce::Justification::topLeft, false);
                                  g.setColour (d.acc); g.drawText (U ("Rumble"), b.reduced (10).removeFromTop (38).removeFromBottom (18), juce::Justification::topLeft, false);
                                  return; }
            case FX_SIDECHAIN:  { const float a = v (2) / 600.0f, l = v (3) / 600.0f, de = v (1);
                                  curve ([&] (float x) { const float t = std::fmod (x * 2.0f, 1.0f) * 0.5f; float e = t < a ? t / a : t < a + l ? 1 - (t - a) / l : 0; e = e * e * (3 - 2 * e); return 0.95f * (1 - de * e); }); break; }
            case FX_RESONATOR:  {
                                  // Kammspitzen jeder Saite: Grundton und Obertoene, Helligkeit daempft nach oben
                                  float st[4]; const int n = tk::Resonator::chord ((int) v (2), st);
                                  static const char* nn[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "H" };
                                  for (int k = n - 1; k >= 0; --k)
                                  {
                                      const float semis = v (0) + st[k], f0 = 16.3516f * std::pow (2.0f, v (1) + (semis + v (3) * 0.01f) / 12.0f);
                                      const float fb = std::pow (0.001f, 1.0f / (f0 * v (4))), damp = 0.12f + 0.88f * v (5) * v (5);
                                      Path q;
                                      for (int i = 0; i <= 400; ++i)
                                      {
                                          const float x = (float) i / 400.0f, hz = xHz (x);
                                          // Einpol-Tiefpass in der Schleife (wie in der DSP), bei 48 kHz gerechnet
                                          const float wv = 6.2831853f * hz / 48000.0f, q1 = 1 - damp;
                                          const float lpm = damp / std::sqrt (1 - 2 * q1 * std::cos (wv) + q1 * q1);
                                          const float gg = fb * lpm, ph = 6.2831853f * hz / f0;
                                          const float re = 1 - gg * std::cos (ph), im = gg * std::sin (ph), db = 20.0f * std::log10 (1.0f / std::sqrt (re * re + im * im));
                                          const float y = b.getBottom() - juce::jlimit (0.0f, 1.0f, 0.1f + db / 46.0f) * b.getHeight();
                                          if (i == 0) q.startNewSubPath (b.getX(), y); else q.lineTo (b.getX() + x * b.getWidth(), y);
                                      }
                                      const auto col = k == 0 ? d.acc : EqGraph::bandColour (k);
                                      g.setColour (col.withAlpha (0.9f)); g.strokePath (q, juce::PathStrokeType (k == 0 ? 2.0f : 1.4f));
                                      const int oct = (int) v (1) + (int) std::floor ((v (0) + st[k]) / 12.0f), ni = ((int) (v (0) + st[k])) % 12;
                                      const float xx = b.getX() + logX (f0) * b.getWidth();
                                      Rectangle<float> tag (xx - 34, b.getY() + 6 + 20.0f * (float) k, 68, 18);
                                      g.setColour (theme::well.withAlpha (0.85f)); g.fillRoundedRectangle (tag, 4.0f);
                                      g.setColour (col); g.setFont (theme::font (12.0f, true));
                                      g.drawText (String (nn[ni]) + String (oct) + "  " + String ((int) std::round (f0)) + " Hz", tag, juce::Justification::centred, false);
                                  }
                                  return; }
            case FX_LIMITER:    {
                                  // Wie Pro-L: Gain-Reduktion als Verlauf von oben, Decke als Linie, aktueller Wert gross
                                  float now = 0, mx = 0;
                                  const int N = (int) grHist.size();
                                  Path q; q.startNewSubPath (b.getX(), b.getY());
                                  for (int i = 0; i < N; ++i)
                                  {
                                      const float gr = grHist[(size_t) ((grPos + i) % N)]; mx = juce::jmax (mx, gr); if (i == N - 1) now = gr;
                                      q.lineTo (b.getX() + b.getWidth() * (float) i / (float) (N - 1), b.getY() + juce::jlimit (0.0f, 1.0f, gr / 12.0f) * b.getHeight());
                                  }
                                  q.lineTo (b.getRight(), b.getY()); q.closeSubPath();
                                  g.setColour (theme::hot.withAlpha (0.35f)); g.fillPath (q);
                                  g.setColour (theme::hot); g.strokePath (q, juce::PathStrokeType (1.4f));
                                  g.setColour (theme::line);
                                  for (int db = 3; db <= 12; db += 3) { const float y = b.getY() + (float) db / 12.0f * b.getHeight(); g.drawHorizontalLine ((int) y, b.getX(), b.getRight());
                                      g.setColour (theme::dim); g.setFont (theme::font (11.0f)); g.drawText ("-" + String (db) + " dB", Rectangle<float> (b.getX() + 4, y - 14, 50, 13), juce::Justification::centredLeft, false); g.setColour (theme::line); }
                                  g.setColour (theme::ink); g.setFont (theme::font (34.0f, true));
                                  g.drawText ((now > 0.05f ? String (-now, 1) : String ("0.0")) + " dB", b.reduced (20).removeFromBottom (44), juce::Justification::bottomRight, false);
                                  g.setColour (theme::dim); g.setFont (theme::font (13.0f));
                                  g.drawText (U ("Max ") + (mx > 0.05f ? String (-mx, 1) : String ("0.0")) + U (" dB   Decke ") + String (v (1), 1) + " dB", b.reduced (20).removeFromBottom (74).removeFromTop (20), juce::Justification::bottomRight, false);
                                  return; }
            case FX_DIMENSION: case FX_UTILITY: case FX_STEREO:
                                { paintScope (g, b); return; }
            case FX_COMP:       {
                                  // Wie Pro-C: links Kennlinie mit Live-Punkt, rechts Verlauf von Pegel (grau), Ausgang (hell) und Reduktion (rot von oben)
                                  const float side = juce::jmin (b.getHeight(), b.getWidth() * 0.4f);
                                  auto cb = b.removeFromLeft (side).reduced (4); b.removeFromLeft (14);
                                  const float thr = v (0), ratio = v (1), knee = v (4);
                                  const auto outOf = [&] (float in) { const float ov = in - thr;
                                      if (knee > 0 && std::fabs (ov) < knee * 0.5f) { const float o = ov + knee * 0.5f; return in + (1 / ratio - 1) * o * o / (2 * knee); }
                                      return ov > 0 ? thr + ov / ratio : in; };
                                  g.setColour (theme::line);
                                  for (int db = -48; db < 0; db += 12) { const float t = 1.0f + (float) db / 60.0f;
                                      g.drawVerticalLine ((int) (cb.getX() + t * cb.getWidth()), cb.getY(), cb.getBottom()); g.drawHorizontalLine ((int) (cb.getBottom() - t * cb.getHeight()), cb.getX(), cb.getRight()); }
                                  g.drawRect (cb, 1.0f);
                                  g.setColour (theme::dim.withAlpha (0.4f)); g.drawLine (cb.getX(), cb.getBottom(), cb.getRight(), cb.getY(), 1.0f);
                                  Path q;
                                  for (int i = 0; i <= 160; ++i) { const float x = (float) i / 160.0f, in = -60.0f * (1 - x), o = outOf (in);
                                      const float px = cb.getX() + x * cb.getWidth(), py = cb.getBottom() - juce::jlimit (0.0f, 1.0f, 1.0f + o / 60.0f) * cb.getHeight();
                                      if (i == 0) q.startNewSubPath (px, py); else q.lineTo (px, py); }
                                  g.setColour (d.acc); g.strokePath (q, juce::PathStrokeType (2.2f));
                                  const float tx = cb.getX() + (1.0f + thr / 60.0f) * cb.getWidth();
                                  g.setColour (d.acc.withAlpha (0.35f)); g.drawVerticalLine ((int) tx, cb.getY(), cb.getBottom());
                                  const float lin = juce::jlimit (-60.0f, 0.0f, ottSmooth[1]);
                                  if (lin > -59.0f) { const float px = cb.getX() + (1.0f + lin / 60.0f) * cb.getWidth(), py = cb.getBottom() - (1.0f + outOf (lin) / 60.0f) * cb.getHeight();
                                      g.setColour (theme::ink); g.fillEllipse (px - 5, py - 5, 10, 10); }
                                  // Verlauf
                                  const int N = (int) hist[0].size();
                                  const auto yOf = [&] (float db) { return b.getBottom() - juce::jlimit (0.0f, 1.0f, 1.0f + db / 60.0f) * b.getHeight(); };
                                  Path pin, pout, pgr; pin.startNewSubPath (b.getX(), b.getBottom()); pgr.startNewSubPath (b.getX(), b.getY());
                                  for (int i = 0; i < N; ++i)
                                  {
                                      const float x = b.getX() + b.getWidth() * (float) i / (float) (N - 1);
                                      pin.lineTo (x, yOf (histAt (1, i)));
                                      if (i == 0) pout.startNewSubPath (x, yOf (histAt (2, i))); else pout.lineTo (x, yOf (histAt (2, i)));
                                      pgr.lineTo (x, b.getY() + juce::jlimit (0.0f, 1.0f, histAt (0, i) / 24.0f) * b.getHeight());
                                  }
                                  pin.lineTo (b.getRight(), b.getBottom()); pin.closeSubPath(); pgr.lineTo (b.getRight(), b.getY()); pgr.closeSubPath();
                                  g.setColour (theme::dim.withAlpha (0.28f)); g.fillPath (pin);
                                  g.setColour (theme::ink.withAlpha (0.85f)); g.strokePath (pout, juce::PathStrokeType (1.3f));
                                  g.setColour (theme::hot.withAlpha (0.45f)); g.fillPath (pgr);
                                  g.setColour (d.acc.withAlpha (0.6f)); g.drawHorizontalLine ((int) yOf (thr), b.getX(), b.getRight());
                                  g.setColour (theme::ink); g.setFont (theme::font (26.0f, true));
                                  g.drawText (String (-ottSmooth[0], 1) + " dB", b.reduced (12).removeFromTop (34), juce::Justification::topRight, false);
                                  static const char* st[] = { "Clean", "Punch", "Opto", "Bus", "Pumping" };
                                  g.setColour (theme::dim); g.setFont (theme::font (13.0f));
                                  g.drawText (String (st[juce::jlimit (0, 4, (int) v (10))]) + "   " + String (ratio, 1) + ":1", b.reduced (12).removeFromTop (54).removeFromBottom (18), juce::Justification::topRight, false);
                                  return; }
            case FX_OTT:        {
                                  // Wie OTT: drei Saeulen, Pegel als Balken, die Bereiche aufwaerts/abwaerts als Zonen, Gain als Pfeil
                                  static const char* nm[] = { "Tief", "Mitte", "Hoch" };
                                  const float w = b.getWidth() / 3.0f;
                                  const auto yOf = [&] (float db, Rectangle<float> r) { return r.getBottom() - juce::jlimit (0.0f, 1.0f, 1.0f + db / 72.0f) * r.getHeight(); };
                                  for (int k = 0; k < 3; ++k)
                                  {
                                      auto col = Rectangle<float> (b.getX() + w * (float) k, b.getY(), w, b.getHeight()).reduced (w * 0.18f, 8);
                                      auto bar = col.withTrimmedBottom (24);
                                      const float up = yOf (-18.0f, bar), lo = yOf (-60.0f, bar);
                                      g.setColour (theme::hot.withAlpha (0.10f + 0.12f * v (9))); g.fillRect (bar.withBottom (up));
                                      g.setColour (EqGraph::bandColour (2).withAlpha (0.08f + 0.12f * v (8))); g.fillRect (bar.withTop (up).withBottom (lo));
                                      g.setColour (theme::line); g.drawRect (bar, 1.0f);
                                      const float lv = ottSmooth[(size_t) k], gn = ottSmooth[(size_t) (3 + k)];
                                      const float y = yOf (lv, bar);
                                      g.setColour (d.acc.withAlpha (0.85f)); g.fillRect (bar.getX() + bar.getWidth() * 0.15f, y, bar.getWidth() * 0.35f, bar.getBottom() - y);
                                      const float y2 = yOf (lv + gn, bar);
                                      g.setColour (theme::ink.withAlpha (0.9f)); g.fillRect (bar.getX() + bar.getWidth() * 0.55f, y2, bar.getWidth() * 0.3f, bar.getBottom() - y2);
                                      g.setColour (theme::ink); g.setFont (theme::font (13.0f, true));
                                      g.drawText (String (nm[k]) + "  " + (gn >= 0 ? "+" : "") + String (gn, 1) + " dB", col.removeFromBottom (20), juce::Justification::centred, false);
                                  }
                                  return; }
            case FX_TRANSIENT:  {
                                  const int N = (int) hist[0].size(); const float cy = b.getCentreY();
                                  Path q; q.startNewSubPath (b.getX(), cy);
                                  for (int i = 0; i < N; ++i) q.lineTo (b.getX() + b.getWidth() * (float) i / (float) (N - 1), cy - juce::jlimit (-1.0f, 1.0f, histAt (0, i) / 24.0f) * b.getHeight() * 0.48f);
                                  q.lineTo (b.getRight(), cy); q.closeSubPath();
                                  g.saveState(); g.reduceClipRegion (b.withBottom (cy).toNearestInt()); g.setColour (d.acc.withAlpha (0.5f)); g.fillPath (q); g.restoreState();
                                  g.saveState(); g.reduceClipRegion (b.withTop (cy).toNearestInt()); g.setColour (theme::hot.withAlpha (0.5f)); g.fillPath (q); g.restoreState();
                                  g.setColour (theme::dim); g.setFont (theme::font (12.0f));
                                  g.drawText (U ("Anschlag lauter"), b.reduced (8).removeFromTop (16), juce::Justification::topLeft, false);
                                  g.drawText (U ("leiser"), b.reduced (8).removeFromBottom (16), juce::Justification::bottomLeft, false);
                                  return; }
            default:
                g.setColour (theme::dim); g.setFont (theme::font (16.0f));
                if (type() == FX_OFF) g.drawText (U ("Wähle oben einen Effekt für diesen Slot."), b, juce::Justification::centred, false);
                else g.drawFittedText (U (fxHint (type())), b.toNearestInt().reduced (20), juce::Justification::centred, 3, 0.9f);
                return;
        }
        if (! p.isEmpty()) { g.setColour (d.acc); g.strokePath (p, juce::PathStrokeType (2.2f, juce::PathStrokeType::curved)); }
        for (int i = 0; i < handles(); ++i)
        {
            const auto c = handle (i);
            g.setColour (theme::ink); g.fillEllipse (c.x - 6.0f, c.y - 6.0f, 12.0f, 12.0f);
            g.setColour (d.acc); g.fillEllipse (c.x - 3.5f, c.y - 3.5f, 7.0f, 7.0f);
        }
    }
private:
    Ed& d; int slot; float last = -1, phase = 0; Spectrum* link = nullptr; int grabbed = -1;
    std::array<float, 240> grHist {}; int grPos = 0;
    std::array<std::array<float, 240>, 6> hist {}; int hPos = 0; std::array<float, 6> ottSmooth {};
    float histAt (int k, int i) const { return hist[(size_t) k][(size_t) ((hPos + i) % (int) hist[0].size())]; }
    /** Vektorskop aus der Probe: senkrecht Mitte, waagrecht Seite, dazu die Korrelation */
    void paintScope (Graphics& g, Rectangle<float> b)
    {
        auto& pr = d.p.fxProbe; const int w = pr.write.load (std::memory_order_acquire), S = tk::FxProbe::SIZE, N = 2048;
        auto sq = b.withSizeKeepingCentre (juce::jmin (b.getWidth(), b.getHeight()), juce::jmin (b.getWidth(), b.getHeight())).reduced (10);
        g.setColour (theme::line);
        g.drawEllipse (sq, 1.0f); g.drawLine (sq.getCentreX(), sq.getY(), sq.getCentreX(), sq.getBottom(), 1.0f); g.drawLine (sq.getX(), sq.getCentreY(), sq.getRight(), sq.getCentreY(), 1.0f);
        g.setColour (theme::dim); g.setFont (theme::font (12.0f));
        g.drawText ("M", Rectangle<float> (sq.getCentreX() - 10, sq.getY() - 2, 20, 14), juce::Justification::centred, false);
        g.drawText ("L", Rectangle<float> (sq.getX() + sq.getWidth() * 0.14f - 10, sq.getY() + sq.getHeight() * 0.14f - 7, 20, 14), juce::Justification::centred, false);
        g.drawText ("R", Rectangle<float> (sq.getRight() - sq.getWidth() * 0.14f - 10, sq.getY() + sq.getHeight() * 0.14f - 7, 20, 14), juce::Justification::centred, false);
        float pk = 1e-4f;
        for (int i = 0; i < N; ++i) { const int k = (w - N + i + S) % S; pk = juce::jmax (pk, std::fabs (pr.out[(size_t) k].load()) + std::fabs (pr.side[(size_t) k].load())); }
        const float sc = 0.5f * sq.getWidth() / pk;
        double lr = 0, ll = 0, rr = 0;
        g.setColour (d.acc.withAlpha (0.55f));
        for (int i = 0; i < N; ++i)
        {
            const int k = (w - N + i + S) % S; const float m = pr.out[(size_t) k].load(), sd = pr.side[(size_t) k].load();
            const float l = m + sd, r = m - sd; lr += (double) l * r; ll += (double) l * l; rr += (double) r * r;
            g.fillRect (sq.getCentreX() - sd * sc - 0.8f, sq.getCentreY() - m * sc - 0.8f, 1.6f, 1.6f);
        }
        const float corr = ll * rr > 1e-12 ? (float) (lr / std::sqrt (ll * rr)) : 1.0f;
        // Korrelation unten: -1 links (Phase kaputt), +1 rechts (mono)
        auto bar = Rectangle<float> (b.getX() + 20, b.getBottom() - 22, b.getWidth() - 40, 8);
        g.setColour (theme::well.brighter (0.1f)); g.fillRoundedRectangle (bar, 3.0f);
        const float x = bar.getX() + (corr * 0.5f + 0.5f) * bar.getWidth();
        g.setColour (corr < 0 ? theme::hot : d.acc); g.fillRoundedRectangle (juce::jmin (x, bar.getCentreX()), bar.getY(), std::fabs (x - bar.getCentreX()) + 2, bar.getHeight(), 3.0f);
        g.setColour (theme::ink); g.setFont (theme::font (12.0f, true));
        g.drawText (U ("Korrelation ") + String (corr, 2), Rectangle<float> (bar.getX(), bar.getY() - 18, bar.getWidth(), 16), juce::Justification::centred, false);
        g.setColour (theme::dim); g.setFont (theme::font (11.0f));
        g.drawText ("-1", Rectangle<float> (bar.getX() - 18, bar.getY() - 4, 16, 16), juce::Justification::centred, false);
        g.drawText ("+1", Rectangle<float> (bar.getRight() + 2, bar.getY() - 4, 16, 16), juce::Justification::centred, false);
    }
};

/** Effekte nach Art sortiert, fuer das Auswahlmenue */
struct FxCategory { const char* name; std::vector<int> types; };
static const std::vector<FxCategory>& fxCategories()
{
    static const std::vector<FxCategory> c {
        { "Verzerrung und Sättigung", { FX_FORGE, FX_DIST, FX_DESTRUCTOR, FX_CLIP, FX_SHAPER, FX_CRUSH, FX_TAPE } },
        { "Filter und EQ", { FX_FILTER, FX_EQ, FX_RESONATOR } },
        { "Dynamik", { FX_COMP, FX_OTT, FX_TRANSIENT, FX_LIMITER, FX_SIDECHAIN, FX_GATE } },
        { "Modulation", { FX_CHORUS, FX_FLANGER, FX_PHASER, FX_SHIFT, FX_RING } },
        { "Raum", { FX_DELAY, FX_REVERB, FX_RUMBLE } },
        { "Stereo und Werkzeug", { FX_STEREO, FX_DIMENSION, FX_UTILITY } } };
    return c;
}
static void showFxMenu (juce::Component& target, int current, std::function<void (int)> chosen)
{
    juce::PopupMenu m;
    for (auto& c : fxCategories())
    {
        juce::PopupMenu sub;
        for (int t : c.types) sub.addItem (t, U (fxNames()[(size_t) t]), true, t == current);
        m.addSubMenu (U (c.name), sub);
    }
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&target),
                     [chosen = std::move (chosen)] (int r) { if (r > 0) chosen (r); });
}

/** Auswahl-Regler eines Effekts (Art, Sync, Teiler ...): Klick oeffnet die Liste, Mausrad blaettert. */
class FxChoice : public Ticking
{
public:
    FxChoice (Ed& ed, int paramIndex, const FxP& info, String title) : d (ed), idx (paramIndex), p (info), name (std::move (title))
    { items = juce::StringArray::fromTokens (p.items, "|", ""); }
    int current() const { return juce::jlimit (0, items.size() - 1, (int) (fxReal (p, d.p.rawValue (idx)) - p.min)); }
    void set (int i)
    {
        PRef r { d.p.param (idx) }; r.begin(); r.setNorm (fxNorm (p, p.min + (float) juce::jlimit (0, items.size() - 1, i))); r.end();
    }
    void paint (Graphics& g) override
    {
        auto b = getLocalBounds();
        auto lab = b.removeFromBottom (30).removeFromTop (14);
        auto box = b.withSizeKeepingCentre (b.getWidth() - 8, 30).toFloat();
        g.setColour (theme::well); g.fillRoundedRectangle (box, 5.0f);
        g.setColour (d.acc.withAlpha (0.8f)); g.drawRoundedRectangle (box, 5.0f, 1.2f);
        g.setColour (theme::ink); g.setFont (theme::font (13.0f, true));
        g.drawFittedText (items[current()], box.toNearestInt().reduced (4, 0), juce::Justification::centred, 1, 0.7f);
        g.setColour (theme::dim); g.setFont (theme::font (12.0f));
        g.drawFittedText (name, lab, juce::Justification::centred, 1, 0.7f);
    }
    void mouseDown (const juce::MouseEvent&) override
    {
        if (items.size() == 2) { set (1 - current()); repaint(); return; }   // An/Aus: direkt umschalten
        juce::PopupMenu m;
        for (int i = 0; i < items.size(); ++i) m.addItem (i + 1, items[i], true, i == current());
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this),
                         [sp = SafePointer<FxChoice> (this)] (int r) { if (sp != nullptr && r > 0) { sp->set (r - 1); sp->repaint(); } });
    }
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& w) override
    {
        if (w.deltaY != 0) { set (current() + (w.deltaY < 0 ? 1 : -1)); repaint(); }
    }
    void tick() override { if (const int c = current(); c != last) { last = c; repaint(); } }
private:
    Ed& d; int idx; FxP p; String name; juce::StringArray items; int last = -1;
};

/** Forge-Anzeige ueber dem Analyzer: Baender farbig, Trennlinien ziehen, im Band hoch/runter ziehen = Drive, Klick waehlt das Band. */
class ForgeView : public Ticking
{
public:
    ForgeView (Ed& ed, Spectrum& s, int slotIndex) : d (ed), spec (s), slot (slotIndex) { setOpaque (false); }
    bool hitTest (int x, int y) override { return ! spec.tabs().contains (x, y); }
    float v (int k) const { return fxReal (fxInfo (FX_FORGE)[k], d.p.rawValue (slotParam (slot, S_P1 + k))); }
    juce::RangedAudioParameter* par (int k) const { return d.p.param (slotParam (slot, S_P1 + k)); }
    void setReal (int k, float x) { par (k)->setValueNotifyingHost (fxNorm (fxInfo (FX_FORGE)[k], x)); }
    int bands() const { return juce::jlimit (1, FORGE_BANDS, (int) v (0)); }
    /** Trennfrequenzen sortiert, mit der Parameternummer, zu der sie gehoeren */
    std::vector<std::pair<float, int>> cuts() const
    {
        std::vector<std::pair<float, int>> c;
        for (int i = 0; i < bands() - 1; ++i) c.push_back ({ v (1 + i), 1 + i });
        std::sort (c.begin(), c.end());
        return c;
    }
    float xOf (float hz) const { const auto b = spec.plot(); return b.getX() + logX (juce::jlimit (20.0f, 20000.0f, hz)) * b.getWidth(); }
    int bandAt (float x) const { int k = 0; for (auto& c : cuts()) if (x > xOf (c.first)) ++k; return k; }
    void paint (Graphics& g) override
    {
        const auto b = spec.plot(); const auto c = cuts();
        const auto names = juce::StringArray::fromTokens (TK_SATS, "|", "");
        for (int k = 0; k < bands(); ++k)
        {
            const float x0 = k == 0 ? b.getX() : xOf (c[(size_t) k - 1].first), x1 = k == bands() - 1 ? b.getRight() : xOf (c[(size_t) k].first);
            const auto col = EqGraph::bandColour (k);
            const bool on = k == d.e.fxBand;
            g.setColour (col.withAlpha (on ? 0.16f : 0.06f)); g.fillRect (x0, b.getY(), x1 - x0, b.getHeight());
            const int base = FORGE_GLOBALS + k * FORGE_STRIDE;
            const float drive = v (base + 1), dyn = v (base + 2);
            const float h = drive / 36.0f * b.getHeight() * 0.8f;
            g.setColour (col.withAlpha (on ? 0.85f : 0.5f)); g.fillRoundedRectangle (x0 + 6, b.getBottom() - h, juce::jmax (4.0f, x1 - x0 - 12), h, 3.0f);
            if (std::fabs (dyn) > 0.01f)
            {
                const float dh = std::fabs (dyn) * 18.0f / 36.0f * b.getHeight() * 0.8f;
                g.setColour (theme::hot.withAlpha (0.8f));
                g.fillRect (x0 + 6, dyn > 0 ? b.getBottom() - h - dh : b.getBottom() - h, 4.0f, dh);
            }
            g.setColour (on ? theme::ink : theme::dim); g.setFont (theme::font (13.0f, on));
            g.drawFittedText (String (k + 1) + "  " + names[(int) v (base)] + "\n" + String (drive, 1) + " dB", Rectangle<float> (x0 + 4, b.getY() + 26, x1 - x0 - 8, 36).toNearestInt(), juce::Justification::centredTop, 2, 0.7f);
        }
        for (size_t i = 0; i < c.size(); ++i)
        {
            const float x = xOf (c[i].first);
            g.setColour (theme::ink.withAlpha (i == (size_t) hot ? 1.0f : 0.6f)); g.fillRect (x - 1.0f, b.getY(), 2.0f, b.getHeight());
            g.setColour (theme::well); g.fillRoundedRectangle (x - 30, b.getBottom() - 20, 60, 17, 4.0f);
            g.setColour (theme::ink); g.setFont (theme::font (11.5f, true));
            g.drawText (hzText (c[i].first), Rectangle<float> (x - 30, b.getBottom() - 20, 60, 17), juce::Justification::centred, false);
        }
    }
    void mouseMove (const juce::MouseEvent& e) override
    {
        spec.setHover (e.getPosition());
        int h = -1; const auto c = cuts();
        for (size_t i = 0; i < c.size(); ++i) if (std::fabs ((float) e.x - xOf (c[i].first)) < 6) h = (int) i;
        if (h != hot) { hot = h; repaint(); }
        setMouseCursor (h >= 0 ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::UpDownResizeCursor);
    }
    void mouseExit (const juce::MouseEvent&) override { spec.clearHover(); hot = -1; repaint(); }
    void mouseDown (const juce::MouseEvent& e) override
    {
        const auto c = cuts();
        dragCut = hot >= 0 && hot < (int) c.size() ? c[(size_t) hot].second : -1;
        if (dragCut >= 0) { par (dragCut)->beginChangeGesture(); return; }
        const int band = bandAt ((float) e.x);
        if (band != d.e.fxBand) { d.e.fxBand = band; changed = true; }
        dragBand = band; startDrive = v (FORGE_GLOBALS + band * FORGE_STRIDE + 1);
        par (FORGE_GLOBALS + band * FORGE_STRIDE + 1)->beginChangeGesture();
        repaint();
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        const auto b = spec.plot();
        if (dragCut >= 0) { setReal (dragCut, xHz (juce::jlimit (0.0f, 1.0f, ((float) e.x - b.getX()) / b.getWidth()))); repaint(); return; }
        if (dragBand >= 0) { setReal (FORGE_GLOBALS + dragBand * FORGE_STRIDE + 1, juce::jlimit (0.0f, 36.0f, startDrive - (float) e.getDistanceFromDragStartY() * 0.15f)); repaint(); }
    }
    void mouseUp (const juce::MouseEvent&) override
    {
        if (dragCut >= 0) par (dragCut)->endChangeGesture();
        if (dragBand >= 0) par (FORGE_GLOBALS + dragBand * FORGE_STRIDE + 1)->endChangeGesture();
        dragCut = dragBand = -1;
        if (changed) { changed = false; d.e.requestRebuild(); }
    }
    void tick() override
    {
        float sum = 0; for (int k = 0; k < FX_PARAMS; ++k) sum += d.p.rawValue (slotParam (slot, S_P1 + k)) * (float) (k + 3);
        if (sum != last) { last = sum; repaint(); }
    }
private:
    Ed& d; Spectrum& spec; int slot, hot = -1, dragCut = -1, dragBand = -1; float startDrive = 0, last = -1; bool changed = false;
};

/** Gezeichnete Kurve eines Slots: Waveshaper (Eingang -> Ausgang) oder Sidechain (Lautstaerke ueber die Zeit). Rechtsklick: Vorlagen. */
class FxCurveEdit : public Ticking
{
public:
    FxCurveEdit (Ed& ed, int slotIndex, bool shaperCurve) : d (ed), slot (slotIndex), shaper (shaperCurve) {}
    std::atomic<float>& pt (int i) const { return d.p.fxCurves[(size_t) slot][(size_t) i]; }
    bool symmetric() const { return shaper && fxReal (fxInfo (FX_SHAPER)[7], d.p.rawValue (slotParam (slot, S_P1 + 7))) > 0.5f; }
    Rectangle<float> area() const { return getLocalBounds().toFloat().reduced (14.0f).withTrimmedTop (16.0f); }
    void paint (Graphics& g) override
    {
        auto o = getLocalBounds().toFloat();
        g.setColour (theme::well); g.fillRoundedRectangle (o, 6.0f);
        const auto b = area();
        g.setColour (theme::line);
        const int grid = shaper ? 8 : 16;
        for (int i = 1; i < grid; ++i)
        {
            g.drawVerticalLine ((int) (b.getX() + b.getWidth() * (float) i / (float) grid), b.getY(), b.getBottom());
            if (shaper) g.drawHorizontalLine ((int) (b.getY() + b.getHeight() * (float) i / (float) grid), b.getX(), b.getRight());
        }
        if (shaper) { g.setColour (theme::dim); g.drawLine (b.getX(), b.getBottom(), b.getRight(), b.getY(), 1.0f); }
        Path p;
        for (int i = 0; i < FX_CURVE_POINTS; ++i)
        {
            const float x = b.getX() + b.getWidth() * (float) i / (float) (FX_CURVE_POINTS - 1), y = b.getBottom() - pt (i).load() * b.getHeight();
            if (i == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
        }
        Path f (p); f.lineTo (b.getRight(), shaper ? b.getCentreY() : b.getBottom()); f.lineTo (b.getX(), shaper ? b.getCentreY() : b.getBottom()); f.closeSubPath();
        g.setColour (d.acc.withAlpha (0.16f)); g.fillPath (f);
        g.setColour (d.acc); g.strokePath (p, juce::PathStrokeType (2.4f, juce::PathStrokeType::curved));
        g.setColour (theme::dim); g.setFont (theme::font (12.0f));
        g.drawText (shaper ? U ("Eingang links, Ausgang oben. Mit der Maus zeichnen, Rechtsklick für Vorlagen.")
                           : U ("Lautstärke über die Takt-Länge. Mit der Maus zeichnen, Rechtsklick für Vorlagen."),
                    o.reduced (14.0f, 4.0f).removeFromTop (16), juce::Justification::centredLeft, false);
    }
    void store (int i, float y)
    {
        y = juce::jlimit (0.0f, 1.0f, y);
        pt (i).store (y);
        if (symmetric()) pt (FX_CURVE_POINTS - 1 - i).store (1.0f - y);
    }
    void paintAt (const juce::MouseEvent& e)
    {
        const auto b = area();
        const int i = juce::jlimit (0, FX_CURVE_POINTS - 1, (int) std::round (((float) e.x - b.getX()) / b.getWidth() * (float) (FX_CURVE_POINTS - 1)));
        const float y = juce::jlimit (0.0f, 1.0f, (b.getBottom() - (float) e.y) / b.getHeight());
        const int a = prev < 0 ? i : prev;
        const int lo = juce::jmin (a, i), hi = juce::jmax (a, i);
        for (int k = lo; k <= hi; ++k)
        {
            const float t = hi == lo ? 1.0f : (float) (k - a) / (float) (i - a);
            store (k, prevY + (y - prevY) * t);
        }
        prev = i; prevY = y; repaint();
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu()) { presets(); return; }
        prev = -1; paintAt (e);
    }
    void mouseDrag (const juce::MouseEvent& e) override { if (! e.mods.isPopupMenu()) paintAt (e); }
    void mouseUp (const juce::MouseEvent& e) override { if (! e.mods.isPopupMenu()) { d.p.auditionNow.store (true); d.p.markChanged(); } }
    void presets()
    {
        juce::PopupMenu m;
        if (shaper) { m.addItem (1, U ("Linear")); m.addItem (2, U ("Weich")); m.addItem (3, U ("Hart")); m.addItem (4, U ("Stufen")); m.addItem (5, U ("Falten")); m.addItem (6, U ("Asymmetrisch")); }
        else { m.addItem (11, U ("Klassisch")); m.addItem (12, U ("Kurz und hart")); m.addItem (13, U ("Lang pumpen")); m.addItem (14, U ("Zweimal pro Länge")); m.addItem (15, U ("Rampe")); }
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this), [sp = SafePointer<FxCurveEdit> (this)] (int r)
        {
            if (sp == nullptr || r == 0) return;
            const auto ease = [] (float t) { t = juce::jlimit (0.0f, 1.0f, t); return t * t * (3 - 2 * t); };
            for (int i = 0; i < FX_CURVE_POINTS; ++i)
            {
                const float x = (float) i / (float) (FX_CURVE_POINTS - 1), v = x * 2 - 1;
                float y = x;
                switch (r)
                {
                    case 2: y = 0.5f + 0.5f * softClip (v * 1.8f) / softClip (1.8f); break;
                    case 3: y = 0.5f + 0.5f * juce::jlimit (-1.0f, 1.0f, v * 2.5f); break;
                    case 4: y = 0.5f + 0.5f * std::round (v * 4.0f) / 4.0f; break;
                    case 5: y = 0.5f + 0.5f * std::sin (v * 4.0f); break;
                    case 6: y = 0.5f + 0.5f * (v > 0 ? softClip (v * 2.5f) / softClip (2.5f) : v * 0.6f); break;
                    case 11: y = ease (x / 0.45f); break;
                    case 12: y = ease (x / 0.2f); break;
                    case 13: y = std::pow (x, 0.6f); break;
                    case 14: y = ease (std::fmod (x * 2.0f, 1.0f) / 0.45f); break;
                    default: break;
                }
                sp->pt (i).store (juce::jlimit (0.0f, 1.0f, y));
            }
            sp->repaint(); sp->d.p.auditionNow.store (true);
        });
    }
private:
    Ed& d; int slot; bool shaper; int prev = -1; float prevY = 0;
};

/** Eigenes Gate-Muster: 16 Schritte, Klicken schaltet, Ziehen malt die Lautstaerke. Laeuft im Takt mit. */
class FxStepEdit : public Ticking
{
public:
    FxStepEdit (Ed& ed, int slotIndex) : d (ed), slot (slotIndex) {}
    std::atomic<float>& pt (int i) const { return d.p.fxCurves[(size_t) slot][(size_t) i]; }
    Rectangle<float> area() const { return getLocalBounds().toFloat().reduced (14.0f).withTrimmedTop (18.0f); }
    void paint (Graphics& g) override
    {
        g.setColour (theme::well); g.fillRoundedRectangle (getLocalBounds().toFloat(), 6.0f);
        const auto b = area(); const float w = b.getWidth() / 16.0f;
        for (int i = 0; i < 16; ++i)
        {
            Rectangle<float> r (b.getX() + (float) i * w + 3, b.getY(), w - 6, b.getHeight());
            g.setColour (theme::plateHi.withAlpha (i % 4 == 0 ? 0.9f : 0.55f)); g.fillRoundedRectangle (r, 4.0f);
            const float v = pt (i).load(), h = r.getHeight() * v;
            g.setColour (i == playing ? theme::ink : d.acc.withAlpha (0.5f + 0.5f * v)); g.fillRoundedRectangle (r.withTop (r.getBottom() - h), 4.0f);
        }
        g.setColour (theme::dim); g.setFont (theme::font (12.0f));
        g.drawText (U ("Eigenes Muster: Klick schaltet einen Schritt, Ziehen malt die Lautstärke."), getLocalBounds().toFloat().reduced (14.0f, 4.0f).removeFromTop (16), juce::Justification::centredLeft, false);
    }
    int stepAt (float x) const { const auto b = area(); return juce::jlimit (0, 15, (int) ((x - b.getX()) / b.getWidth() * 16.0f)); }
    void mouseDown (const juce::MouseEvent& e) override
    {
        const int i = stepAt ((float) e.x); dragged = false; first = i;
        pt (i).store (pt (i).load() > 0.5f ? 0.0f : 1.0f); repaint();
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        const auto b = area(); const int i = stepAt ((float) e.x);
        if (! dragged && i == first && e.getDistanceFromDragStart() < 4) return;
        dragged = true;
        pt (i).store (juce::jlimit (0.0f, 1.0f, (b.getBottom() - (float) e.y) / b.getHeight())); repaint();
    }
    void mouseUp (const juce::MouseEvent&) override { d.p.markChanged(); }
    void tick() override
    {
        // laufender Schritt im Takt des Projekts
        const int st = (int) d.p.rawValue (slotParam (slot, S_P1 + 4));
        static const double rate[4] = { 0.5, 1, 2, 4 };
        const double beat = d.p.engine.lfoBeat.load (std::memory_order_relaxed);
        const int now = beat < 0 ? -1 : ((int) std::floor (beat * 4.0 * rate[juce::jlimit (0, 3, (int) std::round (fxReal (fxInfo (FX_GATE)[4], d.p.rawValue (slotParam (slot, S_P1 + 4)))))])) & 15;
        (void) st;
        if (now != playing) { playing = now; repaint(); }
    }
private:
    Ed& d; int slot, playing = -1, first = -1; bool dragged = false;
};

/** Effekt-Browser: Kategorien links, Karten rechts. Klick fuegt hinzu (oder ersetzt), Ziehen setzt an eine Stelle der Kette. */
class FxBrowser : public juce::Component
{
public:
    FxBrowser (Ed& ed, int currentType, std::function<void (int)> pick) : d (ed), current (currentType), onPick (std::move (pick))
    {
        close.setButtonText (U ("Schließen")); close.onClick = [this] { if (onClose) onClose(); };
        close.setColour (juce::TextButton::buttonColourId, theme::well); close.setColour (juce::TextButton::textColourOffId, theme::ink); close.setColour (juce::ComboBox::outlineColourId, theme::line);
        addAndMakeVisible (close);
    }
    std::function<void()> onClose;
    static Colour catColour (int c) { static const juce::uint32 k[6] = { 0xffff6a3d, 0xff3fd6c8, 0xffffc94a, 0xffb58cff, 0xff4aa3ff, 0xff7be36a }; return Colour (k[juce::jlimit (0, 5, c)]); }
    std::vector<int> types() const
    {
        std::vector<int> v;
        const auto& cats = fxCategories();
        for (int c = 0; c < (int) cats.size(); ++c) if (cat < 0 || cat == c) for (int t : cats[(size_t) c].types) v.push_back (t);
        return v;
    }
    int catOf (int t) const { const auto& cats = fxCategories(); for (int c = 0; c < (int) cats.size(); ++c) for (int x : cats[(size_t) c].types) if (x == t) return c; return 0; }
    Rectangle<int> catRow (int i) const { return { 12, 56 + i * 34, 170, 30 }; }
    Rectangle<int> card (int i) const
    {
        const int x0 = 196, w = (getWidth() - x0 - 12) / 3, h = 92;
        return Rectangle<int> (x0 + (i % 3) * w, 56 + (i / 3) * (h + 8), w - 8, h);
    }
    void resized() override { close.setBounds (getWidth() - 112, 10, 100, 30); }
    void paint (Graphics& g) override
    {
        auto b = getLocalBounds().toFloat();
        g.setColour (theme::plate.withAlpha (0.97f)); g.fillRoundedRectangle (b, 10.0f);
        g.setColour (theme::line); g.drawRoundedRectangle (b.reduced (0.5f), 10.0f, 1.0f);
        g.setColour (theme::ink); g.setFont (theme::font (19.0f, true));
        g.drawText (U ("Effekt-Browser"), 16, 10, 400, 30, juce::Justification::centredLeft, false);
        g.setColour (theme::dim); g.setFont (theme::font (12.5f));
        g.drawText (U ("Klick = hinzufügen. Karte in die Kette links ziehen = an diese Stelle setzen."), 220, 10, getWidth() - 360, 30, juce::Justification::centredLeft, false);
        const auto& cats = fxCategories();
        for (int i = -1; i < (int) cats.size(); ++i)
        {
            auto r = catRow (i + 1).toFloat(); const bool sel = cat == i;
            if (sel) { g.setColour ((i < 0 ? d.acc : catColour (i)).withAlpha (0.25f)); g.fillRoundedRectangle (r, 6.0f); }
            if (i >= 0) { g.setColour (catColour (i)); g.fillRoundedRectangle (r.getX() + 6, r.getCentreY() - 5, 10, 10, 3.0f); }
            g.setColour (sel ? theme::ink : theme::dim); g.setFont (theme::font (14.0f, sel));
            g.drawText (i < 0 ? U ("Alle") : U (cats[(size_t) i].name), r.withTrimmedLeft (24), juce::Justification::centredLeft, false);
        }
        const auto v = types();
        for (int i = 0; i < (int) v.size(); ++i)
        {
            const int t = v[(size_t) i]; auto r = card (i).toFloat(); const Colour cc = catColour (catOf (t));
            const bool cur = t == current, over = i == hot;
            g.setGradientFill (juce::ColourGradient (theme::plateHi.withAlpha (over ? 0.95f : 0.7f), 0, r.getY(), theme::well.withAlpha (0.9f), 0, r.getBottom(), false));
            g.fillRoundedRectangle (r, 8.0f);
            g.setColour (cur ? cc : cc.withAlpha (over ? 0.8f : 0.35f)); g.drawRoundedRectangle (r.reduced (0.5f), 8.0f, cur ? 2.0f : 1.0f);
            g.setColour (cc); g.fillRoundedRectangle (r.getX() + 10, r.getY() + 12, 4, 20, 2.0f);
            g.setColour (theme::ink); g.setFont (theme::font (16.0f, true));
            g.drawText (U (fxNames()[(size_t) t]), r.withTrimmedLeft (22).withHeight (44), juce::Justification::centredLeft, false);
            g.setColour (cc); g.setFont (theme::font (11.5f, true));
            g.drawText (U (fxRef (t)), r.withTrimmedRight (10).withHeight (44), juce::Justification::centredRight, false);
            g.setColour (theme::dim); g.setFont (theme::font (12.0f));
            g.drawFittedText (U (fxHint (t)), r.reduced (12, 0).withTrimmedTop (40).toNearestInt(), juce::Justification::topLeft, 3);
        }
    }
    int cardAt (juce::Point<int> p) const { const auto v = types(); for (int i = 0; i < (int) v.size(); ++i) if (card (i).contains (p)) return i; return -1; }
    void mouseMove (const juce::MouseEvent& e) override { const int h = cardAt (e.getPosition()); if (h != hot) { hot = h; repaint(); } }
    void mouseExit (const juce::MouseEvent&) override { hot = -1; repaint(); }
    void mouseDown (const juce::MouseEvent& e) override
    {
        for (int i = -1; i < (int) fxCategories().size(); ++i) if (catRow (i + 1).contains (e.getPosition())) { cat = i; hot = -1; repaint(); return; }
        downCard = cardAt (e.getPosition()); dragged = false;
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (downCard < 0 || dragged || e.getDistanceFromDragStart() < 6) return;
        if (auto* c = juce::DragAndDropContainer::findParentDragContainerFor (this))
        {
            dragged = true;
            const int t = types()[(size_t) downCard];
            c->startDragging ("tkadd:" + String (t), this, juce::ScaledImage (createComponentSnapshot (card (downCard))), true);
        }
    }
    void mouseUp (const juce::MouseEvent& e)override
    {
        if (! dragged && downCard >= 0 && cardAt (e.getPosition()) == downCard) onPick (types()[(size_t) downCard]);
        downCard = -1;
    }
private:
    Ed& d; int current, cat = -1, hot = -1, downCard = -1; bool dragged = false;
    std::function<void (int)> onPick; juce::TextButton close;
};

class FxPage;
/** Eine Zeile der Kette: Klick waehlt, Ziehen sortiert, Punkt rechts schaltet, x entfernt. */
class FxChainRow : public Ticking
{
public:
    FxChainRow (Ed& ed, int slotIndex, int position, FxPage& owner) : d (ed), slot (slotIndex), pos (position), page (owner) {}
    void paint (Graphics& g) override;
    Rectangle<int> powerArea() const { return getLocalBounds().removeFromRight (64).removeFromLeft (32); }
    Rectangle<int> removeArea() const { return getLocalBounds().removeFromRight (32); }
    void mouseDown (const juce::MouseEvent& e) override;
    void mouseDrag (const juce::MouseEvent& e) override;
    void mouseUp (const juce::MouseEvent& e) override;
    juce::MouseCursor getMouseCursor() override { return dragging ? juce::MouseCursor::DraggingHandCursor : juce::MouseCursor::NormalCursor; }
    void tick() override
    {
        float sum = 0; for (int k : { S_ON, S_TYPE, S_MIX }) sum = sum * 7 + d.p.rawValue (slotParam (slot, k));
        if (sum != last || ++frames % 8 == 0) { last = sum; repaint(); }
    }
    int frames = 0;
    const int slot, pos;
private:
    Ed& d; FxPage& page; float last = -1; bool dragging = false;
};

/** Ein- und Ausgangspegel des sichtbaren Effekts, wie im Kopf eines Plugins */
class SlotIoMeter : public Ticking
{
public:
    SlotIoMeter (Ed& ed, int s) : d (ed), slot (s) {}
    void tick() override
    {
        const float out = d.p.slotOut[(size_t) slot].load (std::memory_order_relaxed), gn = d.p.slotGain[(size_t) slot].load (std::memory_order_relaxed);
        const float o = 20.0f * std::log10 (out + 1e-6f), i = o - gn;
        lvOut = juce::jmax (o, lvOut - 1.5f); lvIn = juce::jmax (i, lvIn - 1.5f);
        repaint();
    }
    void paint (Graphics& g) override
    {
        auto b = getLocalBounds().toFloat();
        const auto row = [&] (Rectangle<float> r, const char* name, float db)
        {
            g.setColour (theme::dim); g.setFont (theme::font (11.5f));
            g.drawText (U (name), r.removeFromLeft (28), juce::Justification::centredLeft, false);
            auto val = r.removeFromRight (52);
            auto bar = r.reduced (2, 4);
            g.setColour (theme::well); g.fillRoundedRectangle (bar, 3.0f);
            const float t = juce::jlimit (0.0f, 1.0f, (db + 48.0f) / 54.0f);
            g.setColour (db > -0.5f ? theme::hot : d.acc); g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * t), 3.0f);
            g.setColour (theme::line); g.drawVerticalLine ((int) (bar.getX() + bar.getWidth() * 48.0f / 54.0f), bar.getY(), bar.getBottom());
            g.setColour (theme::ink); g.setFont (theme::font (11.5f, true));
            g.drawText (db < -70.0f ? String ("-inf") : String (db, 1), val, juce::Justification::centredRight, false);
        };
        row (b.removeFromTop (b.getHeight() / 2), "Ein", lvIn); row (b, "Aus", lvOut);
    }
private:
    Ed& d; int slot; float lvIn = -100, lvOut = -100;
};

class FxPage : public Ticking, public juce::DragAndDropTarget
{
public:
    explicit FxPage (Ed& ed) : d (ed)
    {
        scope = juce::jlimit (0, NUM_FX_SCOPES - 1, d.e.fxScope);
        chain = d.p.fxChain (scope);
        if (std::find (chain.begin(), chain.end(), d.e.selectedSlot) == chain.end())
            d.e.selectedSlot = chain.empty() ? -1 : chain.front();
        for (int i = 0; i < NUM_FX_SCOPES; ++i)
        {
            const int used = (int) d.p.fxChain (i).size();
            auto b = std::make_unique<juce::TextButton> ((i == 0 ? String ("Master") : U (layerName (d.mode, i - 1))) + (used > 0 ? " (" + String (used) + ")" : String()));
            b->setColour (juce::TextButton::buttonColourId, i == scope ? d.acc : theme::well);
            b->setColour (juce::TextButton::textColourOffId, i == scope ? theme::well : theme::ink);
            b->setColour (juce::ComboBox::outlineColourId, theme::line);
            b->onClick = [this, i] { d.e.fxScope = i; d.e.requestRebuild(); };
            addAndMakeVisible (*b); scopeTabs.push_back (std::move (b));
        }
        for (int i = 0; i < (int) chain.size(); ++i)
        {
            rows.push_back (std::make_unique<FxChainRow> (d, chain[(size_t) i], i, *this));
            addAndMakeVisible (*rows.back());
        }
        const bool full = (int) chain.size() >= scopeCount (scope);
        addBtn.setButtonText (full ? U ("Kette ist voll") : U ("+  Effekt hinzufügen"));
        addBtn.setEnabled (! full);
        styleBtn (addBtn, true);
        addBtn.onClick = [this] { d.e.fxBrowser = true; d.e.fxBrowserReplace = -1; d.e.requestRebuild(); };
        addAndMakeVisible (addBtn);
        for (auto* b : { &chainSave, &chainLoad }) { styleBtn (*b, false); addAndMakeVisible (*b); }
        chainSave.setButtonText (U ("Kette speichern")); chainLoad.setButtonText (U ("Kette laden"));
        hasBranch = std::any_of (chain.begin(), chain.end(), [this] (int sl) { return d.p.fxBranch[(size_t) sl].load() != 0; });
        if (hasBranch)
        {
            branchMix.setSliderStyle (juce::Slider::LinearHorizontal); branchMix.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
            branchMix.setRange (0.0, 1.0, 0.01); branchMix.setValue (d.p.branchMix[(size_t) scope].load(), juce::dontSendNotification);
            branchMix.setColour (juce::Slider::trackColourId, d.acc); branchMix.setColour (juce::Slider::backgroundColourId, theme::well);
            branchMix.onValueChange = [this] { d.p.branchMix[(size_t) scope].store ((float) branchMix.getValue()); repaint(); };
            branchMix.onDragEnd = [this] { d.p.markChanged(); };
            addAndMakeVisible (branchMix);
        }
        chainSave.setEnabled (! chain.empty());
        chainSave.onClick = [this]
        {
            chooser = std::make_unique<juce::FileChooser> (U ("Kette speichern"), d.p.chainFolder().getChildFile ("Meine Kette.tkchain"), "*.tkchain");
            chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting, [this] (const juce::FileChooser& c)
            { if (c.getResult() != juce::File()) d.p.saveChain (scope, c.getResult().withFileExtension ("tkchain")); });
        };
        chainLoad.onClick = [this]
        {
            // gespeicherte Ketten direkt im Menue, dazu Datei waehlen
            juce::PopupMenu m; auto list = d.p.chainFolder().findChildFiles (juce::File::findFiles, false, "*.tkchain"); list.sort();
            for (int i = 0; i < list.size(); ++i) m.addItem (i + 1, list[i].getFileNameWithoutExtension());
            if (list.isEmpty()) m.addItem (-1, U ("Noch keine Ketten gespeichert"), false);
            m.addSeparator(); m.addItem (1000, U ("Datei wählen ..."));
            m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&chainLoad), [this, list] (int r)
            {
                if (r > 0 && r <= list.size()) { d.p.loadChain (scope, list[r - 1]); d.e.selectedSlot = -1; d.e.requestRebuild(); }
                if (r == 1000)
                {
                    chooser = std::make_unique<juce::FileChooser> (U ("Kette laden"), d.p.chainFolder(), "*.tkchain");
                    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this] (const juce::FileChooser& c)
                    { if (c.getResult().existsAsFile()) { d.p.loadChain (scope, c.getResult()); d.e.selectedSlot = -1; d.e.requestRebuild(); } });
                }
            });
        };

        const int s = d.e.selectedSlot;
        if (s >= 0)
        {
            const int t = (int) d.p.rawValue (slotParam (s, S_TYPE));
            typeBtn.setButtonText (U (fxNames()[(size_t) t]) + U ("  ▾"));
            styleBtn (typeBtn, false);
            typeBtn.onClick = [this, s] { d.e.fxBrowser = true; d.e.fxBrowserReplace = s; d.e.requestRebuild(); };
            addAndMakeVisible (typeBtn);
            for (auto* b : { &dupBtn, &resetBtn, &delBtn }) { styleBtn (*b, false); addAndMakeVisible (*b); }
            dupBtn.setButtonText (U ("Duplizieren")); dupBtn.setEnabled (! full);
            dupBtn.onClick = [this, s] { const int n = d.p.duplicateFx (s); if (n >= 0) d.e.selectedSlot = n; d.e.requestRebuild(); };
            resetBtn.setButtonText (U ("Zurücksetzen"));
            resetBtn.onClick = [this, s, t] { const float mix = d.p.rawValue (slotParam (s, S_MIX)); d.p.setFxType (s, t);
                                              PRef m { d.p.param (slotParam (s, S_MIX)) }; m.begin(); m.setReal (mix); m.end(); };
            delBtn.setButtonText (U ("Entfernen"));
            delBtn.onClick = [this, s] { d.p.removeFx (s); d.e.requestRebuild(); };
            // Effektkopf: An/Aus, Werks-Presets, Pegel davor und danach
            const bool isOn = d.p.rawValue (slotParam (s, S_ON)) > 0.5f;
            styleBtn (bypassBtn, isOn); bypassBtn.setButtonText (isOn ? U ("An") : U ("Aus"));
            bypassBtn.onClick = [this, s] { PRef r { d.p.param (slotParam (s, S_ON)) }; r.begin(); r.setReal (d.p.rawValue (slotParam (s, S_ON)) > 0.5f ? 0.0f : 1.0f); r.end(); d.e.requestRebuild(); };
            addAndMakeVisible (bypassBtn);
            styleBtn (presetBtn, false); presetBtn.setButtonText (U ("Presets ") + juce::String::fromUTF8 ("\xe2\x96\xbe"));
            presetBtn.setEnabled (! tk::fxPresets (t).empty());
            presetBtn.onClick = [this, s, t]
            {
                juce::PopupMenu m; int id = 1;
                for (auto& pr : tk::fxPresets (t)) m.addItem (id++, U (pr.name));
                m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&presetBtn), [this, s, t] (int r)
                {
                    if (r <= 0) return;
                    d.p.applyFxPreset (s, t, r - 1);
                    d.e.requestRebuild();
                });
            };
            addAndMakeVisible (presetBtn);
            ioMeter = std::make_unique<SlotIoMeter> (d, s); addAndMakeVisible (*ioMeter);

            visualKey = viewKey();
            const FxP* info0 = fxInfo (t);
            const bool drawn = (t == FX_SHAPER || t == FX_SIDECHAIN) && fxReal (info0[6], d.p.rawValue (slotParam (s, S_P1 + 6))) > 0.5f;
            if (t == FX_EQ || t == FX_FILTER || t == FX_FORGE || t == FX_RESONATOR)
            {
                analyzer = std::make_unique<Spectrum> (d, [] (std::vector<float>&) {});
                analyzer->curveOnly = t != FX_FILTER;
                analyzer->probeMode = true;
                addAndMakeVisible (*analyzer);
            }
            if (t == FX_EQ) { eqGraph = std::make_unique<EqGraph> (d, *analyzer, EqAccess::slotEq (d, s)); view = eqGraph.get(); }
            else if (t == FX_FORGE) { forgeView = std::make_unique<ForgeView> (d, *analyzer, s); view = forgeView.get(); }
            else if (drawn) { curveEdit = std::make_unique<FxCurveEdit> (d, s, t == FX_SHAPER); view = curveEdit.get(); }
            else if (t == FX_GATE && (int) fxReal (info0[0], d.p.rawValue (slotParam (s, S_P1))) == 6) { stepEdit = std::make_unique<FxStepEdit> (d, s); view = stepEdit.get(); }
            else
            {
                visual = std::make_unique<FxVisual> (d, s);
                if (analyzer != nullptr) visual->attachTo (analyzer.get());
                view = visual.get();
            }
            addAndMakeVisible (*view);

            // EQ und Forge: Baender als Reiter, darunter nur die Regler des gewaehlten Bandes
            int bandCount = t == FX_EQ ? FX_EQ_BANDS : t == FX_FORGE ? juce::jlimit (1, FORGE_BANDS, (int) fxReal (info0[0], d.p.rawValue (slotParam (s, S_P1)))) : 0;
            if (bandCount > 0)
            {
                d.e.fxBand = juce::jlimit (0, bandCount - 1, d.e.fxBand);
                for (int i = 0; i < bandCount; ++i)
                {
                    const bool on = t == FX_FORGE || d.p.rawValue (slotParam (s, S_P1 + i * FX_EQ_STRIDE)) > 0.5f;
                    auto b = std::make_unique<juce::TextButton> ("Band " + String (i + 1) + (on ? "" : U (" (aus)")));
                    b->setColour (juce::TextButton::buttonColourId, i == d.e.fxBand ? EqGraph::bandColour (i) : theme::well);
                    b->setColour (juce::TextButton::textColourOffId, i == d.e.fxBand ? Colour (0xff15121c) : (on ? theme::ink : theme::dim));
                    b->setColour (juce::ComboBox::outlineColourId, theme::line);
                    b->onClick = [this, i] { d.e.fxBand = i; d.e.requestRebuild(); };
                    addAndMakeVisible (*b); bandTabs.push_back (std::move (b));
                }
            }

            // Regler in Gruppen, eine Gruppe beginnt dort, wo der Effekt sie benennt
            const FxP* info = fxInfo (t);
            String group = U ("Klang");
            const String wantBand = "Band " + String (d.e.fxBand + 1);
            for (int k = 0; k < FX_PARAMS; ++k)
            {
                if (info[k].label[0] == 0) continue;
                if (info[k].group != nullptr) group = U (info[k].group);
                if (bandCount > 0 && group.startsWith ("Band ") && group != wantBand) continue;
                if (t == FX_FORGE && k >= 1 && k <= 4 && k > bandCount - 1) continue;     // ungenutzte Trennungen
                if (info[k].items != nullptr) items.push_back ({ std::make_unique<FxChoice> (d, slotParam (s, S_P1 + k), info[k], U (info[k].label)), group });
                else items.push_back ({ std::make_unique<Knob> (d, slotParam (s, S_P1 + k), U (info[k].label)), group });
            }
            // Mix gehoert in die Ausgang-Gruppe des Effekts, wenn es eine gibt
            auto at = items.end();
            for (auto it = items.begin(); it != items.end(); ++it) if (it->group == U ("Ausgang")) at = it + 1;
            const bool hasOut = at != items.end() || (! items.empty() && items.back().group == U ("Ausgang"));
            items.insert (hasOut ? at : items.end(), Item { std::make_unique<Knob> (d, slotParam (s, S_MIX), U ("Effekt-Mix")), U ("Ausgang") });
            for (auto& it : items) addAndMakeVisible (*it.knob);
        }
        d.p.fxProbe.slot.store (d.e.selectedSlot);                    // Live-Daten fuer den sichtbaren Effekt
        if (d.e.fxBrowser)
        {
            const int rep = d.e.fxBrowserReplace;
            browser = std::make_unique<FxBrowser> (d, rep >= 0 ? (int) d.p.rawValue (slotParam (rep, S_TYPE)) : -1, [this, rep] (int t)
            {
                if (rep >= 0) { d.p.setFxType (rep, t); d.e.selectedSlot = rep; }
                else if (const int sl = d.p.addFx (scope, t); sl >= 0) d.e.selectedSlot = sl;
                d.e.fxBrowser = false; d.e.requestRebuild();
            });
            browser->onClose = [this] { d.e.fxBrowser = false; d.e.requestRebuild(); };
            addAndMakeVisible (*browser);
        }
    }
    static void styleBtn (juce::TextButton& b, bool strong)
    {
        b.setColour (juce::TextButton::buttonColourId, strong ? theme::plateHi : theme::well);
        b.setColour (juce::TextButton::textColourOffId, theme::ink);
        b.setColour (juce::ComboBox::outlineColourId, theme::line);
    }

    void selectRow (int slot) { d.e.selectedSlot = slot; d.e.requestRebuild(); }
    // Drag-and-Drop: Zeilen umsortieren ("tkfx:<slot>") oder Effekte aus dem Browser einsetzen ("tkadd:<typ>")
    bool isInterestedInDragSource (const SourceDetails& e) override
    {
        const auto t = e.description.toString();
        return t.startsWith ("tkfx:") || t.startsWith ("tkadd:");
    }
    int insertIndex (int y, int skipSlot) const
    {
        int idx = 0;
        for (auto& r : rows) if (r->slot != skipSlot && r->getBounds().getCentreY() < y) ++idx;
        return idx;
    }
    void showLine (int y, int skipSlot)
    {
        const int idx = insertIndex (y, skipSlot);
        int seen = 0, lineY = listTop;
        for (auto& r : rows)
        {
            if (r->slot == skipSlot) continue;
            if (seen == idx) { lineY = r->getY() - 3; break; }
            lineY = r->getBottom() + 2; ++seen;
        }
        if (lineY != dropLine) { dropLine = lineY; repaint(); }
    }
    static int dragSlot (const SourceDetails& e) { const auto t = e.description.toString(); return t.startsWith ("tkfx:") ? t.fromFirstOccurrenceOf (":", false, false).getIntValue() : -1; }
    void itemDragMove (const SourceDetails& e) override { if (e.localPosition.x < 310) showLine (e.localPosition.y, dragSlot (e)); else if (dropLine >= 0) { dropLine = -1; repaint(); } }
    void itemDragExit (const SourceDetails&) override { dropLine = -1; repaint(); }
    void itemDropped (const SourceDetails& e) override
    {
        dropLine = -1;
        const auto t = e.description.toString();
        const int slotDragged = dragSlot (e), idx = insertIndex (e.localPosition.y, slotDragged);
        if (slotDragged >= 0) { if (scopeOf (slotDragged) == scope) d.p.moveFx (slotDragged, idx); }
        else
        {
            const int type = t.fromFirstOccurrenceOf (":", false, false).getIntValue();
            const int sl = d.p.addFx (scope, type, e.localPosition.x < 310 ? idx : -1);
            if (sl >= 0) d.e.selectedSlot = sl;
            d.e.fxBrowser = false;
        }
        d.e.requestRebuild();
    }
    void rowMenu (FxChainRow& row)
    {
        juce::PopupMenu m;
        m.addItem (1, U ("Effekt wechseln ...")); m.addItem (2, U ("Duplizieren"), (int) chain.size() < scopeCount (scope));
        m.addItem (3, U ("Nach oben"), row.pos > 0); m.addItem (4, U ("Nach unten"), row.pos < (int) chain.size() - 1);
        m.addItem (6, U ("Parallel laufen lassen (Zweig B)"), true, d.p.fxBranch[(size_t) row.slot].load() != 0);
        m.addSeparator(); m.addItem (5, U ("Entfernen"));
        const int slot = row.slot, pos = row.pos;
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&row), [sp = juce::Component::SafePointer<FxPage> (this), slot, pos] (int r)
        {
            if (sp == nullptr || r == 0) return;
            auto* self = sp.getComponent(); auto& d = self->d;
            if (r == 1) { d.e.fxBrowser = true; d.e.fxBrowserReplace = slot; d.e.selectedSlot = slot; d.e.requestRebuild(); return; }
            if (r == 2) { const int n = d.p.duplicateFx (slot); if (n >= 0) d.e.selectedSlot = n; }
            if (r == 3) d.p.moveFx (slot, pos - 1);
            if (r == 4) d.p.moveFx (slot, pos + 1);
            if (r == 5) d.p.removeFx (slot);
            if (r == 6) { d.p.fxBranch[(size_t) slot].store (d.p.fxBranch[(size_t) slot].load() != 0 ? 0 : 1); d.p.markChanged(); }
            d.e.requestRebuild();
        });
    }

    void resized() override
    {
        auto b = getLocalBounds();
        auto left = b.removeFromLeft (300); b.removeFromLeft (12);
        auto tabs = left.removeFromTop (34); const int tw = tabs.getWidth() / (int) scopeTabs.size();
        for (auto& t : scopeTabs) t->setBounds (tabs.removeFromLeft (tw).withTrimmedRight (3));
        left.removeFromTop (10);
        listTop = left.getY();
        for (auto& r : rows) r->setBounds (left.removeFromTop (50).withTrimmedBottom (5));
        addBtn.setBounds (left.removeFromTop (40)); left.removeFromTop (6);
        auto cr = left.removeFromTop (30); chainSave.setBounds (cr.removeFromLeft (cr.getWidth() / 2).withTrimmedRight (3)); chainLoad.setBounds (cr.withTrimmedLeft (3));
        if (hasBranch) { left.removeFromTop (8); branchArea = left.removeFromTop (40); branchMix.setBounds (branchArea.withTrimmedTop (18)); }
        hintArea = left.removeFromBottom (60);

        right = b;
        if (browser != nullptr) browser->setBounds (b);
        if (view == nullptr) return;
        auto head = b.removeFromTop (40);
        bypassBtn.setBounds (head.removeFromLeft (56)); head.removeFromLeft (6);
        typeBtn.setBounds (head.removeFromLeft (210)); head.removeFromLeft (6);
        presetBtn.setBounds (head.removeFromLeft (110)); head.removeFromLeft (12);
        for (auto* x : { &delBtn, &resetBtn, &dupBtn }) { x->setBounds (head.removeFromRight (108)); head.removeFromRight (6); }
        if (ioMeter != nullptr) ioMeter->setBounds (head.reduced (6, 0));
        b.removeFromTop (10);
        if (! bandTabs.empty())
        {
            auto bt = b.removeFromBottom (30); b.removeFromBottom (6);
            const int w = juce::jmin (130, bt.getWidth() / (int) bandTabs.size());
            for (auto& x : bandTabs) x->setBounds (bt.removeFromLeft (w).withTrimmedRight (4));
        }

        // Regler fliessen in Zeilen, jede Gruppe bekommt ihre Ueberschrift
        constexpr int cw = 84, ch = 96, title = 18, gap = 22;
        groupTitles.clear();
        const int rowsNeeded = [&]
        {
            int x = 0, r = 1; String g;
            for (auto& it : items)
            {
                if (it.group != g) { if (x > 0) x += gap; g = it.group; if (x + cw > b.getWidth()) { x = 0; ++r; } }
                if (x + cw > b.getWidth()) { x = 0; ++r; }
                x += cw;
            }
            return r;
        }();
        auto knobArea = b.removeFromBottom (rowsNeeded * (ch + title));
        b.removeFromBottom (10);
        int x = knobArea.getX(), y = knobArea.getY(); String g;
        for (auto& it : items)
        {
            if (it.group != g)
            {
                if (x > knobArea.getX()) x += gap;
                if (x + cw > knobArea.getRight()) { x = knobArea.getX(); y += ch + title; }
                g = it.group;
                groupTitles.push_back ({ Rectangle<int> (x, y, cw * 4, title), g });
            }
            if (x + cw > knobArea.getRight()) { x = knobArea.getX(); y += ch + title; }
            it.knob->setBounds (x, y + title, cw, ch);
            x += cw;
        }
        if (analyzer != nullptr) analyzer->setBounds (b);
        view->setBounds (b);
    }
    void paint (Graphics& g) override
    {
        g.setFont (theme::font (12.5f));
        g.setColour (theme::dim);
        g.drawFittedText (U ("Effekte laufen von oben nach unten. Zeilen ziehen zum Sortieren, Rechtsklick für mehr. ")
                              + String (chain.size()) + " / " + String (scopeCount (scope)) + U (" Plätze belegt."),
                          hintArea, juce::Justification::topLeft, 4);
        if (view == nullptr)
        {
            g.setFont (theme::font (17.0f)); g.setColour (theme::dim);
            g.drawFittedText (U ("Noch kein Effekt in diesem Bereich.\nKlick links auf + Effekt hinzufügen."), right, juce::Justification::centred, 3);
        }
        for (auto& t : groupTitles)
        {
            g.setColour (d.acc); g.setFont (theme::font (12.0f, true));
            g.drawText (t.second.toUpperCase(), t.first.withTrimmedLeft (6), juce::Justification::centredLeft, false);
        }
    }
    void paintOverChildren (Graphics& g) override
    {
        if (dropLine >= 0) { g.setColour (d.acc); g.fillRoundedRectangle (0.0f, (float) dropLine - 1.5f, 300.0f, 3.0f, 1.5f); }
        if (hasBranch)
        {
            const int pc = juce::roundToInt (d.p.branchMix[(size_t) scope].load() * 100.0f);
            g.setColour (theme::dim); g.setFont (theme::font (12.0f));
            g.drawText (U ("Zweig A ") + String (100 - pc) + U (" %   ·   Zweig B ") + String (pc) + " %", branchArea.removeFromTop (18), juce::Justification::centredLeft, false);
        }
    }
    void tick() override
    {
        Ticking::tick();
        // Kette von aussen geaendert (Automation, Preset): neu aufbauen
        if (d.p.fxChain (scope) != chain || (view != nullptr && viewKey() != visualKey)) d.e.requestRebuild();
    }
    /** Was den Aufbau der Seite bestimmt: Effekt, gezeichnete Kurve an/aus, Zahl der Forge-Baender, EQ-Baender an/aus */
    int viewKey() const
    {
        const int s = d.e.selectedSlot;
        if (s < 0) return -1;
        const int t = (int) d.p.rawValue (slotParam (s, S_TYPE));
        int key = t * 1000;
        if (t == FX_SHAPER || t == FX_SIDECHAIN) key += d.p.rawValue (slotParam (s, S_P1 + 6)) > 0.5f ? 1 : 0;
        if (t == FX_FORGE) key += 10 * (int) fxReal (fxInfo (FX_FORGE)[0], d.p.rawValue (slotParam (s, S_P1)));
        if (t == FX_GATE) key += (int) fxReal (fxInfo (FX_GATE)[0], d.p.rawValue (slotParam (s, S_P1))) == 6 ? 1 : 0;
        if (t == FX_EQ) for (int i = 0; i < FX_EQ_BANDS; ++i) key += d.p.rawValue (slotParam (s, S_P1 + i * FX_EQ_STRIDE)) > 0.5f ? (2 << i) : 0;
        return key;
    }
private:
    Ed& d; int scope = 0, listTop = 0, dropLine = -1;
    std::vector<int> chain;
    struct Item { std::unique_ptr<Ticking> knob; String group; };
    std::vector<Item> items;
    std::vector<std::pair<Rectangle<int>, String>> groupTitles;
    Rectangle<int> hintArea, right;
    std::vector<std::unique_ptr<FxChainRow>> rows;
    std::vector<std::unique_ptr<juce::TextButton>> scopeTabs;
    juce::TextButton addBtn, typeBtn, dupBtn, resetBtn, delBtn, chainSave, chainLoad, bypassBtn, presetBtn;
    std::unique_ptr<SlotIoMeter> ioMeter;
    juce::Slider branchMix; bool hasBranch = false; Rectangle<int> branchArea;
    std::unique_ptr<juce::FileChooser> chooser;
    std::unique_ptr<Spectrum> analyzer; std::unique_ptr<FxVisual> visual;
    std::unique_ptr<EqGraph> eqGraph; std::unique_ptr<ForgeView> forgeView; std::unique_ptr<FxCurveEdit> curveEdit; std::unique_ptr<FxStepEdit> stepEdit;
    juce::Component* view = nullptr; int visualKey = -1;
    std::unique_ptr<FxBrowser> browser;
    std::vector<std::unique_ptr<juce::TextButton>> bandTabs;
};

void FxChainRow::paint (Graphics& g)
{
    const int t = (int) d.p.rawValue (slotParam (slot, S_TYPE)); const bool on = d.p.rawValue (slotParam (slot, S_ON)) > 0.5f, sel = d.e.selectedSlot == slot;
    auto b = getLocalBounds().toFloat();
    g.setColour (sel ? d.acc.withAlpha (0.22f) : theme::plateHi.withAlpha (dragging ? 0.9f : 0.5f)); g.fillRoundedRectangle (b, 6.0f);
    if (sel) { g.setColour (d.acc); g.fillRoundedRectangle (b.withWidth (4.0f), 2.0f); }
    g.setColour (theme::dim);
    for (int i = 0; i < 3; ++i) g.fillRect (12.0f, b.getCentreY() - 5.0f + (float) i * 4.0f, 10.0f, 1.5f);   // Griff
    g.setFont (theme::font (13.0f)); g.drawText (String (pos + 1), 28, 0, 18, getHeight(), juce::Justification::centredLeft, false);
    if (d.p.fxBranch[(size_t) slot].load() != 0)
    {
        // Zweig B: eigener Streifen und Kennzeichen
        g.setColour (theme::hot); g.fillRoundedRectangle (b.getRight() - 6.0f, 6.0f, 3.0f, b.getHeight() - 12.0f, 1.5f);
        g.setFont (theme::font (10.5f, true)); g.drawText ("B", 28, 2, 18, 12, juce::Justification::centredLeft, false);
    }
    g.setColour (on ? theme::ink : theme::dim); g.setFont (theme::font (15.5f, true));
    g.drawText (U (fxNames()[(size_t) t]), 48, 0, getWidth() - 190, getHeight() - 6, juce::Justification::centredLeft, false);
    auto led = powerArea().toFloat().withSizeKeepingCentre (14, 14);
    g.setColour (on ? d.acc : theme::well); g.fillEllipse (led);
    g.setColour (theme::dim); g.setFont (theme::font (15.0f));
    g.drawText ("x", removeArea(), juce::Justification::centred, false);
    {
        // Rechenzeit und was der Effekt am Pegel macht
        const float cpu = d.p.slotLoad[(size_t) slot].load() * 100.0f, gain = d.p.slotGain[(size_t) slot].load(), out = d.p.slotOut[(size_t) slot].load();
        auto info = Rectangle<int> (getWidth() - 140, 4, 74, getHeight() / 2 - 2);
        g.setFont (theme::font (10.5f));
        g.setColour (cpu > 15.0f ? theme::hot : theme::dim);
        g.drawText (String (cpu, 1) + " %", info, juce::Justification::centredRight, false);
        if (out > 1e-4f)
        {
            g.setColour (std::fabs (gain) > 6.0f ? theme::hot : theme::dim);
            g.drawText ((gain >= 0 ? "+" : "") + String (gain, 1) + " dB", info.translated (0, info.getHeight()), juce::Justification::centredRight, false);
        }
    }
    const float mix = d.p.rawValue (slotParam (slot, S_MIX));
    Rectangle<float> bar (48.0f, (float) getHeight() - 9.0f, (float) getWidth() - 120.0f, 3.0f);
    g.setColour (theme::well); g.fillRect (bar); g.setColour (on ? d.acc : theme::dim); g.fillRect (bar.withWidth (bar.getWidth() * mix));
}
void FxChainRow::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu()) { page.rowMenu (*this); return; }
    if (powerArea().contains (e.getPosition()))
    {
        PRef r { d.p.param (slotParam (slot, S_ON)) };
        r.begin(); r.setNorm (r.real() > 0.5f ? 0.0f : 1.0f); r.end(); repaint();
    }
}
void FxChainRow::mouseDrag (const juce::MouseEvent& e)
{
    // Ziehen ueber das Drag-and-Drop von JUCE: die Zeile haengt als Bild an der Maus, die Seite zeigt die Einfuegelinie
    if (e.mods.isPopupMenu() || powerArea().contains (e.getMouseDownPosition()) || removeArea().contains (e.getMouseDownPosition())) return;
    if (dragging || e.getDistanceFromDragStart() < 5) return;
    if (auto* c = juce::DragAndDropContainer::findParentDragContainerFor (this))
    {
        dragging = true;
        c->startDragging ("tkfx:" + String (slot), this, juce::ScaledImage (createComponentSnapshot (getLocalBounds())), true);
    }
}
void FxChainRow::mouseUp (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu()) return;
    if (dragging) { dragging = false; return; }
    if (powerArea().contains (e.getMouseDownPosition())) return;
    if (removeArea().contains (e.getMouseDownPosition())) { d.p.removeFx (slot); d.e.requestRebuild(); return; }
    page.selectRow (slot);
}

/** Acht Baender nebeneinander: Punkt schaltet, Flaeche waehlt. */
class EqBar : public Ticking
{
public:
    EqBar (Ed& ed, int eqIndex) : d (ed), eq (eqIndex) {}
    void paint (Graphics& g) override
    {
        const float w = (float) getWidth() / (float) EQ_BANDS;
        for (int i = 0; i < EQ_BANDS; ++i)
        {
            Rectangle<float> r ((float) i * w, 0, w, (float) getHeight()); r.reduce (2, 1);
            const bool sel = i == d.e.eqBand, on = d.p.rawValue (eqParam (eq, i, E_ON)) > 0.5f;
            g.setColour (sel ? d.acc : theme::well); g.fillRoundedRectangle (r, 5.0f);
            g.setColour (on ? (sel ? theme::well : d.acc) : theme::line); g.fillEllipse (r.getX() + 8, r.getCentreY() - 6, 12, 12);
            g.setColour (sel ? theme::well : theme::ink); g.setFont (theme::font (13.0f, sel));
            g.drawFittedText (String (i + 1) + "  " + U (eqKindNames[(int) d.p.rawValue (eqParam (eq, i, E_TYPE))]), r.toNearestInt().withTrimmedLeft (26), juce::Justification::centredLeft, 1, 0.8f);
        }
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        const int i = juce::jlimit (0, EQ_BANDS - 1, e.x * EQ_BANDS / juce::jmax (1, getWidth()));
        const int inside = e.x - i * getWidth() / EQ_BANDS;
        if (inside < 26) { PRef x { d.p.param (eqParam (eq, i, E_ON)) }; x.begin(); x.setReal (x.real() > 0.5f ? 0.0f : 1.0f); x.end(); repaint(); }
        if (i != d.e.eqBand) { d.e.eqBand = i; d.e.requestRebuild(); }
    }
    void tick() override
    {
        float sum = 0; for (int i = 0; i < EQ_BANDS; ++i) sum += d.p.rawValue (eqParam (eq, i, E_ON)) * (float) (1 << i) + d.p.rawValue (eqParam (eq, i, E_TYPE)) * 300.0f * (float) (i + 1);
        if (sum != last) { last = sum; repaint(); }
    }
private:
    Ed& d; int eq; float last = -1;
};

class EqPage : public Ticking
{
public:
    explicit EqPage (Ed& ed) : d (ed), eq (juce::jlimit (0, NUM_EQS - 1, ed.e.eqScope)), spec (ed, [] (std::vector<float>&) {}), graph (ed, spec, EqAccess::pageEq (ed, eq)), bar (ed, eq),
        form (ed, eqParam (eq, ed.e.eqBand, E_TYPE), 4), slope (ed, eqParam (eq, ed.e.eqBand, E_SLOPE), 1), stereo (ed, eqParam (eq, ed.e.eqBand, E_STEREO), 1)
    {
        spec.curveOnly = true;
        const int band = d.e.eqBand;
        for (int i = 0; i <= NUM_LAYERS; ++i)
        {
            auto b = std::make_unique<juce::TextButton> (i == 0 ? String ("Master") : U (layerName (d.mode, i - 1)));
            b->setColour (juce::TextButton::buttonColourId, i == eq ? d.acc : theme::well);
            b->setColour (juce::TextButton::textColourOffId, i == eq ? theme::well : theme::ink);
            b->setColour (juce::ComboBox::outlineColourId, theme::line);
            b->onClick = [this, i] { d.e.eqScope = i; d.e.requestRebuild(); };
            addAndMakeVisible (*b); tabs.push_back (std::move (b));
        }
        static const char* const names[5] = { "Frequenz", "Gain", "Q", "Dynamik", "Schwelle" };
        static const int ids[5] = { E_FREQ, E_GAIN, E_Q, E_DYN, E_THR };
        for (int i = 0; i < 5; ++i) { knobs.push_back (std::make_unique<Knob> (d, eqParam (eq, band, ids[i]), U (names[i]))); addAndMakeVisible (*knobs.back()); }
        for (auto* c : { (juce::Component*) &spec, (juce::Component*) &graph, (juce::Component*) &bar, (juce::Component*) &form, (juce::Component*) &slope, (juce::Component*) &stereo, (juce::Component*) &rangeBtn, (juce::Component*) &startBtn }) addAndMakeVisible (c);
        const auto style = [this] (juce::TextButton& b, const char* t)
        {
            b.setButtonText (U (t)); b.setColour (juce::TextButton::buttonColourId, theme::well); b.setColour (juce::TextButton::textColourOffId, theme::ink);
            b.setColour (juce::ComboBox::outlineColourId, theme::line);
        };
        style (rangeBtn, d.e.eqRange == 0 ? "Bereich 15 dB" : "Bereich 30 dB"); style (startBtn, "Startpunkt laden");
        rangeBtn.onClick = [this] { d.e.eqRange = 1 - d.e.eqRange; d.e.requestRebuild(); };
        startBtn.onClick = [this] { showStarts(); };
    }
    struct Band { int kind; float hz, gain, q; int slope, stereo; };
    void apply (std::initializer_list<Band> bands)
    {
        int i = 0;
        for (int b = 0; b < EQ_BANDS; ++b) { PRef x { d.p.param (eqParam (eq, b, E_ON)) }; x.begin(); x.setReal (0); x.end(); }
        for (const auto& s : bands)
        {
            const auto put = [&] (int p, float v) { PRef x { d.p.param (eqParam (eq, i, p)) }; x.begin(); x.setReal (v); x.end(); };
            put (E_TYPE, (float) s.kind); put (E_FREQ, s.hz); put (E_GAIN, s.gain); put (E_Q, s.q); put (E_SLOPE, (float) s.slope); put (E_STEREO, (float) s.stereo); put (E_DYN, 0); put (E_ON, 1);
            ++i;
        }
        d.e.eqBand = 0; d.e.requestRebuild();
    }
    void showStarts()
    {
        juce::PopupMenu m;
        m.addItem (1, U ("Kick-Bass: Rumpeln weg, Mitten frei")); m.addItem (2, U ("Topkick: Bass raus, Klick betonen"));
        m.addItem (3, U ("Melo oder Stab: Platz für die Kick")); m.addItem (4, U ("Master: Unten mono, oben Luft"));
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&startBtn), [sp = SafePointer<EqPage> (this)] (int r)
        {
            if (sp == nullptr) return;
            if (r == 1) sp->apply ({ { EQ_LOWCUT, 28, 0, 1, 2, 0 }, { EQ_BELL, 280, -3, 1.2f, 1, 0 }, { EQ_BELL, 900, 2, 1, 1, 0 } });
            if (r == 2) sp->apply ({ { EQ_LOWCUT, 180, 0, 1, 1, 0 }, { EQ_BELL, 3200, 3, 1, 1, 0 } });
            if (r == 3) sp->apply ({ { EQ_LOWCUT, 160, 0, 1, 1, 0 }, { EQ_BELL, 350, -2, 1.2f, 1, 0 }, { EQ_HIGHSHELF, 8000, 2, 0.7f, 1, 0 } });
            if (r == 4) sp->apply ({ { EQ_LOWCUT, 25, 0, 1, 2, 0 }, { EQ_LOWCUT, 140, 0, 1, 1, ES_SIDE }, { EQ_HIGHSHELF, 11000, 1.5f, 0.7f, 1, 0 } });
        });
    }
    void resized() override
    {
        auto b = getLocalBounds();
        auto t = b.removeFromTop (34);
        startBtn.setBounds (t.removeFromRight (170)); t.removeFromRight (4); rangeBtn.setBounds (t.removeFromRight (130)); t.removeFromRight (10);
        for (size_t i = 0; i < tabs.size(); ++i) tabs[i]->setBounds (t.removeFromLeft (150).withTrimmedRight (3));
        b.removeFromTop (6);
        auto row = b.removeFromBottom (96); b.removeFromBottom (4);
        bar.setBounds (b.removeFromBottom (42)); b.removeFromBottom (4);
        spec.setBounds (b); graph.setBounds (b);
        form.setBounds (row.removeFromLeft (330).reduced (0, 8)); row.removeFromLeft (6);
        slope.setBounds (row.removeFromLeft (80)); row.removeFromLeft (6);
        stereo.setBounds (row.removeFromLeft (80)); row.removeFromLeft (10);
        const int w = row.getWidth() / (int) knobs.size();
        for (auto& k : knobs) k->setBounds (row.removeFromLeft (w));
    }
    void tick() override
    {
        spec.tick(); graph.repaint(); bar.tick(); form.tick(); slope.tick(); stereo.tick();
        for (auto& k : knobs) k->tick();
    }
private:
    Ed& d; int eq; Spectrum spec; EqGraph graph; EqBar bar; Strip form, slope, stereo;
    juce::TextButton rangeBtn, startBtn;
    std::vector<std::unique_ptr<juce::TextButton>> tabs; std::vector<std::unique_ptr<Knob>> knobs;
};

// ---------------- Seite: Kick (Kurven wie in Kick 3, Tekk-Werkzeuge) -------
/** Gezeichnete Huellkurve einer Ebene: Punkte ziehen, Raute in der Mitte biegt den Abschnitt,
    Doppelklick setzt oder loescht einen Punkt. Aus: zeigt die klassische Kurve der Regler. */
class EnvNodeEdit : public Ticking
{
public:
    EnvNodeEdit (Ed& ed, int layerIndex, int whichEnv) : d (ed), layer (layerIndex), which (whichEnv) {}
    EnvShape& sh() const { return d.p.envShapes[(size_t) envShapeIndex (d.mode, layer, which)]; }
    float q (int p) const { return d.p.rawValue (modeParam (d.mode, Y (layer, p))); }
    bool on() const { return sh().on.load() != 0; }
    Rectangle<float> area() const { return getLocalBounds().toFloat().reduced (16.0f, 12.0f).withTrimmedTop (20.0f).withTrimmedBottom (14.0f); }
    float classic (float x) const
    {
        if (which == 2) return 1.0f;
        if (which == 0) return std::pow (1.0f - x, 1.0f + q (LY_PCURVE) * 9.0f);
        const float tA = juce::jmax (q (LY_ATT), 0.2f), tD = juce::jmax (q (LY_LEN), 1.0f), t = x * (tA + tD);
        const float sus = q (LY_HOLD) > 0.5f ? q (LY_SUS) : 0.0f;
        if (t < tA) return t / tA;
        return sus + (1.0f - sus) * std::pow (1.0f - (t - tA) / tD, 0.6f + q (LY_CURVE) * 5.4f);
    }
    juce::Point<float> nodePos (int i) const { const auto b = area(); return { b.getX() + sh().x[i].load() * b.getWidth(), b.getBottom() - sh().y[i].load() * b.getHeight() }; }
    juce::Point<float> bendPos (int i) const
    {
        const auto b = area(); const float x0 = sh().x[i].load(), x1 = sh().x[i + 1].load(), xm = 0.5f * (x0 + x1);
        return { b.getX() + xm * b.getWidth(), b.getBottom() - sh().eval (xm) * b.getHeight() };
    }
    void paint (Graphics& g) override
    {
        g.setColour (theme::well); g.fillRoundedRectangle (getLocalBounds().toFloat(), 6.0f);
        const auto b = area();
        g.setColour (theme::line);
        for (int i = 1; i < 8; ++i) g.drawVerticalLine ((int) (b.getX() + b.getWidth() * (float) i / 8.0f), b.getY(), b.getBottom());
        for (int i = 1; i < 4; ++i) g.drawHorizontalLine ((int) (b.getY() + b.getHeight() * (float) i / 4.0f), b.getX(), b.getRight());
        // Achsen: Zeit unten, Wert links
        const float totalMs = which == 0 ? q (LY_PTIME) : juce::jmax (q (LY_ATT), 0.2f) + q (LY_LEN);   // Drive laeuft wie die Lautstaerke
        g.setColour (theme::dim); g.setFont (theme::font (11.5f));
        for (int i = 0; i <= 4; ++i)
            g.drawText (String (juce::roundToInt (totalMs * (float) i / 4.0f)) + " ms", Rectangle<float> (b.getX() + b.getWidth() * (float) i / 4.0f - 30, b.getBottom() + 1, 60, 13), juce::Justification::centred, false);
        g.drawText (which == 0 ? "+" + String (juce::roundToInt (q (LY_PAMT))) + " st" : which == 2 ? U ("voller Drive") : String ("100 %"), Rectangle<float> (b.getX() + 4, b.getY(), 120, 14), juce::Justification::centredLeft, false);
        g.setColour (theme::ink); g.setFont (theme::font (14.0f, true));
        g.drawText (which == 0 ? U ("Tonhöhe") : which == 2 ? U ("Drive über die Zeit") : U ("Lautstärke"), getLocalBounds().reduced (16, 4).removeFromTop (18), juce::Justification::centredLeft, false);
        Path p;
        for (int i = 0; i <= 300; ++i)
        {
            const float x = (float) i / 300.0f, y = on() ? sh().eval (x) : classic (x);
            const float px = b.getX() + x * b.getWidth(), py = b.getBottom() - juce::jlimit (0.0f, 1.0f, y) * b.getHeight();
            if (i == 0) p.startNewSubPath (px, py); else p.lineTo (px, py);
        }
        Path f (p); f.lineTo (b.getRight(), b.getBottom()); f.lineTo (b.getX(), b.getBottom()); f.closeSubPath();
        g.setColour (d.acc.withAlpha (on() ? 0.2f : 0.08f)); g.fillPath (f);
        g.setColour (on() ? d.acc : d.acc.withAlpha (0.5f)); g.strokePath (p, juce::PathStrokeType (2.4f));
        if (! on())
        {
            g.setColour (theme::dim); g.setFont (theme::font (13.0f));
            g.drawText (which == 2 ? U ("Drive bleibt gleich. „Zeichnen“: z. B. harter Anschlag, sauberer Tail.")
                                   : U ("Klassische Kurve aus den Reglern. „Zeichnen“ macht daraus Punkte zum Ziehen."), b.reduced (10), juce::Justification::topRight, false);
            return;
        }
        const int n = sh().count.load();
        for (int i = 0; i < n - 1; ++i)
        {
            const auto m = bendPos (i);
            Path dm; dm.addQuadrilateral (m.x, m.y - 5, m.x + 5, m.y, m.x, m.y + 5, m.x - 5, m.y);
            g.setColour (i == hotBend ? theme::ink : theme::dim); g.fillPath (dm);
        }
        for (int i = 0; i < n; ++i)
        {
            const auto c = nodePos (i); const bool h = i == hotNode;
            g.setColour (theme::ink); g.fillEllipse (c.x - (h ? 8.0f : 6.5f), c.y - (h ? 8.0f : 6.5f), h ? 16.0f : 13.0f, h ? 16.0f : 13.0f);
            g.setColour (d.acc); g.fillEllipse (c.x - 3.5f, c.y - 3.5f, 7.0f, 7.0f);
        }
        if (hotNode >= 0)
        {
            const float val = sh().y[hotNode].load();
            const String t = String (sh().x[hotNode].load() * totalMs, 1) + " ms  " + (which == 0 ? String (val * q (LY_PAMT), 1) + " st" : String (juce::roundToInt (val * 100.0f)) + " %");
            g.setColour (theme::ink); g.setFont (theme::font (12.5f, true));
            g.drawText (t, b.reduced (8).removeFromBottom (18), juce::Justification::centredRight, false);
        }
    }
    void findHot (juce::Point<float> p)
    {
        hotNode = hotBend = -1; float best = 12.0f;
        const int n = sh().count.load();
        for (int i = 0; i < n; ++i) if (const float r = nodePos (i).getDistanceFrom (p); r < best) { best = r; hotNode = i; }
        if (hotNode < 0) for (int i = 0; i < n - 1; ++i) if (bendPos (i).getDistanceFrom (p) < 9.0f) hotBend = i;
    }
    void mouseMove (const juce::MouseEvent& e) override { if (! on()) return; findHot (e.position); repaint(); }
    void mouseExit (const juce::MouseEvent&) override { hotNode = hotBend = -1; repaint(); }
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (! on()) return;
        findHot (e.position);
        if (e.mods.isPopupMenu() && hotNode > 0 && hotNode < sh().count.load() - 1) { removeNode (hotNode); return; }
        if (hotBend >= 0) startBend = sh().c[hotBend].load();
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (! on()) return;
        const auto b = area(); auto& s = sh(); const int n = s.count.load();
        if (hotNode >= 0)
        {
            float x = juce::jlimit (0.0f, 1.0f, (e.position.x - b.getX()) / b.getWidth());
            if (hotNode == 0) x = 0; else if (hotNode == n - 1) x = 1;
            else x = juce::jlimit (s.x[hotNode - 1].load() + 0.002f, s.x[hotNode + 1].load() - 0.002f, x);
            s.x[hotNode].store (x); s.y[hotNode].store (juce::jlimit (0.0f, 1.0f, (b.getBottom() - e.position.y) / b.getHeight()));
        }
        else if (hotBend >= 0)
        {
            // nach oben ziehen biegt den Abschnitt nach oben, egal ob er steigt oder faellt
            const float dir = s.y[hotBend + 1].load() >= s.y[hotBend].load() ? -1.0f : 1.0f;
            s.c[hotBend].store (juce::jlimit (-1.0f, 1.0f, startBend + dir * (float) e.getDistanceFromDragStartY() / 120.0f));
        }
        repaint();
    }
    void mouseUp (const juce::MouseEvent&) override { if (on()) { d.p.auditionNow.store (true); d.p.markChanged(); } }
    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (! on()) return;
        findHot (e.position);
        auto& s = sh(); const int n = s.count.load();
        if (hotNode > 0 && hotNode < n - 1) { removeNode (hotNode); return; }
        if (hotNode >= 0 || n >= ENV_NODES) return;
        const auto b = area(); const float x = juce::jlimit (0.001f, 0.999f, (e.position.x - b.getX()) / b.getWidth());
        std::vector<std::array<float, 3>> pts;
        for (int i = 0; i < n; ++i)
        {
            pts.push_back ({ s.x[i].load(), s.y[i].load(), s.c[i].load() });
            if (i < n - 1 && x > s.x[i].load() && x < s.x[i + 1].load())
                pts.push_back ({ x, juce::jlimit (0.0f, 1.0f, (b.getBottom() - e.position.y) / b.getHeight()), 0.0f });
        }
        s.set (pts); repaint(); d.p.auditionNow.store (true);
    }
    void removeNode (int k)
    {
        auto& s = sh(); std::vector<std::array<float, 3>> pts;
        for (int i = 0; i < s.count.load(); ++i) if (i != k) pts.push_back ({ s.x[i].load(), s.y[i].load(), s.c[i].load() });
        s.set (pts); hotNode = -1; repaint(); d.p.auditionNow.store (true);
    }
    void tick() override
    {
        float sum = (float) d.p.kickVersion.load() + (float) sh().on.load() * 7.0f;
        for (int p : { LY_PAMT, LY_PTIME, LY_PCURVE, LY_ATT, LY_LEN, LY_CURVE, LY_SUS, LY_HOLD }) sum = sum * 1.3f + q (p);
        if (sum != last) { last = sum; repaint(); }
    }
private:
    Ed& d; int layer, which, hotNode = -1, hotBend = -1; float startBend = 0, last = -1;
};

/** Balken der Punch-Messung */
class KickMeter : public Ticking
{
public:
    explicit KickMeter (Ed& ed) : d (ed) {}
    void paint (Graphics& g) override
    {
        const auto st = d.e.kickStats();
        struct Row { const char* name; float value, max; String text; };
        const Row rows[4] = { { "Punch", st.punch + 6.0f, 30.0f, (st.punch >= 0 ? "+" : "") + String (juce::roundToInt (st.punch * 10.0f) / 10.0f) + " dB" },
                              { "Sub-Anteil", st.sub * 100.0f, 100.0f, String (juce::roundToInt (st.sub * 100.0f)) + " %" },
                              { "Klick-Anteil", st.click * 100.0f, 100.0f, String (juce::roundToInt (st.click * 100.0f)) + " %" },
                              { "L\xc3\xa4nge", st.length, 1500.0f, String (juce::roundToInt (st.length)) + " ms" } };
        auto b = getLocalBounds();
        for (const auto& r : rows)
        {
            auto line = b.removeFromTop (30);
            g.setColour (theme::dim); g.setFont (theme::font (12.5f));
            g.drawText (String::fromUTF8 (r.name), line.removeFromLeft (100), juce::Justification::centredLeft, false);
            g.setColour (theme::ink); g.drawText (r.text, line.removeFromRight (70), juce::Justification::centredRight, false);
            auto bar = line.reduced (4, 10).toFloat();
            g.setColour (theme::well); g.fillRoundedRectangle (bar, 3.0f);
            g.setColour (d.acc); g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * juce::jlimit (0.0f, 1.0f, r.value / r.max)), 3.0f);
        }
        g.setColour (theme::dim); g.setFont (theme::font (11.5f));
        g.drawFittedText (U ("Gemessen an der Vorschau-Note. Punch = Spitze der ersten 15 ms gegen den Körper danach."), b, juce::Justification::topLeft, 2);
    }
    void tick() override { const auto st = d.e.kickStats(); const float s = st.punch + st.sub * 3 + st.click * 7 + st.length; if (s != last) { last = s; repaint(); } }
private:
    Ed& d; float last = -1;
};

class KickPage : public Ticking, public juce::FileDragAndDropTarget
{
public:
    KickPage (Ed& ed, std::function<int (std::vector<float>&, std::vector<float>&, float&)> waveSrc)
        : d (ed), layer (juce::jlimit (0, NUM_LAYERS - 1, ed.e.kickLayer)), pitch (ed, layer, 0), amp (ed, layer, 1), drive (ed, layer, 2), wave (ed, std::move (waveSrc)), meter (ed)
    {
        for (int l = 0; l < NUM_LAYERS; ++l)
        {
            auto b = std::make_unique<juce::TextButton> (U (layerName (d.mode, l)));
            b->setColour (juce::TextButton::buttonColourId, l == layer ? d.acc : theme::well);
            b->setColour (juce::TextButton::textColourOffId, l == layer ? theme::well : theme::ink);
            b->setColour (juce::ComboBox::outlineColourId, theme::line);
            b->onClick = [this, l] { d.e.kickLayer = l; d.e.requestRebuild(); };
            addAndMakeVisible (*b); layerTabs.push_back (std::move (b));
        }
        for (int w = 0; w < 3; ++w)
        {
            auto& t = toggles[w]; auto& c = copyBtn[w];
            const bool on = d.p.envShapes[(size_t) envShapeIndex (d.mode, layer, w)].on.load() != 0;
            t.setButtonText (on ? U ("Gezeichnet") : U ("Zeichnen")); c.setButtonText (U ("Aus Reglern neu"));
            for (auto* b : { &t, &c }) { b->setColour (juce::TextButton::buttonColourId, b == &t && on ? d.acc : theme::well); b->setColour (juce::TextButton::textColourOffId, b == &t && on ? theme::well : theme::ink); b->setColour (juce::ComboBox::outlineColourId, theme::line); addAndMakeVisible (*b); }
            t.onClick = [this, w]
            {
                auto& s = d.p.envShapes[(size_t) envShapeIndex (d.mode, layer, w)];
                if (s.on.load() == 0) { d.p.shapeFromClassic (d.mode, layer, w); s.on.store (1); }   // gleicher Klang, jetzt mit Punkten
                else s.on.store (0);
                ++d.p.kickVersion; d.p.auditionNow.store (true); d.e.requestRebuild();
            };
            c.onClick = [this, w] { d.p.shapeFromClassic (d.mode, layer, w); d.p.auditionNow.store (true); d.e.requestRebuild(); };
            c.setEnabled (on);
        }
        const auto knob = [this] (int p, const char* name) { knobs.push_back (std::make_unique<Knob> (d, modeParam (d.mode, Y (layer, p)), U (name))); addAndMakeVisible (*knobs.back()); };
        knob (LY_PAMT, "Pitch Menge"); knob (LY_PTIME, "Pitch Zeit"); knob (LY_PCURVE, "Pitch Kurve"); knob (LY_GLIDE, "Tail Pitch");
        knob (LY_ATT, "Attack"); knob (LY_LEN, U ("Länge").toRawUTF8()); knob (LY_CURVE, "Kurve"); knob (LY_REL, "Release");
        knob (LY_DRV, "Drive"); knob (LY_DRVTONE, "Drive Ton"); knob (LY_DRV2, "Drive 2"); knob (LY_LOWCUT, "Lowcut");
        addAndMakeVisible (pitch); addAndMakeVisible (amp); addAndMakeVisible (drive); addAndMakeVisible (wave); addAndMakeVisible (meter);

        // Kickbass-Rolle
        rollBtn.setButtonText (d.p.roll.on.load() ? U ("Rolle an") : U ("Rolle aus"));
        rollLayerBtn.setButtonText (U ("Ebene: ") + U (layerName (d.mode, d.p.roll.layer.load())));
        rollRateBtn.setButtonText (U ("Takt: ") + juce::StringArray::fromTokens (TK_DIVS, "|", "")[d.p.roll.rate.load()]);
        phaseBtn.setButtonText (U ("Phase Topkick / Bass prüfen"));
        flipBtn.setButtonText (U ("Bass-Phase drehen"));
        for (auto* b : { &rollBtn, &rollLayerBtn, &rollRateBtn, &phaseBtn, &flipBtn })
        {
            const bool hl = b == &rollBtn && d.p.roll.on.load();
            b->setColour (juce::TextButton::buttonColourId, hl ? d.acc : theme::well); b->setColour (juce::TextButton::textColourOffId, hl ? theme::well : theme::ink);
            b->setColour (juce::ComboBox::outlineColourId, theme::line); addAndMakeVisible (*b);
        }
        rollBtn.onClick = [this] { d.p.roll.on.store (d.p.roll.on.load() ? 0 : 1); d.e.requestRebuild(); };
        rollLayerBtn.onClick = [this, safe = SafePointer<KickPage> (this)]
        {
            juce::PopupMenu m; for (int l = 0; l < NUM_LAYERS; ++l) m.addItem (l + 1, U (layerName (d.mode, l)), true, l == d.p.roll.layer.load());
            m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&rollLayerBtn), [sp = safe] (int r) { if (sp != nullptr && r > 0) { sp->d.p.roll.layer.store (r - 1); sp->d.e.requestRebuild(); } });
        };
        rollRateBtn.onClick = [this, safe = SafePointer<KickPage> (this)]
        {
            juce::PopupMenu m; const auto items = juce::StringArray::fromTokens (TK_DIVS, "|", "");
            for (int i = 0; i < items.size(); ++i) m.addItem (i + 1, items[i], true, i == d.p.roll.rate.load());
            m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&rollRateBtn), [sp = safe] (int r) { if (sp != nullptr && r > 0) { sp->d.p.roll.rate.store (r - 1); sp->d.e.requestRebuild(); } });
        };
        phaseBtn.onClick = [this]
        {
            const float c = d.p.phaseCheck (d.mode, 0, 1);
            d.e.phaseResult = c;
            d.e.requestRebuild();
        };
        flipBtn.onClick = [this]
        {
            PRef r { d.p.param (modeParam (d.mode, Y (1, LY_PHASE))) }; r.begin(); r.setReal (r.real() > 0.5f ? 0.0f : 1.0f); r.end();
            d.e.phaseResult = d.p.phaseCheck (d.mode, 0, 1); d.e.requestRebuild();
        };
        flipBtn.setVisible (d.e.phaseResult < -0.05f && d.e.phaseResult > -1.5f);

        for (auto* b : { &analyseBtn, &clickBtn, &keyBtn, &tuneBtn })
        { b->setColour (juce::TextButton::buttonColourId, theme::well); b->setColour (juce::TextButton::textColourOffId, theme::ink); b->setColour (juce::ComboBox::outlineColourId, theme::line); addAndMakeVisible (*b); }
        analyseBtn.setButtonText (U ("Kick-Sample analysieren ..."));
        analyseBtn.onClick = [this, safe = SafePointer<KickPage> (this)]
        {
            chooser = std::make_unique<juce::FileChooser> (U ("Kick-Sample wählen"), juce::File::getSpecialLocation (juce::File::userMusicDirectory), "*.wav;*.aif;*.aiff;*.flac;*.mp3");
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [sp = safe] (const juce::FileChooser& c)
            { if (sp != nullptr && c.getResult().existsAsFile()) sp->analyse (c.getResult()); });
        };
        clickBtn.setButtonText (U ("Klick erzeugen ▾"));
        clickBtn.onClick = [this, safe = SafePointer<KickPage> (this)]
        {
            juce::PopupMenu m;
            static const char* names[6] = { "Knack", "Tick", "Beater", "Snap", "Holz", "Knall" };
            for (int i = 0; i < 6; ++i) { m.addItem (1 + i, U (names[i]) + U (" (hell)")); m.addItem (11 + i, U (names[i]) + U (" (dunkel)")); }
            m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&clickBtn), [sp = safe] (int r)
            { if (sp != nullptr && r > 0) sp->makeClick ((r - 1) % 10, r > 10); });
        };
        static const char* keys[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "H" };
        keyBtn.setButtonText (d.e.songKey < 0 ? U ("Tonart wählen ▾") : U ("Tonart: ") + keys[d.e.songKey % 12] + (d.e.songKey >= 12 ? "-Moll" : "-Dur"));
        keyBtn.onClick = [this, safe = SafePointer<KickPage> (this)]
        {
            juce::PopupMenu m, dur, moll;
            for (int i = 0; i < 12; ++i) { dur.addItem (1 + i, String (keys[i]) + "-Dur", true, d.e.songKey == i); moll.addItem (13 + i, String (keys[i]) + "-Moll", true, d.e.songKey == 12 + i); }
            m.addSubMenu ("Moll", moll); m.addSubMenu ("Dur", dur);
            m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&keyBtn), [sp = safe] (int r) { if (sp != nullptr && r > 0) { sp->d.e.songKey = r - 1; sp->d.e.requestRebuild(); } });
        };
        tuneBtn.setButtonText (U ("Auf Tonart ziehen"));
        tuneBtn.onClick = [this] { pullToKey(); };
    }
    /** Naechster Ton der Tonart zu einer MIDI-Tonhoehe (mit Kommastellen) */
    float nearestInKey (float midi) const
    {
        static const int dur[7] = { 0, 2, 4, 5, 7, 9, 11 }, moll[7] = { 0, 2, 3, 5, 7, 8, 10 };
        const int root = d.e.songKey % 12; const int* sc = d.e.songKey >= 12 ? moll : dur;
        float best = midi, dist = 1e9f;
        for (int oct = -1; oct <= 1; ++oct)
            for (int k = 0; k < 7; ++k)
            {
                const float cand = (float) ((int) std::floor (midi / 12.0f) * 12 + oct * 12 + root + sc[k]);
                if (std::fabs (cand - midi) < dist) { dist = std::fabs (cand - midi); best = cand; }
            }
        return best;
    }
    void pullToKey()
    {
        const auto st = d.e.kickStats();
        if (d.e.songKey < 0 || st.tailHz < 20.0f) return;
        const float midi = 69.0f + 12.0f * std::log2 (st.tailHz / 440.0f), delta = nearestInKey (midi) - midi;
        // ganze Halbtoene auf Tune, der Rest in Cent auf Fein, fuer die gewaehlte Ebene
        PRef tu { d.p.param (modeParam (d.mode, Y (layer, LY_TUNE))) }, fi { d.p.param (modeParam (d.mode, Y (layer, LY_FINE))) };
        float semis = tu.real() + std::round (delta), cents = fi.real() + (delta - std::round (delta)) * 100.0f;
        if (cents > 50.0f) { cents -= 100.0f; semis += 1.0f; } else if (cents < -50.0f) { cents += 100.0f; semis -= 1.0f; }
        tu.begin(); tu.setReal (semis); tu.end(); fi.begin(); fi.setReal (cents); fi.end();
        d.p.auditionNow.store (true);
    }
    void analyse (const juce::File& f)
    {
        juce::AudioFormatManager fm; fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (f));
        if (rd == nullptr) { d.e.kickInfo = U ("Die Datei lässt sich nicht lesen."); repaint(); return; }
        const int n = (int) std::min<juce::int64> (rd->lengthInSamples, (juce::int64) (rd->sampleRate * 3.0));
        juce::AudioBuffer<float> buf ((int) rd->numChannels, n); rd->read (&buf, 0, n, 0, true, true);
        std::vector<float> mono ((size_t) n);
        for (int c = 0; c < buf.getNumChannels(); ++c) for (int i = 0; i < n; ++i) mono[(size_t) i] += buf.getSample (c, i) / (float) buf.getNumChannels();
        const auto r = analyzeKick (mono, (float) rd->sampleRate);
        if (! r.ok) { d.e.kickInfo = U ("Keine klare Kick erkannt (Tail sollte zwischen 20 und 400 Hz liegen)."); repaint(); return; }
        const auto set = [this] (int p, float real) { PRef x { d.p.param (modeParam (d.mode, Y (layer, p))) }; x.begin(); x.setReal (real); x.end(); };
        // Sinus als Quelle, dann Tonhoehe, Laenge und beide Kurven aus der Analyse
        set (LY_SRC, 0); set (LY_TABLE, 0); set (LY_WAVE, 0); set (LY_MUTE, 0); set (LY_HOLD, 0);
        set (LY_PAMT, r.pitchSemis); set (LY_PTIME, r.pitchMs); set (LY_ATT, juce::jmax (0.0f, r.attackMs)); set (LY_LEN, juce::jmax (5.0f, r.lengthMs - r.attackMs));
        auto& ps = d.p.envShapes[(size_t) envShapeIndex (d.mode, layer, 0)]; ps.set (r.pitchNodes); ps.on.store (1);
        auto& as = d.p.envShapes[(size_t) envShapeIndex (d.mode, layer, 1)]; as.set (r.ampNodes); as.on.store (1);
        ++d.p.kickVersion; d.p.markChanged(); d.p.auditionNow.store (true);
        static const char* names[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "H" };
        d.e.kickInfo = f.getFileNameWithoutExtension() + ": " + String (juce::roundToInt (r.startHz)) + U (" → ") + String (r.endHz, 1) + " Hz ("
                       + names[((r.endNote % 12) + 12) % 12] + String (r.endNote / 12 - 1) + "), " + String (r.pitchSemis, 1) + U (" Halbtöne in ") + String (juce::roundToInt (r.pitchMs)) + " ms, "
                       + String (juce::roundToInt (r.lengthMs)) + " ms lang.";
        d.e.requestRebuild();
        startTimbreMatch (std::move (mono), (float) rd->sampleRate, r, f.getFileNameWithoutExtension());
    }
    /** Teil 2 im Hintergrund: Welle, Position, Drive und Klick suchen. Laeuft rund eine Sekunde. */
    void startTimbreMatch (std::vector<float> mono, float sr, KickAnalysis a, String name)
    {
        static std::atomic<int> generation { 0 };
        const int gen = ++generation;
        // Kopien fuer den Hintergrund: Parameter und die eben gesetzten Kurven
        std::vector<float> base ((size_t) NUM_PARAMS);
        for (int i = 0; i < NUM_PARAMS; ++i) base[(size_t) i] = d.p.rawValue (i);
        auto shapes = std::make_shared<EnvShapes>();
        for (size_t i = 0; i < shapes->size(); ++i)
        {
            auto& dst = (*shapes)[i]; const auto& src = d.p.envShapes[i];
            dst.on.store (src.on.load()); dst.count.store (src.count.load());
            for (int k = 0; k < ENV_NODES; ++k) { dst.x[k].store (src.x[k].load()); dst.y[k].store (src.y[k].load()); dst.c[k].store (src.c[k].load()); }
        }
        const int mode = d.mode, lay = layer, note = juce::jlimit (24, 60, a.endNote);
        auto* proc = &d.p;
        juce::Component::SafePointer<TekkforgeEditor> ed (&d.e);
        const auto info = d.e.kickInfo;
        d.e.kickInfo = info + U (" Klangfarbe wird gesucht …");
        std::thread ([=, mono = std::move (mono)]
        {
            int lastPct = -1;
            auto res = matchKickTimbre (mono, sr, base, shapes.get(), mode, lay, note, [&] (float p)
            {
                const int pct = (int) (p * 10) * 10;
                if (pct == lastPct) return; lastPct = pct;
                juce::MessageManager::callAsync ([ed, info, pct, gen] { if (ed != nullptr && gen == generation.load()) { ed->kickInfo = info + U (" Klangfarbe wird gesucht … ") + String (pct) + " %"; ed->repaint(); } });
            });
            juce::MessageManager::callAsync ([ed, proc, res = std::move (res), info, name, mode, lay, gen] () mutable
            {
                if (ed == nullptr || gen != generation.load()) return;
                const auto set = [&] (int l, int prm, float real) { PRef x { proc->param (modeParam (mode, Y (l, prm))) }; x.begin(); x.setReal (real); x.end(); };
                set (lay, LY_TABLE, (float) res.table); set (lay, LY_WAVE, res.wave); set (lay, LY_DRV, res.drive); set (lay, LY_DRVTYPE, (float) res.driveType);
                set (lay, LY_DRV2, 0); set (lay, LY_H2, 0); set (lay, LY_H3, 0); set (lay, LY_H5, 0); set (lay, LY_FTYPE, 9); set (lay, LY_PREAMT, 0); set (lay, LY_UNI, 1);
                String clickText;
                const int clickLayer = lay == 2 ? 0 : 2;
                if (! res.click.empty())
                {
                    auto dir = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Tekkforge").getChildFile ("Klicks"); dir.createDirectory();
                    auto file = dir.getChildFile ("Klick aus " + juce::File::createLegalFileName (name) + ".wav"); file.deleteFile();
                    if (auto os = std::unique_ptr<juce::FileOutputStream> (file.createOutputStream()))
                    {
                        juce::WavAudioFormat wav;
                        if (auto w = std::unique_ptr<juce::AudioFormatWriter> (wav.createWriterFor (os.get(), 44100.0, 1, 24, {}, 0)))
                        {
                            os.release();
                            juce::AudioBuffer<float> b (1, (int) res.click.size()); b.copyFrom (0, 0, res.click.data(), (int) res.click.size());
                            w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples()); w.reset();
                            ed->loadSampleFile (file, clickLayer);
                            set (clickLayer, LY_MUTE, 0); set (clickLayer, LY_LVL, juce::jlimit (0.1f, 1.0f, res.clickLevel)); set (clickLayer, LY_PAMT, 0);
                            set (clickLayer, LY_LEN, 25); set (clickLayer, LY_PITCH, 0); set (clickLayer, LY_FREE, 1); set (clickLayer, LY_ATT, 0);
                            clickText = U (" Klick herausgelöst und auf Ebene ") + String (clickLayer + 1) + U (" gelegt.");
                        }
                    }
                }
                ed->kickInfo = info + U (" Klangfarbe: ") + U (waveInfos()[res.table].name) + U (", Übereinstimmung ") + String (juce::roundToInt (res.match))
                               + U (" % (reiner Sinus wäre ") + String (juce::roundToInt (res.sineMatch)) + " %)." + clickText;
                proc->auditionNow.store (true);
                ed->requestRebuild();
            });
        }).detach();
    }
    /** Klick als Sample erzeugen und auf die dritte Ebene legen */
    void makeClick (int type, bool dark)
    {
        const float sr = 44100.0f; const int n = (int) (sr * 0.045f);
        std::vector<float> x ((size_t) n); juce::Random rng (1234 + type);
        float bp1 = 0, bp2 = 0, hp = 0;
        const float bright = dark ? 0.55f : 1.0f;
        for (int i = 0; i < n; ++i)
        {
            const float t = (float) i / sr, nz = rng.nextFloat() * 2.0f - 1.0f;
            float v = 0;
            switch (type)
            {
                case 0: v = std::sin (6.2831853f * 2800.0f * bright * t) * std::exp (-t / 0.0015f) + 0.5f * nz * std::exp (-t / 0.0008f); break;          // Knack
                case 1: { const float h = nz - hp; hp = nz; v = h * std::exp (-t / (0.0004f / bright)); break; }                                              // Tick
                case 2: { const float f = 1600.0f * bright, w = 6.2831853f * f / sr, q = 0.15f;                                                               // Beater
                          bp1 += w * (nz - bp1 - q * bp2); bp2 += w * bp1; v = bp2 * 6.0f * std::exp (-t / 0.004f); break; }
                case 3: { const float h = nz - hp; hp = nz; v = 0.7f * h * std::exp (-t / 0.002f) + 0.5f * std::sin (6.2831853f * 4500.0f * bright * t) * std::exp (-t / 0.001f); break; }   // Snap
                case 4: v = (std::sin (6.2831853f * 900.0f * bright * t) + 0.6f * std::sin (6.2831853f * 2300.0f * bright * t)) * std::exp (-t / 0.006f); break;   // Holz
                default: { const float f = 800.0f + 2200.0f * bright * std::exp (-t / 0.004f); v = 0.6f * nz * std::exp (-t / 0.008f) + std::sin (6.2831853f * f * t) * std::exp (-t / 0.006f); break; } // Knall
            }
            x[(size_t) i] = v;
        }
        float pk = 0; for (float v : x) pk = juce::jmax (pk, std::fabs (v));
        for (auto& v : x) v *= 0.9f / juce::jmax (pk, 1e-6f);
        static const char* names[6] = { "Knack", "Tick", "Beater", "Snap", "Holz", "Knall" };
        auto dir = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Tekkforge").getChildFile ("Klicks"); dir.createDirectory();
        auto file = dir.getChildFile (String ("Klick ") + names[type] + (dark ? " dunkel" : " hell") + ".wav"); file.deleteFile();
        if (auto os = std::unique_ptr<juce::FileOutputStream> (file.createOutputStream()))
        {
            juce::WavAudioFormat wav;
            if (auto w = std::unique_ptr<juce::AudioFormatWriter> (wav.createWriterFor (os.get(), sr, 1, 24, {}, 0)))
            {
                os.release();
                juce::AudioBuffer<float> b (1, n); b.copyFrom (0, 0, x.data(), n);
                w->writeFromAudioSampleBuffer (b, 0, n); w.reset();
                d.e.loadSampleFile (file, 2);
                const auto set = [this] (int p, float real) { PRef q { d.p.param (modeParam (d.mode, Y (2, p))) }; q.begin(); q.setReal (real); q.end(); };
                set (LY_LVL, 0.6f); set (LY_PAMT, 0); set (LY_LEN, 45);
                d.e.kickInfo = U ("Klick „") + names[type] + U ("“ liegt jetzt auf der dritten Ebene. Pegel dort einstellen.");
                d.e.requestRebuild();
            }
        }
    }
    void resized() override
    {
        auto b = getLocalBounds();
        auto right = b.removeFromRight (380); b.removeFromRight (12);
        auto tabs = b.removeFromTop (34);
        for (auto& t : layerTabs) t->setBounds (tabs.removeFromLeft (150).withTrimmedRight (4));
        b.removeFromTop (8);
        const int h = (b.getHeight() - 16) / 3;
        auto top = b.removeFromTop (h); b.removeFromTop (8);
        auto mid = b.removeFromTop (h); b.removeFromTop (8);
        layoutEnv (top, 0); layoutEnv (mid, 1); layoutEnv (b, 2);

        right.removeFromTop (2);
        rightTitles[0] = right.removeFromTop (20);
        auto r1 = right.removeFromTop (30); rollBtn.setBounds (r1.removeFromLeft (110)); r1.removeFromLeft (4); rollLayerBtn.setBounds (r1.removeFromLeft (140)); r1.removeFromLeft (4); rollRateBtn.setBounds (r1);
        rightTexts[0] = right.removeFromTop (30);
        rightTitles[1] = right.removeFromTop (20);
        auto r2 = right.removeFromTop (30); phaseBtn.setBounds (r2.removeFromLeft (220)); r2.removeFromLeft (4); flipBtn.setBounds (r2);
        rightTexts[1] = right.removeFromTop (30);
        rightTitles[3] = right.removeFromTop (20);
        auto r3 = right.removeFromTop (30); analyseBtn.setBounds (r3.removeFromLeft (220)); r3.removeFromLeft (4); clickBtn.setBounds (r3);
        rightTexts[2] = right.removeFromTop (78);
        rightTitles[4] = right.removeFromTop (20);
        auto r4 = right.removeFromTop (30); keyBtn.setBounds (r4.removeFromLeft (180)); r4.removeFromLeft (4); tuneBtn.setBounds (r4);
        rightTexts[3] = right.removeFromTop (30);
        rightTitles[2] = right.removeFromTop (20);
        meter.setBounds (right.removeFromTop (136)); right.removeFromTop (4);
        wave.setBounds (right);
    }
    void layoutEnv (Rectangle<int> area, int w)
    {
        // Kurve links, rechts daneben Knoepfe und Regler, so bleibt fuer drei Kurven genug Hoehe
        auto side = area.removeFromRight (250); area.removeFromRight (8);
        auto btns = side.removeFromTop (34);
        toggles[w].setBounds (btns.removeFromLeft (btns.getWidth() / 2).withTrimmedRight (3)); copyBtn[w].setBounds (btns.withTrimmedLeft (3));
        side.removeFromTop (4);
        auto k1 = side.removeFromTop (side.getHeight() / 2), k2 = side;
        for (int k = 0; k < 4; ++k) knobs[(size_t) (w * 4 + k)]->setBounds ((k < 2 ? k1 : k2).removeFromLeft (125).withSizeKeepingCentre (90, juce::jmin (86, (k < 2 ? k1 : k2).getHeight())));
        (w == 0 ? pitch : w == 1 ? amp : drive).setBounds (area);
    }
    void paint (Graphics& g) override
    {
        static const char* titles[5] = { "KICKBASS-ROLLE", "PHASE", "PUNCH-MESSUNG", "KICK-ANALYSE UND KLICK", "STIMMUNG" };
        for (int i = 0; i < 5; ++i) { g.setColour (d.acc); g.setFont (theme::font (12.5f, true)); g.drawText (titles[i], rightTitles[i], juce::Justification::centredLeft, false); }
        g.setColour (theme::dim); g.setFont (theme::font (12.0f));
        g.drawFittedText (U ("Hältst du die Note, schlägt die gewählte Ebene im Takt neu an. Für rollende Kick-Bässe."), rightTexts[0], juce::Justification::centredLeft, 2);
        String ph = U ("Prüft, ob sich Topkick und Bass im Tiefen verstärken oder auslöschen.");
        const float c = d.e.phaseResult;
        if (c > -1.5f) ph = c >= 0.05f ? U ("Gleichphasig (") + String (c, 2) + U ("): die Ebenen verstärken sich.")
                          : c <= -0.05f ? U ("Auslöschung (") + String (c, 2) + U ("): Bass-Phase drehen bringt Druck.")
                                        : U ("Neutral (") + String (c, 2) + U ("): kaum Überlappung im Tiefen.");
        g.setColour (c <= -0.05f && c > -1.5f ? theme::hot : theme::dim);
        g.drawFittedText (ph, rightTexts[1], juce::Justification::centredLeft, 2);
        g.setColour (theme::dim);
        g.drawFittedText (d.e.kickInfo.isNotEmpty() ? d.e.kickInfo : U ("Zieh eine Kick hier rein oder wähle sie: Tonhöhe, Länge, Kurven, Klangfarbe und Klick werden nachgebaut."), rightTexts[2], juce::Justification::topLeft, 5);
        const auto st = d.e.kickStats();
        String tune = U ("Misst den Ton des Tails in der Vorschau.");
        if (st.tailHz > 20.0f)
        {
            static const char* names[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "H" };
            const float midi = 69.0f + 12.0f * std::log2 (st.tailHz / 440.0f); const int note = (int) std::lround (midi); const int cents = juce::roundToInt ((midi - (float) note) * 100.0f);
            tune = "Tail " + String (st.tailHz, 1) + " Hz = " + names[((note % 12) + 12) % 12] + String (note / 12 - 1) + " " + (cents >= 0 ? "+" : "") + String (cents) + " ct";
            if (d.e.songKey >= 0) { const float dlt = nearestInKey (midi) - midi; tune += std::fabs (dlt) < 0.15f ? U (". Passt zur Tonart.") : U (". Daneben um ") + String (dlt, 2) + U (" Halbtöne."); }
        }
        g.drawFittedText (tune, rightTexts[3], juce::Justification::centredLeft, 2);
    }
    bool isInterestedInFileDrag (const juce::StringArray& f) override { return f.size() == 1 && juce::File (f[0]).hasFileExtension ("wav;aif;aiff;flac;mp3"); }
    void filesDropped (const juce::StringArray& f, int, int) override { analyse (juce::File (f[0])); }
    void tick() override
    {
        Ticking::tick();
        if (d.p.kickVersion.load() != seenVersion) { seenVersion = d.p.kickVersion.load(); pitch.repaint(); amp.repaint(); drive.repaint(); }
    }
private:
    Ed& d; int layer, seenVersion = -1;
    EnvNodeEdit pitch, amp, drive; WaveShapeView wave; KickMeter meter;
    std::vector<std::unique_ptr<juce::TextButton>> layerTabs;
    juce::TextButton toggles[3], copyBtn[3], rollBtn, rollLayerBtn, rollRateBtn, phaseBtn, flipBtn;
    std::vector<std::unique_ptr<Knob>> knobs;
    Rectangle<int> rightTitles[5], rightTexts[4];
    juce::TextButton analyseBtn, clickBtn, keyBtn, tuneBtn;
    std::unique_ptr<juce::FileChooser> chooser;
};

// ---------------- Seite: Sample --------------------------------------------
class SampleWave : public Ticking
{
public:
    explicit SampleWave (Ed& ed) : d (ed), osc (ed.e.sampleOsc), start { ed.p.param (modeParam (ed.mode, Y (ed.e.sampleOsc, LY_START))) }
    {
        if (const auto* s = current()) report = analyzeSample (*s);
    }
    const SampleData* current() const { return d.p.samples[sampleSlot (d.mode, osc)].load(); }
    Rectangle<int> tabs() const { return { 16, 14, 230, 22 }; }
    void buildSonogram (const SampleData& s, int w, int h)
    {
        sono = juce::Image (juce::Image::RGB, w, h, true);
        constexpr int order = 12, N = 1 << order;
        juce::dsp::FFT fft (order);
        std::vector<float> buf ((size_t) N * 2);
        const int n = s.length();
        float top = 1.0e-6f;
        std::vector<std::vector<float>> cols ((size_t) w);
        for (int x = 0; x < w; ++x)
        {
            const int at = (int) ((juce::int64) x * n / w) - N / 2;
            for (int i = 0; i < N; ++i)
            {
                const int k = at + i;
                const float v = k >= 0 && k < n ? s.l[(size_t) k] : 0.0f;
                buf[(size_t) i] = v * (0.5f - 0.5f * std::cos (6.2831853f * (float) i / (float) N));
            }
            std::fill (buf.begin() + N, buf.end(), 0.0f);
            fft.performFrequencyOnlyForwardTransform (buf.data());
            cols[(size_t) x].assign (buf.begin(), buf.begin() + N / 2);
            for (auto v : cols[(size_t) x]) top = juce::jmax (top, v);
        }
        for (int x = 0; x < w; ++x)
            for (int y = 0; y < h; ++y)
            {
                const float hz = xHz (1.0f - (float) y / (float) (h - 1));
                const int bin = juce::jlimit (1, N / 2 - 1, (int) (hz / s.rate * (float) N));
                sono.setPixelAt (x, y, heat (std::pow (juce::jlimit (0.0f, 1.0f, (20.0f * std::log10 (cols[(size_t) x][(size_t) bin] / top + 1.0e-5f) + 60.0f) / 60.0f), 1.6f), d.acc));
            }
    }
    void paint (Graphics& g) override
    {
        auto o = getLocalBounds().toFloat();
        g.setColour (theme::well); g.fillRoundedRectangle (o, 6.0f);
        auto b = o.reduced (10.0f);
        const auto* s = current();
        if (s == nullptr || s->length() < 2)
        {
            g.setColour (theme::ink); g.setFont (theme::font (19.0f, true));
            g.drawText (U ("Audiodatei hierher ziehen oder klicken"), b.withTrimmedBottom (26), juce::Justification::centred, false);
            g.setColour (theme::dim); g.setFont (theme::font (14.0f));
            g.drawText (U ("WAV, AIFF, FLAC oder OGG, das Sample gilt für den aktuellen Modus"), b.withTrimmedTop (34), juce::Justification::centred, false);
            return;
        }
        const int cols = (int) b.getWidth(), n = s->length();
        if (d.e.sampleView == 1)
        {
            if (sono.isNull() || sono.getWidth() != cols) buildSonogram (*s, cols, (int) b.getHeight());
            g.drawImage (sono, b);
            g.setColour (theme::ink.withAlpha (0.85f)); g.setFont (theme::font (12.0f));
            for (float hz : { 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f })
            {
                const float y = b.getBottom() - logX (hz) * b.getHeight();
                g.setColour (theme::well.withAlpha (0.75f)); g.fillRoundedRectangle (b.getX() + 2, y - 8, 56, 16, 3.0f);
                g.setColour (theme::ink);
                g.drawText (hz >= 1000 ? String ((int) (hz / 1000)) + " kHz" : String ((int) hz) + " Hz", Rectangle<float> (b.getX() + 6, y - 8, 52, 16), juce::Justification::centredLeft, false);
            }
            if (report.tonal)
            {
                const float y = b.getBottom() - logX (report.hz) * b.getHeight();
                g.setColour (theme::ink); g.fillRect (b.getX(), y, b.getWidth(), 1.0f);
            }
        }
        g.setColour (theme::line);
        if (d.e.sampleView == 0) g.drawHorizontalLine ((int) b.getCentreY(), b.getX(), b.getRight());
        g.setColour (d.acc);
        for (int x = 0; x < cols && d.e.sampleView == 0; ++x)
        {
            float lo = 0, hi = 0;
            const int a = (int) ((juce::int64) x * n / cols), e = juce::jmax (a + 1, (int) ((juce::int64) (x + 1) * n / cols));
            const int step = juce::jmax (1, (e - a) / 40);
            for (int i = a; i < e; i += step) { lo = juce::jmin (lo, s->l[(size_t) i]); hi = juce::jmax (hi, s->l[(size_t) i]); }
            g.drawVerticalLine ((int) b.getX() + x, b.getCentreY() - hi * b.getHeight() * 0.48f, b.getCentreY() - lo * b.getHeight() * 0.48f + 1.0f);
        }
        const float sx = b.getX() + start.norm() * b.getWidth();
        g.setColour (theme::well.withAlpha (0.65f)); g.fillRect (b.withRight (sx));
        g.setColour (theme::ink); g.fillRect (sx - 1.0f, b.getY(), 2.0f, b.getHeight());
        g.setFont (theme::font (13.0f));
        const String tone = report.tonal ? U ("   Grundton ") + hzText (report.hz) : String();
        g.drawText (U (s->name) + "   " + String ((float) n / s->rate, 2) + " s" + tone, b.removeFromTop (16.0f), juce::Justification::topRight, true);

        static const char* names[] = { "Wellenform", "Spektrogramm" };
        auto t = tabs();
        for (int i = 0; i < 2; ++i)
        {
            auto r = t.removeFromLeft (t.getWidth() / (2 - i)).reduced (1, 0).toFloat();
            g.setColour (i == d.e.sampleView ? d.acc : theme::plateHi); g.fillRoundedRectangle (r, 4.0f);
            g.setColour (i == d.e.sampleView ? theme::well : theme::ink); g.setFont (theme::font (12.5f, i == d.e.sampleView));
            g.drawText (names[i], r, juce::Justification::centred, false);
        }
        if (hover.x >= 0 && d.e.sampleView == 1)
        {
            auto pl = getLocalBounds().toFloat().reduced (10.0f);
            const float hz = xHz (juce::jlimit (0.0f, 1.0f, (pl.getBottom() - (float) hover.y) / pl.getHeight()));
            g.setColour (theme::ink.withAlpha (0.5f)); g.fillRect (pl.getX(), (float) hover.y, pl.getWidth(), 1.0f);
            Rectangle<float> tag (juce::jmin ((float) hover.x + 10.0f, pl.getRight() - 128.0f), juce::jmax (pl.getY() + 28.0f, (float) hover.y - 26.0f), 124.0f, 22.0f);
            g.setColour (theme::well); g.fillRoundedRectangle (tag, 4.0f);
            g.setColour (theme::ink); g.setFont (theme::font (13.0f, true));
            g.drawText (hzText (hz), tag, juce::Justification::centred, false);
        }
    }
    void mouseMove (const juce::MouseEvent& e) override { hover = e.getPosition(); if (d.e.sampleView == 1) repaint(); }
    void mouseExit (const juce::MouseEvent&) override { hover = { -1, -1 }; repaint(); }
    void mouseDown (const juce::MouseEvent& e) override
    {
        const auto* s = current();
        if (s == nullptr) { d.e.chooseSample (osc); return; }
        if (tabs().contains (e.getPosition()))
        {
            d.e.sampleView = e.x < tabs().getCentreX() ? 0 : 1;
            repaint(); return;
        }
        dragging = d.e.sampleView == 0;
        if (dragging) { start.begin(); mouseDrag (e); }
    }
    void mouseDrag (const juce::MouseEvent& e) override { if (dragging) start.setNorm ((float) (e.x - 10) / (float) (getWidth() - 20)); }
    void mouseUp (const juce::MouseEvent&) override { if (dragging) { start.end(); dragging = false; } }
    void tick() override { const float v = start.norm(); if (v != last) { last = v; repaint(); } }
private:
    Ed& d; int osc; PRef start; float last = -1; SampleReport report; juce::Image sono;
    juce::Point<int> hover { -1, -1 }; bool dragging = false;
};

static void styleButton (juce::TextButton& b)
{
    b.setColour (juce::TextButton::buttonColourId, theme::well); b.setColour (juce::TextButton::textColourOffId, theme::ink);
    b.setColour (juce::ComboBox::outlineColourId, theme::line);
}

class SamplePage : public Ticking
{
public:
    explicit SamplePage (Ed& ed) : d (ed), wave (ed), osc (ed.e.sampleOsc), pitch (ed, modeParam (ed.mode, Y (ed.e.sampleOsc, LY_PITCH))), loop (ed, modeParam (ed.mode, Y (ed.e.sampleOsc, LY_LOOP))), len (ed, modeParam (ed.mode, Y (ed.e.sampleOsc, LY_FREE)))
    {
        addAndMakeVisible (wave); addAndMakeVisible (pitch); addAndMakeVisible (loop); addAndMakeVisible (len);
        for (auto [p, n] : std::initializer_list<std::pair<int, const char*>> { { Y (osc, LY_LVL), "Pegel" }, { Y (osc, LY_TUNE), "Tune" }, { Y (osc, LY_FINE), "Fein" }, { Y (osc, LY_ROOT), "Grundton" }, { Y (osc, LY_START), "Start" } })
        {
            knobs.push_back (std::make_unique<Knob> (d, modeParam (d.mode, p), U (n)));
            addAndMakeVisible (*knobs.back());
        }
        styleButton (load); styleButton (clear);
        load.setButtonText (U ("Sample laden")); clear.setButtonText (U ("Sample entfernen"));
        load.onClick = [this] { d.e.chooseSample (osc); };
        clear.onClick = [this] { d.p.clearSample (d.mode, osc); d.e.status = {}; };
        for (int o = 0; o < NUM_LAYERS; ++o)
        {
            auto b = std::make_unique<juce::TextButton> (U (layerName (d.mode, o)));
            styleButton (*b);
            if (o == osc) { b->setColour (juce::TextButton::buttonColourId, d.acc); b->setColour (juce::TextButton::textColourOffId, theme::well); }
            b->onClick = [this, o] { d.e.sampleOsc = o; d.e.status = {}; d.e.requestRebuild(); };
            addAndMakeVisible (*b); oscTabs.push_back (std::move (b));
        }
        addAndMakeVisible (load); addAndMakeVisible (clear);
    }
    void resized() override
    {
        auto b = getLocalBounds();
        auto tabs = b.removeFromTop (32); b.removeFromTop (6);
        for (auto& t : oscTabs) t->setBounds (tabs.removeFromLeft (150).withTrimmedRight (4));
        auto bottom = b.removeFromBottom (196); b.removeFromBottom (8);
        wave.setBounds (b);
        auto buttons = bottom.removeFromRight (190); buttons.removeFromTop (28);
        load.setBounds (buttons.removeFromTop (34)); buttons.removeFromTop (6); clear.setBounds (buttons.removeFromTop (34));
        bottom.removeFromRight (10);
        auto left = bottom.removeFromLeft (400);
        for (auto* row : { &pitch, &loop, &len })
            row->setBounds (left.removeFromTop (60).withTrimmedTop (26).withWidth (360));
        bottom.removeFromTop (28);
        const int w = bottom.getWidth() / (int) knobs.size();
        for (auto& k : knobs) k->setBounds (bottom.removeFromLeft (w).withHeight (90));
    }
    void paint (Graphics& g) override
    {
        const int y0 = getHeight() - 196;
        g.setColour (theme::ink); g.setFont (theme::font (14.0f, true));
        g.drawText (U ("Tonhöhe folgt"), 0, y0 + 4, 300, 20, juce::Justification::centredLeft, false);
        g.drawText (U ("Loop"), 0, y0 + 64, 300, 20, juce::Justification::centredLeft, false);
        g.drawText (U ("Länge bestimmt"), 0, y0 + 124, 300, 20, juce::Justification::centredLeft, false);
        g.setColour (theme::dim); g.setFont (theme::font (13.0f));
        const String hint = d.e.status.isNotEmpty() ? d.e.status : U ("Jede Ebene hat ihr eigenes Sample. Es läuft durch Filter, Drive und FX und wird im Projekt und im Preset mitgespeichert.");
        g.drawText (hint, 410, y0 + 150, getWidth() - 620, 40, juce::Justification::centredLeft, true);
    }
private:
    Ed& d; SampleWave wave; int osc; Strip pitch, loop, len;
    std::vector<std::unique_ptr<Knob>> knobs; juce::TextButton load, clear;
    std::vector<std::unique_ptr<juce::TextButton>> oscTabs;
};

// ---------------- Seite: Mod -----------------------------------------------
class ModRow : public Ticking
{
public:
    ModRow (Ed& ed, int slotIndex) : d (ed), slot (slotIndex)
    {
        amount.setSliderStyle (juce::Slider::LinearHorizontal);
        amount.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
        amount.setColour (juce::Slider::trackColourId, d.acc); amount.setColour (juce::Slider::thumbColourId, theme::ink);
        amount.setColour (juce::Slider::backgroundColourId, theme::well);
        addAndMakeVisible (amount);
        att = std::make_unique<juce::SliderParameterAttachment> (*d.p.param (modSlot (slot, MD_AMOUNT)), amount, nullptr);
        amount.setDoubleClickReturnValue (true, 0.0);
        styleButton (remove); remove.setButtonText ("x");
        remove.onClick = [this] { d.p.disconnect (slot); };
        addAndMakeVisible (remove);
    }
    void resized() override
    {
        auto b = getLocalBounds().reduced (6, 2);
        remove.setBounds (b.removeFromRight (26)); b.removeFromRight (6);
        amount.setBounds (b.removeFromRight (150));
    }
    void paint (Graphics& g) override
    {
        g.setColour (theme::plateHi.withAlpha (0.5f)); g.fillRoundedRectangle (getLocalBounds().toFloat(), 4.0f);
        g.setColour (d.acc); g.setFont (theme::font (13.0f, true));
        g.drawText (U (sourceName ((int) d.p.rawValue (modSlot (slot, MD_SOURCE)))), 8, 0, 56, getHeight(), juce::Justification::centredLeft, false);
        g.setColour (theme::ink); g.setFont (theme::font (13.0f));
        g.drawText (d.p.targetName ((int) d.p.rawValue (modSlot (slot, MD_TARGET))), 66, 0, getWidth() - 256, getHeight(), juce::Justification::centredLeft, true);
    }
private:
    Ed& d; int slot; juce::Slider amount; juce::TextButton remove;
    std::unique_ptr<juce::SliderParameterAttachment> att;
};

class ModPage : public Ticking
{
public:
    explicit ModPage (Ed& ed) : d (ed)
    {
        for (int m = 0; m < NUM_MODS; ++m)
            if ((int) d.p.rawValue (modSlot (m, MD_TARGET)) >= 0)
            {
                rows.push_back (std::make_unique<ModRow> (d, m));
                addAndMakeVisible (*rows.back());
            }
        hash = signature();
    }
    int signature() const { int h = 0; for (int m = 0; m < NUM_MODS; ++m) h = h * 31 + (int) d.p.rawValue (modSlot (m, MD_TARGET)) + 2; return h; }
    void tick() override { const int h = signature(); if (h != hash) { hash = h; d.e.requestRebuild(); } }
    void resized() override
    {
        auto list = getLocalBounds().withTrimmedTop (32);
        const int rowW = (list.getWidth() - 8) / 2;
        for (int i = 0; i < (int) rows.size(); ++i)
            rows[(size_t) i]->setBounds (list.getX() + (i / 16) * (rowW + 8), list.getY() + (i % 16) * 40, rowW, 34);
    }
    void paint (Graphics& g) override
    {
        g.setColour (theme::ink); g.setFont (theme::font (16.0f, true));
        g.drawText (U ("Matrix"), 0, 2, 300, 22, juce::Justification::centredLeft, false);
        if (! rows.empty()) return;
        g.setColour (theme::dim); g.setFont (theme::font (16.0f));
        g.drawText (U ("Noch keine Verbindung. Zieh auf der Seite Synth den Reiter eines LFOs oder einer Env auf einen Regler."), getLocalBounds(), juce::Justification::centred, false);
    }
private:
    Ed& d; std::vector<std::unique_ptr<ModRow>> rows; int hash = 0;
};

// ---------------- Seite: Presets und Designs ---------------------------------
class PresetsPage : public Ticking, private juce::ListBoxModel
{
public:
    // Bibliothek: Favoriten, Tags und Modus je Preset, in einer kleinen Datei neben den Presets
    struct Entry { bool fav = false; juce::StringArray tags; int mode = -1; };
    std::map<String, Entry> lib;
    static const juce::StringArray& allTags() { static juce::StringArray t { "Hart", "Rollend", "Weich", "Dreckig", "Clean", "Kurz", "Lang", "Melodisch" }; return t; }
    juce::File libFile() const { return d.p.presetFolder().getChildFile ("bibliothek.xml"); }
    void loadLib()
    {
        lib.clear();
        if (auto x = juce::XmlDocument::parse (libFile()))
            for (auto* e : x->getChildIterator())
            { Entry en; en.fav = e->getBoolAttribute ("fav"); en.tags = juce::StringArray::fromTokens (e->getStringAttribute ("tags"), ",", ""); en.mode = e->getIntAttribute ("mode", -1); lib[e->getStringAttribute ("name")] = en; }
        bool changed = false;
        for (auto& f : files)
        {
            auto& en = lib[f.getFileNameWithoutExtension()];
            if (en.mode < 0) { en.mode = readMode (f); changed = true; }      // einmal lesen, dann gemerkt
        }
        if (changed) saveLib();
    }
    void saveLib()
    {
        juce::XmlElement x ("TKLIB");
        for (auto& [n, en] : lib)
        { auto* e = x.createNewChildElement ("P"); e->setAttribute ("name", n); e->setAttribute ("fav", en.fav); e->setAttribute ("tags", en.tags.joinIntoString (",")); e->setAttribute ("mode", en.mode); }
        x.writeTo (libFile());
    }
    static int readMode (const juce::File& f)
    {
        juce::FileInputStream raw (f); if (raw.failedToOpen()) return 0;
        juce::GZIPDecompressorInputStream gz (raw);
        auto xml = juce::parseXML (gz.readEntireStreamAsString()); if (xml == nullptr) return 0;
        const String id (params()[(size_t) G_MODE].id);
        for (auto* e : xml->getChildIterator()) if (e->getStringAttribute ("id") == id) return juce::jlimit (0, NUM_MODES - 1, e->getIntAttribute ("value"));
        return 0;
    }
    void filter()
    {
        shown.clear();
        const auto q = search.getText().trim().toLowerCase();
        for (int i = 0; i < files.size(); ++i)
        {
            const auto n = files[i].getFileNameWithoutExtension(); const auto& en = lib[n];
            if (q.isNotEmpty() && ! n.toLowerCase().contains (q) && ! en.tags.joinIntoString (" ").toLowerCase().contains (q)) continue;
            if (d.e.presetFilter == 1 && ! en.fav) continue;
            if (d.e.presetFilter >= 2 && en.mode != d.e.presetFilter - 2) continue;
            bool tagsOk = true;
            for (auto& t : d.e.presetTags) if (! en.tags.contains (t)) tagsOk = false;
            if (tagsOk) shown.push_back (i);
        }
        list.updateContent(); list.repaint();
    }
    /** Preset vorhoeren, ohne es zu laden: ein zweiter, unsichtbarer Tekkforge rendert es */
    void preview (const juce::File& f)
    {
        if (pv == nullptr) { pv = std::make_unique<TekkforgeProcessor>(); pv->prepareToPlay (juce::jmax (22050.0, d.p.getSampleRate()), 512); }
        if (! pv->loadPresetFile (f)) return;
        juce::String msg;
        const int mode = (int) pv->rawValue (G_MODE);
        auto snd = pv->renderSound (modeIsMono (mode) ? 29 : 60, msg);
        if (snd != nullptr) d.p.playPreview (std::shared_ptr<const SampleData> (std::move (snd)));
        playing = f.getFileNameWithoutExtension(); list.repaint();
    }
    void tagMenu (int fileIndex)
    {
        const auto n = files[fileIndex].getFileNameWithoutExtension();
        juce::PopupMenu m;
        for (int i = 0; i < allTags().size(); ++i) m.addItem (i + 1, allTags()[i], true, lib[n].tags.contains (allTags()[i]));
        m.addSeparator(); m.addItem (100, lib[n].fav ? U ("Favorit entfernen") : U ("Als Favorit markieren"));
        m.showMenuAsync (juce::PopupMenu::Options(), [sp = SafePointer<PresetsPage> (this), n] (int r)
        {
            if (sp == nullptr || r == 0) return;
            auto& en = sp->lib[n];
            if (r == 100) en.fav = ! en.fav;
            else { const auto t = allTags()[r - 1]; if (en.tags.contains (t)) en.tags.removeString (t); else en.tags.add (t); }
            sp->saveLib(); sp->filter();
        });
    }
    explicit PresetsPage (Ed& ed) : d (ed)
    {
        files = d.p.listPresets();
        loadLib();
        search.setTextToShowWhenEmpty (U ("Suchen (Name oder Tag)"), theme::dim);
        search.setColour (juce::TextEditor::backgroundColourId, theme::well); search.setColour (juce::TextEditor::textColourId, theme::ink);
        search.setColour (juce::TextEditor::outlineColourId, theme::line); search.setFont (theme::font (14.0f));
        search.setText (d.e.presetSearch, false);
        search.onTextChange = [this] { d.e.presetSearch = search.getText(); filter(); };
        addAndMakeVisible (search);
        static const char* fl[5] = { "Alle", "Favoriten", "Melo", "Stab", "Kick" };
        for (int i = 0; i < 5; ++i)
        {
            auto b = std::make_unique<juce::TextButton> (U (fl[i]));
            const bool on = d.e.presetFilter == i;
            b->setColour (juce::TextButton::buttonColourId, on ? d.acc : theme::well); b->setColour (juce::TextButton::textColourOffId, on ? theme::well : theme::ink);
            b->setColour (juce::ComboBox::outlineColourId, theme::line);
            b->onClick = [this, i] { d.e.presetFilter = i; d.e.requestRebuild(); };
            addAndMakeVisible (*b); filterBtns.push_back (std::move (b));
        }
        for (auto& t : allTags())
        {
            auto b = std::make_unique<juce::TextButton> (t);
            const bool on = d.e.presetTags.contains (t);
            b->setColour (juce::TextButton::buttonColourId, on ? d.acc.withAlpha (0.7f) : theme::well); b->setColour (juce::TextButton::textColourOffId, on ? theme::well : theme::dim);
            b->setColour (juce::ComboBox::outlineColourId, theme::line);
            b->onClick = [this, t] { if (d.e.presetTags.contains (t)) d.e.presetTags.removeString (t); else d.e.presetTags.add (t); d.e.requestRebuild(); };
            addAndMakeVisible (*b); tagBtns.push_back (std::move (b));
        }
        // Zufall mit Sperren
        static const char* gn[TekkforgeProcessor::RG_COUNT] = { "Quelle", "Hüllkurve", "Pitch", "Filter", "Drive", "FX", "", "", "" };
        for (int g = 0; g < TekkforgeProcessor::RG_COUNT; ++g)
        {
            auto b = std::make_unique<juce::TextButton> (g >= TekkforgeProcessor::RG_LAYER0 ? U (layerName (d.mode, g - TekkforgeProcessor::RG_LAYER0)) : U (gn[g]));
            const bool locked = (d.e.randLock >> g) & 1;
            b->setButtonText ((locked ? U ("🔒 ") : String()) + b->getButtonText());
            b->setColour (juce::TextButton::buttonColourId, locked ? theme::plateHi : theme::well); b->setColour (juce::TextButton::textColourOffId, locked ? theme::dim : theme::ink);
            b->setColour (juce::ComboBox::outlineColourId, theme::line);
            b->onClick = [this, g] { d.e.randLock ^= (1 << g); d.e.requestRebuild(); };
            addAndMakeVisible (*b); lockBtns.push_back (std::move (b));
        }
        dice.setButtonText (U ("Würfeln")); dice.setColour (juce::TextButton::buttonColourId, d.acc); dice.setColour (juce::TextButton::textColourOffId, theme::well);
        dice.onClick = [this] { d.p.randomize (d.e.randLock); d.e.status = U ("Neu gewürfelt. Strg+Z holt den alten Sound zurück."); d.e.requestRebuild(); };
        addAndMakeVisible (dice);
        list.setModel (this); list.setRowHeight (34);
        list.setColour (juce::ListBox::backgroundColourId, theme::well);
        list.setOutlineThickness (0);
        addAndMakeVisible (list);
        name.setText (d.p.currentPreset, false);
        name.setTextToShowWhenEmpty (U ("Name des Presets"), theme::dim);
        name.setColour (juce::TextEditor::backgroundColourId, theme::well); name.setColour (juce::TextEditor::textColourId, theme::ink);
        name.setColour (juce::TextEditor::outlineColourId, theme::line); name.setColour (juce::TextEditor::focusedOutlineColourId, d.acc);
        name.setFont (theme::font (15.0f));
        addAndMakeVisible (name);
        const auto add = [this] (juce::TextButton& b, const char* t, std::function<void()> fn)
        { styleButton (b); b.setButtonText (U (t)); b.onClick = std::move (fn); addAndMakeVisible (b); };
        add (save, "In Tekkforge speichern", [this]
        {
            const auto n = juce::File::createLegalFileName (name.getText().trim());
            if (n.isEmpty()) { d.e.status = U ("Gib dem Preset zuerst einen Namen."); repaint(); return; }
            d.e.status = d.p.savePresetFile (d.p.presetFolder().getChildFile (n + ".tkf")) ? U ("Gespeichert: ") + n : U ("Speichern ist fehlgeschlagen.");
            d.e.requestRebuild();
        });
        add (exportB, "Als Datei exportieren", [this] { d.e.chooseExport(); });
        add (importB, "Datei importieren", [this] { d.e.chooseImport(); });
        add (reset, "Alles zurücksetzen", [this] { d.p.resetToDefaults(); d.e.status = U ("Alle Modi sind zurückgesetzt."); d.e.requestRebuild(); });
        add (render, "Sound fertig rendern", [this] { d.e.askRenderSound(); });
        add (remove, "Preset löschen", [this]
        {
            const int sel = list.getSelectedRow();
            if (sel < 0 || sel >= (int) shown.size()) return;
            const int r = shown[(size_t) sel];
            d.e.status = files[r].moveToTrash() ? U ("In den Papierkorb gelegt: ") + files[r].getFileNameWithoutExtension() : U ("Löschen ist fehlgeschlagen.");
            d.e.requestRebuild();
        });
    }
    ~PresetsPage() override { list.setModel (nullptr); }
    int getNumRows() override { return (int) shown.size(); }
    void paintListBoxItem (int row, Graphics& g, int w, int h, bool selected) override
    {
        if (row >= (int) shown.size()) return;
        const auto& f = files[shown[(size_t) row]]; const auto n = f.getFileNameWithoutExtension(); const auto& en = lib[n];
        if (selected) { g.setColour (d.acc.withAlpha (0.25f)); g.fillRect (0, 0, w, h); }
        g.setColour (en.fav ? Colour (0xffffd84a) : theme::line); g.setFont (theme::font (17.0f));
        g.drawText (en.fav ? U ("★") : U ("☆"), 6, 0, 24, h, juce::Justification::centred, false);
        if (en.mode >= 0) { g.setColour (theme::accent (en.mode)); g.fillRoundedRectangle (34.0f, (float) h * 0.5f - 4.0f, 8.0f, 8.0f, 2.0f); }
        g.setColour (theme::ink); g.setFont (theme::font (15.0f));
        g.drawText (n, 50, 0, w - 220, h, juce::Justification::centredLeft, true);
        g.setColour (theme::dim); g.setFont (theme::font (11.5f));
        g.drawText (en.tags.joinIntoString (" · "), w - 210, 0, 160, h, juce::Justification::centredRight, true);
        const bool pl = n == playing;
        g.setColour (pl ? d.acc : theme::ink); g.setFont (theme::font (15.0f));
        g.drawText (U ("▶"), w - 40, 0, 34, h, juce::Justification::centred, false);
    }
    void listBoxItemClicked (int row, const juce::MouseEvent& e) override
    {
        if (row < 0 || row >= (int) shown.size()) return;
        const int fi = shown[(size_t) row];
        if (e.mods.isPopupMenu()) { tagMenu (fi); return; }
        if (e.x < 30) { auto& en = lib[files[fi].getFileNameWithoutExtension()]; en.fav = ! en.fav; saveLib(); list.repaint(); return; }
        if (e.x > list.getWidth() - 46) { preview (files[fi]); return; }
        loadRow (fi);
    }
    void listBoxItemDoubleClicked (int, const juce::MouseEvent&) override {}
    void loadRow (int row)
    {
        loading = true;
        d.e.status = d.p.loadPresetFile (files[row]) ? U ("Geladen: ") + files[row].getFileNameWithoutExtension() : U ("Dieses Preset lässt sich nicht lesen.");
        d.e.requestRebuild();
    }
    Rectangle<int> themeArea() const { auto b = getLocalBounds(); b.removeFromLeft (b.getWidth() / 2 + 8); b.removeFromTop (402); return b; }
    Rectangle<int> swatch (int i) const
    {
        // 16 Designs plus Kachel fuer den Designer, drei Spalten
        auto a = themeArea(); const int w = a.getWidth() / 3, h = a.getHeight() / 6;
        return Rectangle<int> (a.getX() + (i % 3) * w, a.getY() + (i / 3) * h, w, h).reduced (3);
    }
    void resized() override
    {
        auto b = getLocalBounds();
        auto left = b.removeFromLeft (b.getWidth() / 2 - 8); b.removeFromLeft (16);
        left.removeFromTop (28);
        auto sr = left.removeFromTop (32); search.setBounds (sr.removeFromLeft (sr.getWidth() * 2 / 5)); sr.removeFromLeft (6);
        for (auto& x : filterBtns) x->setBounds (sr.removeFromLeft (sr.getWidth() / (int) (filterBtns.size() - (size_t) (&x - &filterBtns[0]))).withTrimmedRight (3));
        left.removeFromTop (5);
        auto tr = left.removeFromTop (26);
        for (size_t i = 0; i < tagBtns.size(); ++i) tagBtns[i]->setBounds (tr.removeFromLeft (tr.getWidth() / (int) (tagBtns.size() - i)).withTrimmedRight (3));
        left.removeFromTop (6);
        list.setBounds (left);
        b.removeFromTop (28);
        name.setBounds (b.removeFromTop (36)); b.removeFromTop (8);
        auto r = b.removeFromTop (36); const int w = r.getWidth() / 2;
        save.setBounds (r.removeFromLeft (w).reduced (0, 0).withTrimmedRight (4)); remove.setBounds (r.withTrimmedLeft (4));
        b.removeFromTop (8); r = b.removeFromTop (36);
        exportB.setBounds (r.removeFromLeft (w).withTrimmedRight (4)); importB.setBounds (r.withTrimmedLeft (4));
        b.removeFromTop (8); r = b.removeFromTop (36);
        reset.setBounds (r.removeFromLeft (w).withTrimmedRight (4)); render.setBounds (r.withTrimmedLeft (4));
        b.removeFromTop (12);
        randTitle = b.removeFromTop (22);
        auto rr = b.removeFromTop (30); dice.setBounds (rr.removeFromLeft (110)); rr.removeFromLeft (6);
        for (int i = 0; i < 6; ++i) lockBtns[(size_t) i]->setBounds (rr.removeFromLeft (rr.getWidth() / (6 - i)).withTrimmedRight (3));
        b.removeFromTop (4); auto r2 = b.removeFromTop (28); r2.removeFromLeft (116);
        for (int i = 6; i < (int) lockBtns.size(); ++i) lockBtns[(size_t) i]->setBounds (r2.removeFromLeft (r2.getWidth() / ((int) lockBtns.size() - i)).withTrimmedRight (3));
        filter();
    }
    void paint (Graphics& g) override
    {
        g.setColour (theme::ink); g.setFont (theme::font (16.0f, true));
        g.drawText (U ("Deine Presets"), 0, 2, 300, 22, juce::Justification::centredLeft, false);
        auto ra = getLocalBounds(); ra.removeFromLeft (ra.getWidth() / 2 + 8);
        g.drawText (U ("Speichern"), ra.getX(), 2, 300, 22, juce::Justification::centredLeft, false);
        g.drawText (U ("Farbdesign"), ra.getX(), themeArea().getY() - 24, 300, 22, juce::Justification::centredLeft, false);
        g.drawText (U ("Zufall (Schloss = bleibt wie es ist)"), randTitle, juce::Justification::centredLeft, false);
        if (d.e.status.isNotEmpty())
        {
            g.setColour (theme::dim); g.setFont (theme::font (13.0f));
            g.drawText (d.e.status, ra.getX(), 172, ra.getWidth(), 28, juce::Justification::centredLeft, true);
        }
        if (! files.isEmpty() && shown.empty())
        {
            g.setColour (theme::dim); g.setFont (theme::font (15.0f));
            g.drawText (U ("Kein Preset passt zum Filter."), list.getBounds().toFloat(), juce::Justification::centred, false);
        }
        if (files.isEmpty())
        {
            g.setColour (theme::dim); g.setFont (theme::font (15.0f));
            g.drawText (U ("Noch keine Presets. Speichere rechts dein erstes."), list.getBounds().toFloat(), juce::Justification::centred, false);
        }
        for (int i = 0; i < NUM_THEMES; ++i)
        {
            const auto& t = themeDef (i); auto r = swatch (i).toFloat();
            g.setColour (Colour (t.plate)); g.fillRoundedRectangle (r, 6.0f);
            if (i == theme::current) { g.setColour (Colour (t.ink)); g.drawRoundedRectangle (r.reduced (1), 6.0f, 2.0f); }
            auto in = r.reduced (8, 6);
            auto head = in.removeFromTop (18);
            g.setColour (Colour (t.ink)); g.setFont (theme::font (13.0f, true));
            g.drawText (U (t.name), head, juce::Justification::centredLeft, false);
            if (t.live.style != 0) { g.setColour (Colour (t.accent[4])); g.setFont (theme::font (11.0f, true)); g.drawText ("LIVE", head, juce::Justification::centredRight, false); }
            in.removeFromTop (3);
            const float w = in.getWidth() / 5.0f;
            for (int a = 0; a < 5; ++a) { g.setColour (Colour (t.accent[a])); g.fillRoundedRectangle (in.getX() + (float) a * w, in.getY(), w - 3, in.getHeight(), 3.0f); }
        }
    }
    void paintOverChildren (Graphics& g) override
    {
        auto r = swatch (NUM_THEMES).toFloat();
        g.setColour (d.acc); g.fillRoundedRectangle (r, 6.0f);
        g.setColour (theme::well); g.setFont (theme::font (14.0f, true));
        g.drawFittedText (U ("Designer öffnen\n") + (theme::current < 0 ? U ("Eigenes: ") + theme::currentName : U ("Eigene Farben und Live")), r.toNearestInt().reduced (6), juce::Justification::centred, 2);
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (swatch (NUM_THEMES).contains (e.getPosition())) { d.e.showPage (8); return; }
        for (int i = 0; i < NUM_THEMES; ++i)
            if (swatch (i).contains (e.getPosition())) { theme::apply (i); theme::saveChoice(); return; }
    }
private:
    Ed& d; juce::ListBox list { "presets" }; juce::TextEditor name;
    juce::TextButton save, exportB, importB, reset, remove, render;
    juce::Array<juce::File> files; bool loading = false;
    std::vector<int> shown; juce::TextEditor search; String playing;
    std::vector<std::unique_ptr<juce::TextButton>> filterBtns, tagBtns, lockBtns; juce::TextButton dice;
    Rectangle<int> randTitle;
    std::unique_ptr<TekkforgeProcessor> pv;
};

// ---------------- Seite: Guide ---------------------------------------------
class GuidePage : public Ticking
{
public:
    GuidePage (Ed& ed, std::function<void (std::vector<float>&)> spec) : d (ed), spectrum (ed, spec)
    {
        addAndMakeVisible (spectrum);
        recipes = recipesFor (d.mode);
        d.e.recipe = juce::jlimit (0, (int) recipes.size() - 1, d.e.recipe);
        const auto tab = [this] (juce::TextButton& b, const String& t, std::function<void()> fn)
        { styleButton (b); b.setButtonText (t); b.onClick = std::move (fn); addAndMakeVisible (b); };
        tab (viewFreq, U ("Frequenzen"), [this] { d.e.guideView = 0; d.e.requestRebuild(); });
        tab (viewHow, U ("Anleitungen"), [this] { d.e.guideView = 1; d.e.requestRebuild(); });
        (d.e.guideView == 0 ? viewFreq : viewHow).setColour (juce::TextButton::buttonColourId, d.acc);
        (d.e.guideView == 0 ? viewFreq : viewHow).setColour (juce::TextButton::textColourOffId, theme::well);
        if (d.e.guideView == 1)
        {
            for (int i = 0; i < (int) recipes.size(); ++i)
            {
                auto b = std::make_unique<juce::TextButton>();
                tab (*b, U (recipes[(size_t) i].title), [this, i] { d.e.recipe = i; d.e.requestRebuild(); });
                if (i == d.e.recipe) { b->setColour (juce::TextButton::buttonColourId, d.acc); b->setColour (juce::TextButton::textColourOffId, theme::well); }
                recipeTabs.push_back (std::move (b));
            }
            int useOsc = -1;
            for (int o = NUM_LAYERS - 1; o >= 0; --o) if (d.p.samples[sampleSlot (d.mode, o)].load() != nullptr) useOsc = o;
            if (useOsc >= 0)
            {
                hasSample = true; report = analyzeSample (*d.p.samples[sampleSlot (d.mode, useOsc)].load()); advice = suggestSettings (d.mode, report, useOsc);
                tab (apply, U ("Vorschläge übernehmen"), [this]
                {
                    for (const auto& e : advice.items)
                    {
                        PRef r { d.p.param (e.index) };
                        r.begin(); r.setReal (e.value); r.end();
                    }
                    d.e.status = U ("Vorschläge übernommen. Spiel jetzt die Note ") + noteName (advice.playNote) + ".";
                    d.e.requestRebuild();
                });
            }
        }
    }
    void resized() override
    {
        auto b = getLocalBounds();
        spectrum.setBounds (b.removeFromTop (190));
        auto head = b.withTrimmedTop (8).removeFromTop (30);
        viewHow.setBounds (head.removeFromRight (110)); head.removeFromRight (4); viewFreq.setBounds (head.removeFromRight (110));
        const int right = getWidth() / 2 + 12;
        auto tabsRow = Rectangle<int> (right, 240, getWidth() - right, 30);
        if (! recipeTabs.empty())
        {
            const int w = tabsRow.getWidth() / (int) recipeTabs.size();
            for (auto& t : recipeTabs) t->setBounds (tabsRow.removeFromLeft (w).withTrimmedRight (4));
        }
        if (hasSample) apply.setBounds (0, getHeight() - 36, getWidth() / 2 - 24, 34);
    }
    void paint (Graphics& g) override
    {
        const auto& gd = guideFor (d.mode);
        auto b = getLocalBounds().withTrimmedTop (198);
        auto head = b.removeFromTop (32);
        g.setColour (theme::ink); g.setFont (theme::font (24.0f, true));
        g.drawText (U (modeName (d.mode)), head, juce::Justification::centredLeft, false);
        b.removeFromTop (10);
        if (d.e.guideView == 1) { paintHow (g, b); return; }

        g.setColour (theme::dim); g.setFont (theme::font (16.0f));
        g.drawFittedText (U (gd.job), b.removeFromTop (28), juce::Justification::centredLeft, 2);
        b.removeFromTop (8);
        auto left = b.removeFromLeft (b.getWidth() / 2 - 12); b.removeFromLeft (24);

        g.setColour (theme::ink); g.setFont (theme::font (16.0f, true));
        g.drawText (U ("Frequenzbereiche"), left.removeFromTop (24), juce::Justification::centredLeft, false);
        for (auto& z : gd.zones)
        {
            auto row = left.removeFromTop (46);
            const bool keepOut = z.lo < 25.0f;
            g.setColour (keepOut ? theme::hot : d.acc); g.fillRoundedRectangle (row.removeFromLeft (5).reduced (0, 4).toFloat(), 2.0f);
            row.removeFromLeft (10);
            auto top = row.removeFromTop (22);
            g.setColour (theme::ink); g.setFont (theme::font (15.0f, true));
            g.drawText (U (z.name), top.removeFromLeft (140), juce::Justification::centredLeft, false);
            g.setColour (keepOut ? theme::hot : d.acc);
            const auto fmt = [] (float hz) { return hz >= 1000 ? String (hz / 1000.0f, 1).replace (".", ",") + " kHz" : String ((int) hz) + " Hz"; };
            g.drawText (fmt (z.lo) + " bis " + fmt (z.hi), top, juce::Justification::centredLeft, false);
            g.setColour (theme::dim); g.setFont (theme::font (14.0f));
            g.drawText (U (z.what), row.removeFromTop (22), juce::Justification::centredLeft, true);
        }
        g.setColour (theme::ink); g.setFont (theme::font (16.0f, true));
        g.drawText (U ("Darauf achten"), b.removeFromTop (24), juce::Justification::centredLeft, false);
        for (auto* c : gd.check)
        {
            auto row = b.removeFromTop (40);
            g.setColour (d.acc); g.fillEllipse (row.getX() + 1.0f, row.getY() + 8.0f, 6.0f, 6.0f);
            g.setColour (theme::ink); g.setFont (theme::font (14.5f));
            g.drawFittedText (U (c), row.withTrimmedLeft (16), juce::Justification::topLeft, 2);
        }
    }
    void paintHow (Graphics& g, Rectangle<int> b)
    {
        auto left = b.removeFromLeft (b.getWidth() / 2 - 12); b.removeFromLeft (24);
        // rechts: Schritte
        b.removeFromTop (36);
        const auto& steps = recipes[(size_t) d.e.recipe].steps;
        const int stepH = juce::jmin (54, b.getHeight() / juce::jmax (1, (int) steps.size()));
        for (size_t i = 0; i < steps.size(); ++i)
        {
            auto row = b.removeFromTop (stepH);
            auto num = row.removeFromLeft (28).removeFromTop (24).toFloat();
            g.setColour (d.acc); g.fillEllipse (num.withSizeKeepingCentre (22, 22));
            g.setColour (theme::well); g.setFont (theme::font (13.0f, true));
            g.drawText (String ((int) i + 1), num, juce::Justification::centred, false);
            g.setColour (theme::ink); g.setFont (theme::font (14.5f));
            g.drawFittedText (U (steps[i]), row.withTrimmedLeft (6).withTrimmedRight (4), juce::Justification::topLeft, 2);
        }
        // links: Messung und Vorschlaege
        g.setColour (theme::ink); g.setFont (theme::font (16.0f, true));
        g.drawText (U ("Dein Sample"), left.removeFromTop (24), juce::Justification::centredLeft, false);
        if (! hasSample)
        {
            g.setColour (theme::dim); g.setFont (theme::font (15.0f));
            g.drawFittedText (U ("Lade ein Sample, dann misst Tekkforge es und schlägt dir hier Einstellungen für diesen Modus vor."),
                              left.removeFromTop (60), juce::Justification::topLeft, 3);
            return;
        }
        const auto line = [&] (const String& k, const String& v)
        {
            auto r = left.removeFromTop (20);
            g.setColour (theme::dim); g.setFont (theme::font (13.5f)); g.drawText (k, r.removeFromLeft (120), juce::Justification::centredLeft, false);
            g.setColour (theme::ink); g.drawText (v, r, juce::Justification::centredLeft, true);
        };
        line (U ("Grundton"), report.tonal ? hzText (report.hz) + "   " + String (report.cents >= 0 ? "+" : "") + String ((int) std::round (report.cents)) + " ct" : U ("kein klarer Ton gefunden"));
        line (U ("Länge"), String (report.seconds, 2) + " s");
        line (U ("Anschlag"), String (report.attackMs, 1) + " ms");
        line (U ("Bass bis 120 Hz"), String (juce::roundToInt ((report.band[0] + report.band[1]) * 100.0f)) + " % der Energie");
        line (U ("Spiel die Note"), noteName (advice.playNote));
        left.removeFromTop (8);
        g.setColour (theme::ink); g.setFont (theme::font (15.0f, true));
        g.drawText (U ("Warum diese Vorschläge"), left.removeFromTop (22), juce::Justification::centredLeft, false);
        left.removeFromBottom (44);
        for (const auto& e : advice.items)
        {
            if (e.why.empty() || left.getHeight() < 36) continue;
            auto row = left.removeFromTop (36);
            g.setColour (d.acc); g.fillEllipse (row.getX() + 1.0f, row.getY() + 7.0f, 5.0f, 5.0f);
            g.setColour (theme::dim); g.setFont (theme::font (13.5f));
            g.drawFittedText (U (e.why), row.withTrimmedLeft (14), juce::Justification::topLeft, 2);
        }
        if (d.e.status.isNotEmpty())
        {
            g.setColour (d.acc); g.setFont (theme::font (13.0f));
            g.drawText (d.e.status, 0, getHeight() - 56, getWidth() / 2 - 24, 18, juce::Justification::centredLeft, true);
        }
    }
private:
    Ed& d; Spectrum spectrum;
    juce::TextButton viewFreq, viewHow, apply;
    std::vector<Recipe> recipes; std::vector<std::unique_ptr<juce::TextButton>> recipeTabs;
    bool hasSample = false; SampleReport report; SuggestionSet advice;
};

// ---------------- Seite: Designer ------------------------------------------
namespace design
{
    using theme::Pal;
    inline Colour hsv (float h, float s, float v) { return Colour::fromHSV (h - std::floor (h), juce::jlimit (0.0f, 1.0f, s), juce::jlimit (0.0f, 1.0f, v), 1.0f); }
    inline juce::uint32 u (Colour c) { return c.getARGB(); }
    /** Ganzes Design aus einer Grundfarbe: dunkel oder hell, Akzente im Farbkreis verteilt */
    inline Pal fromBase (Colour base, bool light, const Pal& keep)
    {
        Pal p = keep; const float h = base.getHue();
        if (! light)
        {
            p.c[0] = u (hsv (h, 0.45f, 0.15f)); p.c[1] = u (hsv (h, 0.40f, 0.24f)); p.c[2] = u (hsv (h, 0.50f, 0.07f)); p.c[3] = u (hsv (h, 0.35f, 0.34f));
            p.c[4] = u (hsv (h, 0.05f, 0.97f)); p.c[5] = u (hsv (h, 0.18f, 0.74f));
        }
        else
        {
            p.c[0] = u (hsv (h, 0.08f, 0.88f)); p.c[1] = u (hsv (h, 0.10f, 0.80f)); p.c[2] = u (hsv (h, 0.04f, 0.97f)); p.c[3] = u (hsv (h, 0.12f, 0.68f));
            p.c[4] = u (hsv (h, 0.35f, 0.12f)); p.c[5] = u (hsv (h, 0.18f, 0.40f));
        }
        p.c[6] = u (hsv (0.98f, 0.75f, light ? 0.85f : 1.0f));
        const float s = light ? 0.85f : 0.7f, v = light ? 0.72f : 1.0f;
        const float off[5] = { 0.45f, 0.75f, 0.12f, 0.06f, 0.0f };
        for (int a = 0; a < 5; ++a) p.c[7 + a] = u (hsv (h + off[a], s, v));
        return p;
    }
    /** Akzente neu im Farbkreis, ausgehend vom Kick-Akzent */
    inline Pal scheme (const Pal& in, int kind)
    {
        Pal p = in; const Colour k (in.c[11]); const float h = k.getHue(), s = k.getSaturation(), v = k.getBrightness();
        static const float sets[3][4] = { { -0.08f, -0.04f, 0.04f, 0.08f }, { 0.5f, 0.46f, 0.54f, 0.04f }, { 0.333f, 0.667f, 0.333f + 0.04f, 0.667f - 0.04f } };
        const int map[4] = { 7, 8, 9, 10 };
        for (int i = 0; i < 4; ++i) p.c[map[i]] = u (hsv (h + sets[kind][i], s, v));
        return p;
    }
    inline Pal swapLight (const Pal& in)
    {
        Pal p = in;
        for (int i = 0; i < 6; ++i) { const Colour c (in.c[i]); p.c[i] = u (hsv (c.getHue(), c.getSaturation() * 0.6f, 1.0f - c.getBrightness() * 0.95f)); }
        return p;
    }
    inline Pal moreContrast (const Pal& in)
    {
        Pal p = in; const Colour bg (in.c[0]); const bool dark = bg.getBrightness() < 0.5f;
        for (int slot : { 4, 5 })
        {
            Colour c (p.c[slot]); const float want = slot == 4 ? 7.0f : 4.5f;
            for (int k = 0; k < 40 && theme::contrast (c, bg) < want; ++k) c = dark ? c.brighter (0.08f) : c.darker (0.08f);
            p.c[slot] = c.getARGB();
        }
        return p;
    }
}

/** Liste aller Designs: fertige, live, eigene. Klick waehlt. */
class DesignList : public juce::Component
{
public:
    explicit DesignList (Ed& ed) : d (ed) { refresh(); }
    struct Row { String title; int builtin = -1; juce::File file; bool header = false; };
    std::vector<Row> rows;
    void refresh()
    {
        rows.clear();
        rows.push_back ({ U ("Fertige Designs"), -1, {}, true });
        for (int i = 0; i < NUM_PLAIN_THEMES; ++i) rows.push_back ({ U (themeDef (i).name), i, {}, false });
        rows.push_back ({ U ("Live-Designs"), -1, {}, true });
        for (int i = NUM_PLAIN_THEMES; i < NUM_THEMES; ++i) rows.push_back ({ U (themeDef (i).name), i, {}, false });
        rows.push_back ({ U ("Eigene Designs"), -1, {}, true });
        for (auto& f : theme::userFiles()) rows.push_back ({ f.getFileNameWithoutExtension(), -1, f, false });
        setSize (getWidth(), (int) rows.size() * 24 + 4);
        repaint();
    }
    void paint (Graphics& g) override
    {
        for (size_t i = 0; i < rows.size(); ++i)
        {
            const auto& r = rows[i]; Rectangle<int> b (0, (int) i * 24, getWidth(), 24);
            if (r.header) { g.setColour (d.acc); g.setFont (theme::font (12.0f, true)); g.drawText (r.title.toUpperCase(), b.withTrimmedLeft (6), juce::Justification::bottomLeft, false); continue; }
            const bool sel = r.builtin >= 0 ? r.builtin == theme::current : (theme::current < 0 && r.title == juce::File::createLegalFileName (theme::currentName));
            if (sel) { g.setColour (d.acc.withAlpha (0.25f)); g.fillRoundedRectangle (b.toFloat().reduced (1), 4.0f); }
            juce::uint32 cols[3] { 0, 0, 0 };
            if (r.builtin >= 0) { const auto& t = themeDef (r.builtin); cols[0] = t.plate; cols[1] = t.accent[0]; cols[2] = t.accent[4]; }
            for (int k = 0; k < 3; ++k) if (cols[k] != 0) { g.setColour (Colour (cols[k])); g.fillRoundedRectangle ((float) (8 + k * 12), (float) b.getY() + 6.0f, 10.0f, 12.0f, 2.0f); }
            g.setColour (theme::ink); g.setFont (theme::font (13.5f, sel));
            g.drawText (r.title, b.withTrimmedLeft (r.builtin >= 0 ? 50 : 14), juce::Justification::centredLeft, true);
        }
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        const int i = e.y / 24; if (i < 0 || i >= (int) rows.size() || rows[(size_t) i].header) return;
        const auto& r = rows[(size_t) i];
        if (r.builtin >= 0) theme::apply (r.builtin); else theme::applyUser (r.file);
        theme::saveChoice();
        if (onPick) onPick();
        repaint();
    }
    std::function<void()> onPick;
private:
    Ed& d;
};

class DesignerPage : public Ticking, private juce::ChangeListener
{
public:
    explicit DesignerPage (Ed& ed) : d (ed), list (ed), picker (juce::ColourSelector::showColourAtTop | juce::ColourSelector::showSliders | juce::ColourSelector::showColourspace)
    {
        view.setViewedComponent (&list, false); view.setScrollBarsShown (true, false);
        addAndMakeVisible (view);
        list.onPick = [this] { nameEd.setText (theme::current < 0 ? theme::currentName : U ("Mein Design"), false); syncPicker(); refreshControls(); };
        nameEd.setText (theme::current < 0 ? theme::currentName : U ("Mein Design"), false);
        nameEd.setColour (juce::TextEditor::backgroundColourId, theme::well); nameEd.setColour (juce::TextEditor::textColourId, theme::ink);
        nameEd.setColour (juce::TextEditor::outlineColourId, theme::line); nameEd.setFont (theme::font (15.0f));
        addAndMakeVisible (nameEd);
        hexEd.setColour (juce::TextEditor::backgroundColourId, theme::well); hexEd.setColour (juce::TextEditor::textColourId, theme::ink);
        hexEd.setColour (juce::TextEditor::outlineColourId, theme::line); hexEd.setFont (theme::font (15.0f));
        hexEd.setInputRestrictions (7, "#0123456789abcdefABCDEF");
        hexEd.onReturnKey = [this] { auto t = hexEd.getText().removeCharacters ("#"); if (t.length() == 6) setSlot (slot, (juce::uint32) (0xff000000u | (juce::uint32) t.getHexValue32())); syncPicker(); };
        hexEd.onFocusLost = hexEd.onReturnKey;
        addAndMakeVisible (hexEd);
        picker.setColour (juce::ColourSelector::backgroundColourId, juce::Colours::transparentBlack);
        picker.addChangeListener (this);
        addAndMakeVisible (picker);

        const auto btn = [this] (juce::TextButton& b, const char* text, std::function<void()> fn)
        {
            b.setButtonText (U (text)); b.onClick = std::move (fn);
            b.setColour (juce::TextButton::buttonColourId, theme::well); b.setColour (juce::TextButton::textColourOffId, theme::ink); b.setColour (juce::ComboBox::outlineColourId, theme::line);
            addAndMakeVisible (b);
        };
        btn (saveB, "Speichern", [this] { save(); });
        btn (delB, "Löschen", [this] { if (theme::current < 0) { theme::userFile (theme::currentName).deleteFile(); theme::apply (0); theme::saveChoice(); list.refresh(); nameEd.setText (U ("Mein Design")); syncPicker(); refreshControls(); } });
        btn (expB, "Exportieren", [this] { exportDesign(); });
        btn (impB, "Importieren", [this] { importDesign(); });
        btn (baseDark, "Dunkel aus Farbe", [this] { change (design::fromBase (Colour (theme::pal.c[slot]), false, theme::pal)); });
        btn (baseLight, "Hell aus Farbe", [this] { change (design::fromBase (Colour (theme::pal.c[slot]), true, theme::pal)); });
        btn (analog, "Akzente analog", [this] { change (design::scheme (theme::pal, 0)); });
        btn (compl_, "Komplementär", [this] { change (design::scheme (theme::pal, 1)); });
        btn (triad, "Triade", [this] { change (design::scheme (theme::pal, 2)); });
        btn (swapB, "Hell / Dunkel tauschen", [this] { change (design::swapLight (theme::pal)); });
        btn (contrastB, "Mehr Kontrast", [this] { change (design::moreContrast (theme::pal)); });
        btn (randomB, "Zufall", [this]
        {
            juce::Random r; auto p = design::fromBase (design::hsv (r.nextFloat(), 0.8f, 1.0f), r.nextFloat() < 0.2f, theme::pal);
            p.live.style = r.nextInt (tk::live::NUM_STYLES); p.live.seed = r.nextInt (999); change (p);
        });
        btn (undoB, "Rückgängig", [this] { if (! history().empty()) { auto p = history().back(); history().pop_back(); toOwn(); theme::applyPal (p); syncPicker(); refreshControls(); dirty = true; } });
        btn (seedB, "Neues Muster", [this] { auto p = theme::pal; p.live.seed = juce::Random().nextInt (9999); change (p); });

        for (int st = 0; st < tk::live::NUM_STYLES; ++st)
        {
            auto b = std::make_unique<juce::TextButton> (U (tk::live::styleName (st)));
            b->onClick = [this, st] { auto p = theme::pal; p.live.style = st; if (st != 0 && p.live.amount < 0.1f) p.live.amount = 0.6f; change (p); };
            addAndMakeVisible (*b); styleBtns.push_back (std::move (b));
        }
        for (int i = 0; i < 3; ++i)
        {
            static const int fps[3] = { 0, 15, 30 };
            auto b = std::make_unique<juce::TextButton> (i == 0 ? U ("Steht still") : String (fps[i]) + U (" Bilder/s"));
            b->onClick = [this, i] { theme::liveFps = fps[i]; theme::saveChoice(); refreshControls(); };
            addAndMakeVisible (*b); fpsBtns.push_back (std::move (b));
        }
        for (int i = 0; i < 4; ++i)
        {
            static const float sc[4] = { 0.75f, 0.9f, 1.0f, 1.25f };
            auto b = std::make_unique<juce::TextButton> (String (juce::roundToInt (sc[i] * 100.0f)) + " %");
            b->onClick = [this, i] { theme::uiScale = sc[i]; theme::saveChoice(); refreshControls(); d.e.applyScale(); };
            addAndMakeVisible (*b); scaleBtns.push_back (std::move (b));
        }
        const auto slider = [this] (juce::Slider& sl, double lo, double hi, std::function<void (theme::Pal&, float)> fn)
        {
            sl.setSliderStyle (juce::Slider::LinearHorizontal); sl.setTextBoxStyle (juce::Slider::TextBoxRight, false, 52, 20);
            sl.setRange (lo, hi, 0.01);
            sl.setColour (juce::Slider::trackColourId, d.acc); sl.setColour (juce::Slider::backgroundColourId, theme::well);
            sl.setColour (juce::Slider::textBoxTextColourId, theme::ink); sl.setColour (juce::Slider::textBoxOutlineColourId, theme::line);
            sl.onValueChange = [this, &sl, fn] { if (quiet) return; auto p = theme::pal; fn (p, (float) sl.getValue()); change (p, false); };
            addAndMakeVisible (sl);
        };
        slider (speedS, 0.1, 3.0, [] (theme::Pal& p, float v) { p.live.speed = v; });
        slider (reactS, 0.0, 1.0, [] (theme::Pal& p, float v) { p.live.react = v; });
        slider (amountS, 0.0, 1.0, [] (theme::Pal& p, float v) { p.live.amount = v; });
        syncPicker(); refreshControls();
    }
    ~DesignerPage() override { picker.removeChangeListener (this); if (dirty) autosave(); }

    static std::vector<theme::Pal>& history() { static std::vector<theme::Pal> h; return h; }
    /** Aenderung am Design: Schritt fuer Rueckgaengig merken, als eigenes Design weiterfuehren */
    void change (const theme::Pal& p, bool sync = true)
    {
        const auto now = juce::Time::getMillisecondCounter();
        if (now - lastPush > 600) { history().push_back (theme::pal); if (history().size() > 60) history().erase (history().begin()); }
        lastPush = now;
        toOwn(); theme::applyPal (p); dirty = true;
        if (sync) syncPicker();
        refreshControls();
    }
    void toOwn()
    {
        if (theme::current >= 0 || theme::currentName.isEmpty())
        {
            theme::current = -1;
            theme::currentName = nameEd.getText().trim().isNotEmpty() ? nameEd.getText().trim() : U ("Mein Design");
        }
    }
    void setSlot (int i, juce::uint32 c) { auto p = theme::pal; p.c[i] = c; change (p, false); }
    void changeListenerCallback (juce::ChangeBroadcaster*) override
    {
        if (quiet) return;
        setSlot (slot, picker.getCurrentColour().withAlpha (1.0f).getARGB());
        hexEd.setText ("#" + picker.getCurrentColour().toDisplayString (false), false);
    }
    void syncPicker()
    {
        quiet = true;
        picker.setCurrentColour (Colour (theme::pal.c[slot]), juce::dontSendNotification);
        hexEd.setText ("#" + Colour (theme::pal.c[slot]).toDisplayString (false), false);
        quiet = false;
    }
    void refreshControls()
    {
        quiet = true;
        speedS.setValue (theme::pal.live.speed, juce::dontSendNotification); reactS.setValue (theme::pal.live.react, juce::dontSendNotification);
        amountS.setValue (theme::pal.live.amount, juce::dontSendNotification);
        quiet = false;
        for (int st = 0; st < (int) styleBtns.size(); ++st)
        {
            const bool on = st == theme::pal.live.style;
            styleBtns[(size_t) st]->setColour (juce::TextButton::buttonColourId, on ? Colour (theme::pal.c[11]) : theme::well);
            styleBtns[(size_t) st]->setColour (juce::TextButton::textColourOffId, on ? Colour (theme::pal.c[2]) : theme::ink);
            styleBtns[(size_t) st]->setColour (juce::ComboBox::outlineColourId, theme::line);
        }
        for (int i = 0; i < 4; ++i)
        {
            static const float sc[4] = { 0.75f, 0.9f, 1.0f, 1.25f };
            const bool on = std::abs (theme::uiScale - sc[i]) < 0.01f;
            scaleBtns[(size_t) i]->setColour (juce::TextButton::buttonColourId, on ? Colour (theme::pal.c[11]) : theme::well);
            scaleBtns[(size_t) i]->setColour (juce::TextButton::textColourOffId, on ? Colour (theme::pal.c[2]) : theme::ink);
            scaleBtns[(size_t) i]->setColour (juce::ComboBox::outlineColourId, theme::line);
        }
        static const int fps[3] = { 0, 15, 30 };
        for (int i = 0; i < 3; ++i)
        {
            const bool on = theme::liveFps == fps[i];
            fpsBtns[(size_t) i]->setColour (juce::TextButton::buttonColourId, on ? Colour (theme::pal.c[11]) : theme::well);
            fpsBtns[(size_t) i]->setColour (juce::TextButton::textColourOffId, on ? Colour (theme::pal.c[2]) : theme::ink);
            fpsBtns[(size_t) i]->setColour (juce::ComboBox::outlineColourId, theme::line);
        }
        repaint();
    }
    void autosave()
    {
        if (theme::current >= 0) return;
        theme::saveUser (theme::pal, theme::currentName); theme::saveChoice(); dirty = false;
    }
    void save()
    {
        const auto n = nameEd.getText().trim();
        if (n.isEmpty()) return;
        // Speichern unter neuem Namen: alte Arbeitskopie bleibt, neues Design wird aktiv
        theme::current = -1; theme::currentName = n;
        theme::saveUser (theme::pal, n); theme::saveChoice(); dirty = false;
        list.refresh(); status = U ("Gespeichert: ") + n; repaint();
    }
    void exportDesign()
    {
        chooser = std::make_unique<juce::FileChooser> (U ("Design exportieren"), juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile (nameEd.getText() + ".tkdesign"), "*.tkdesign");
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting, [sp = SafePointer<DesignerPage> (this)] (const juce::FileChooser& c)
        {
            if (sp == nullptr || c.getResult() == juce::File()) return;
            sp->status = theme::toXml (theme::pal, sp->nameEd.getText())->writeTo (c.getResult().withFileExtension ("tkdesign")) ? U ("Exportiert.") : U ("Export fehlgeschlagen.");
            sp->repaint();
        });
    }
    void importDesign()
    {
        chooser = std::make_unique<juce::FileChooser> (U ("Design importieren"), juce::File::getSpecialLocation (juce::File::userDocumentsDirectory), "*.tkdesign");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [sp = SafePointer<DesignerPage> (this)] (const juce::FileChooser& c)
        {
            if (sp == nullptr || ! c.getResult().existsAsFile()) return;
            auto x = juce::XmlDocument::parse (c.getResult()); theme::Pal p; String n;
            if (x == nullptr || ! theme::fromXml (*x, p, n)) { sp->status = U ("Das ist keine Design-Datei."); sp->repaint(); return; }
            if (n.isEmpty()) n = c.getResult().getFileNameWithoutExtension();
            theme::saveUser (p, n); theme::applyUser (theme::userFile (n)); theme::saveChoice();
            sp->nameEd.setText (n, false); sp->list.refresh(); sp->syncPicker(); sp->refreshControls(); sp->status = U ("Importiert: ") + n;
        });
    }

    Rectangle<int> slotRow (int i) const { return Rectangle<int> (slotsArea.getX(), slotsArea.getY() + i * 30, slotsArea.getWidth(), 28); }
    void resized() override
    {
        auto b = getLocalBounds();
        auto left = b.removeFromLeft (250); b.removeFromLeft (12);
        auto lb = left; lb.removeFromTop (4);
        auto bottomL = lb.removeFromBottom (140);
        view.setBounds (lb); list.setSize (lb.getWidth() - 10, list.getHeight());
        nameEd.setBounds (bottomL.removeFromTop (32)); bottomL.removeFromTop (6);
        auto r1 = bottomL.removeFromTop (32); saveB.setBounds (r1.removeFromLeft (r1.getWidth() / 2).withTrimmedRight (3)); delB.setBounds (r1.withTrimmedLeft (3)); bottomL.removeFromTop (6);
        auto r2 = bottomL.removeFromTop (32); expB.setBounds (r2.removeFromLeft (r2.getWidth() / 2).withTrimmedRight (3)); impB.setBounds (r2.withTrimmedLeft (3));
        statusArea = bottomL;

        auto mid = b.removeFromLeft (330); b.removeFromLeft (12);
        mid.removeFromTop (24);
        slotsArea = mid.removeFromTop (theme::NUM_SLOTS * 30); mid.removeFromTop (10);
        toolsTitle = mid.removeFromTop (20);
        juce::TextButton* tools[10] = { &baseDark, &baseLight, &analog, &compl_, &triad, &swapB, &contrastB, &randomB, &undoB, &seedB };
        for (int i = 0; i < 10; i += 2)
        {
            auto row = mid.removeFromTop (32); mid.removeFromTop (4);
            tools[i]->setBounds (row.removeFromLeft (row.getWidth() / 2).withTrimmedRight (3)); tools[i + 1]->setBounds (row.withTrimmedLeft (3));
        }

        auto right = b;
        pickerTitle = right.removeFromTop (20);
        auto pr = right.removeFromTop (250);
        hexEd.setBounds (pr.removeFromRight (120).removeFromTop (32));
        pr.removeFromRight (8);
        picker.setBounds (pr);
        right.removeFromTop (10);
        liveTitle = right.removeFromTop (22);
        auto st = right.removeFromTop (64); const int bw = st.getWidth() / 4;
        for (int i = 0; i < (int) styleBtns.size(); ++i) styleBtns[(size_t) i]->setBounds (st.getX() + (i % 4) * bw, st.getY() + (i / 4) * 32, bw - 4, 28);
        right.removeFromTop (6);
        for (auto* sl : { &speedS, &reactS, &amountS }) { auto row = right.removeFromTop (30); sliderLabels.push_back (row.removeFromLeft (90)); sl->setBounds (row); }
        auto fr = right.removeFromTop (32); right.removeFromTop (6);
        for (auto& x : fpsBtns) x->setBounds (fr.removeFromLeft (fr.getWidth() / 3 + 1).withTrimmedRight (4));
        seedArea = fr;
        auto sr = right.removeFromTop (32); right.removeFromTop (4);
        scaleTitle = sr.removeFromLeft (110);
        for (auto& x : scaleBtns) x->setBounds (sr.removeFromLeft (sr.getWidth() / 4 + 1).withTrimmedRight (4));
        previewArea = right.reduced (0, 4);
    }
    void paint (Graphics& g) override
    {
        const auto& P = theme::pal;
        const auto title = [&] (Rectangle<int> r, const String& t) { g.setColour (Colour (P.c[11])); g.setFont (theme::font (12.5f, true)); g.drawText (t.toUpperCase(), r, juce::Justification::centredLeft, false); };
        title (Rectangle<int> (slotsArea.getX(), slotsArea.getY() - 22, 300, 20), U ("Farben"));
        title (toolsTitle, U ("Werkzeuge"));
        title (pickerTitle, U ("Farbe: ") + U (theme::slotName (slot)));
        title (liveTitle, U ("Live-Hintergrund"));
        for (int i = 0; i < theme::NUM_SLOTS; ++i)
        {
            auto r = slotRow (i).toFloat();
            if (i == slot) { g.setColour (Colour (P.c[11]).withAlpha (0.25f)); g.fillRoundedRectangle (r, 5.0f); }
            g.setColour (Colour (P.c[i])); g.fillRoundedRectangle (r.getX() + 4, r.getY() + 4, 36, r.getHeight() - 8, 4.0f);
            g.setColour (theme::line); g.drawRoundedRectangle (r.getX() + 4, r.getY() + 4, 36, r.getHeight() - 8, 4.0f, 1.0f);
            g.setColour (theme::ink); g.setFont (theme::font (13.5f, i == slot));
            g.drawText (U (theme::slotName (i)), r.withTrimmedLeft (50), juce::Justification::centredLeft, false);
            g.setColour (theme::dim); g.setFont (theme::font (12.5f));
            g.drawText ("#" + Colour (P.c[i]).toDisplayString (false), r.withTrimmedRight (8), juce::Justification::centredRight, false);
        }
        g.setColour (theme::dim); g.setFont (theme::font (13.0f)); g.drawText (U ("Fenstergröße"), scaleTitle, juce::Justification::centredLeft, false);
        static const char* sl[3] = { "Tempo", "Reaktion", "Stärke" };
        for (size_t i = 0; i < sliderLabels.size() && i < 3; ++i) { g.setColour (theme::dim); g.setFont (theme::font (13.0f)); g.drawText (U (sl[i]), sliderLabels[i], juce::Justification::centredLeft, false); }
        g.setColour (theme::dim); g.setFont (theme::font (12.0f));
        g.drawFittedText (status.isNotEmpty() ? status : U ("Änderungen gelten sofort und werden als eigenes Design gesichert."), statusArea, juce::Justification::topLeft, 3);
        paintPreview (g);
    }
    /** Kleine Vorschau mit Lesbarkeit: so sehen Flaechen, Knopf, Kurve und Text im Design aus */
    void paintPreview (Graphics& g)
    {
        const auto& P = theme::pal; auto b = previewArea.toFloat();
        if (b.getHeight() < 40) return;
        g.setColour (Colour (P.c[1]).withAlpha (0.5f)); g.fillRoundedRectangle (b, 8.0f);
        auto in = b.reduced (12);
        auto well = in.removeFromLeft (in.getWidth() * 0.55f);
        g.setColour (Colour (P.c[2])); g.fillRoundedRectangle (well, 6.0f);
        Path p; for (int i = 0; i <= 80; ++i) { const float x = (float) i / 80.0f, y = std::exp (-x * 4.0f) * 0.8f * std::cos (x * 30.0f) * 0.5f + 0.5f;
            const float px = well.getX() + 8 + x * (well.getWidth() - 16), py = well.getBottom() - 8 - y * (well.getHeight() - 16); if (i == 0) p.startNewSubPath (px, py); else p.lineTo (px, py); }
        for (int a = 0; a < 3; ++a) { g.setColour (Colour (P.c[a == 0 ? 7 : a == 1 ? 8 : 11]).withAlpha (a == 2 ? 1.0f : 0.5f)); g.strokePath (p, juce::PathStrokeType (2.0f), juce::AffineTransform::translation (0, (float) (a - 2) * 6.0f)); }
        in.removeFromLeft (12);
        const float ratio = theme::contrast (Colour (P.c[4]), Colour (P.c[0])), ratio2 = theme::contrast (Colour (P.c[5]), Colour (P.c[0]));
        g.setColour (Colour (P.c[4])); g.setFont (theme::font (15.0f, true)); g.drawText (U ("Schrift ") + String (ratio, 1) + ":1", in.removeFromTop (22), juce::Justification::centredLeft, false);
        g.setColour (Colour (P.c[5])); g.setFont (theme::font (13.0f)); g.drawText (U ("Leise Schrift ") + String (ratio2, 1) + ":1", in.removeFromTop (20), juce::Justification::centredLeft, false);
        const bool ok = ratio >= 4.5f && ratio2 >= 3.0f;
        g.setColour (ok ? Colour (P.c[11]) : Colour (P.c[6])); g.setFont (theme::font (12.5f, true));
        g.drawFittedText (ok ? U ("Gut lesbar.") : U ("Zu wenig Kontrast: \"Mehr Kontrast\" hilft."), in.removeFromTop (34).toNearestInt(), juce::Justification::topLeft, 2);
        auto knob = in.removeFromTop (juce::jmin (in.getHeight(), 60.0f)).withWidth (60.0f);
        Path arc; arc.addCentredArc (knob.getCentreX(), knob.getCentreY(), 24, 24, 0, -2.36f, 2.36f, true);
        g.setColour (Colour (P.c[2])); g.strokePath (arc, juce::PathStrokeType (4.0f));
        Path arc2; arc2.addCentredArc (knob.getCentreX(), knob.getCentreY(), 24, 24, 0, -2.36f, 0.9f, true);
        g.setColour (Colour (P.c[11])); g.strokePath (arc2, juce::PathStrokeType (4.0f));
        g.setColour (Colour (P.c[1])); g.fillEllipse (knob.withSizeKeepingCentre (34, 34));
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        for (int i = 0; i < theme::NUM_SLOTS; ++i) if (slotRow (i).contains (e.getPosition())) { slot = i; d.e.designSlot = i; syncPicker(); repaint(); return; }
    }
    void tick() override
    {
        // geaenderte Designs nach kurzer Ruhe sichern
        if (dirty && juce::Time::getMillisecondCounter() - lastPush > 1500) autosave();
    }
private:
    Ed& d; int slot = juce::jlimit (0, theme::NUM_SLOTS - 1, d.e.designSlot);
    DesignList list; juce::Viewport view;
    juce::ColourSelector picker; juce::TextEditor nameEd, hexEd;
    juce::TextButton saveB, delB, expB, impB, baseDark, baseLight, analog, compl_, triad, swapB, contrastB, randomB, undoB, seedB;
    std::vector<std::unique_ptr<juce::TextButton>> styleBtns, fpsBtns, scaleBtns;
    Rectangle<int> scaleTitle;
    juce::Slider speedS, reactS, amountS;
    std::vector<Rectangle<int>> sliderLabels;
    Rectangle<int> slotsArea, toolsTitle, pickerTitle, liveTitle, statusArea, previewArea, seedArea;
    std::unique_ptr<juce::FileChooser> chooser;
    String status; bool quiet = false, dirty = false; juce::uint32 lastPush = 0;
};

// ---------------- Kopfzeile ------------------------------------------------
class TopBar : public Ticking
{
public:
    static constexpr int pageOrder[8] = { 0, 7, 1, 2, 6, 3, 4, 5 };
    TopBar (TekkforgeEditor& editor, Ed& ed) : e (editor), d (ed), quality (d, G_QUALITY), master (d, G_MASTER, "Master")
    {
        addAndMakeVisible (quality); addAndMakeVisible (master);
        const auto small = [this] (juce::TextButton& b, const String& t, const String& tip, std::function<void()> fn)
        {
            b.setButtonText (t); b.setTooltip (tip); b.onClick = std::move (fn);
            b.setColour (juce::TextButton::buttonColourId, theme::well); b.setColour (juce::TextButton::textColourOffId, theme::ink); b.setColour (juce::ComboBox::outlineColourId, theme::line);
            addAndMakeVisible (b);
        };
        small (undoB, U ("↶"), U ("Rückgängig (Strg+Z)"), [this] { d.p.undo(); });
        small (redoB, U ("↷"), U ("Wiederholen (Strg+Y)"), [this] { d.p.redo(); });
        redoB.forward = true;
        small (abB, d.p.abActive == 0 ? "A" : "B", U ("A/B: zwischen zwei Ständen wechseln. Rechtsklick: kopieren, Lautstärke angleichen"), [this] { d.p.abSwitch(); });
        abB.setColour (juce::TextButton::buttonColourId, d.acc); abB.setColour (juce::TextButton::textColourOffId, theme::well);
        abB.onRight = [this] { abMenu(); };
    }
    struct RightButton : juce::TextButton
    {
        std::function<void()> onRight;
        void mouseDown (const juce::MouseEvent& e) override { if (e.mods.isPopupMenu()) { if (onRight) onRight(); return; } juce::TextButton::mouseDown (e); }
    };
    /** Knopf mit gezeichnetem Pfeil (Rueckgaengig / Wiederholen), unabhaengig von der Schrift */
    struct ArrowButton : juce::TextButton
    {
        bool forward = false;
        void paintButton (Graphics& g, bool over, bool down) override
        {
            getLookAndFeel().drawButtonBackground (g, *this, findColour (juce::TextButton::buttonColourId), over, down);
            const auto b = getLocalBounds().toFloat().reduced (8.0f, 5.0f);
            // Bogen oben herum, Pfeilspitze am Ende zeigt nach unten (wie die bekannten Rueckgaengig-Symbole)
            const float cx = b.getCentreX(), cy = b.getCentreY() + 2.5f, r = b.getHeight() * 0.42f;
            const float from = forward ? -1.6f : 1.6f, to = -from;
            Path p; p.addCentredArc (cx, cy, r, r, 0, from, to, true);
            g.setColour (theme::ink.withAlpha (isEnabled() ? 1.0f : 0.35f));
            g.strokePath (p, juce::PathStrokeType (1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            const float ex = cx + std::sin (to) * r, ey = cy - std::cos (to) * r;
            Path tip; tip.addTriangle (ex - 3.5f, ey - 1.0f, ex + 3.5f, ey - 1.0f, ex, ey + 4.0f);
            g.fillPath (tip);
        }
    };
    ArrowButton undoB, redoB; RightButton abB;
    void abMenu()
    {
        juce::PopupMenu m;
        m.addItem (1, U ("Aktuellen Stand nach ") + (d.p.abActive == 0 ? "B" : "A") + U (" kopieren"));
        m.addItem (2, U ("Lautstärke angleichen"), true, d.p.abMatch);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&abB), [sp = SafePointer<TopBar> (this)] (int r)
        { if (sp == nullptr) return; if (r == 1) sp->d.p.abCopy(); if (r == 2) { sp->d.p.abMatch = ! sp->d.p.abMatch; if (! sp->d.p.abMatch) sp->d.p.abTrim.store (1.0f); } });
    }
    Rectangle<int> modeArea() const { return { 136, 8, 300, 50 }; }
    Rectangle<int> pageArea() const { return { 444, 8, 390, 50 }; }
    Rectangle<int> auditionArea() const { return { 840, 10, 86, 30 }; }
    void resized() override
    {
        quality.setBounds (932, 9, 96, 28);
        undoB.setBounds (932, 40, 30, 22); redoB.setBounds (965, 40, 30, 22); abB.setBounds (998, 40, 30, 22);
        master.setBounds (getWidth() - 150, 0, 64, 66);
    }
    void paint (Graphics& g) override
    {
        // Neuer Look: Leiste mit Verlauf und Lichtlinie, Logo in Akzentfarbe
        const auto full = getLocalBounds().toFloat();
        g.setGradientFill (juce::ColourGradient (theme::well.withAlpha (0.75f), 0, 0, theme::well.withAlpha (0.25f), 0, full.getBottom(), false));
        g.fillRect (full);
        g.setGradientFill (juce::ColourGradient (d.acc.withAlpha (0.0f), 0, 0, d.acc.withAlpha (0.8f), full.getCentreX(), 0, false));
        g.fillRect (0.0f, full.getBottom() - 1.0f, full.getWidth() * 0.5f, 1.0f);
        g.setGradientFill (juce::ColourGradient (d.acc.withAlpha (0.8f), full.getCentreX(), 0, d.acc.withAlpha (0.0f), full.getRight(), 0, false));
        g.fillRect (full.getCentreX(), full.getBottom() - 1.0f, full.getWidth() * 0.5f, 1.0f);
        g.setGradientFill (juce::ColourGradient (theme::ink, 14, 0, d.acc, 136, 0, false));
        g.setFont (theme::font (22.0f, true));
        g.drawText ("TEKKFORGE", 14, 4, 122, 44, juce::Justification::centredLeft, false);
        {
            // Rechenzeit des Plugins am Block gemessen
            const float cpu = d.p.cpuLoad.load() * 100.0f;
            g.setColour (cpu > 60 ? theme::hot : theme::dim); g.setFont (theme::font (11.5f));
            g.drawText ("CPU " + String (juce::roundToInt (cpu)) + " %", 16, 44, 110, 14, juce::Justification::centredLeft, false);
        }

        // Modi als Pillen in einer gemeinsamen Schiene
        auto ma = modeArea(); const int w = ma.getWidth() / NUM_MODES;
        g.setColour (theme::well.withAlpha (0.8f)); g.fillRoundedRectangle (ma.toFloat().reduced (0, 6), 18.0f);
        for (int m = 0; m < NUM_MODES; ++m)
        {
            auto r = ma.removeFromLeft (w).reduced (4, 10).toFloat();
            const Colour c = theme::accent (m); const bool sel = m == d.mode;
            if (sel)
            {
                g.setColour (c.withAlpha (0.25f)); g.fillRoundedRectangle (r.expanded (3.0f), 16.0f);
                g.setGradientFill (juce::ColourGradient (c.brighter (0.15f), 0, r.getY(), c.darker (0.1f), 0, r.getBottom(), false));
                g.fillRoundedRectangle (r, 14.0f);
            }
            g.setColour (sel ? theme::well : c); g.setFont (theme::font (14.5f, true));
            g.drawText (U (modeName (m)), r, juce::Justification::centred, false);
        }
        static const char* pages[] = { "Synth", "Kick", "Sample", "FX", "EQ", "Matrix", "Guide", "Presets" };
        auto pa = pageArea(); const int pw = pa.getWidth() / 8;
        // Seiten als Reiter: aktive Seite hell mit leuchtendem Strich darunter
        for (int i = 0; i < 8; ++i)
        {
            auto r = pa.removeFromLeft (pw).reduced (2, 8).toFloat();
            const bool sel = pageOrder[i] == e.getPage();
            if (sel) { g.setColour (theme::plateHi.withAlpha (0.6f)); g.fillRoundedRectangle (r, 6.0f); }
            g.setColour (sel ? theme::ink : theme::dim); g.setFont (theme::font (13.5f, sel));
            g.drawFittedText (pages[i], r.toNearestInt().reduced (1, 0), juce::Justification::centred, 1, 0.8f);
            if (sel)
            {
                g.setColour (d.acc.withAlpha (0.3f)); g.fillRoundedRectangle (r.getX() + 6, r.getBottom() + 1.0f, r.getWidth() - 12, 5.0f, 2.5f);
                g.setColour (d.acc); g.fillRoundedRectangle (r.getX() + 8, r.getBottom() + 2.0f, r.getWidth() - 16, 3.0f, 1.5f);
            }
        }
        {
            auto r = auditionArea().toFloat();
            if (e.auditionOn) { g.setColour (d.acc.withAlpha (0.25f)); g.fillRoundedRectangle (r.expanded (2.0f), 16.0f); }
            g.setColour (e.auditionOn ? d.acc : theme::well); g.fillRoundedRectangle (r, 14.0f);
            g.setColour (e.auditionOn ? theme::well : theme::ink); g.setFont (theme::font (13.0f, e.auditionOn));
            g.drawText (U ("Vorhören"), r, juce::Justification::centred, false);
        }
        // Note und Frequenz fuer sauberes Stimmen
        const int note = d.p.lastNote.load();
        auto info = Rectangle<int> (1034, 8, getWidth() - 1034 - 152, 50);
        if (note >= 0)
        {
            const float tune = d.p.rawValue (modeParam (d.mode, M_TUNE)) + d.p.rawValue (modeParam (d.mode, M_FINE)) * 0.01f;
            float hz = 440.0f * std::pow (2.0f, ((float) note + tune - 69.0f) / 12.0f);
            if (d.mode == KICK && (int) d.p.rawValue (modeParam (KICK, Y (1, LY_KEY))) == 1) { while (hz >= 80.0f) hz *= 0.5f; while (hz < 40.0f) hz *= 2.0f; }   // so klingt der Bass wirklich
            g.setColour (theme::ink); g.setFont (theme::font (15.0f, true));
            g.drawText (noteName (note), info.removeFromTop (25), juce::Justification::bottomRight, false);
            g.setColour (theme::dim); g.setFont (theme::font (12.5f));
            g.drawText (String (hz, 1) + " Hz", info, juce::Justification::topRight, false);
        }
        // Pegel
        auto mb = Rectangle<float> ((float) getWidth() - 78.0f, 8.0f, 66.0f, 50.0f);
        for (int c = 0; c < 2; ++c)
        {
            auto lane = mb.removeFromTop (22.0f).reduced (0, 2); mb.removeFromTop (6.0f);
            const float pk = c == 0 ? peakL : peakR, db = 20.0f * std::log10 (pk + 1e-5f), n = juce::jlimit (0.0f, 1.0f, (db + 48.0f) / 48.0f);
            g.setColour (theme::well); g.fillRoundedRectangle (lane, 3.0f);
            g.setColour (pk >= 0.99f ? theme::hot : d.acc); g.fillRoundedRectangle (lane.withWidth (lane.getWidth() * n), 3.0f);
        }
    }
    void mouseDown (const juce::MouseEvent& ev) override
    {
        if (modeArea().contains (ev.getPosition()))
        {
            const int m = juce::jlimit (0, NUM_MODES - 1, (ev.x - modeArea().getX()) * NUM_MODES / modeArea().getWidth());
            PRef r { d.p.param (G_MODE) }; r.begin(); r.setReal ((float) m); r.end();
        }
        else if (pageArea().contains (ev.getPosition()))
            e.showPage (pageOrder[juce::jlimit (0, 7, (ev.x - pageArea().getX()) * 8 / pageArea().getWidth())]);
        else if (auditionArea().contains (ev.getPosition())) { e.auditionOn = ! e.auditionOn; repaint(); }
    }
    void tick() override
    {
        Ticking::tick();
        peakL = d.p.meterL.load(); peakR = d.p.meterR.load();
        const int n = d.p.lastNote.load();
        if (peakL != shownL || peakR != shownR || n != shownNote) { shownL = peakL; shownR = peakR; shownNote = n; repaint(); }
        undoB.setEnabled (d.p.canUndo()); redoB.setEnabled (d.p.canRedo());
        abB.setButtonText (d.p.abActive == 0 ? "A" : "B");
        if (++cpuTick % 15 == 0) repaint (0, 40, 136, 24);
    }
    int cpuTick = 0;
private:
    TekkforgeEditor& e; Ed& d; Strip quality; Knob master;
    float peakL = 0, peakR = 0, shownL = -1, shownR = -1; int shownNote = -2;
};

// ---------------- Live-Hintergrund -----------------------------------------
/** Bewegter Hintergrund des Designs. Rechnet in kleiner Aufloesung und wird weich hochskaliert. */
struct LiveBg
{
    static constexpr int W = 200, H = 150;
    juce::Image img { juce::Image::ARGB, W, H, true };
    tk::live::Skin skin; tk::live::Field fa, fb; tk::live::Motion motion;
    tk::LiveDef def; juce::uint32 key = 0; int seen = -1, frame = 0; float lastLevel = 0, slow = 0; juce::Random rng;
    bool on() const { return def.style != tk::live::OFF && def.amount > 0.001f; }
    bool moving() const { return on() && theme::liveFps > 0 && skin.reactive; }
    /** Liest das aktuelle Design. Felder werden nur neu gerechnet, wenn sich Stil oder Startwert aendern. */
    void sync()
    {
        if (seen == theme::version) return;
        seen = theme::version; def = theme::pal.live;
        const auto& c = theme::pal.c;
        skin = tk::live::makeSkin (def.style, c[0], c[1], c[11], c[8], c[7], def.seed);
        skin.speed *= def.speed;
        const juce::uint32 k = (juce::uint32) def.style * 7919u + (juce::uint32) def.seed;
        if (k != key || fa.w == 0) { key = k; fa = tk::live::makeField (skin, W, H, 0); fb = skin.reactive ? tk::live::makeField (skin, W, H, 1) : fa; }
        draw();
    }
    void draw()
    {
        if (! on()) return;
        std::vector<juce::uint32> px ((size_t) (W * H));
        tk::live::Motion still; still.time = motion.time;
        tk::live::render (skin, fa, fb, moving() ? motion : still, def.react, px.data());
        const juce::uint32 base = theme::pal.c[0];
        juce::Image::BitmapData bd (img, juce::Image::BitmapData::writeOnly);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
            {
                const juce::uint32 v = tk::live::mixCol (base, px[(size_t) (y * W + x)], def.amount);
                reinterpret_cast<juce::PixelARGB*> (bd.getPixelPointer (x, y))->setARGB (255, (juce::uint8) (v >> 16), (juce::uint8) (v >> 8), (juce::uint8) v);
            }
    }
    /** Ein Schritt bei 30 Bildern je Sekunde. true = neu zeichnen. */
    bool step (float level)
    {
        if (! moving()) return false;
        const float dt = 1.0f / 30.0f;
        motion.time += dt;
        // Kick erkennen: Pegel springt deutlich ueber den langsamen Mittelwert
        slow += (level - slow) * 0.08f;
        if (level > slow * 1.6f + 0.08f && level > lastLevel + 0.05f && motion.pulse < 0.5f)
        {
            motion.pulse = 1.0f;
            for (auto& w : motion.waves) if (w.age >= 1.0f) { w = { rng.nextFloat() * 260.0f - 130.0f, rng.nextFloat() * 160.0f - 80.0f, 0.0f }; break; }
        }
        lastLevel = level;
        motion.level += (juce::jmin (1.0f, level) - motion.level) * 0.2f;
        motion.pulse *= 0.86f;
        for (auto& w : motion.waves) if (w.age < 1.0f) w.age = juce::jmin (1.0f, w.age + dt * 0.9f);
        if (theme::liveFps < 30 && (++frame & 1)) return false;
        draw();
        return true;
    }
    void paint (Graphics& g, Rectangle<float> area)
    {
        if (! on()) return;
        g.setImageResamplingQuality (Graphics::mediumResamplingQuality);
        g.drawImage (img, area);
        if (skin.stars)
        {
            // Sterne wie bei Dark Matter: funkeln, leuchten mit der Kick auf
            juce::Random r (def.seed * 31 + 5);
            for (int i = 0; i < 90; ++i)
            {
                const float x = area.getX() + r.nextFloat() * area.getWidth(), y = area.getY() + r.nextFloat() * area.getHeight(), sz = 1.0f + r.nextFloat() * 2.2f, ph = r.nextFloat() * 6.28f;
                const float a = juce::jlimit (0.0f, 1.0f, (0.25f + 0.3f * std::sin (motion.time * 1.7f + ph) + def.react * (0.4f * motion.level + 0.6f * motion.pulse)) * def.amount);
                g.setColour (Colour (0xffffffff).withAlpha (a)); g.fillEllipse (x, y, sz, sz);
            }
        }
    }
};

// ---------------- Hauptfenster ---------------------------------------------
TekkforgeEditor::TekkforgeEditor (TekkforgeProcessor& p) : AudioProcessorEditor (p), proc (p)
{
    theme::loadChoice();
    look = std::make_unique<TkLook>();
    setLookAndFeel (look.get());
    juce::LookAndFeel::setDefaultLookAndFeel (look.get());
    preview = std::make_unique<Preview> (p);
    keys = std::make_unique<juce::MidiKeyboardComponent> (p.keyboard, juce::MidiKeyboardComponent::horizontalKeyboard);
    keys->setAvailableRange (24, 96);
    keys->setKeyWidth (29.0f);
    addAndMakeVisible (*keys);
    update = std::make_unique<tk::UpdateBanner> ("brucknerjulian55-netizen/tekkforge", JucePlugin_VersionString);
    update->fill = [this] { return theme::accent ((int) proc.rawValue (G_MODE)); };
    update->text = [] { return theme::well; };
    addChildComponent (*update);
    live = std::make_unique<LiveBg>();
    setSize (juce::roundToInt (1280.0f * theme::uiScale), juce::roundToInt (960.0f * theme::uiScale));
    setWantsKeyboardFocus (true);
    rebuild();
    startTimerHz (30);
}
TekkforgeEditor::~TekkforgeEditor()
{
    stopTimer();
    top.reset(); page.reset(); live.reset();
    juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
    setLookAndFeel (nullptr);
}

void TekkforgeEditor::rebuild()
{
    const int mode = (int) proc.rawValue (G_MODE);
    lastMode = mode;
    page.reset(); top.reset();
    lastTheme = theme::version; lastSample = proc.sampleVersion.load(); lastPreviewNote = -1;
    keys->setColour (juce::MidiKeyboardComponent::whiteNoteColourId, theme::plateHi);
    keys->setColour (juce::MidiKeyboardComponent::blackNoteColourId, theme::well.getBrightness() > 0.5f ? theme::ink : theme::well);   // helles Design: dunkle Tasten
    keys->setColour (juce::MidiKeyboardComponent::keySeparatorLineColourId, theme::plate);
    keys->setColour (juce::MidiKeyboardComponent::textLabelColourId, theme::dim);
    keys->setColour (juce::MidiKeyboardComponent::keyDownOverlayColourId, theme::accent (mode));
    keys->setColour (juce::MidiKeyboardComponent::mouseOverKeyOverlayColourId, theme::accent (mode).withAlpha (0.3f));
    proc.fxProbe.slot.store (-1);          // die FX-Seite setzt es wieder, wenn sie offen ist
    ctx.reset (new Ed { *this, proc, mode, theme::accent (mode) });
    live->sync();
    look->accent = ctx->acc; look->refresh();
    auto& d = *ctx;

    top = std::make_unique<TopBar> (*this, d);
    addAndMakeVisible (*top);

    auto* pv = preview.get();
    auto waveSrc = [pv] (std::vector<float>& lo, std::vector<float>& hi, float& len)
    {
        std::lock_guard<std::mutex> l (pv->m);
        lo = pv->waveLo; hi = pv->waveHi; len = pv->duration;
        return pv->version.load();
    };
    auto specSrc = [pv] (std::vector<float>& s) { std::lock_guard<std::mutex> l (pv->m); s = pv->staticSpec; };

    switch (pageIndex)
    {
        case 1:  page = std::make_unique<SamplePage> (d); break;
        case 2:  page = std::make_unique<FxPage> (d); break;
        case 3:  page = std::make_unique<ModPage> (d); break;
        case 4:  page = std::make_unique<GuidePage> (d, specSrc); break;
        case 5:  page = std::make_unique<PresetsPage> (d); break;
        case 6:  page = std::make_unique<EqPage> (d); break;
        case 7:  page = std::make_unique<KickPage> (d, waveSrc); break;
        case 8:  page = std::make_unique<DesignerPage> (d); break;
        default: page = std::make_unique<SynthPage> (d, waveSrc, specSrc); break;
    }
    addAndMakeVisible (*page);
    update->toFront (false);
    resized();
    repaint();
}

void TekkforgeEditor::selectTheme (int i) { theme::apply (i); rebuild(); }
void TekkforgeEditor::requestRebuild() { juce::MessageManager::callAsync ([sp = juce::Component::SafePointer<TekkforgeEditor> (this)] { if (sp != nullptr) sp->rebuild(); }); }
void TekkforgeEditor::showPage (int p) { pageIndex = p; requestRebuild(); }

void TekkforgeEditor::paint (Graphics& g)
{
    g.fillAll (theme::plate);
    live->paint (g, getLocalBounds().toFloat());
}

bool TekkforgeEditor::keyPressed (const juce::KeyPress& k)
{
    if (k == juce::KeyPress ('z', juce::ModifierKeys::commandModifier, 0)) { proc.undo(); return true; }
    if (k == juce::KeyPress ('y', juce::ModifierKeys::commandModifier, 0) || k == juce::KeyPress ('z', juce::ModifierKeys::commandModifier | juce::ModifierKeys::shiftModifier, 0)) { proc.redo(); return true; }
    return false;
}
void TekkforgeEditor::applyScale()
{
    setSize (juce::roundToInt (1280.0f * theme::uiScale), juce::roundToInt (960.0f * theme::uiScale));
    resized();
}
void TekkforgeEditor::resized()
{
    // Alles wird in 1280 x 960 angeordnet und dann als Ganzes skaliert
    auto b = Rectangle<int> (0, 0, 1280, 960);
    if (top != nullptr) top->setBounds (b.removeFromTop (66));
    keys->setBounds (b.removeFromBottom (72).reduced (10, 0).withTrimmedBottom (8));
    if (update != nullptr) update->setBounds (840, 45, 86, 17);
    if (page != nullptr) page->setBounds (b.reduced (10, 4));
    const auto t = juce::AffineTransform::scale (theme::uiScale);
    for (auto* c : getChildren()) c->setTransform (t);
}

void TekkforgeEditor::filesDropped (const juce::StringArray& files, int x, int y)
{
    if (files.isEmpty()) return;
    // Wird die Datei auf einem Oszillator abgelegt, landet sie genau dort
    int osc = sampleOsc;
    for (auto* c = getComponentAt (x, y); c != nullptr; c = c->getParentComponent())
        if (auto* p = dynamic_cast<Panel*> (c); p != nullptr && p->oscIndex >= 0) { osc = p->oscIndex; break; }
    loadSampleFile (juce::File (files[0]), osc);
}

void TekkforgeEditor::loadSampleFile (const juce::File& file, int osc)
{
    const int mode = (int) proc.rawValue (G_MODE);
    String msg;
    if (proc.loadSample (mode, osc, file, msg))
    {
        const auto set = [this, mode] (int p, float real)
        {
            auto* x = proc.param (modeParam (mode, p));
            x->beginChangeGesture(); x->setValueNotifyingHost (x->convertTo0to1 (real)); x->endChangeGesture();
        };
        set (Y (osc, LY_SRC), 1.0f);
        set (Y (osc, LY_MUTE), 0.0f);
        if (proc.rawValue (modeParam (mode, Y (osc, LY_LVL))) <= 0.0f) set (Y (osc, LY_LVL), 1.0f);
        status = msg.isNotEmpty() ? msg : U ("Sample geladen. Es läuft auf dieser Ebene, die anderen bleiben aktiv.");
    }
    else status = msg;
    sampleOsc = osc;
    requestRebuild();
}

void TekkforgeEditor::chooseSample (int osc)
{
    chooser = std::make_unique<juce::FileChooser> (U ("Sample laden"), juce::File(), "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [sp = SafePointer<TekkforgeEditor> (this), osc] (const juce::FileChooser& c)
                          { if (sp != nullptr && c.getResult().existsAsFile()) sp->loadSampleFile (c.getResult(), osc); });
}

void TekkforgeEditor::askRenderSound()
{
    const int mode = (int) proc.rawValue (G_MODE), last = proc.lastNote.load();
    const int note = last >= 0 ? last : (modeIsMono (mode) ? 29 : 60);
    auto* w = new juce::AlertWindow (U ("Sound fertig rendern"),
        U ("Der aktuelle Sound wird mit allen Effekten auf Note ") + noteName (note) + U (" in ein Sample gerechnet. "
           "Danach steht das ganze Plugin wieder auf Standard und nur dieses Sample bleibt im Modus ") + U (modeName (mode)) + U (".\n\n"
           "Einstellungen und die anderen Modi sind dann weg. Möchtest du vorher ein Preset speichern?"),
        juce::MessageBoxIconType::QuestionIcon, this);
    w->addTextEditor ("name", proc.currentPreset.isNotEmpty() ? proc.currentPreset : U (modeName (mode)) + " " + noteName (note), U ("Presetname"));
    w->addButton (U ("Speichern und rendern"), 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton (U ("Ohne Speichern rendern"), 2);
    w->addButton (U ("Abbrechen"), 0, juce::KeyPress (juce::KeyPress::escapeKey));
    w->enterModalState (true, juce::ModalCallbackFunction::create ([sp = SafePointer<TekkforgeEditor> (this), w, mode, note] (int choice)
    {
        std::unique_ptr<juce::AlertWindow> owner (w);
        if (sp == nullptr || choice == 0) return;
        auto& pr = sp->proc;
        String msg;
        auto data = pr.renderSound (note, msg);    // zuerst rendern: scheitert es, bleibt alles unveraendert
        if (data == nullptr) { sp->status = msg; sp->requestRebuild(); return; }
        if (choice == 1)
        {
            const auto base = juce::File::createLegalFileName (w->getTextEditorContents ("name").trim());
            if (base.isEmpty()) { sp->status = U ("Gib dem Preset einen Namen. Es wurde nichts geändert."); sp->requestRebuild(); return; }
            const auto file = pr.presetFolder().getChildFile (base + ".tkf").getNonexistentSibling (false);
            if (! pr.savePresetFile (file)) { sp->status = U ("Speichern ist fehlgeschlagen. Es wurde nichts geändert."); sp->requestRebuild(); return; }
        }
        const auto seconds = (float) data->length() / data->rate;
        pr.applyRendered (std::move (data), mode, note);
        sp->sampleOsc = 0;
        sp->status = U ("Fertig gerendert: ") + String (seconds, 2) + U (" s. Das Plugin steht auf Standard.");
        sp->showPage (1);
    }), false);
}

void TekkforgeEditor::chooseExport()
{
    chooser = std::make_unique<juce::FileChooser> (U ("Preset exportieren"), juce::File::getSpecialLocation (juce::File::userDocumentsDirectory), "*.tkf");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                          [sp = SafePointer<TekkforgeEditor> (this)] (const juce::FileChooser& c)
    {
        if (sp == nullptr || c.getResult() == juce::File()) return;
        const auto file = c.getResult().withFileExtension ("tkf");
        sp->status = sp->proc.savePresetFile (file) ? U ("Exportiert: ") + file.getFileName() : U ("Export ist fehlgeschlagen.");
        sp->requestRebuild();
    });
}

void TekkforgeEditor::chooseImport()
{
    chooser = std::make_unique<juce::FileChooser> (U ("Preset importieren"), juce::File::getSpecialLocation (juce::File::userDocumentsDirectory), "*.tkf");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [sp = SafePointer<TekkforgeEditor> (this)] (const juce::FileChooser& c)
    {
        if (sp == nullptr || ! c.getResult().existsAsFile()) return;
        // Kopie in die interne Liste, damit das Preset dort dauerhaft auftaucht
        const auto target = sp->proc.presetFolder().getChildFile (c.getResult().getFileName());
        if (target != c.getResult()) c.getResult().copyFileTo (target);
        sp->status = sp->proc.loadPresetFile (target) ? U ("Importiert: ") + target.getFileNameWithoutExtension() : U ("Diese Datei ist kein Tekkforge-Preset.");
        sp->requestRebuild();
    });
}

void TekkforgeEditor::timerCallback()
{
    const int mode = (int) proc.rawValue (G_MODE);
    // Im Designer wird nicht neu gebaut, sonst verschwindet der Farbwaehler unter der Maus. Dort wird nur neu gezeichnet.
    if (theme::version != lastTheme && pageIndex == 8)
    {
        lastTheme = theme::version; ctx->acc = theme::accent (mode); look->accent = ctx->acc; look->refresh(); live->sync(); repaint();
    }
    if (mode != lastMode || theme::version != lastTheme || proc.sampleVersion.load() != lastSample) { rebuild(); return; }
    if (const int cv = proc.ccVersion.load(); cv != lastCc) { if (lastCc >= 0) proc.saveCcMap(); lastCc = cv; }
    // Live-Hintergrund: Zeit, Puls bei der Kick, Ringwellen
    if (live->step (juce::jmax (proc.meterL.load(), proc.meterR.load()))) repaint();
    if (const int fv = proc.fxVersion.load(); fv != lastFx) { lastFx = fv; if (pageIndex == 2) { rebuild(); return; } }

    float now[NUM_PARAMS]; proc.snapshot (now);
    bool changed = false;
    bool soundChanged = false;
    for (int i = 0; i < NUM_PARAMS; ++i)
        if (now[i] != lastValues[i])
        {
            changed = true; lastValues[i] = now[i];
            if ((i >= MODE_BASE && i < LFO_BASE) || i >= EQ_BASE) soundChanged = true;
        }
    // Vorhoeren: kurz nach dem Drehen die Note anspielen, damit man jede Aenderung hoert
    const auto nowMs = juce::Time::getMillisecondCounter();
    if (soundChanged && lastPreviewNote >= 0) { auditionDue = true; auditionAt = nowMs + 120; }
    if (auditionDue && nowMs >= auditionAt) { auditionDue = false; if (auditionOn) proc.auditionNow.store (true); }
    const int defaultNote = modeIsMono (mode) ? 29 : 60;
    const int ln = proc.lastNote.load(), note = ln >= 0 ? ln : defaultNote;
    if (changed || note != lastPreviewNote) { lastPreviewNote = note; preview->request (now, note); }

    if (auto* t = dynamic_cast<Ticking*> (page.get())) t->tick();
    if (top != nullptr) top->tick();
}
