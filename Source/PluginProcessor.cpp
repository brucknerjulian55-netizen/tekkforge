#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <set>
using namespace tk;

static juce::String toJ (const std::string& s) { return juce::String::fromUTF8 (s.c_str()); }

static juce::String prettyValue (float v, const juce::String& unit)
{
    const float a = std::fabs (v);
    if (unit == "Hz" && a >= 1000.0f) return juce::String (v / 1000.0f, 2) + " kHz";
    if (unit == "ms" && a >= 1000.0f) return juce::String (v / 1000.0f, 2) + " s";
    if (unit.isEmpty()) return juce::String (v, 2);
    return juce::String (v, a >= 100.0f ? 0 : 1) + " " + unit;
}

juce::AudioProcessorValueTreeState::ParameterLayout TekkforgeProcessor::makeLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    tk::WavetableBank::get().addUser();
    const auto& table = params();
    for (int i = 0; i < NUM_PARAMS; ++i)
    {
        const auto& d = table[(size_t) i];
        const juce::ParameterID id { toJ (d.id), 1 };
        if (d.kind == CHOICE)
        {
            juce::StringArray items;
            for (auto& c : d.choices) items.add (toJ (c));
            layout.add (std::make_unique<juce::AudioParameterChoice> (id, toJ (d.name), items, (int) d.def));
        }
        else if (d.kind == INT)
        {
            auto attr = juce::AudioParameterIntAttributes().withStringFromValueFunction ([this] (int v, int) { return targetName (v); });
            layout.add (std::make_unique<juce::AudioParameterInt> (id, toJ (d.name), (int) d.min, (int) d.max, (int) d.def, attr));
        }
        else
        {
            // FX-Regler zeigen in FL Studio den echten Namen und Wert des gerade geladenen Effekts
            const bool isFx = i >= slotParam (0, S_P1) && i < LFO_BASE && (i - SLOT_BASE) % S_COUNT >= S_P1;
            const int slot = (i - SLOT_BASE) / S_COUNT, k = (i - SLOT_BASE) % S_COUNT - S_P1;
            const juce::String unit = toJ (d.unit);
            auto attr = juce::AudioParameterFloatAttributes().withStringFromValueFunction ([=] (float v, int)
            {
                if (isFx && raw[(size_t) slotParam (slot, S_TYPE)] != nullptr)
                {
                    const auto& p = fxInfo ((int) rawValue (slotParam (slot, S_TYPE)))[k];
                    if (p.label[0] == 0) return juce::String ("-");
                    const float real = fxReal (p, v);
                    if (p.items != nullptr)
                        return juce::StringArray::fromTokens (p.items, "|", "")[(int) (real - p.min)];
                    return juce::String::fromUTF8 (p.label) + " " + prettyValue (real, p.unit);
                }
                return prettyValue (v, unit);
            });
            layout.add (std::make_unique<juce::AudioParameterFloat> (id, toJ (d.name),
                juce::NormalisableRange<float> (d.min, d.max, 0.0f, d.skew), d.def, attr));
        }
    }
    return layout;
}

TekkforgeProcessor::TekkforgeProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)
                                       .withInput ("Sidechain", juce::AudioChannelSet::stereo(), false)),
      apvts (*this, nullptr, "TEKKFORGE", makeLayout())
{
    tk::WavetableBank::get().addUser();
    const auto& table = params();
    for (int i = 0; i < NUM_PARAMS; ++i)
    {
        const auto id = toJ (table[(size_t) i].id);
        raw[(size_t) i] = apvts.getRawParameterValue (id);
        ptrs[(size_t) i] = apvts.getParameter (id);
    }
    for (auto& m : modView) m.store (0.0f);
    for (auto& s : scope) s.store (0.0f);
    for (int l = 0; l < NUM_LFOS; ++l) shapeLane (l, 3);
    resetFxOrder();
    for (int sl = 0; sl < NUM_SLOTS; ++sl) resetFxCurve (sl, FX_OFF);
    for (auto& x : slotLoad) x.store (0);
    resetEnvShapes();
    for (auto& x : slotOut) x.store (0);
    for (auto& x : slotGain) x.store (0);
    for (auto& c : ccMap) c.store (-1);
    loadCcMap();
    for (auto* prm : getParameters()) prm->addListener (this);
    freeSwitch.fn = [this]
    {
        for (int i = 0; i < NUM_MODES * NUM_LAYERS; ++i)
            if (wantEnvelope[(size_t) i].exchange (false))
            {
                auto* p = param (modeParam (i / NUM_LAYERS, Y (i % NUM_LAYERS, LY_FREE)));
                p->beginChangeGesture(); p->setValueNotifyingHost (0.0f); p->endChangeGesture();
            }
    };
    undoTrigger.fn = [this] { takeUndo(); };
    engine.fxOrder = fxOrder.data();
    engine.fxCurves = &fxCurves;
    engine.envShapes = &envShapes; engine.roll = &roll; engine.probe = &fxProbe; engine.fxBranch = fxBranch.data(); engine.branchMix = branchMix.data();
    engine.curves = &curves;
    engine.modView = &modView;
    engine.samples = samples;
    for (auto& s : samples) s.store (nullptr);
    liveSamples.resize (NUM_MODES * NUM_LAYERS);
    formats.registerBasicFormats();
}
TekkforgeProcessor::~TekkforgeProcessor() { cancelPendingUpdate(); tk::WavetableBank::get().removeUser(); }

void TekkforgeProcessor::installSample (int slot, std::unique_ptr<SampleData> data)
{
    const auto now = juce::Time::getMillisecondCounter();
    oldSamples.erase (std::remove_if (oldSamples.begin(), oldSamples.end(), [now] (const Old& o) { return now - o.when > 5000; }), oldSamples.end());
    samples[slot].store (data.get(), std::memory_order_release);
    if (liveSamples[(size_t) slot] != nullptr) oldSamples.push_back ({ std::move (liveSamples[(size_t) slot]), now });
    liveSamples[(size_t) slot] = std::move (data);
    ++sampleVersion;
}
void TekkforgeProcessor::clearSample (int mode, int osc) { installSample (sampleSlot (mode, osc), nullptr); }

bool TekkforgeProcessor::loadSample (int mode, int osc, const juce::File& file, juce::String& message)
{
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    if (reader == nullptr) { message = juce::String::fromUTF8 ("Diese Datei lässt sich nicht lesen. Nimm WAV, AIFF, FLAC oder OGG."); return false; }
    constexpr double maxSeconds = 30.0;
    const auto total = (int) juce::jmin (reader->lengthInSamples, (juce::int64) (reader->sampleRate * maxSeconds));
    juce::AudioBuffer<float> b (2, total);
    reader->read (&b, 0, total, 0, true, true);
    auto d = std::make_unique<SampleData>();
    d->rate = (float) reader->sampleRate;
    d->name = file.getFileName().toStdString();
    d->l.assign (b.getReadPointer (0), b.getReadPointer (0) + total);
    if (reader->numChannels > 1) d->r.assign (b.getReadPointer (1), b.getReadPointer (1) + total);
    installSample (sampleSlot (mode, osc), std::move (d));
    message = reader->lengthInSamples > total ? juce::String::fromUTF8 ("Nur die ersten 30 Sekunden wurden geladen.") : juce::String();
    return true;
}

void TekkforgeProcessor::connect (int source, int target)
{
    int free = -1;
    for (int i = NUM_MODS - 1; i >= 0; --i)
    {
        const int t = (int) rawValue (modSlot (i, MD_TARGET));
        if (t < 0) free = i;
        else if (t == target && (int) rawValue (modSlot (i, MD_SOURCE)) == source) return;
    }
    if (free < 0) return;
    const auto set = [] (juce::RangedAudioParameter* p, float real)
    { p->beginChangeGesture(); p->setValueNotifyingHost (p->convertTo0to1 (real)); p->endChangeGesture(); };
    set (param (modSlot (free, MD_SOURCE)), (float) source);
    set (param (modSlot (free, MD_AMOUNT)), 0.3f);
    set (param (modSlot (free, MD_TARGET)), (float) target);
}
void TekkforgeProcessor::disconnect (int slot)
{
    auto* p = param (modSlot (slot, MD_TARGET));
    p->beginChangeGesture(); p->setValueNotifyingHost (p->convertTo0to1 (-1.0f)); p->endChangeGesture();
}

void TekkforgeProcessor::shapeLane (int lane, int shape)
{
    juce::Random r (lane * 77 + 5);
    for (int i = 0; i < LFO_POINTS; ++i)
    {
        const float x = (float) i / (float) (LFO_POINTS - 1);
        float y = 0;
        switch (shape)
        {
            case 0: y = 1.0f - x; break;                                   // Rampe runter
            case 1: y = x; break;                                          // Rampe hoch
            case 2: y = 1.0f - std::fabs (2.0f * x - 1.0f); break;         // Dreieck
            case 3: y = 0.5f - 0.5f * std::cos (2.0f * kPi * x); break;    // Sinus
            case 4: y = std::fmod (x * 4.0f, 1.0f) < 0.5f ? 1.0f : 0.0f; break; // Gate
            case 5: y = std::floor (x * 16.0f) == std::floor (((float) i - 1) / 63.0f * 16.0f) && i > 0
                          ? curves[(size_t) lane][(size_t) i - 1].load() : r.nextFloat(); break;  // Zufall in Stufen
            default: y = 0; break;                                         // Leer
        }
        curves[(size_t) lane][(size_t) i].store (y);
    }
}

// ---------------- FX-Kette ------------------------------------------------------
void TekkforgeProcessor::resetFxCurve (int slot, int type)
{
    for (int i = 0; i < FX_CURVE_POINTS; ++i) fxCurves[(size_t) slot][(size_t) i].store (fxCurveDefault (type, i));
}
void TekkforgeProcessor::resetFxOrder()
{
    for (int i = 0; i < NUM_SLOTS; ++i) { fxOrder[(size_t) i].store (i); fxBranch[(size_t) i].store (0); }
    for (auto& m : branchMix) m.store (0.5f);
    ++fxVersion;
}
int TekkforgeProcessor::fxPosition (int slot) const
{
    const int sc = scopeOf (slot), first = scopeFirst (sc);
    int pos = 0;
    for (int i = first; i < first + scopeCount (sc); ++i)
    {
        const int s = fxSlotAt (i);
        if (s == slot) return pos;
        if ((int) rawValue (slotParam (s, S_TYPE)) != FX_OFF) ++pos;
    }
    return pos;
}
std::vector<int> TekkforgeProcessor::fxChain (int scope) const
{
    std::vector<int> v;
    const int first = scopeFirst (scope);
    for (int i = first; i < first + scopeCount (scope); ++i)
        if (const int s = fxSlotAt (i); (int) rawValue (slotParam (s, S_TYPE)) != FX_OFF) v.push_back (s);
    return v;
}
void TekkforgeProcessor::moveFx (int slot, int toIndex)
{
    markChanged();
    // Neue Reihenfolge: benutzte Slots in der gewuenschten Folge, danach die leeren
    const int sc = scopeOf (slot), first = scopeFirst (sc), count = scopeCount (sc);
    auto used = fxChain (sc);
    used.erase (std::remove (used.begin(), used.end(), slot), used.end());
    if ((int) rawValue (slotParam (slot, S_TYPE)) != FX_OFF)
        used.insert (used.begin() + juce::jlimit (0, (int) used.size(), toIndex), slot);
    std::vector<int> all (used);
    for (int i = first; i < first + count; ++i)
        if (const int s = fxSlotAt (i); std::find (all.begin(), all.end(), s) == all.end()) all.push_back (s);
    for (int i = 0; i < count; ++i) fxOrder[(size_t) (first + i)].store (all[(size_t) i]);
    ++fxVersion;
}
static void setParamReal (juce::RangedAudioParameter* p, float real)
{
    p->beginChangeGesture(); p->setValueNotifyingHost (p->convertTo0to1 (real)); p->endChangeGesture();
}
void TekkforgeProcessor::disconnectTargets (int first, int last)
{
    for (int m = 0; m < NUM_MODS; ++m)
        if (const int t = (int) rawValue (modSlot (m, MD_TARGET)); t >= first && t <= last) disconnect (m);
}
void TekkforgeProcessor::setFxType (int slot, int type)
{
    disconnectTargets (slotParam (slot, S_P1), slotParam (slot, S_P1 + FX_PARAMS - 1));
    setParamReal (param (slotParam (slot, S_TYPE)), (float) type);
    setParamReal (param (slotParam (slot, S_ON)), 1.0f);
    const FxP* info = fxInfo (type);
    for (int k = 0; k < FX_PARAMS; ++k) setParamReal (param (slotParam (slot, S_P1 + k)), fxNorm (info[k], info[k].def));
    setParamReal (param (slotParam (slot, S_MIX)), fxDefaultMix (type));
    resetFxCurve (slot, type);
    ++fxVersion;
}
void TekkforgeProcessor::applyFxPreset (int slot, int type, int index)
{
    const auto& list = tk::fxPresets (type);
    if (index < 0 || index >= (int) list.size() || (int) rawValue (slotParam (slot, S_TYPE)) != type) return;
    const tk::FxP* info = tk::fxInfo (type);
    std::vector<float> real ((size_t) FX_PARAMS);
    for (int k = 0; k < FX_PARAMS; ++k) real[(size_t) k] = info[k].def;
    for (auto [k, v] : list[(size_t) index].values) if (k >= 0 && k < FX_PARAMS) real[(size_t) k] = v;
    for (int k = 0; k < FX_PARAMS; ++k)
    {
        auto* p = param (slotParam (slot, S_P1 + k));
        p->beginChangeGesture(); p->setValueNotifyingHost (tk::fxNorm (info[k], real[(size_t) k])); p->endChangeGesture();
    }
}
int TekkforgeProcessor::addFx (int scope, int type, int atIndex)
{
    const int first = scopeFirst (scope);
    for (int i = first; i < first + scopeCount (scope); ++i)
        if (const int s = fxSlotAt (i); (int) rawValue (slotParam (s, S_TYPE)) == FX_OFF)
        {
            const int end = (int) fxChain (scope).size();
            setFxType (s, type);
            moveFx (s, atIndex < 0 ? end : atIndex);
            return s;
        }
    return -1;
}
void TekkforgeProcessor::removeFx (int slot)
{
    fxBranch[(size_t) slot].store (0);
    disconnectTargets (slotParam (slot, 0), slotParam (slot, S_COUNT - 1));
    setFxType (slot, FX_OFF);
    moveFx (slot, 0);
}
int TekkforgeProcessor::duplicateFx (int slot)
{
    const int type = (int) rawValue (slotParam (slot, S_TYPE));
    if (type == FX_OFF) return -1;
    const int s = addFx (scopeOf (slot), type, fxPosition (slot) + 1);
    if (s < 0) return -1;
    for (int k = 0; k < S_COUNT; ++k)
    {
        auto* p = param (slotParam (s, k));
        p->beginChangeGesture(); p->setValueNotifyingHost (param (slotParam (slot, k))->getValue()); p->endChangeGesture();
    }
    for (int i = 0; i < FX_CURVE_POINTS; ++i) fxCurves[(size_t) s][(size_t) i].store (fxCurves[(size_t) slot][(size_t) i].load());
    fxBranch[(size_t) s].store (fxBranch[(size_t) slot].load());
    ++fxVersion;
    return s;
}

void TekkforgeProcessor::resetEnvShapes()
{
    for (int i = 0; i < (int) envShapes.size(); ++i)
    {
        auto& e = envShapes[(size_t) i]; e.on.store (0);
        if (i % ENV_KINDS == 2) e.set ({ { 0, 1, 0 }, { 1, 1, 0 } });    // Drive: gleichbleibend
        else e.set ({ { 0, 1, 0 }, { 1, 0, 0 } });
    }
}
void TekkforgeProcessor::shapeFromClassic (int mode, int layer, int which)
{
    markChanged();
    const auto q = [&] (int p) { return rawValue (modeParam (mode, Y (layer, p))); };
    std::vector<std::array<float, 3>> pts;
    if (which == 2)
        pts = { { 0.0f, 1.0f, 0.0f }, { 0.15f, 1.0f, 0.0f }, { 1.0f, 1.0f, 0.0f } };      // Drive: gleichbleibend, Punkte zum Formen
    else if (which == 0)
    {
        // Tonhoehe: (1 - x)^Kurve, an sieben Stellen abgetastet
        const float pC = 1.0f + q (LY_PCURVE) * 9.0f;
        for (float x : { 0.0f, 0.04f, 0.1f, 0.2f, 0.35f, 0.6f, 1.0f }) pts.push_back ({ x, std::pow (1.0f - x, pC), 0.0f });
    }
    else
    {
        const float tA = juce::jmax (q (LY_ATT), 0.2f), tD = juce::jmax (q (LY_LEN), 1.0f), total = tA + tD, a = tA / total;
        const float aC = 0.6f + q (LY_CURVE) * 5.4f, sus = q (LY_HOLD) > 0.5f ? q (LY_SUS) : 0.0f;
        pts.push_back ({ 0.0f, 0.0f, 0.0f }); pts.push_back ({ a, 1.0f, 0.0f });
        for (float u : { 0.1f, 0.25f, 0.45f, 0.7f, 1.0f }) pts.push_back ({ a + (1.0f - a) * u, sus + (1.0f - sus) * std::pow (1.0f - u, aC), 0.0f });
        if (a < 0.002f) pts.erase (pts.begin());     // ohne Attack beginnt die Kurve gleich oben
        pts.front()[0] = 0.0f;
    }
    envShapes[(size_t) envShapeIndex (mode, layer, which)].set (pts);
    ++kickVersion;
}

float TekkforgeProcessor::phaseCheck (int mode, int a, int b)
{
    float v[NUM_PARAMS]; snapshot (v);
    v[G_MODE] = (float) mode; v[G_LIMIT] = 0;
    for (int s = 0; s < NUM_SLOTS; ++s) v[slotParam (s, S_TYPE)] = 0;      // nur die rohen Ebenen vergleichen
    const double rate = baseRate;
    const auto renderLayer = [&] (int l, std::vector<float>& out)
    {
        float w[NUM_PARAMS]; std::copy (v, v + NUM_PARAMS, w);
        for (int k = 0; k < NUM_LAYERS; ++k) w[modeParam (mode, Y (k, LY_SOLO))] = k == l ? 1.0f : 0.0f;
        w[modeParam (mode, Y (l, LY_MUTE))] = 0;
        auto eng = std::make_unique<Engine>();
        eng->allocate ((float) rate); eng->setSampleRate ((float) rate);
        eng->curves = &curves; eng->samples = samples; eng->envShapes = &envShapes; eng->reset();
        const int n = (int) (0.06 * rate);
        std::vector<float> L ((size_t) n), R ((size_t) n);
        const int note = lastNote.load() >= 0 ? lastNote.load() : 29;
        eng->noteOn (note, 1.0f, w);
        for (int i = 0; i < n; i += 256) eng->process (L.data() + i, R.data() + i, juce::jmin (256, n - i), w, 170.0, -1.0);
        // Nur der tiefe Teil zaehlt, dort entscheidet die Phase ueber Druck
        OnePole p1, p2; p1.set (200.0f, (float) rate); p2.set (200.0f, (float) rate);
        out.resize ((size_t) n);
        for (int i = 0; i < n; ++i) out[(size_t) i] = p2.lp (p1.lp (0.5f * (L[(size_t) i] + R[(size_t) i])));
    };
    std::vector<float> x, y; renderLayer (a, x); renderLayer (b, y);
    double xy = 0, xx = 0, yy = 0;
    for (size_t i = 0; i < x.size(); ++i) { xy += x[i] * y[i]; xx += x[i] * x[i]; yy += y[i] * y[i]; }
    return xx > 1e-9 && yy > 1e-9 ? (float) (xy / std::sqrt (xx * yy)) : 0.0f;
}

juce::String TekkforgeProcessor::targetName (int index) const
{
    if (index < 0 || index >= NUM_PARAMS) return juce::String::fromUTF8 ("Kein Ziel");
    if (index >= SLOT_BASE && index < LFO_BASE)
    {
        const int slot = (index - SLOT_BASE) / S_COUNT, k = (index - SLOT_BASE) % S_COUNT;
        const int type = raw[(size_t) slotParam (slot, S_TYPE)] != nullptr ? (int) rawValue (slotParam (slot, S_TYPE)) : 0;
        const int pos = fxPosition (slot) + 1, sc = scopeOf (slot);
        const juce::String head = (sc == 0 ? "Master FX" + juce::String (pos) : "Ebene " + juce::String (sc) + " FX" + juce::String (pos)) + " " + toJ (fxNames()[(size_t) type]) + " ";
        if (k == S_MIX) return head + "Mix";
        if (k >= S_P1) return head + juce::String::fromUTF8 (fxInfo (type)[k - S_P1].label);
    }
    return toJ (params()[(size_t) index].name);
}

void TekkforgeProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    baseRate = sampleRate; maxBlock = samplesPerBlock;
    for (int q = 1; q < 3; ++q)
    {
        os[q] = std::make_unique<juce::dsp::Oversampling<float>> (2, (size_t) q, juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR, true, false);
        os[q]->initProcessing ((size_t) samplesPerBlock);
    }
    work.setSize (2, samplesPerBlock);
    engine.allocate ((float) sampleRate * 4.0f);
    quality = -1;
    applyQuality ((int) rawValue (G_QUALITY));
}

void TekkforgeProcessor::applyQuality (int q)
{
    if (q == quality) return;
    quality = q;
    engine.setSampleRate ((float) baseRate * (float) (1 << q));
    if (os[1] != nullptr) { os[1]->reset(); os[2]->reset(); }
    triggerAsyncUpdate();
}
void TekkforgeProcessor::parameterValueChanged (int index, float)
{
    if (restoring) return;
    for (int m = 0; m < NUM_MODES; ++m)
        for (int l = 0; l < NUM_LAYERS; ++l)
        {
            const int b = modeParam (m, Y (l, 0));
            if (index != b + LY_LEN && index != b + LY_SUS) continue;
            if (rawValue (b + LY_SRC) > 0.5f && rawValue (b + LY_FREE) > 0.5f)
            {
                wantEnvelope[(size_t) (m * NUM_LAYERS + l)] = true;
                freeSwitch.triggerAsyncUpdate();
            }
            return;
        }
}

void TekkforgeProcessor::handleAsyncUpdate()
{
    const int q = quality;
    setLatencySamples (q > 0 && os[q] != nullptr ? (int) std::round (os[q]->getLatencyInSamples()) : 0);
}

void TekkforgeProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    const auto t0 = juce::Time::getHighResolutionTicks();
    const int n = buffer.getNumSamples();
    // Sidechain-Eingang zuerst lesen, er liegt im selben Puffer wie der Ausgang
    float side = 0;
    if (auto* bus = getBus (true, 0); bus != nullptr && bus->isEnabled())
        side = getBusBuffer (buffer, true, 0).getMagnitude (0, n);
    engine.sideLevel.store (side, std::memory_order_relaxed);
    auto output = getBusBuffer (buffer, false, 0);
    output.clear();
    if (n > maxBlock) return;   // JUCE-Hosts halten die zugesagte Blockgroesse ein

    snapshot (values);
    applyQuality ((int) values[G_QUALITY]);
    keyboard.processNextMidiBuffer (midi, 0, n, true);

    double bpm = 170.0, ppq = -1.0;
    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
        {
            if (auto b = pos->getBpm()) bpm = *b;
            if (pos->getIsPlaying()) if (auto p = pos->getPpqPosition()) ppq = *p;
        }

    // Vorhoeren: beim Drehen am Regler die letzte Note kurz anspielen, nur bei gestopptem Transport
    if (auditionNow.exchange (false) && ppq < 0)
    {
        if (auditionLeft > 0) engine.noteOff (auditionNote, values);
        const int note = lastNote.load();
        auditionNote = note >= 0 ? note : (modeIsMono ((int) values[G_MODE]) ? 29 : 60);
        engine.noteOn (auditionNote, 0.9f, values);
        auditionLeft = (int) (0.45 * baseRate);
    }
    if (auditionLeft > 0 && (auditionLeft -= n) <= 0) { auditionLeft = 0; engine.noteOff (auditionNote, values); }

    lastBpm.store (bpm, std::memory_order_relaxed);
    const int factor = 1 << quality;
    float* L; float* R;
    juce::dsp::AudioBlock<float> outBlock (output);
    juce::dsp::AudioBlock<float> up = outBlock;
    if (quality > 0) up = os[quality]->processSamplesUp (outBlock);
    L = up.getChannelPointer (0); R = up.getChannelPointer (1);

    int done = 0;
    const auto render = [&] (int until)
    {
        if (until <= done) return;
        const double p = ppq < 0 ? -1.0 : ppq + (double) done / baseRate * bpm / 60.0;
        engine.process (L + done * factor, R + done * factor, (until - done) * factor, values, bpm, p);
        done = until;
    };
    for (const auto m : midi)
    {
        const auto msg = m.getMessage();
        if (msg.isController())
        {
            const int cc = msg.getControllerNumber();
            if (const int t = learnTarget.exchange (-1); t >= 0)
            {
                for (auto& c : ccMap) if (c.load() == t) c.store (-1);
                ccMap[(size_t) cc].store (t); ++ccVersion;            // gespeichert wird im Fenster, nicht im Audio-Thread
            }
            else if (const int t2 = ccMap[(size_t) cc].load(); t2 >= 0 && t2 < NUM_PARAMS)
                param (t2)->setValueNotifyingHost ((float) msg.getControllerValue() / 127.0f);
            continue;
        }
        render (juce::jlimit (0, n, m.samplePosition));
        if (msg.isNoteOn()) { engine.noteOn (msg.getNoteNumber(), msg.getFloatVelocity(), values); lastNote.store (msg.getNoteNumber()); }
        else if (msg.isNoteOff()) engine.noteOff (msg.getNoteNumber(), values);
        else if (msg.isAllNotesOff() || msg.isAllSoundOff()) engine.allNotesOff();
    }
    render (n);
    if (quality > 0) os[quality]->processSamplesDown (outBlock);
    if (const float tr = abTrim.load (std::memory_order_relaxed); tr != 1.0f) output.applyGain (tr);
    if (auto pv = std::atomic_load (&pvData); pv != nullptr)
    {
        // Preset-Vorschau dazumischen
        int pos = pvPos.load (std::memory_order_relaxed);
        const int len = (int) pv->l.size();
        auto* wL = output.getWritePointer (0); auto* wR = output.getWritePointer (1);
        for (int i = 0; i < n && pos < len; ++i, ++pos) { wL[i] += pv->l[(size_t) pos]; wR[i] += pv->r.empty() ? pv->l[(size_t) pos] : pv->r[(size_t) pos]; }
        pvPos.store (pos, std::memory_order_relaxed);
        if (pos >= len) std::atomic_store (&pvData, std::shared_ptr<const SampleData>());
    }

    auto* oL = output.getReadPointer (0); auto* oR = output.getReadPointer (1);
    float pkL = 0, pkR = 0; int w = scopeWrite.load (std::memory_order_relaxed);
    for (int i = 0; i < n; ++i)
    {
        pkL = std::max (pkL, std::fabs (oL[i])); pkR = std::max (pkR, std::fabs (oR[i]));
        scope[(size_t) w].store ((oL[i] + oR[i]) * 0.5f, std::memory_order_relaxed);
        w = (w + 1) % SCOPE;
    }
    scopeWrite.store (w, std::memory_order_release);
    meterL.store (std::max (pkL, meterL.load (std::memory_order_relaxed) * 0.9f), std::memory_order_relaxed);
    meterR.store (std::max (pkR, meterR.load (std::memory_order_relaxed) * 0.9f), std::memory_order_relaxed);

    // Rechenzeit: Anteil an der Zeit, die der Block dauern darf, geglaettet
    const double avail = (double) n / baseRate, used = juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0);
    cpuLoad.store (cpuLoad.load (std::memory_order_relaxed) * 0.9f + 0.1f * (float) (used / avail), std::memory_order_relaxed);
    for (int i = 0; i < NUM_SLOTS; ++i)
    {
        const float l = (float) (engine.slotSeconds[(size_t) i] / avail); engine.slotSeconds[(size_t) i] = 0;
        slotOut[(size_t) i].store (engine.slotPeakOut[(size_t) i], std::memory_order_relaxed);
        if (engine.slotPeakIn[(size_t) i] > 1e-4f) slotGain[(size_t) i].store (20.0f * std::log10 ((engine.slotPeakOut[(size_t) i] + 1e-6f) / engine.slotPeakIn[(size_t) i]), std::memory_order_relaxed);
        engine.slotPeakIn[(size_t) i] *= 0.8f; engine.slotPeakOut[(size_t) i] *= 0.8f;
        slotLoad[(size_t) i].store (slotLoad[(size_t) i].load (std::memory_order_relaxed) * 0.9f + 0.1f * l, std::memory_order_relaxed);
    }
}

// ---------------- MIDI-Learn -------------------------------------------------
static juce::File ccFile() { return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Tekkforge").getChildFile ("midi.txt"); }
void TekkforgeProcessor::saveCcMap()
{
    juce::StringArray lines;
    const auto& t = params();
    for (int c = 0; c < 128; ++c) if (const int p = ccMap[(size_t) c].load(); p >= 0) lines.add (juce::String (c) + "=" + juce::String (t[(size_t) p].id));
    ccFile().getParentDirectory().createDirectory();
    ccFile().replaceWithText (lines.joinIntoString ("\n"));
}
void TekkforgeProcessor::loadCcMap()
{
    const auto& t = params();
    for (auto& l : juce::StringArray::fromLines (ccFile().loadFileAsString()))
    {
        const int c = l.upToFirstOccurrenceOf ("=", false, false).getIntValue(); const auto id = l.fromFirstOccurrenceOf ("=", false, false).trim();
        if (c < 0 || c > 127 || id.isEmpty()) continue;
        for (int p = 0; p < NUM_PARAMS; ++p) if (id == juce::String (t[(size_t) p].id)) { ccMap[(size_t) c].store (p); break; }   // ueber den Namen, damit es Versionen ueberlebt
    }
}

// ---------------- FX-Ketten als Datei -----------------------------------------
juce::File TekkforgeProcessor::chainFolder() const
{
    auto f = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Tekkforge").getChildFile ("Ketten");
    f.createDirectory(); return f;
}
bool TekkforgeProcessor::saveChain (int scope, const juce::File& file)
{
    juce::XmlElement x ("TKCHAIN"); x.setAttribute ("format", 1);
    for (int slot : fxChain (scope))
    {
        auto* e = x.createNewChildElement ("FX");
        e->setAttribute ("type", fxNames()[(size_t) (int) rawValue (slotParam (slot, S_TYPE))].c_str());
        for (int k = 0; k < S_COUNT; ++k) if (k != S_TYPE) e->setAttribute ("v" + juce::String (k), param (slotParam (slot, k))->getValue());
        juce::StringArray c; for (int i = 0; i < FX_CURVE_POINTS; ++i) c.add (juce::String (fxCurves[(size_t) slot][(size_t) i].load(), 4));
        e->setAttribute ("curve", c.joinIntoString (","));
    }
    return x.writeTo (file);
}
bool TekkforgeProcessor::loadChain (int scope, const juce::File& file)
{
    auto x = juce::XmlDocument::parse (file);
    if (x == nullptr || ! x->hasTagName ("TKCHAIN")) return false;
    for (int s : fxChain (scope)) removeFx (s);
    for (auto* e : x->getChildIterator())
    {
        int type = -1; const auto name = e->getStringAttribute ("type");
        for (int t = 1; t < FX_TYPES; ++t) if (name == fxNames()[(size_t) t].c_str()) type = t;   // Effekt ueber den Namen, nicht die Nummer
        if (type < 0) continue;
        const int s = addFx (scope, type);
        if (s < 0) break;
        for (int k = 0; k < S_COUNT; ++k)
            if (k != S_TYPE && e->hasAttribute ("v" + juce::String (k)))
            { auto* p = param (slotParam (s, k)); p->beginChangeGesture(); p->setValueNotifyingHost ((float) e->getDoubleAttribute ("v" + juce::String (k))); p->endChangeGesture(); }
        auto c = juce::StringArray::fromTokens (e->getStringAttribute ("curve"), ",", "");
        if (c.size() == FX_CURVE_POINTS) for (int i = 0; i < FX_CURVE_POINTS; ++i) fxCurves[(size_t) s][(size_t) i].store (c[i].getFloatValue());
    }
    ++fxVersion; markChanged();
    return true;
}

// ---------------- Zufall mit Sperren ------------------------------------------
void TekkforgeProcessor::randomize (int lock)
{
    juce::Random r;
    const int mode = (int) rawValue (G_MODE);
    const bool kick = mode == 2;
    struct G { int group, p; float lo, hi; };
    static const G table[] = {
        { RG_SOURCE, LY_WAVE, 0, 1 }, { RG_SOURCE, LY_TABLE, 0, 1 }, { RG_SOURCE, LY_WARP, 0, 1 }, { RG_SOURCE, LY_WARPAMT, 0, 0.6f },
        { RG_SOURCE, LY_UNI, 0, 0.5f }, { RG_SOURCE, LY_DETUNE, 0, 0.5f }, { RG_SOURCE, LY_WIDTH, 0.2f, 0.9f },
        { RG_SOURCE, LY_H2, 0, 0.5f }, { RG_SOURCE, LY_H3, 0, 0.4f }, { RG_SOURCE, LY_H5, 0, 0.3f }, { RG_SOURCE, LY_SUB, 0, 0.5f },
        { RG_ENV, LY_LEN, 0.2f, 0.7f }, { RG_ENV, LY_ATT, 0, 0.12f }, { RG_ENV, LY_CURVE, 0.2f, 0.8f }, { RG_ENV, LY_REL, 0, 0.4f },
        { RG_PITCH, LY_PAMT, 0.3f, 0.9f }, { RG_PITCH, LY_PTIME, 0.1f, 0.5f }, { RG_PITCH, LY_PCURVE, 0.3f, 0.9f },
        { RG_FILTER, LY_FTYPE, 0, 1 }, { RG_FILTER, LY_CUT, 0.45f, 1 }, { RG_FILTER, LY_RES, 0, 0.6f }, { RG_FILTER, LY_FAMT, 0.3f, 0.8f }, { RG_FILTER, LY_FDEC, 0.1f, 0.6f },
        { RG_DRIVE, LY_DRV, 0, 0.6f }, { RG_DRIVE, LY_DRVTYPE, 0, 1 }, { RG_DRIVE, LY_DRVTONE, 0.3f, 1 }, { RG_DRIVE, LY_DRV2, 0, 0.4f }, { RG_DRIVE, LY_DRV2TYPE, 0, 1 } };
    for (int l = 0; l < NUM_LAYERS; ++l)
    {
        if (lock & (1 << (RG_LAYER0 + l))) continue;
        for (const auto& g : table)
        {
            if (lock & (1 << g.group)) continue;
            if (g.group == RG_PITCH && ! kick) continue;          // Melo und Stab bleiben auf ihrer Tonhoehe
            auto* p = param (modeParam (mode, Y (l, g.p)));
            p->beginChangeGesture(); p->setValueNotifyingHost (g.lo + r.nextFloat() * (g.hi - g.lo)); p->endChangeGesture();
        }
    }
    if (! (lock & (1 << RG_FX)))
    {
        // Master-Kette: zwei bis vier passende Effekte mit leicht verschobenen Startwerten
        static const int pool[] = { FX_FORGE, FX_DIST, FX_CLIP, FX_OTT, FX_COMP, FX_EQ, FX_TRANSIENT, FX_TAPE, FX_REVERB, FX_DESTRUCTOR, FX_SHAPER };
        for (int s : fxChain (0)) removeFx (s);
        const int n = 2 + r.nextInt (3);
        for (int i = 0; i < n; ++i)
        {
            const int t = pool[r.nextInt ((int) (sizeof pool / sizeof pool[0]))];
            const int s = addFx (0, t);
            if (s < 0) break;
            const FxP* info = fxInfo (t);
            for (int k = 0; k < 6; ++k)
                if (info[k].label[0] != 0 && info[k].items == nullptr)
                {
                    auto* p = param (slotParam (s, S_P1 + k));
                    p->setValueNotifyingHost (juce::jlimit (0.0f, 1.0f, p->getValue() + (r.nextFloat() - 0.5f) * 0.4f));
                }
            if (t == FX_REVERB) param (slotParam (s, S_MIX))->setValueNotifyingHost (0.12f);   // Hall nur als Hauch
        }
    }
    auditionNow.store (true); markChanged();
}

// ---------------- Rueckgaengig und A/B ----------------------------------------
juce::MemoryBlock TekkforgeProcessor::undoState()
{
    auto x = stateToXml();
    if (auto* smp = x->getChildByName ("SAMPLES")) x->removeChildElement (smp, true);   // Samples sind gross und aendern sich nicht beim Drehen
    juce::MemoryBlock mb; copyXmlToBinary (*x, mb); return mb;
}
void TekkforgeProcessor::loadUndoState (const juce::MemoryBlock& mb)
{
    restoring = true;
    if (auto xml = getXmlFromBinary (mb.getData(), (int) mb.getSize())) stateFromXml (*xml);
    restoring = false;
}
void TekkforgeProcessor::markChanged() { if (! restoring) undoTrigger.triggerAsyncUpdate(); }
void TekkforgeProcessor::takeUndo()
{
    if (restoring) return;
    auto now = undoState();
    if (undoCurrent.getSize() == 0) { undoCurrent = now; return; }
    if (now == undoCurrent) return;
    undoStack.push_back (undoCurrent);
    if (undoStack.size() > 80) undoStack.erase (undoStack.begin());
    redoStack.clear();
    undoCurrent = now; ++undoVersion;
}
bool TekkforgeProcessor::undo()
{
    takeUndo();
    if (undoStack.empty()) return false;
    redoStack.push_back (undoCurrent);
    undoCurrent = undoStack.back(); undoStack.pop_back();
    loadUndoState (undoCurrent); ++undoVersion;
    return true;
}
bool TekkforgeProcessor::redo()
{
    if (redoStack.empty()) return false;
    undoStack.push_back (undoCurrent);
    undoCurrent = redoStack.back(); redoStack.pop_back();
    loadUndoState (undoCurrent); ++undoVersion;
    return true;
}
float TekkforgeProcessor::measureRms()
{
    juce::String msg;
    const auto s = renderSound (lastNote.load() >= 0 ? lastNote.load() : 33, msg);
    if (s == nullptr || s->l.empty()) return 0;
    double e = 0; const size_t n = juce::jmin (s->l.size(), (size_t) (s->rate * 0.5f));
    for (size_t i = 0; i < n; ++i) e += 0.5 * ((double) s->l[i] * s->l[i] + (double) s->r[i] * s->r[i]);
    return (float) std::sqrt (e / (double) juce::jmax ((size_t) 1, n));
}
void TekkforgeProcessor::abSwitch()
{
    takeUndo();
    abSlot[abActive] = undoState(); abRms[abActive] = measureRms();
    const int other = 1 - abActive;
    if (abSlot[other].getSize() == 0) { abSlot[other] = abSlot[abActive]; abRms[other] = abRms[abActive]; }
    abActive = other;
    loadUndoState (abSlot[other]);
    // Angleichen: der leisere Stand wird auf den Pegel des anderen gehoben, damit lauter nicht automatisch besser klingt
    abTrim.store (abMatch && abRms[other] > 1e-5f && abRms[1 - other] > 1e-5f ? juce::jlimit (0.25f, 4.0f, abRms[1 - other] / abRms[other]) : 1.0f);
    takeUndo(); ++undoVersion;
}
void TekkforgeProcessor::abCopy()
{
    abSlot[1 - abActive] = undoState(); abRms[1 - abActive] = measureRms(); abTrim.store (1.0f); ++undoVersion;
}

std::unique_ptr<juce::XmlElement> TekkforgeProcessor::stateToXml()
{
    auto state = apvts.copyState();
    for (const char* n : { "CURVES", "SAMPLES", "FXCURVES", "ENVSHAPES" }) state.removeChild (state.getChildWithName (n), nullptr);
    juce::ValueTree c ("CURVES");
    for (int l = 0; l < NUM_LFOS; ++l)
    {
        juce::StringArray s;
        for (int i = 0; i < LFO_POINTS; ++i) s.add (juce::String (curves[(size_t) l][(size_t) i].load(), 4));
        c.setProperty ("l" + juce::String (l), s.joinIntoString (","), nullptr);
    }
    state.addChild (c, -1, nullptr);

    // Samples wandern mit in Projekt und Preset, die Originaldatei wird danach nicht mehr gebraucht
    juce::ValueTree smp ("SAMPLES");
    for (int m = 0; m < NUM_MODES * NUM_LAYERS; ++m)
        if (const auto* d = liveSamples[(size_t) m].get())
        {
            juce::ValueTree e ("S");
            e.setProperty ("slot", m, nullptr); e.setProperty ("rate", d->rate, nullptr);
            e.setProperty ("name", juce::String::fromUTF8 (d->name.c_str()), nullptr);
            e.setProperty ("l", juce::MemoryBlock (d->l.data(), d->l.size() * sizeof (float)).toBase64Encoding(), nullptr);
            if (! d->r.empty()) e.setProperty ("r", juce::MemoryBlock (d->r.data(), d->r.size() * sizeof (float)).toBase64Encoding(), nullptr);
            smp.addChild (e, -1, nullptr);
        }
    state.addChild (smp, -1, nullptr);
    juce::ValueTree fc ("FXCURVES");
    for (int sl = 0; sl < NUM_SLOTS; ++sl)
    {
        juce::StringArray s;
        for (int i = 0; i < FX_CURVE_POINTS; ++i) s.add (juce::String (fxCurves[(size_t) sl][(size_t) i].load(), 4));
        fc.setProperty ("c" + juce::String (sl), s.joinIntoString (","), nullptr);
    }
    state.addChild (fc, -1, nullptr);
    juce::ValueTree es ("ENVSHAPES");
    for (int i = 0; i < (int) envShapes.size(); ++i)
    {
        const auto& e = envShapes[(size_t) i];
        juce::StringArray t; t.add (juce::String (e.on.load())); t.add (juce::String (e.count.load()));
        for (int k = 0; k < e.count.load(); ++k) { t.add (juce::String (e.x[k].load(), 4)); t.add (juce::String (e.y[k].load(), 4)); t.add (juce::String (e.c[k].load(), 3)); }
        es.setProperty ("e" + juce::String (i), t.joinIntoString (","), nullptr);
    }
    es.setProperty ("stride", ENV_KINDS, nullptr);
    es.setProperty ("roll", juce::String (roll.on.load()) + "," + juce::String (roll.layer.load()) + "," + juce::String (roll.rate.load()), nullptr);
    state.addChild (es, -1, nullptr);
    juce::StringArray ord;
    for (int i = 0; i < NUM_SLOTS; ++i) ord.add (juce::String (fxSlotAt (i)));
    state.setProperty ("fxorder", ord.joinIntoString (","), nullptr);
    juce::StringArray br, bm;
    for (int i = 0; i < NUM_SLOTS; ++i) br.add (juce::String (fxBranch[(size_t) i].load()));
    for (auto& m : branchMix) bm.add (juce::String (m.load(), 3));
    state.setProperty ("fxbranch", br.joinIntoString (","), nullptr);
    state.setProperty ("fxbmix", bm.joinIntoString (","), nullptr);
    state.setProperty ("format", 7, nullptr);
    return state.createXml();
}

/** Presets vor 0.4: Filterarten lagen auf anderen Nummern, Welle war ein Regler und die Tonlage gab es nicht. */
/** Startwert eines in 2.0 neuen Reglers fuer umgerechnete alte Presets: neutral, damit sie gleich klingen */
static float legacyNeutral (int type, int k, float def)
{
    if (type == FX_FORGE && k == 32) return 0.0f;        // Punch aus
    if (type == FX_FORGE && k == 33) return 0.0f;        // Auto-Gain wie bisher (fest)
    return def;
}
static void migrateOldState (juce::ValueTree& state)
{
    const int format = (int) state.getProperty ("format", 0);
    const auto find = [&] (const juce::String& id) { for (auto c : state) if (c.getProperty ("id").toString() == id) return c; return juce::ValueTree(); };
    const auto put = [&] (const juce::String& id, float v)
    {
        auto c = find (id);
        if (! c.isValid()) { c = juce::ValueTree ("PARAM"); c.setProperty ("id", id, nullptr); state.addChild (c, -1, nullptr); }
        c.setProperty ("value", v, nullptr);
    };
    const auto& table = params();
    for (int m = 0; m < NUM_MODES && format < 4; ++m)
        for (int l = 0; l < NUM_LAYERS; ++l)
        {
            const auto idOf = [&] (int p) { return juce::String (table[(size_t) modeParam (m, Y (l, p))].id); };
            if (auto c = find (idOf (LY_FTYPE)); c.isValid())
            {
                static const int map[4] = { 0, 2, 4, 9 };
                c.setProperty ("value", map[juce::jlimit (0, 3, (int) c.getProperty ("value"))], nullptr);
            }
            if (auto c = find (idOf (LY_WAVE)); c.isValid())
            {
                static const int tables[5] = { 0, 1, 2, 3, tk::WT_NOISE_INDEX };
                put (idOf (LY_TABLE), (float) tables[juce::jlimit (0, 4, juce::roundToInt ((float) c.getProperty ("value")))]);
                c.setProperty ("value", 0.0f, nullptr);
            }
            put (idOf (LY_KEY), 0.0f);
        }

    // Vor 0.5: 3 statt 6 Slots je Ebene und 6 Regler je Effekt. In 0.5: 16 Regler. Seit 0.6: 32 Regler.
    if (format < 7)
    {
        const int oldSpl = format < 5 ? legacy::SLOTS_PER_LAYER : legacy::V5_SLOTS_PER_LAYER;
        const int oldStride = format < 5 ? legacy::S_COUNT : format < 6 ? legacy::V5_S_COUNT : legacy::V6_S_COUNT;
        const int oldSlots = format < 5 ? legacy::NUM_SLOTS : legacy::V5_NUM_SLOTS;
        const int oldFx = format < 5 ? 6 : format < 6 ? legacy::V5_FX_PARAMS : legacy::V6_FX_PARAMS;
        const auto newSlot = [oldSpl] (int s) { return s < 8 ? s : 8 + ((s - 8) / oldSpl) * SLOTS_PER_LAYER + (s - 8) % oldSpl; };
        if (format < 5)
            for (auto c : state)
            {
                const auto id = c.getProperty ("id").toString();
                if (! id.startsWithChar ('s') || ! id.containsChar ('_')) continue;
                const auto num = id.substring (1).upToFirstOccurrenceOf ("_", false, false);
                if (! num.containsOnly ("0123456789") || num.isEmpty()) continue;
                c.setProperty ("id", "s" + juce::String (newSlot (num.getIntValue())) + "_" + id.fromFirstOccurrenceOf ("_", false, false), nullptr);
            }
        // Modulationsziele sind Parameternummern, sie verschieben sich mit
        const int oldEnd = SLOT_BASE + oldSlots * oldStride, shift = NUM_SLOTS * S_COUNT - oldSlots * oldStride;
        for (int i = 0; i < NUM_MODS; ++i)
            if (auto c = find ("mod" + juce::String (i) + "_target"); c.isValid())
            {
                const int t = (int) c.getProperty ("value");
                int n = t;
                if (t >= SLOT_BASE && t < oldEnd) n = slotParam (newSlot ((t - SLOT_BASE) / oldStride), (t - SLOT_BASE) % oldStride);
                else if (t >= oldEnd) n = t + shift;
                c.setProperty ("value", n, nullptr);
            }
        for (int s = 0; s < NUM_SLOTS; ++s)
        {
            const auto pre = "s" + juce::String (s) + "_";
            const auto tc = find (pre + "type");
            const int type = tc.isValid() ? (int) tc.getProperty ("value") : 0;
            const FxP* info = fxInfo (type);
            const auto get = [&] (int k) { auto c = find (pre + "p" + juce::String (k + 1)); return c.isValid() ? (float) c.getProperty ("value") : 0.5f; };
            const auto set = [&] (int k, float n) { put (pre + "p" + juce::String (k + 1), n); };
            // Werte, deren Bereich sich geaendert hat, auf den gleichen echten Wert umrechnen
            float old[6]; for (int k = 0; k < 6; ++k) old[k] = get (k);
            if (format < 6)
            {
                if (type == FX_SIDECHAIN) set (0, std::round (old[0] * 3.0f) / 6.0f);
                if (type == FX_PHASER) set (4, (2.0f + old[4] * 10.0f - 2.0f) / 22.0f);
                if (type == FX_DIST) old[1] = std::round (old[1] * 3.0f) / 9.0f;     // 4 -> 10 Arten
                if (type == FX_FILTER) old[0] = std::round (old[0] * 3.0f) / 6.0f;   // 4 -> 7 Arten
                if (type == FX_GATE) set (0, std::round (old[0] * 5.0f) / 6.0f);     // 6 -> 7 Muster
            }
            // Arten, die in 2.0 mehr Stufen haben: gleicher Index, neue Skala
            if (type == FX_DIST) set (1, std::round (old[1] * 9.0f) / (fxInfo (FX_DIST)[1].max - fxInfo (FX_DIST)[1].min));
            if (type == FX_FILTER) set (0, std::round (old[0] * 6.0f) / (fxInfo (FX_FILTER)[0].max - fxInfo (FX_FILTER)[0].min));
            // Neue Regler starten so, dass alte Sounds gleich klingen
            for (int k = oldFx; k < FX_PARAMS; ++k)
            {
                float def = info[k].def;
                if (format < 5 && ((type == FX_DELAY && k == 6) || (type == FX_REVERB && k == 6))) def = 0;   // kein Sync, kein Pre-Delay
                def = legacyNeutral (type, k, def);                                                          // neue Regler: so, dass es gleich klingt
                set (k, fxNorm (info[k], def));
            }
            if (type == FX_EQ && format < 6)
            {
                // Alter 3-Band-EQ (Low Shelf, Mitte, High Shelf) wird zu Band 1, 2 und 6 des neuen EQ
                const FxP lo { "", -24, 24, 1, "", 0 }, lf { "", 30, 500, 0.4f, "", 0 }, mf { "", 100, 10000, 0.3f, "", 0 }, hf { "", 1000, 18000, 0.4f, "", 0 };
                const auto band = [&] (int b, int kind, float hz, float gain, float q)
                {
                    const int base = b * FX_EQ_STRIDE;
                    set (base, 1.0f); set (base + 1, fxNorm (info[base + 1], (float) kind)); set (base + 2, fxNorm (info[base + 2], hz));
                    set (base + 3, fxNorm (info[base + 3], gain)); set (base + 4, fxNorm (info[base + 4], q));
                };
                for (int k = 0; k < FX_PARAMS; ++k) set (k, fxNorm (info[k], info[k].def));
                band (0, EQ_LOWSHELF, fxReal (lf, old[1]), fxReal (lo, old[0]), 0.7f);
                band (1, EQ_BELL, fxReal (mf, old[3]), fxReal (lo, old[2]), 1.0f);
                band (5, EQ_HIGHSHELF, fxReal (hf, old[5]), fxReal (lo, old[4]), 0.7f);
            }
        }
    }
    // Was im Zustand fehlt, startet auf Standard statt den alten Wert zu behalten
    std::set<juce::String> have;
    for (auto c : state) have.insert (c.getProperty ("id").toString());
    for (int i = 0; i < NUM_PARAMS; ++i)
        if (const auto id = juce::String (table[(size_t) i].id); have.count (id) == 0)
        {
            juce::ValueTree c ("PARAM"); c.setProperty ("id", id, nullptr); c.setProperty ("value", table[(size_t) i].def, nullptr);
            state.addChild (c, -1, nullptr);
        }
}

void TekkforgeProcessor::stateFromXml (const juce::XmlElement& xml)
{
    if (! xml.hasTagName (apvts.state.getType())) return;
    auto state = juce::ValueTree::fromXml (xml);
    migrateOldState (state);
    {
        // Reihenfolge der FX-Kette, je Bereich muss sie jeden Slot genau einmal enthalten
        auto ord = juce::StringArray::fromTokens (state.getProperty ("fxorder").toString(), ",", "");
        resetFxOrder();
        if (ord.size() == NUM_SLOTS)
        {
            bool ok = true;
            for (int sc = 0; sc < NUM_FX_SCOPES && ok; ++sc)
            {
                std::vector<int> seen;
                for (int i = scopeFirst (sc); i < scopeFirst (sc) + scopeCount (sc); ++i)
                {
                    const int v = ord[i].getIntValue();
                    ok = ok && v >= scopeFirst (sc) && v < scopeFirst (sc) + scopeCount (sc) && std::find (seen.begin(), seen.end(), v) == seen.end();
                    seen.push_back (v);
                }
            }
            if (ok) for (int i = 0; i < NUM_SLOTS; ++i) fxOrder[(size_t) i].store (ord[i].getIntValue());
        }
        state.removeProperty ("fxorder", nullptr);
        auto br = juce::StringArray::fromTokens (state.getProperty ("fxbranch").toString(), ",", "");
        if (br.size() == NUM_SLOTS) for (int i = 0; i < NUM_SLOTS; ++i) fxBranch[(size_t) i].store (br[i].getIntValue() != 0 ? 1 : 0);
        auto bm = juce::StringArray::fromTokens (state.getProperty ("fxbmix").toString(), ",", "");
        if (bm.size() == NUM_FX_SCOPES) for (int i = 0; i < NUM_FX_SCOPES; ++i) branchMix[(size_t) i].store (juce::jlimit (0.0f, 1.0f, bm[i].getFloatValue()));
        state.removeProperty ("fxbranch", nullptr); state.removeProperty ("fxbmix", nullptr);
    }
    for (int sl = 0; sl < NUM_SLOTS; ++sl) resetFxCurve (sl, (int) state.getChildWithProperty ("id", "s" + juce::String (sl) + "_type").getProperty ("value", 0));
    if (auto c = state.getChildWithName ("FXCURVES"); c.isValid())
    {
        for (int sl = 0; sl < NUM_SLOTS; ++sl)
        {
            auto t = juce::StringArray::fromTokens (c.getProperty ("c" + juce::String (sl)).toString(), ",", "");
            if (t.size() == FX_CURVE_POINTS)
                for (int i = 0; i < FX_CURVE_POINTS; ++i) fxCurves[(size_t) sl][(size_t) i].store (juce::jlimit (0.0f, 1.0f, t[i].getFloatValue()));
        }
        state.removeChild (c, nullptr);
    }
    resetEnvShapes();
    roll.on.store (0); roll.layer.store (1); roll.rate.store (2);
    if (auto c = state.getChildWithName ("ENVSHAPES"); c.isValid())
    {
        const int stride = (int) c.getProperty ("stride", 2);       // 0.6 und 0.7 hatten zwei Kurven je Ebene
        for (int i = 0; i < (int) envShapes.size(); ++i)
        {
            const int src = stride == ENV_KINDS ? i : (i % ENV_KINDS < stride ? (i / ENV_KINDS) * stride + i % ENV_KINDS : -1);
            if (src < 0) continue;
            auto t = juce::StringArray::fromTokens (c.getProperty ("e" + juce::String (src)).toString(), ",", "");
            if (t.size() < 2) continue;
            const int n = juce::jlimit (2, ENV_NODES, t[1].getIntValue());
            if (t.size() < 2 + n * 3) continue;
            std::vector<std::array<float, 3>> pts;
            for (int k = 0; k < n; ++k) pts.push_back ({ t[2 + k * 3].getFloatValue(), t[3 + k * 3].getFloatValue(), t[4 + k * 3].getFloatValue() });
            envShapes[(size_t) i].set (pts); envShapes[(size_t) i].on.store (t[0].getIntValue() != 0 ? 1 : 0);
        }
        auto r = juce::StringArray::fromTokens (c.getProperty ("roll").toString(), ",", "");
        if (r.size() == 3) { roll.on.store (r[0].getIntValue() != 0 ? 1 : 0); roll.layer.store (juce::jlimit (0, NUM_LAYERS - 1, r[1].getIntValue())); roll.rate.store (juce::jlimit (0, 13, r[2].getIntValue())); }
        state.removeChild (c, nullptr);
    }
    ++kickVersion;
    if (auto c = state.getChildWithName ("CURVES"); c.isValid())
    {
        for (int l = 0; l < NUM_LFOS; ++l)
        {
            auto s = juce::StringArray::fromTokens (c.getProperty ("l" + juce::String (l)).toString(), ",", "");
            for (int i = 0; i < juce::jmin (LFO_POINTS, s.size()); ++i)
                curves[(size_t) l][(size_t) i].store (s[i].getFloatValue());
        }
        state.removeChild (c, nullptr);
    }
    if (! restoring) for (int m = 0; m < NUM_MODES * NUM_LAYERS; ++m) if (liveSamples[(size_t) m] != nullptr) installSample (m, nullptr);
    if (auto smp = state.getChildWithName ("SAMPLES"); smp.isValid())
    {
        for (auto e : smp)
        {
            auto d = std::make_unique<SampleData>();
            d->rate = (float) e.getProperty ("rate");
            d->name = e.getProperty ("name").toString().toStdString();
            const auto read = [] (const juce::var& v, std::vector<float>& out)
            {
                juce::MemoryBlock mb;
                if (! mb.fromBase64Encoding (v.toString())) return;
                out.resize (mb.getSize() / sizeof (float));
                std::memcpy (out.data(), mb.getData(), out.size() * sizeof (float));
            };
            read (e.getProperty ("l"), d->l);
            if (e.hasProperty ("r")) read (e.getProperty ("r"), d->r);
            installSample (juce::jlimit (0, NUM_MODES * NUM_LAYERS - 1, (int) e.getProperty ("slot")), std::move (d));
        }
        state.removeChild (smp, nullptr);
    }
    apvts.replaceState (state);
}

void TekkforgeProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    if (auto xml = stateToXml()) copyXmlToBinary (*xml, dest);
}
void TekkforgeProcessor::setStateInformation (const void* data, int size)
{
    if (auto xml = getXmlFromBinary (data, size)) stateFromXml (*xml);
    undoStack.clear(); redoStack.clear(); undoCurrent = {}; takeUndo();
}

juce::File TekkforgeProcessor::presetFolder() const
{
    auto f = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Tekkforge").getChildFile ("Presets");
    f.createDirectory();
    return f;
}
juce::Array<juce::File> TekkforgeProcessor::listPresets() const
{
    auto a = presetFolder().findChildFiles (juce::File::findFiles, false, "*.tkf");
    a.sort();
    return a;
}
bool TekkforgeProcessor::savePresetFile (const juce::File& file)
{
    auto xml = stateToXml();
    if (xml == nullptr) return false;
    juce::TemporaryFile tmp (file);
    {
        juce::FileOutputStream raw (tmp.getFile());
        if (raw.failedToOpen()) return false;
        juce::GZIPCompressorOutputStream gz (raw);
        gz.writeText (xml->toString(), false, false, nullptr);
    }
    if (! tmp.overwriteTargetFileWithTemporary()) return false;
    currentPreset = file.getFileNameWithoutExtension();
    return true;
}
bool TekkforgeProcessor::loadPresetFile (const juce::File& file)
{
    juce::FileInputStream raw (file);
    if (raw.failedToOpen()) return false;
    juce::GZIPDecompressorInputStream gz (raw);
    auto xml = juce::parseXML (gz.readEntireStreamAsString());
    if (xml == nullptr || ! xml->hasTagName (apvts.state.getType())) return false;
    stateFromXml (*xml);
    currentPreset = file.getFileNameWithoutExtension();
    return true;
}
std::unique_ptr<SampleData> TekkforgeProcessor::renderSound (int note, juce::String& message)
{
    float v[NUM_PARAMS]; snapshot (v);
    // Rendern immer mit 4x Oversampling: sauberer Export, live bleibt deine Einstellung
    const int mode = (int) v[G_MODE], q = 2, factor = 1 << q;
    const float* m = v + modeParam (mode, 0);
    const double rate = baseRate;
    constexpr int block = 512;
    constexpr double maxSeconds = 20.0;

    auto eng = std::make_unique<Engine>();
    eng->allocate ((float) rate * (float) factor); eng->setSampleRate ((float) rate * (float) factor);
    eng->curves = &curves; eng->samples = samples; eng->fxOrder = fxOrder.data(); eng->fxCurves = &fxCurves; eng->envShapes = &envShapes; eng->roll = &roll; eng->fxBranch = fxBranch.data(); eng->branchMix = branchMix.data(); eng->reset();

    std::unique_ptr<juce::dsp::Oversampling<float>> over;
    if (q > 0)
    {
        over = std::make_unique<juce::dsp::Oversampling<float>> (2, (size_t) q, juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR, true, false);
        over->initProcessing ((size_t) block); over->reset();
    }

    // Die Stille muss laenger sein als jede Pause zwischen zwei Delay-Echos
    double silenceNeeded = 0.3;
    for (int s = 0; s < NUM_SLOTS; ++s)
        if ((int) v[slotParam (s, S_TYPE)] == FX_DELAY && v[slotParam (s, S_ON)] > 0.5f)
            silenceNeeded = juce::jmax (silenceNeeded, fxReal (fxInfo (FX_DELAY)[0], v[slotParam (s, S_P1)]) * 0.001 + 0.1);

    double noteLen = 0.02;
    for (int l = 0; l < NUM_LAYERS; ++l)
    {
        const float* q = m + Y (l, 0);
        if (q[LY_MUTE] > 0.5f) continue;
        noteLen = juce::jmax (noteLen, (double) (q[LY_ATT] + q[LY_LEN]) * 0.001);
    }

    auto out = std::make_unique<SampleData>();
    out->rate = (float) rate;
    juce::AudioBuffer<float> buf (2, block);
    const auto bpm = lastBpm.load();
    const int latency = over != nullptr ? (int) std::round (over->getLatencyInSamples()) : 0;
    const int maxSamples = (int) (maxSeconds * rate), silenceTarget = (int) (silenceNeeded * rate);
    int done = 0, quiet = 0, lastLoud = 0;
    bool off = false;
    float peak = 0;
    eng->noteOn (note, 1.0f, v);
    while (done < maxSamples && (quiet < silenceTarget || ! off || eng->activeVoices() > 0))
    {
        if (! off && (double) done / rate >= noteLen) { eng->noteOff (note, v); off = true; }
        buf.clear();
        juce::dsp::AudioBlock<float> ab (buf), up = ab;
        if (over != nullptr) up = over->processSamplesUp (ab);
        eng->process (up.getChannelPointer (0), up.getChannelPointer (1), block * factor, v, bpm, -1.0);
        if (over != nullptr) over->processSamplesDown (ab);
        const auto* L = buf.getReadPointer (0); const auto* R = buf.getReadPointer (1);
        for (int i = 0; i < block; ++i)
        {
            const float a = juce::jmax (std::fabs (L[i]), std::fabs (R[i]));
            peak = juce::jmax (peak, a);
            if (a > 0.0002f) { lastLoud = done + i; quiet = 0; } else ++quiet;
        }
        out->l.insert (out->l.end(), L, L + block);
        out->r.insert (out->r.end(), R, R + block);
        done += block;
    }
    if (peak < 0.0002f) { message = juce::String::fromUTF8 ("Der Sound ist stumm, deshalb wurde nichts geändert."); return nullptr; }

    // Latenz vorn und Stille hinten abschneiden, Ende weich ausblenden
    const int end = juce::jmin ((int) out->l.size(), lastLoud + (int) (0.01 * rate));
    out->l.erase (out->l.begin() + end, out->l.end()); out->r.erase (out->r.begin() + end, out->r.end());
    out->l.erase (out->l.begin(), out->l.begin() + latency); out->r.erase (out->r.begin(), out->r.begin() + latency);
    const int fade = juce::jmin ((int) out->l.size(), (int) (0.005 * rate));
    for (int i = 0; i < fade; ++i)
    {
        const float g = (float) i / (float) fade;
        out->l[out->l.size() - 1 - (size_t) i] *= g; out->r[out->r.size() - 1 - (size_t) i] *= g;
    }
    bool mono = true;
    for (size_t i = 0; i < out->l.size() && mono; ++i) mono = std::fabs (out->l[i] - out->r[i]) < 1.0e-6f;
    if (mono) { out->r.clear(); out->r.shrink_to_fit(); }

    static const char* n[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    out->name = std::string (modeName (mode)) + " gerendert " + n[note % 12] + std::to_string (note / 12);
    return out;
}

void TekkforgeProcessor::applyRendered (std::unique_ptr<SampleData> data, int mode, int note)
{
    resetToDefaults();
    installSample (sampleSlot (mode, 0), std::move (data));
    for (const auto& f : frozenValues (mode, note))
    {
        auto* p = param (f.index);
        p->beginChangeGesture(); p->setValueNotifyingHost (p->convertTo0to1 (f.value)); p->endChangeGesture();
    }
}

void TekkforgeProcessor::resetToDefaults()
{
    for (int i = 0; i < NUM_PARAMS; ++i) { auto* p = param (i); p->setValueNotifyingHost (p->getDefaultValue()); }
    for (int m = 0; m < NUM_MODES * NUM_LAYERS; ++m) if (liveSamples[(size_t) m] != nullptr) installSample (m, nullptr);
    for (int l = 0; l < NUM_LFOS; ++l) shapeLane (l, 3);
    resetFxOrder();
    for (int sl = 0; sl < NUM_SLOTS; ++sl) resetFxCurve (sl, FX_OFF);
    resetEnvShapes();
    roll.on.store (0); roll.layer.store (1); roll.rate.store (2);
    ++kickVersion;
    currentPreset = {};
}

juce::AudioProcessorEditor* TekkforgeProcessor::createEditor() { return new TekkforgeEditor (*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new TekkforgeProcessor(); }
