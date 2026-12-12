#pragma once
#include "PluginProcessor.h"
#include "ui/UpdateCheck.h"

class TopBar;
class TkLook;

class TekkforgeEditor : public juce::AudioProcessorEditor, public juce::DragAndDropContainer,
                        public juce::FileDragAndDropTarget, private juce::Timer
{
public:
    explicit TekkforgeEditor (TekkforgeProcessor&);
    ~TekkforgeEditor() override;
    void paint (juce::Graphics&) override;
    void resized() override;

    void showPage (int page);
    int getPage() const { return pageIndex; }
    TekkforgeProcessor& proc;

    int selectedSlot = 0;
    void rebuild();
    void requestRebuild();
    void tickNow() { timerCallback(); }
    void selectTheme (int i);      // fuer Tests und Presets
    bool keyPressed (const juce::KeyPress&) override;
    void applyScale();

    bool isInterestedInFileDrag (const juce::StringArray&) override { return true; }
    void filesDropped (const juce::StringArray&, int, int) override;
    void loadSampleFile (const juce::File&, int osc);
    void chooseSample (int osc);
    void chooseExport();
    void chooseImport();
    void askRenderSound();
    juce::String status;     // Hinweistext auf den Seiten Sample und Presets
    int specMode = 0, sampleView = 0, guideView = 0, recipe = 0, sampleOsc = 0, fxScope = 0, envTab = 0, lfoTab = 0, layerTab = 1, eqScope = 0, eqBand = 0, eqRange = 0, fxBand = 0, kickLayer = 0, designSlot = 11, presetFilter = 0, randLock = 0;
    juce::String presetSearch; juce::StringArray presetTags;
    float phaseResult = -2.0f;      // letzter Phasen-Check, -2 = noch keiner
    struct KickStats { float punch = 0, sub = 0, click = 0, length = 0, tailHz = 0; };
    int songKey = -1;
    bool fxBrowser = false; int fxBrowserReplace = -1;
    juce::String kickInfo;          // Tonart fuer den Stimmungs-Check: 0..11 Dur, 12..23 Moll, -1 = keine
    KickStats kickStats();
    bool auditionOn = true;   // gemerkte Ansichten

private:
    void timerCallback() override;

    std::unique_ptr<TkLook> look;
    std::unique_ptr<TopBar> top;
    std::unique_ptr<juce::Component> page;
    std::unique_ptr<juce::FileChooser> chooser;
    std::unique_ptr<juce::MidiKeyboardComponent> keys;
    std::unique_ptr<tk::UpdateBanner> update;
    struct Preview;
    std::unique_ptr<struct Ed> ctx;
    float lastValues[tk::NUM_PARAMS] {};
    int lastPreviewNote = -1;
    bool auditionDue = false; juce::uint32 auditionAt = 0;
    std::unique_ptr<Preview> preview;
    std::unique_ptr<struct LiveBg> live;
    int pageIndex = 0, lastFx = -1, lastCc = -1, lastMode = -1, lastSample = -1, lastTheme = -1;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TekkforgeEditor)
};
