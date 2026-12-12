#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>
#include "dsp/Engine.h"

class TekkforgeProcessor : public juce::AudioProcessor, private juce::AsyncUpdater, private juce::AudioProcessorParameter::Listener
{
public:
    /** Bei einem Sample mit "Sample Laenge: Ganz" Laenge/Sustain gedreht: auf Huellkurve umschalten */
    struct FreeSwitch : juce::AsyncUpdater { std::function<void()> fn; void handleAsyncUpdate() override { if (fn) fn(); } } freeSwitch;
    TekkforgeProcessor();
    ~TekkforgeProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& l) const override
    {
        const auto in = l.getChannelSet (true, 0);
        return l.getMainOutputChannelSet() == juce::AudioChannelSet::stereo()
            && (in.isDisabled() || in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo());
    }
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "Tekkforge"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 2.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return "Tekkforge"; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    juce::AudioProcessorValueTreeState apvts;
    juce::MidiKeyboardState keyboard;
    tk::Curves curves;
    std::array<std::atomic<float>, tk::NUM_PARAMS> modView;
    tk::Engine engine;

    // Daten fuer die Anzeigen
    static constexpr int SCOPE = 8192;
    std::array<std::atomic<float>, SCOPE> scope;
    std::atomic<int> scopeWrite { 0 };
    std::atomic<float> meterL { 0 }, meterR { 0 };
    std::atomic<int> lastNote { -1 };
    double currentSampleRate() const { return baseRate; }

    juce::RangedAudioParameter* param (int i) const { return ptrs[(size_t) i]; }
    float rawValue (int i) const { return raw[(size_t) i]->load (std::memory_order_relaxed); }
    void snapshot (float* out) const { for (int i = 0; i < tk::NUM_PARAMS; ++i) out[i] = rawValue (i); }
    void shapeLane (int lane, int shape);

    // Samples: je Modus und Oszillator; werden beim Speichern eingebettet
    std::atomic<const tk::SampleData*> samples[tk::NUM_MODES * tk::NUM_LAYERS];
    std::atomic<int> sampleVersion { 0 };
    bool loadSample (int mode, int osc, const juce::File&, juce::String& message);
    void clearSample (int mode, int osc);

    // Presets
    juce::File presetFolder() const;
    juce::Array<juce::File> listPresets() const;
    bool savePresetFile (const juce::File&);
    bool loadPresetFile (const juce::File&);
    void resetToDefaults();

    /** Rechnet den aktuellen Sound komplett in ein Sample. Aendert noch nichts am Plugin. */
    std::unique_ptr<tk::SampleData> renderSound (int note, juce::String& message);
    /** Setzt alles auf Standard und laesst nur das gerenderte Sample im aktuellen Modus uebrig. */
    void applyRendered (std::unique_ptr<tk::SampleData>, int mode, int note);
    std::atomic<double> lastBpm { 170.0 };
    std::atomic<bool> auditionNow { false };   // spielt die letzte Note kurz an
    juce::String currentPreset;

    // FX-Kette: je Position der Slot, der dort laeuft. Leere Slots stehen hinten.
    std::array<std::atomic<int>, tk::NUM_SLOTS> fxOrder;
    tk::FxCurves fxCurves;
    tk::FxProbe fxProbe;                                   // Live-Daten des gerade sichtbaren Effekts
    std::array<std::atomic<int>, tk::NUM_SLOTS> fxBranch;          // Zweig je Slot (0 = A, 1 = B parallel)
    std::array<std::atomic<float>, tk::NUM_FX_SCOPES> branchMix;   // Mischung der Zweige je Bereich                                 // gezeichnete Kurven (Waveshaper, Sidechain), wandern mit ins Preset
    void resetFxCurve (int slot, int type);

    // Kick-Seite: gezeichnete Huellkurven, Kickbass-Rolle, Phasen-Check
    tk::EnvShapes envShapes;
    tk::RollSettings roll;
    std::atomic<int> kickVersion { 0 };

    // Rueckgaengig fuer alles: Zustand nach jeder Bedienung, ohne Samples (die bleiben)
    void markChanged();                                    // nach Aenderungen ohne Regler (Kette, Kurven)
    bool undo(), redo();
    bool canUndo() const { return ! undoStack.empty(); }
    bool canRedo() const { return ! redoStack.empty(); }
    std::atomic<int> undoVersion { 0 };

    // A/B-Vergleich
    int abActive = 0;                                      // 0 = A, 1 = B
    bool abMatch = true;                                   // Lautstaerke angleichen
    void abSwitch();
    void abCopy();                                         // aktuellen Stand in den anderen Platz
    std::atomic<float> abTrim { 1.0f };

    // MIDI-Learn: Regler am Controller (CC) steuert einen Parameter, gilt in allen Projekten
    std::array<std::atomic<int>, 128> ccMap;               // Parameter je CC, -1 = frei
    std::atomic<int> learnTarget { -1 };                   // wartet auf den naechsten CC
    std::atomic<int> ccVersion { 0 };
    int ccFor (int param) const { for (int c = 0; c < 128; ++c) if (ccMap[(size_t) c].load() == param) return c; return -1; }
    void clearCc (int param) { for (auto& c : ccMap) if (c.load() == param) c.store (-1); saveCcMap(); ++ccVersion; }
    void saveCcMap();
    void loadCcMap();

    // Vorschau aus dem Preset-Browser: fertig gerenderter Klang, der einmal abgespielt wird
    void playPreview (std::shared_ptr<const tk::SampleData> s) { std::atomic_store (&pvData, std::move (s)); pvPos.store (0); }
    std::shared_ptr<const tk::SampleData> pvData; std::atomic<int> pvPos { 0 };

    // FX-Ketten als Datei
    bool saveChain (int scope, const juce::File&);
    bool loadChain (int scope, const juce::File&);
    juce::File chainFolder() const;

    // Zufall mit Sperren: Bit je Gruppe gesetzt = gesperrt
    enum RandGroup { RG_SOURCE = 0, RG_ENV, RG_PITCH, RG_FILTER, RG_DRIVE, RG_FX, RG_LAYER0, RG_LAYER1, RG_LAYER2, RG_COUNT };
    void randomize (int lockMask);

    // Pegel je Effekt: was am Ausgang anliegt und wie viel lauter oder leiser er macht
    std::array<std::atomic<float>, tk::NUM_SLOTS> slotOut, slotGain;

    // Leistung
    std::atomic<float> cpuLoad { 0 };                      // Anteil der verfuegbaren Zeit, 0..1
    std::array<std::atomic<float>, tk::NUM_SLOTS> slotLoad;
    /** Setzt die Kurve so, dass sie genau wie die klassischen Regler klingt (Startpunkt beim Umschalten) */
    void shapeFromClassic (int mode, int layer, int which);
    void resetEnvShapes();
    /** Korrelation von Topkick und Bass unter 200 Hz in den ersten 60 ms: unter 0 loeschen sie sich teilweise aus */
    float phaseCheck (int mode, int a, int b);
    void resetFxOrder();
    int fxSlotAt (int pos) const { return fxOrder[(size_t) pos].load (std::memory_order_relaxed); }
    int fxPosition (int slot) const;                       // Position in der Kette, ab 0 innerhalb des Bereichs
    std::vector<int> fxChain (int scope) const;
    void applyFxPreset (int slot, int type, int index);    // Werks-Preset: alle Regler auf Standard, dann die Werte des Presets            // benutzte Slots in Kettenreihenfolge
    void moveFx (int slot, int toIndex);                   // toIndex = Platz unter den benutzten Slots
    int addFx (int scope, int type, int atIndex = -1);     // -1 wenn kein Slot frei ist
    void setFxType (int slot, int type);                   // setzt die Regler auf die Startwerte des Effekts
    void removeFx (int slot);
    int duplicateFx (int slot);
    void disconnectTargets (int first, int last);          // loest Modulationen auf Parameter in [first, last]
    std::atomic<int> fxVersion { 0 };                      // aendert sich mit der Kette, damit die Oberflaeche neu baut

    // gezogene Modulationen
    void connect (int source, int target);
    void disconnect (int slot);
    juce::String targetName (int index) const;

private:
    void handleAsyncUpdate() override;
    void parameterValueChanged (int index, float) override;
    std::array<std::atomic<bool>, tk::NUM_MODES * tk::NUM_LAYERS> wantEnvelope {};
    void parameterGestureChanged (int, bool starting) override { if (! starting) markChanged(); }
    juce::MemoryBlock undoState();
    void loadUndoState (const juce::MemoryBlock&);
    std::vector<juce::MemoryBlock> undoStack, redoStack;
    juce::MemoryBlock undoCurrent, abSlot[2];
    float abRms[2] { 0, 0 };
    float measureRms();
    bool restoring = false;
    struct UndoTrigger : juce::AsyncUpdater { std::function<void()> fn; void handleAsyncUpdate() override { if (fn) fn(); } } undoTrigger;
    void takeUndo();
    juce::AudioProcessorValueTreeState::ParameterLayout makeLayout();
    void applyQuality (int q);
    void installSample (int slot, std::unique_ptr<tk::SampleData>);
    std::unique_ptr<juce::XmlElement> stateToXml();
    void stateFromXml (const juce::XmlElement&);

    juce::AudioFormatManager formats;
    std::vector<std::unique_ptr<tk::SampleData>> liveSamples;     // aktuell benutzte Samples
    struct Old { std::unique_ptr<tk::SampleData> data; juce::uint32 when; };
    std::vector<Old> oldSamples;                                  // erst spaeter loeschen, der Audio-Thread koennte noch lesen

    std::array<std::atomic<float>*, tk::NUM_PARAMS> raw {};
    std::array<juce::RangedAudioParameter*, tk::NUM_PARAMS> ptrs {};
    std::unique_ptr<juce::dsp::Oversampling<float>> os[3];
    juce::AudioBuffer<float> work;
    float values[tk::NUM_PARAMS] {};
    double baseRate = 44100;
    int auditionLeft = 0, auditionNote = 29;
    int quality = -1, maxBlock = 512;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TekkforgeProcessor)
};
