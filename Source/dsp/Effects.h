// Tekkforge - FX-Slot. Jeder Slot besitzt eigene Zustaende, deshalb kann jeder Effekt mehrfach laufen.
#pragma once
#include "Params.h"
#include <cstring>
#include <vector>

namespace tk
{
constexpr float kPi = 3.14159265358979f;
constexpr int MAX_CHUNK = 128;
inline float dbToGain (float db) { return std::pow (10.0f, db * 0.05f); }
inline float softClip (float x)  // schnelle tanh-Naeherung
{
    if (x > 3.0f) return 1.0f;
    if (x < -3.0f) return -1.0f;
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}
inline float shape (float x, int type, float asym = 0.0f)
{
    switch (type)
    {
        case 0: return softClip (x);
        case 1: return std::clamp (x, -1.0f, 1.0f);
        case 2: return std::sin (std::clamp (x, -32.0f, 32.0f) * 1.5707963f);
        case 4: { const float y = x > 0 ? 1.0f - std::exp (-x) : -(1.0f - std::exp (x * 0.6f)) * 0.9f; return y; }      // Tube
        case 5: return x > 0 ? softClip (x) : softClip (x * 0.35f);                                                    // Asym
        case 6: return 2.0f * std::fabs (softClip (x)) - 1.0f;                                                         // Rectify
        case 7: return std::sin (std::clamp (x, -32.0f, 32.0f) * 3.14159f);                                            // Sinus
        case 8: return std::round (softClip (x) * 7.0f) / 7.0f;                                                        // Bit
        case 9: { const float a = std::sin (std::clamp (x, -32.0f, 32.0f) * 2.6f); return softClip (a * a * a * 3.0f + 0.5f * a); }  // Screech
        default:
        {
            // Tekk: asymmetrisch, oben weich und unten hart, ergibt das knurrende Obertonbild
            const float a = 0.25f + asym * 0.5f;
            const float y = softClip (x + a) - softClip (a);
            return std::clamp (y * 1.35f, -1.0f, 0.92f);
        }
    }
}

struct OnePole
{
    float z = 0, a = 1;
    void set (float hz, float sr) { a = 1.0f - std::exp (-2.0f * kPi * std::min (hz, sr * 0.45f) / sr); }
    float lp (float x) { z += a * (x - z); return z; }
    float hp (float x) { return x - lp (x); }
    void reset() { z = 0; }
};

struct Svf  // TPT-Filter, stabil auch bei schneller Modulation
{
    float ic1 = 0, ic2 = 0, g = 0, k = 1, a1 = 0, a2 = 0, a3 = 0;
    void set (float hz, float res, float sr)
    {
        g = std::tan (kPi * std::clamp (hz, 10.0f, sr * 0.45f) / sr);
        k = 2.0f - 1.96f * std::clamp (res, 0.0f, 1.0f);
        a1 = 1.0f / (1.0f + g * (g + k)); a2 = g * a1; a3 = g * a2;
    }
    void tick (float x, float& lo, float& hi, float& band)
    {
        const float v3 = x - ic2, v1 = a1 * ic1 + a2 * v3, v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0f * v1 - ic1; ic2 = 2.0f * v2 - ic2;
        lo = v2; band = v1; hi = x - k * v1 - v2;
    }
    float process (float x, int type)
    {
        float l, h, b; tick (x, l, h, b);
        switch (type) { case 0: return l; case 1: return h; case 2: return b; default: return l + h; }
    }
    void reset() { ic1 = ic2 = 0; }
};

struct Biquad
{
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    float process (float x) { const float y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
    void reset() { z1 = z2 = 0; }
    enum { LOWSHELF, PEAK, HIGHSHELF };
    void set (int kind, float hz, float db, float q, float sr)
    {
        const float A = std::pow (10.0f, db / 40.0f), w = 2.0f * kPi * std::min (hz, sr * 0.45f) / sr;
        const float c = std::cos (w), s = std::sin (w), al = s / (2.0f * q), sq = 2.0f * std::sqrt (A) * al;
        float B0, B1, B2, A0, A1, A2;
        if (kind == PEAK) { B0 = 1 + al * A; B1 = -2 * c; B2 = 1 - al * A; A0 = 1 + al / A; A1 = -2 * c; A2 = 1 - al / A; }
        else if (kind == LOWSHELF)
        { B0 = A * ((A + 1) - (A - 1) * c + sq); B1 = 2 * A * ((A - 1) - (A + 1) * c); B2 = A * ((A + 1) - (A - 1) * c - sq);
          A0 = (A + 1) + (A - 1) * c + sq; A1 = -2 * ((A - 1) + (A + 1) * c); A2 = (A + 1) + (A - 1) * c - sq; }
        else
        { B0 = A * ((A + 1) + (A - 1) * c + sq); B1 = -2 * A * ((A - 1) + (A + 1) * c); B2 = A * ((A + 1) + (A - 1) * c - sq);
          A0 = (A + 1) - (A - 1) * c + sq; A1 = 2 * ((A - 1) - (A + 1) * c); A2 = (A + 1) - (A - 1) * c - sq; }
        b0 = B0 / A0; b1 = B1 / A0; b2 = B2 / A0; a1 = A1 / A0; a2 = A2 / A0;
    }
};

struct Phaser
{
    static constexpr int MAX_STAGES = 24;
    float z[2][MAX_STAGES] {}, fb[2] {}, phase = 0, held = 0, fbLp[2] {}, coef[2][MAX_STAGES] {};
    unsigned rng = 0x2545F491u; int count = 0;
    void reset() { std::memset (z, 0, sizeof z); fb[0] = fb[1] = 0; fbLp[0] = fbLp[1] = 0; count = 0; }
    float wave (float ph, int form)
    {
        switch (form)
        {
            case 1: return 1.0f - 4.0f * std::fabs (ph - 0.5f);                 // Dreieck
            case 2: return 2.0f * ph - 1.0f;                                      // Rampe
            case 3: return held;                                                  // Zufall in Stufen
            default: return std::sin (2 * kPi * ph);
        }
    }
    /** spread verteilt die Stufen ueber bis zu 3 Oktaven, fbTone daempft die Rueckkopplung, drive saettigt sie */
    void process (float* L, float* R, int n, float rate, float depth, float center, float feedback, int stages, float width, float sr,
                  int form = 0, float spread = 0, float fbTone = 20000, float drive = 0)
    {
        stages = std::clamp (stages, 1, MAX_STAGES);
        const float inc = rate / sr, lpA = 1.0f - std::exp (-2.0f * kPi * std::min (fbTone, sr * 0.45f) / sr);
        const float dg = std::pow (10.0f, drive * 0.05f);
        for (int i = 0; i < n; ++i)
        {
            phase += inc;
            if (phase >= 1) { phase -= 1; rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; held = (float) (rng & 0xffff) / 32768.0f - 1.0f; }
            if ((count++ & 3) == 0)          // Koeffizienten alle 4 Samples, spart viel Rechenzeit
                for (int c = 0; c < 2; ++c)
                {
                    float ph = phase + (c ? width * 0.25f : 0.0f); ph -= std::floor (ph);
                    const float base = center * std::pow (2.0f, wave (ph, form) * depth * 2.0f);
                    for (int s = 0; s < stages; ++s)
                    {
                        const float off = stages > 1 ? ((float) s / (float) (stages - 1) - 0.5f) * spread * 3.0f : 0.0f;
                        const float t = std::tan (kPi * std::clamp (base * std::pow (2.0f, off), 20.0f, sr * 0.45f) / sr);
                        coef[c][s] = (t - 1) / (t + 1);
                    }
                }
            for (int c = 0; c < 2; ++c)
            {
                float x = (c ? R[i] : L[i]) + fb[c] * feedback;
                for (int s = 0; s < stages; ++s) { const float a = coef[c][s], y = a * x + z[c][s]; z[c][s] = x - a * y; x = y; }
                fbLp[c] += lpA * (x - fbLp[c]);
                fb[c] = softClip (fbLp[c] * dg);
                (c ? R[i] : L[i]) = drive > 0 ? softClip (x * dg) / softClip (dg) : x;
            }
        }
    }
};

/** Linkwitz-Riley-Weiche 4. Ordnung aus zwei TPT-Butterworth-Stufen; Tief + Hoch ergibt einen Allpass. */
struct Lr4
{
    struct Bw { float s1 = 0, s2 = 0; void reset() { s1 = s2 = 0; }
                void run (float x, float g, float& lo, float& hi)
                { const float k = 1.41421356f, h = (x - (k + g) * s1 - s2) / (1 + k * g + g * g), b = g * h + s1; lo = g * b + s2;
                  s1 = g * h + b; s2 = g * b + lo; hi = h; } };
    Bw a[2], b[2];
    void reset() { for (auto& x : a) x.reset(); for (auto& x : b) x.reset(); }
    void split (float x, float g, float& lo, float& hi)
    {
        float l1, h1, l2, h2, dummy;
        a[0].run (x, g, l1, h1); a[1].run (l1, g, l2, dummy);
        b[0].run (x, g, dummy, h1); b[1].run (h1, g, dummy, h2);
        lo = l2; hi = h2;
    }
    float allpass (float x, float g) { float lo, hi; split (x, g, lo, hi); return lo + hi; }
};

/** Saettigungskurven der Forge, passend zu TK_SATS */
inline float forgeSat (float x, int t)
{
    switch (t)
    {
        case 0: return x;
        case 1: return softClip (x);
        case 2: return 0.5f * (softClip (x) + x / (1.0f + std::fabs (x)));
        case 3: return shape (x, 4);
        case 4: return softClip (x + 0.12f * x * x) - 0.12f * softClip (x) * softClip (x) * 0.5f;
        case 5: return std::clamp (x, -1.0f, 1.0f);
        case 6: return shape (x, 3, 0.2f);
        case 7: return shape (x, 5);
        case 8: return shape (x, 2);
        case 9: return shape (x, 6);
        case 10: return shape (x, 7);
        case 11: return shape (x, 8);
        default: return shape (x, 9);
    }
}

/** Forge: Mehrband-Saettigung. Baender werden phasenrichtig getrennt, so klingt alles auf Clean wie vorher. */
struct Forge
{
    Lr4 xo[2][4], comp[2][6];
    float env[FORGE_BANDS] {}, dc[2] {}, fastE[FORGE_BANDS] {}, slowE[FORGE_BANDS] {}, bandPeak[FORGE_BANDS] {};
    float inPow = 0, outPow = 0, agGain = 1;
    float lcKey[FORGE_BANDS][3] {}, lcVal[FORGE_BANDS] {};
    /** Gemessener Angleich: ein Sinus mit typischem Kick-Pegel geht durch Kennlinie und Mix; Ergebnis = Faktor fuer gleiche Lautheit.
        Wird nur neu gerechnet, wenn sich Art, Drive oder Mix des Bands aendern. */
    float loudnessComp (int k, int type, float drive, float mix)
    {
        if (lcKey[k][0] == (float) type && lcKey[k][1] == drive && lcKey[k][2] == mix && lcVal[k] > 0) return lcVal[k];
        lcKey[k][0] = (float) type; lcKey[k][1] = drive; lcKey[k][2] = mix;
        const float dg = dbToGain (drive); double pi = 0, po = 0;
        for (int amp = 0; amp < 3; ++amp)
        {
            const float a = 0.25f + 0.25f * (float) amp;          // mehrere Pegel, damit leise und laute Stellen beide passen
            for (int i = 0; i < 256; ++i)
            {
                const float x = a * std::sin (6.2831853f * (float) i / 256.0f), y = forgeSat (x * dg, type), o = x + (y - x) * mix;
                pi += (double) x * x; po += (double) o * o;
            }
        }
        lcVal[k] = po > 1e-12 ? (float) std::clamp (std::sqrt (pi / po), 0.05, 4.0) : 1.0f;
        return lcVal[k];
    }
    void reset()
    {
        for (auto& c : xo) for (auto& x : c) x.reset(); for (auto& c : comp) for (auto& x : c) x.reset();
        for (int k = 0; k < FORGE_BANDS; ++k) env[k] = fastE[k] = slowE[k] = bandPeak[k] = 0;
        dc[0] = dc[1] = 0; inPow = outPow = 0; agGain = 1;
        for (int k = 0; k < FORGE_BANDS; ++k) lcVal[k] = 0;
    }
    void process (float* L, float* R, int n, const float* p, float sr)
    {
        const int bands = std::clamp ((int) p[0], 1, FORGE_BANDS), cuts = bands - 1;
        float f[4];
        for (int i = 0; i < 4; ++i) f[i] = p[1 + i];
        std::sort (f, f + cuts);
        float g[4];
        for (int i = 0; i < cuts; ++i) g[i] = std::tan (kPi * std::clamp (f[i], 20.0f, sr * 0.45f) / sr);
        const bool autoGain = p[5] > 0.5f, measured = autoGain && p[33] > 0.5f; const float out = dbToGain (p[6]);
        // Punch: Anschlaege (schnelle Huellkurve ueber der langsamen) laufen am Drive vorbei, so bleibt der Druck der Kick
        const float punch = p[32];
        const float fA = std::exp (-1.0f / (0.0008f * sr)), fR = std::exp (-1.0f / (0.02f * sr));
        const float sA = std::exp (-1.0f / (0.012f * sr)), sR = std::exp (-1.0f / (0.12f * sr));
        const float atk = std::exp (-1.0f / (0.005f * sr)), rel = std::exp (-1.0f / (0.08f * sr)), dcA = 1.0f - std::exp (-2.0f * kPi * 8.0f / sr);
        struct B { int type; float drive, dyn, mix, lvl; } b[FORGE_BANDS];
        for (int k = 0; k < bands; ++k)
        {
            const float* q = p + FORGE_GLOBALS + k * FORGE_STRIDE;
            b[k] = { (int) q[0], q[1], q[2], q[3], dbToGain (q[4]) * (autoGain && ! measured && (int) q[0] != 0 ? dbToGain (-q[1] * 0.55f) : 1.0f) };
            if (measured && (int) q[0] != 0) b[k].lvl *= loudnessComp (k, (int) q[0], q[1], q[3]);
        }
        for (int i = 0; i < n; ++i)
        {
            float part[2][FORGE_BANDS];
            for (int c = 0; c < 2; ++c)
            {
                float rest = c ? R[i] : L[i];
                for (int k = 0; k < cuts; ++k) { float lo, hi; xo[c][k].split (rest, g[k], lo, hi); part[c][k] = lo; rest = hi; }
                part[c][cuts] = rest;
                // Ausgleich: tiefe Baender laufen durch die Allpaesse der hoeheren Weichen
                int ci = 0;
                for (int k = 0; k < cuts; ++k)
                    for (int j = k + 1; j < cuts; ++j) part[c][k] = comp[c][ci++ % 6].allpass (part[c][k], g[j]);
            }
            float sumL = 0, sumR = 0, subL = 0, subR = 0, subInL = 0, subInR = 0;
            for (int k = 0; k < bands; ++k)
            {
                const float lv = std::max (std::fabs (part[0][k]), std::fabs (part[1][k]));
                env[k] = lv > env[k] ? atk * env[k] + (1 - atk) * lv : rel * env[k] + (1 - rel) * lv;
                float dDb = b[k].drive;
                if (b[k].dyn != 0) dDb += b[k].dyn * 18.0f * std::clamp ((20.0f * std::log10 (env[k] + 1e-6f) + 36.0f) / 36.0f, 0.0f, 1.0f);
                const float dg = dbToGain (std::max (dDb, -24.0f));
                float tr = 0;
                if (punch > 0)
                {
                    fastE[k] = lv > fastE[k] ? fA * fastE[k] + (1 - fA) * lv : fR * fastE[k] + (1 - fR) * lv;
                    slowE[k] = lv > slowE[k] ? sA * slowE[k] + (1 - sA) * lv : sR * slowE[k] + (1 - sR) * lv;
                    tr = punch * std::clamp ((fastE[k] - slowE[k]) / (fastE[k] + 1e-6f) * 2.0f, 0.0f, 1.0f);
                }
                for (int c = 0; c < 2; ++c)
                {
                    const float x = part[c][k];
                    float y = forgeSat (x * dg, b[k].type);
                    if (tr > 0) y += (x * std::min (dg, 2.0f) - y) * tr;      // im Anschlag fast sauber, mit etwas Gain, damit er vorne bleibt
                    const float o = (x + (y - x) * b[k].mix) * b[k].lvl;
                    if (k == 0 && cuts > 0 && b[k].type == 0) { (c ? subR : subL) += o; (c ? subInR : subInL) += x; }   // sauberer Sub: bleibt aussen vor
                    else (c ? sumR : sumL) += o;
                    bandPeak[k] = std::max (bandPeak[k] * 0.99995f, std::fabs (o));
                }
            }
            dc[0] += dcA * (sumL - dc[0]); dc[1] += dcA * (sumR - dc[1]);
            float oL = sumL - dc[0], oR = sumR - dc[1];
            oL += subL; oR += subR;
            L[i] = oL * out; R[i] = oR * out;
        }
    }
};

struct Comb
{
    std::vector<float> b; int p = 0, len = 1; float store = 0;
    void init (int maxLen) { b.assign ((size_t) maxLen + 1, 0.0f); }
    void clear() { std::fill (b.begin(), b.end(), 0.0f); store = 0; p = 0; }
    float run (float x, float fbk, float damp)
    {
        const float y = b[(size_t) p];
        store = y * (1 - damp) + store * damp;
        b[(size_t) p] = x + store * fbk;
        if (++p >= len) p = 0;
        return y;
    }
};
struct AllPass
{
    std::vector<float> b; int p = 0, len = 1;
    void init (int maxLen) { b.assign ((size_t) maxLen + 1, 0.0f); }
    void clear() { std::fill (b.begin(), b.end(), 0.0f); p = 0; }
    float run (float x)
    {
        const float d = b[(size_t) p], y = d - x;
        b[(size_t) p] = x + d * 0.5f;
        if (++p >= len) p = 0;
        return y;
    }
};

/** Resonator: bis zu 4 gestimmte Saiten (Kammfilter mit Daempfung) pro Kanal */
struct Resonator
{
    static constexpr int VOICES = 4;
    std::vector<float> buf[2][VOICES]; int w[2][VOICES] {}; float lp[2][VOICES] {}, hpz[2] {}, peak = 0;
    void allocate (float maxSr) { for (auto& c : buf) for (auto& b : c) b.assign ((size_t) (maxSr / 18.0f) + 8, 0.0f); }
    void reset() { for (int c = 0; c < 2; ++c) { for (int v = 0; v < VOICES; ++v) { std::fill (buf[c][v].begin(), buf[c][v].end(), 0.0f); w[c][v] = 0; lp[c][v] = 0; } hpz[c] = 0; } peak = 0; }
    static int chord (int t, float* st)   // Halbtoene ueber dem Grundton
    {
        static const float c[7][4] = { { 0, 0, 0, 0 }, { 0, 12, 0, 0 }, { 0, 7, 0, 0 }, { 0, 4, 7, 12 }, { 0, 3, 7, 12 }, { 0, 5, 7, 12 }, { 0, 7, 12, 19 } };
        static const int n[7] = { 1, 2, 2, 4, 4, 4, 4 };
        t = std::clamp (t, 0, 6); for (int k = 0; k < 4; ++k) st[k] = c[t][k]; return n[t];
    }
    static float noteHz (const float* p, int k) { float st[4]; chord ((int) p[2], st); return 16.3516f * std::pow (2.0f, p[1] + (p[0] + st[k] + p[3] * 0.01f) / 12.0f); }
    void process (float* L, float* R, int n, const float* p, float sr)
    {
        float st[4]; const int voices = chord ((int) p[2], st);
        const float a = 0.12f + 0.88f * p[5] * p[5], drive = p[6], out = dbToGain (p[9]) * 0.5f / std::sqrt ((float) voices);
        const float hpA = std::exp (-2.0f * kPi * p[8] / sr);
        float d[2][VOICES], fb[2][VOICES]; int len = (int) buf[0][0].size();
        for (int c = 0; c < 2; ++c)
            for (int v = 0; v < voices; ++v)
            {
                const float det = (c == 0 ? -1.0f : 1.0f) * p[7] * 12.0f;    // Stereo: bis +-12 Cent
                const float hz = 16.3516f * std::pow (2.0f, p[1] + (p[0] + st[v] + (p[3] + det) * 0.01f) / 12.0f);
                d[c][v] = std::clamp (sr / hz, 2.0f, (float) len - 3.0f);
                fb[c][v] = std::pow (0.001f, d[c][v] / (sr * p[4]));             // Decay = Zeit bis -60 dB
            }
        float pk = 0;
        for (int i = 0; i < n; ++i)
            for (int c = 0; c < 2; ++c)
            {
                float* x = c ? R : L;
                const float in = x[i] - hpz[c]; hpz[c] = hpz[c] * hpA + x[i] * (1 - hpA);   // Lowcut vor den Saiten
                float y = 0;
                for (int v = 0; v < voices; ++v)
                {
                    auto& b = buf[c][v]; float pos = (float) w[c][v] - d[c][v]; if (pos < 0) pos += (float) len;
                    const int i0 = (int) pos, i1 = (i0 + 1) % len; const float fr = pos - (float) i0;
                    const float tap = b[(size_t) i0] + (b[(size_t) i1] - b[(size_t) i0]) * fr;
                    lp[c][v] += a * (tap - lp[c][v]);
                    float fbk = lp[c][v] * fb[c][v];
                    if (drive > 0) fbk = fbk + (softClip (fbk * (1 + drive * 4)) / (1 + drive * 1.5f) - fbk) * drive;
                    b[(size_t) w[c][v]] = in * 0.5f + fbk;
                    if (++w[c][v] >= len) w[c][v] = 0;
                    y += tap;
                }
                x[i] = y * out; pk = std::max (pk, std::fabs (x[i]));
            }
        peak = pk;
    }
};

/** Limiter mit Vorausschau: Gain folgt dem Ziel sofort nach unten (geglaettet ueber die Vorausschau), langsam nach oben */
struct Limiter
{
    std::vector<float> buf[2]; int w = 0; float env = 1, gr = 0;
    void allocate (float maxSr) { for (auto& b : buf) b.assign ((size_t) (maxSr * 0.006f) + 8, 0.0f); }
    void reset() { for (auto& b : buf) std::fill (b.begin(), b.end(), 0.0f); w = 0; env = 1; gr = 0; }
    void process (float* L, float* R, int n, const float* p, float sr)
    {
        const float pre = dbToGain (p[0]), ceil = dbToGain (p[1]); const int style = (int) p[4];
        const int len = (int) buf[0].size(), la = std::clamp ((int) (p[3] * 0.001f * sr), 0, len - 2);
        const float att = la > 0 ? std::exp (-2.2f / (float) la) : 0.0f;
        float relMs = p[2]; if (style == 1) relMs *= 0.5f;
        const float rel = std::exp (-1.0f / (relMs * 0.001f * sr)), link = p[5];
        float minG = 1;
        for (int i = 0; i < n; ++i)
        {
            float a = L[i] * pre, b = R[i] * pre;
            if (style == 2) { a = ceil * 1.12f * softClip (a / (ceil * 1.12f)); b = ceil * 1.12f * softClip (b / (ceil * 1.12f)); }   // Tekk: Clipper davor
            const float pa = std::fabs (a), pb = std::fabs (b), pl = std::max (pa, pb);
            const float lv = pl * link + 0.5f * (pa + pb) * (1 - link);
            const float target = lv > ceil ? ceil / lv : 1.0f;
            env = target < env ? att * env + (1 - att) * target : rel * env + (1 - rel) * target;
            env = std::min (env, 1.0f);
            buf[0][(size_t) w] = a; buf[1][(size_t) w] = b;
            int r = w - la; if (r < 0) r += len;
            if (++w >= len) w = 0;
            const float g = std::min (env, target < env && la == 0 ? target : env);
            L[i] = std::clamp (buf[0][(size_t) r] * g, -ceil, ceil);    // Sicherheits-Clip an der Decke
            R[i] = std::clamp (buf[1][(size_t) r] * g, -ceil, ceil);
            minG = std::min (minG, g);
        }
        gr = -20.0f * std::log10 (std::max (minG, 1e-6f));
    }
};

} // namespace tk
