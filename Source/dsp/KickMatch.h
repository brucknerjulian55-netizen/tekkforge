// Tekkforge - Kick nachbauen, Teil 2: Klangfarbe. Die Kick-Analyse liefert Tonhoehe und Lautstaerke,
// hier wird dazu gesucht, welche Welle, Position und Drive der Ebene am naechsten an das Sample kommen.
// Jede Variante wird mit der echten Engine gerendert und an ihren Obertoenen gemessen. Dazu wird der
// Klick am Anfang herausgeloest. Ohne JUCE, damit es sich testen laesst.
#pragma once
#include "Engine.h"
#include "KickAnalysis.h"
#include <functional>
#include <memory>
#include <cstdio>
#include <cstdlib>

namespace tk
{
struct KickTimbre
{
    int table = 0; float wave = 0, drive = 0; int driveType = 0;
    float match = 0;                         // 0..100 %: wie nah die Obertoene am Original liegen
    float sineMatch = 0;                     // zum Vergleich: reiner Sinus wie bisher
    std::vector<float> click;                // herausgeloester Klick (44,1 kHz, normalisiert), leer wenn kaum Klick
    float clickLevel = 0;                    // Pegel fuer die Klick-Ebene 0..1
    std::array<float, 10> origHarm {}, bestHarm {};   // Obertoene in dB relativ zum Grundton, fuer die Anzeige
};

namespace kickmatch
{
    /** Obertoene 1..10 eines Kick-Koerpers in dB relativ zum Grundton, gemessen im Ausklang */
    inline std::array<float, 10> harmonics (const std::vector<float>& xIn, float sr)
    {
        std::array<float, 10> h {}; h.fill (-60.0f);
        const auto a = analyzeKick (xIn, sr);
        if (! a.ok || a.endHz <= 0) return h;
        // gleicher Anfang wie in der Analyse
        float peak = 0; for (float v : xIn) peak = std::max (peak, std::fabs (v));
        size_t on = 0; while (on < xIn.size() && std::fabs (xIn[on]) < peak * 0.03f) ++on;
        const float t0 = std::max (a.pitchMs * 1.1f, a.lengthMs * 0.18f) * 0.001f, t1 = std::max (t0 + 0.03f, a.lengthMs * 0.6f * 0.001f);
        const size_t i0 = on + (size_t) (t0 * sr), i1 = std::min (xIn.size(), on + (size_t) (t1 * sr));
        if (i1 <= i0 + 64) return h;
        double ref = 0;
        for (int k = 1; k <= 10; ++k)
        {
            // Goertzel mit Hann-Fenster bei k * Grundton
            const double w = 2.0 * 3.14159265358979 * k * a.endHz / sr;
            if (k * a.endHz > sr * 0.45f) break;
            double re = 0, im = 0; const size_t n = i1 - i0;
            for (size_t i = 0; i < n; ++i)
            {
                const double win = 0.5 - 0.5 * std::cos (2.0 * 3.14159265358979 * (double) i / (double) (n - 1));
                re += xIn[i0 + i] * win * std::cos (w * (double) i); im -= xIn[i0 + i] * win * std::sin (w * (double) i);
            }
            const double mag = std::sqrt (re * re + im * im) + 1e-12;
            if (k == 1) ref = mag;
            h[(size_t) k - 1] = std::max (-60.0f, (float) (20.0 * std::log10 (mag / ref)));
        }
        return h;
    }
    /** Abstand zweier Oberton-Profile in dB (Grundton zaehlt nicht, tiefe Obertoene zaehlen mehr) */
    inline float distance (const std::array<float, 10>& a, const std::array<float, 10>& b)
    {
        float s = 0, w = 0;
        for (int k = 1; k < 10; ++k) { const float wk = 1.0f / std::sqrt ((float) k); s += wk * std::fabs (std::max (a[(size_t) k], -50.0f) - std::max (b[(size_t) k], -50.0f)); w += wk; }
        return s / w;
    }
    inline float matchPercent (float dist) { return 100.0f * std::exp (-dist / 12.0f); }

    inline size_t onsetOf (const std::vector<float>& x, float& peak)
    {
        peak = 0; for (float v : x) peak = std::max (peak, std::fabs (v));
        size_t on = 0; while (on < x.size() && std::fabs (x[on]) < peak * 0.03f) ++on;
        return on;
    }
    /** Klick = was vom Original uebrig bleibt, wenn der nachgebaute Koerper abgezogen wird (erste 25 ms).
        Beide auf Spitze 1, Anfang uebereinander, Feinabgleich per Kreuzkorrelation, Rest ueber 700 Hz. */
    inline std::vector<float> extractClick (const std::vector<float>& orig, const std::vector<float>& synth, float sr, float& level)
    {
        level = 0;
        float po = 0, ps = 0; const size_t oo = onsetOf (orig, po), os = onsetOf (synth, ps);
        if (po < 1e-4f || ps < 1e-4f) return {};
        const int pre = (int) (sr * 0.001f), n = (int) (sr * 0.025f), maxLag = (int) (sr * 0.002f);
        const auto O = [&] (int i) { const long k = (long) oo - pre + i; return k >= 0 && k < (long) orig.size() ? orig[(size_t) k] / po : 0.0f; };
        const auto S = [&] (int i) { const long k = (long) os - pre + i; return k >= 0 && k < (long) synth.size() ? synth[(size_t) k] / ps : 0.0f; };
        int lag = 0; double bestC = -1e9;
        for (int l = -maxLag; l <= maxLag; ++l) { double c = 0; for (int i = 0; i < n; ++i) c += O (i) * S (i + l); if (c > bestC) { bestC = c; lag = l; } }
        // Pegel des Koerpers passend skalieren (kleinste Quadrate)
        double num = 0, den = 0; for (int i = 0; i < n; ++i) { num += O (i) * S (i + lag); den += S (i + lag) * S (i + lag); }
        const float g = den > 0 ? (float) (num / den) : 1.0f;
        std::vector<float> y ((size_t) n);
        for (int i = 0; i < n; ++i) y[(size_t) i] = O (i) - g * S (i + lag);
        // Rest ueber 700 Hz (RBJ-Hochpass, vor und zurueck ohne Phasenversatz)
        const float w = 2.0f * 3.14159265f * 700.0f / sr, c = std::cos (w), al = std::sin (w) / (2.0f * 0.707f), a0 = 1 + al;
        struct Hp { float b0, b1, b2, a1, a2, z1 = 0, z2 = 0; float process (float x) { const float o = b0 * x + z1; z1 = b1 * x - a1 * o + z2; z2 = b2 * x - a2 * o; return o; } };
        Hp h1 { (1 + c) / 2 / a0, -(1 + c) / a0, (1 + c) / 2 / a0, -2 * c / a0, (1 - al) / a0 }, h2 = h1;
        for (auto& v : y) v = h2.process (h1.process (v));
        h1.z1 = h1.z2 = h2.z1 = h2.z2 = 0;
        for (int i = n - 1; i >= 0; --i) y[(size_t) i] = h2.process (h1.process (y[(size_t) i]));
        const int fade = (int) (sr * 0.012f);
        for (int i = n - fade; i < n; ++i) y[(size_t) i] *= 0.5f + 0.5f * std::cos (3.14159265f * (float) (i - (n - fade)) / (float) fade);
        float cp = 0; for (float v : y) cp = std::max (cp, std::fabs (v));
        if (std::getenv ("TK_CLICKDBG")) std::printf ("  Klick-Rest %.3f\n", cp);
        if (cp < 0.08f) return {};                     // kaum Klick: keine Klick-Ebene
        level = std::clamp (cp * 1.1f, 0.0f, 1.0f);
        std::vector<float> out; const float step = sr / 44100.0f;      // die Klick-Datei wird mit 44,1 kHz geschrieben
        for (float p = 0; p < (float) (n - 1); p += step) { const int i = (int) p; const float f = p - (float) i; out.push_back ((y[(size_t) i] * (1 - f) + y[(size_t) i + 1] * f) / cp); }
        return out;
    }
}

/** base: alle Parameter (echte Werte) mit schon gesetzter Tonhoehe/Laenge aus der Kick-Analyse.
    shapes: gezeichnete Kurven (Tonhoehe/Lautstaerke der Ebene). progress bekommt 0..1. */
inline KickTimbre matchKickTimbre (const std::vector<float>& sample, float sr, std::vector<float> base, const EnvShapes* shapes,
                                   int mode, int layer, int note, const std::function<void (float)>& progress = {})
{
    KickTimbre r;
    const auto orig = analyzeKick (sample, sr);
    r.origHarm = kickmatch::harmonics (sample, sr);

    // Nur diese Ebene, ohne Effekte: gemessen wird der rohe Koerper
    for (int l = 0; l < NUM_LAYERS; ++l) { base[(size_t) modeParam (mode, Y (l, LY_MUTE))] = l == layer ? 0.0f : 1.0f; base[(size_t) modeParam (mode, Y (l, LY_SOLO))] = 0; }
    for (int s = 0; s < NUM_SLOTS; ++s) base[(size_t) slotParam (s, S_ON)] = 0;
    base[G_MODE] = (float) mode; base[G_LIMIT] = 0;
    const float renderSr = sr;
    const float lenS = std::clamp ((orig.ok ? orig.lengthMs : 400.0f) * 0.001f + 0.1f, 0.25f, 2.0f);
    WavetableBank::get().wait();
    auto eng = std::make_unique<Engine>(); eng->allocate (renderSr); eng->setSampleRate (renderSr); eng->envShapes = shapes;
    std::vector<float> L, R;
    const auto renderWith = [&] (int table, float wave, float drv, int dType) -> std::array<float, 10>
    {
        auto v = base;
        const auto set = [&] (int p, float x) { v[(size_t) modeParam (mode, Y (layer, p))] = x; };
        set (LY_TABLE, (float) table); set (LY_WAVE, wave); set (LY_DRV, drv); set (LY_DRVTYPE, (float) dType); set (LY_DRV2, 0);
        set (LY_H2, 0); set (LY_H3, 0); set (LY_H5, 0); set (LY_FTYPE, 9); set (LY_PREAMT, 0); set (LY_UNI, 1);
        const int n = (int) (renderSr * lenS); L.assign ((size_t) n, 0.0f); R.assign ((size_t) n, 0.0f);
        eng->reset(); eng->noteOn (note, 1.0f, v.data());
        for (int i = 0; i < n; i += 64) eng->process (L.data() + i, R.data() + i, std::min (64, n - i), v.data(), 150.0, -1.0);
        return kickmatch::harmonics (L, renderSr);
    };
    struct Cand { int table; float wave, drv; int dType; float dist; };
    std::vector<Cand> tried;
    const int tables[] = { 0, 36, 37, 38, 39, 40, 41, 42, 43 };
    const float waves[] = { 0.0f, 0.5f, 1.0f }, drives[] = { 0.0f, 0.3f, 0.6f };
    const int total = 9 * 3 * 3 + 2 * 5 * 3 * 3; int done = 0;
    const auto tick = [&] { ++done; if (progress) progress ((float) done / (float) total); };
    for (int t : tables)
        for (float w : waves)
        {
            if (t == 0 && w > 0) { done += 3; continue; }          // Sinus hat keine Positionen
            for (float d : drives) { tried.push_back ({ t, w, d, 0, kickmatch::distance (renderWith (t, w, d, 0), r.origHarm) }); tick(); }
        }
    // fein: Drive-Arten, Position und Drive rund um die zwei besten Wellen
    std::sort (tried.begin(), tried.end(), [] (const Cand& a, const Cand& b) { return a.dist < b.dist; });
    std::vector<Cand> seeds { tried[0] };
    for (const auto& c : tried) if (c.table != tried[0].table) { seeds.push_back (c); break; }
    for (const auto& best : seeds)
    for (int dt : { 0, 1, 2, 3, 4 })
        for (float dw : { -0.2f, 0.0f, 0.2f })
            for (float dd : { -0.12f, 0.0f, 0.12f })
            {
                const float w = std::clamp (best.wave + dw, 0.0f, 1.0f), d = std::clamp (best.drv + dd, 0.0f, 1.0f);
                if (best.table == 0 && dw != 0) { tick(); continue; }
                tried.push_back ({ best.table, w, d, dt, kickmatch::distance (renderWith (best.table, w, d, dt), r.origHarm) }); tick();
            }
    const auto best = *std::min_element (tried.begin(), tried.end(), [] (const Cand& a, const Cand& b) { return a.dist < b.dist; });
    r.table = best.table; r.wave = best.wave; r.drive = best.drv; r.driveType = best.dType;
    r.match = kickmatch::matchPercent (best.dist);
    r.bestHarm = renderWith (best.table, best.wave, best.drv, best.dType);
    // Klick nur, wenn das Original am Anfang deutlich mehr Hoehen hat als der nachgebaute Koerper
    const float synthClick = analyzeKick (L, sr).click;
    if (std::getenv ("TK_CLICKDBG")) std::printf ("  Hoehen am Anfang: Original %.2f, Nachbau %.2f\n", orig.click, synthClick);
    if (orig.click - synthClick > 0.12f) r.click = kickmatch::extractClick (sample, L, sr, r.clickLevel);     // L = gerade gerenderter bester Koerper
    r.sineMatch = kickmatch::matchPercent (kickmatch::distance (renderWith (0, 0, 0, 0), r.origHarm));
    if (progress) progress (1.0f);
    return r;
}
}
