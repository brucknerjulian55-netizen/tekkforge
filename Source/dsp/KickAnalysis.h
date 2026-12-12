// Tekkforge - Kick-Analyse: liest aus einem Kick-Sample Tonhoehen- und Lautstaerkekurve,
// Grundton des Tails und den Klick-Anteil. Ohne JUCE, damit sie sich testen laesst.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace tk
{
struct KickAnalysis
{
    bool ok = false;
    float startHz = 0, endHz = 0;            // Tonhoehe am Anschlag und im Tail
    float pitchSemis = 0, pitchMs = 0;       // Sweep in Halbtoenen und wie lange er dauert
    float lengthMs = 0, attackMs = 0;        // bis -45 dB unter der Spitze, Zeit bis zur Spitze
    float click = 0;                         // Anteil ueber 2 kHz in den ersten 10 ms, 0..1
    std::vector<std::array<float, 3>> pitchNodes, ampNodes;   // fuer die gezeichneten Kurven (x, y, Biegung)
    int endNote = 0; float endCents = 0;     // naechster MIDI-Ton zum Tail
};

namespace kickdetail
{
    /** Tonhoehe ueber die Zeit aus Nulldurchgaengen eines tiefpassgefilterten Signals. t in s, f in Hz. */
    inline void trackPitch (const std::vector<float>& x, float sr, std::vector<float>& t, std::vector<float>& f)
    {
        // zweimal Tiefpass bei 1 kHz: der Klick soll die Messung nicht stoeren
        std::vector<float> y (x.size());
        const float a = 1.0f - std::exp (-2.0f * 3.14159265f * 1000.0f / sr);
        float s1 = 0, s2 = 0;
        for (size_t i = 0; i < x.size(); ++i) { s1 += a * (x[i] - s1); s2 += a * (s1 - s2); y[i] = s2; }
        double lastCross = -1;
        for (size_t i = 1; i < y.size(); ++i)
            if (y[i - 1] <= 0 && y[i] > 0)
            {
                const double frac = (double) (i - 1) + (double) (-y[i - 1]) / (double) (y[i] - y[i - 1] + 1e-12f);
                if (lastCross >= 0)
                {
                    const double period = (frac - lastCross) / sr;
                    if (period > 1.0 / 2000.0 && period < 1.0 / 15.0) { t.push_back ((float) (0.5 * (frac + lastCross) / sr)); f.push_back ((float) (1.0 / period)); }
                }
                lastCross = frac;
            }
        // Ausreisser glaetten: Median ueber 5
        if (f.size() >= 5)
        {
            std::vector<float> g (f);
            for (size_t i = 2; i + 2 < f.size(); ++i) { float w[5] = { f[i - 2], f[i - 1], f[i], f[i + 1], f[i + 2] }; std::nth_element (w, w + 2, w + 5); g[i] = w[2]; }
            f = g;
        }
    }
}

/** x = Mono-Signal, sr = Abtastrate */
inline KickAnalysis analyzeKick (std::vector<float> x, float sr)
{
    KickAnalysis r;
    if (x.size() < (size_t) (sr * 0.03f)) return r;
    // Anfang suchen und normalisieren
    float peak = 0; for (float v : x) peak = std::max (peak, std::fabs (v));
    if (peak < 1e-4f) return r;
    size_t on = 0; while (on < x.size() && std::fabs (x[on]) < peak * 0.03f) ++on;
    x.erase (x.begin(), x.begin() + (std::ptrdiff_t) on);
    for (auto& v : x) v /= peak;

    // Lautstaerke: RMS in 2-ms-Fenstern
    const int win = std::max (8, (int) (sr * 0.002f));
    std::vector<float> env;
    for (size_t i = 0; i + (size_t) win <= x.size(); i += (size_t) win)
    { double e = 0; for (int k = 0; k < win; ++k) e += (double) x[i + (size_t) k] * x[i + (size_t) k]; env.push_back ((float) std::sqrt (e / win)); }
    if (env.size() < 4) return r;
    const float envPeak = *std::max_element (env.begin(), env.end());
    const size_t peakIdx = (size_t) (std::max_element (env.begin(), env.end()) - env.begin());
    size_t last = peakIdx; for (size_t i = peakIdx; i < env.size(); ++i) if (env[i] > envPeak * 0.0056f) last = i;   // -45 dB
    const float winMs = 1000.0f * (float) win / sr;
    r.lengthMs = (float) (last + 1) * winMs; r.attackMs = (float) peakIdx * winMs;

    // Tonhoehe
    std::vector<float> tt, ff; kickdetail::trackPitch (x, sr, tt, ff);
    const float lenS = r.lengthMs * 0.001f;
    std::vector<float> tail;
    for (size_t i = 0; i < tt.size(); ++i) if (tt[i] > lenS * 0.45f && tt[i] < lenS * 0.9f) tail.push_back (ff[i]);
    if (tail.size() < 3) for (size_t i = ff.size() / 2; i < ff.size(); ++i) tail.push_back (ff[i]);
    if (tail.empty()) return r;
    std::nth_element (tail.begin(), tail.begin() + (std::ptrdiff_t) (tail.size() / 2), tail.end());
    r.endHz = tail[tail.size() / 2];
    // Start: Kicks fallen fast exponentiell, also ln(f - Tail) gegen die Zeit als Gerade anpassen und auf t = 0 zurueckrechnen.
    // Der erste gemessene Zyklus allein mittelt schon zu viel weg.
    {
        double sx = 0, sy = 0, sxx = 0, sxy = 0; int n = 0;
        for (size_t i = 0; i < tt.size() && n < 12; ++i)
        {
            const float over = ff[i] - r.endHz;
            if (over < r.endHz * 0.15f) break;
            const double xx = tt[i], yy = std::log ((double) over);
            sx += xx; sy += yy; sxx += xx * xx; sxy += xx * yy; ++n;
        }
        if (n >= 3 && (n * sxx - sx * sx) > 1e-12)
        {
            const double b = (n * sxy - sx * sy) / (n * sxx - sx * sx), a0 = (sy - b * sx) / n;
            r.startHz = r.endHz + (float) std::exp (a0);
        }
        else r.startHz = ff.empty() ? r.endHz : ff.front();
        r.startHz = std::clamp (r.startHz, r.endHz, r.endHz * 64.0f);
    }
    r.pitchSemis = 12.0f * std::log2 (r.startHz / r.endHz);
    // Sweep-Dauer: bis die Tonhoehe weniger als einen halben Halbton ueber dem Tail liegt
    r.pitchMs = 5.0f;
    for (size_t i = 0; i < tt.size(); ++i) if (12.0f * std::log2 (std::max (ff[i], r.endHz) / r.endHz) > 0.5f) r.pitchMs = tt[i] * 1000.0f;
    r.pitchMs = std::clamp (r.pitchMs, 2.0f, std::max (2.0f, r.lengthMs));

    // Kurve der Tonhoehe: Halbtoene ueber dem Tail relativ zum Sweep, an sieben Stellen
    const auto semisAt = [&] (float ts) -> float
    {
        if (tt.empty()) return 0;
        size_t k = 0; while (k + 1 < tt.size() && tt[k + 1] < ts) ++k;
        float hz = ff[k];
        if (k + 1 < tt.size() && tt[k + 1] > tt[k]) { const float u = std::clamp ((ts - tt[k]) / (tt[k + 1] - tt[k]), 0.0f, 1.0f); hz = ff[k] + (ff[k + 1] - ff[k]) * u; }
        return 12.0f * std::log2 (std::max (hz, r.endHz) / r.endHz);
    };
    r.pitchNodes.clear();
    for (float xn : { 0.0f, 0.06f, 0.15f, 0.3f, 0.5f, 0.75f, 1.0f })
    {
        // vor dem ersten Messpunkt gilt die zurueckgerechnete Kurve
        const float ts = xn * r.pitchMs * 0.001f;
        float sm = semisAt (ts);
        if (! tt.empty() && ts < tt.front()) { const float u = ts / tt.front(); sm = r.pitchSemis + (semisAt (tt.front()) - r.pitchSemis) * u; }
        const float y = xn == 0.0f ? 1.0f : (r.pitchSemis > 0.1f ? std::clamp (sm / r.pitchSemis, 0.0f, 1.0f) : 0.0f);
        r.pitchNodes.push_back ({ xn, xn == 1.0f ? 0.0f : y, 0.0f });
    }
    // Kurve der Lautstaerke ueber Attack + Laenge
    r.ampNodes.clear();
    const auto envAt = [&] (float ms) { const size_t k = std::min (env.size() - 1, (size_t) (ms / winMs)); return env[k] / envPeak; };
    const float aX = r.lengthMs > 0 ? r.attackMs / r.lengthMs : 0;
    if (aX > 0.01f) r.ampNodes.push_back ({ 0.0f, envAt (0), 0.0f });
    r.ampNodes.push_back ({ aX > 0.01f ? aX : 0.0f, 1.0f, 0.0f });
    for (float xn : { 0.08f, 0.18f, 0.32f, 0.5f, 0.7f, 0.86f })
        if (xn > aX + 0.02f) r.ampNodes.push_back ({ xn, envAt (xn * r.lengthMs), 0.0f });
    r.ampNodes.push_back ({ 1.0f, 0.0f, 0.0f });
    if (r.ampNodes.size() > 10) r.ampNodes.resize (10);

    // Klick: Anteil der Hoehen in den ersten 10 ms
    {
        const size_t n = std::min (x.size(), (size_t) (sr * 0.01f));
        double all = 0, hi = 0; float p1 = 0, p2 = 0;
        for (size_t i = 0; i < n; ++i) { const float d2 = x[i] - 2 * p1 + p2; p2 = p1; p1 = x[i]; all += (double) x[i] * x[i]; hi += (double) d2 * d2; }
        r.click = all > 0 ? (float) std::clamp (hi / all * 40.0, 0.0, 1.0) : 0.0f;
    }
    const float midi = 69.0f + 12.0f * std::log2 (r.endHz / 440.0f);
    r.endNote = (int) std::lround (midi); r.endCents = (midi - (float) r.endNote) * 100.0f;
    r.ok = r.endHz > 20.0f && r.endHz < 400.0f;
    return r;
}
} // namespace tk
