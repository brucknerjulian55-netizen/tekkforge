// Tekkforge - FX-Slot. Jeder Slot besitzt eigene Zustaende, deshalb kann jeder Effekt mehrfach laufen.
#pragma once
#include "Eq.h"
#include <array>
#include <atomic>

namespace tk
{
/** Was der Sidechain-Effekt pro Rechenschritt von aussen braucht. */
using FxCurves = std::array<std::array<std::atomic<float>, FX_CURVE_POINTS>, NUM_SLOTS>;
/** Startkurve je Effekt: Waveshaper weich saettigend, Sidechain klassisch geduckt */
inline float fxCurveDefault (int type, int i)
{
    const float x = (float) i / (float) (FX_CURVE_POINTS - 1);
    if (type == FX_SIDECHAIN) { const float t = std::min (1.0f, x / 0.45f); return t * t * (3.0f - 2.0f * t); }
    const float v = x * 2.0f - 1.0f; return 0.5f + 0.5f * softClip (v * 1.8f) / softClip (1.8f);
}
struct FxContext { double ppq = 0, bpm = 170; int notes = 0; float sideLevel = 0, layerLevel[NUM_LAYERS] {}; };

class FxSlot
{
public:
    const FxContext* ctx = nullptr;
    const std::atomic<float>* curve = nullptr;     // gezeichnete Kurve dieses Slots, FX_CURVE_POINTS Werte 0..1
    float curveAt (float x) const                  // x 0..1, linear zwischen den Punkten
    {
        if (curve == nullptr) return x;
        const float f = std::clamp (x, 0.0f, 1.0f) * (float) (FX_CURVE_POINTS - 1);
        const int a = std::min ((int) f, FX_CURVE_POINTS - 2);
        const float y0 = curve[a].load (std::memory_order_relaxed), y1 = curve[a + 1].load (std::memory_order_relaxed);
        return y0 + (y1 - y0) * (f - (float) a);
    }
    void allocate (float maxSr)
    {
        dlLen = (int) (maxSr * 1.6f) + 8;
        dl[0].assign ((size_t) dlLen, 0.0f); dl[1].assign ((size_t) dlLen, 0.0f);
        const float scale = maxSr / 44100.0f;
        for (int c = 0; c < 2; ++c)
        {
            for (auto& x : comb[c]) x.init ((int) (1700.0f * scale) + 32);
            for (auto& x : ap[c])   x.init ((int) (620.0f * scale) + 32);
        }
    }
    void setSampleRate (float s)
    {
        sr = s;
        static const int cl[8] = { 1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617 };
        static const int al[4] = { 556, 441, 341, 225 };
        const float scale = sr / 44100.0f;
        for (int c = 0; c < 2; ++c)
        {
            for (int i = 0; i < 8; ++i) comb[c][i].len = std::max (1, (int) ((cl[i] + c * 23) * scale));
            for (int i = 0; i < 4; ++i) ap[c][i].len = std::max (1, (int) ((al[i] + c * 23) * scale));
        }
        eqx.setSampleRate (sr);
        reset();
    }
    void reset()
    {
        for (auto& d : dl) std::fill (d.begin(), d.end(), 0.0f);
        for (int c = 0; c < 2; ++c)
        {
            for (auto& x : comb[c]) x.clear();
            for (auto& x : ap[c]) x.clear();
            svf[c].reset(); hp[c].reset(); post[c].reset();
            for (auto& b : eq[c]) b.reset();
            hold[c] = 0;
        }
        for (auto& x : xo) x.reset();
        for (auto& e : ottEnv) e = 0;
        tFast = tSlow = 0; duckEnv = 0; tapeKey = 1.0e9f; ringPh = 0; gateNow = 1;
        std::memset (shiftZ, 0, sizeof shiftZ); shiftPh[0] = shiftPh[1] = 0; shiftFb[0] = shiftFb[1] = 0;
        duckTime = 1.0e6f; lastBeat = -1.0e9; lastNotes = -1; sideOver = false;
        phaser.reset(); forge.reset(); eqx.reset(); scPhaseStart = 0; wr = 0; lfo = 0; holdCount = 0; envDb = 0; lastEqKey = 1e30f;
    }
    void setLowcut (float hz) { for (auto& x : hp) x.set (hz, sr); }
    void setTone (float hz)   { for (auto& x : post) x.set (hz, sr); }

    /** v = Slotparameter ab S_ON. Wechselt der Typ, wird der Zustand geleert. */
    void process (float* L, float* R, int n, const float* v)
    {
        const int type = (int) v[S_TYPE];
        if (type != lastType) { reset(); lastType = type; }
        if (v[S_ON] < 0.5f || type == FX_OFF) return;

        const FxP* info = fxInfo (type);
        float p[FX_PARAMS];
        for (int i = 0; i < FX_PARAMS; ++i) p[i] = fxReal (info[i], v[S_P1 + i]);

        float dryL[MAX_CHUNK], dryR[MAX_CHUNK];
        std::memcpy (dryL, L, sizeof (float) * (size_t) n);
        std::memcpy (dryR, R, sizeof (float) * (size_t) n);

        // Tempo-Sync: Rate in Hz aus dem Takt-Teiler
        const auto synced = [&] (int rateIdx, int syncIdx)
        {
            if (p[syncIdx] > 0.5f && ctx != nullptr) p[rateIdx] = (float) (ctx->bpm / 60.0 / fxDivBeats ((int) p[syncIdx + 1]));
        };
        if (type == FX_FILTER) synced (4, 6);
        if (type == FX_CHORUS || type == FX_FLANGER || type == FX_PHASER) synced (0, 6);

        switch (type)
        {
            case FX_DIST:       distortion (L, R, n, p); break;
            case FX_FILTER:     filter (L, R, n, p); break;
            case FX_CHORUS:     modDelay (L, R, n, p[0], p[1] * 6.0f, p[2], p[3], p[4], p[5]); break;
            case FX_FLANGER:    modDelay (L, R, n, p[0], p[1] * p[2], p[2], p[3], p[4], p[5]); break;
            case FX_PHASER:     phaser.process (L, R, n, p[0], p[1], p[2], p[3], std::max (2, (int) std::round (p[4])), p[5], sr, (int) p[8], p[9], p[10], p[11]); break;
            case FX_FORGE:      forge.process (L, R, n, p, sr); break;
            case FX_DESTRUCTOR: destructor (L, R, n, p); break;
            case FX_CRUSH:      crush (L, R, n, p); break;
            case FX_DELAY:      delay (L, R, n, p); break;
            case FX_REVERB:     reverb (L, R, n, p); break;
            case FX_EQ:         equalizer (L, R, n, p); break;
            case FX_COMP:       compressor (L, R, n, p); break;
            case FX_CLIP:       clipper (L, R, n, p); break;
            case FX_SIDECHAIN:  sidechain (L, R, n, p); break;
            case FX_OTT:        ott (L, R, n, p); break;
            case FX_TRANSIENT:  transient (L, R, n, p); break;
            case FX_SHAPER:     shaper (L, R, n, p); break;
            case FX_STEREO:     stereo (L, R, n, p); break;
            case FX_SHIFT:      shifter (L, R, n, p); break;
            case FX_RING:       ringMod (L, R, n, p); break;
            case FX_RUMBLE:     rumble (L, R, n, p); break;
            case FX_TAPE:       tape (L, R, n, p); break;
            case FX_GATE:       gate (L, R, n, p); break;
            default: break;
        }
        const float mix = v[S_MIX];
        for (int i = 0; i < n; ++i)
        {
            L[i] = dryL[i] + (L[i] - dryL[i]) * mix;
            R[i] = dryR[i] + (R[i] - dryR[i]) * mix;
            if (! std::isfinite (L[i]) || ! std::isfinite (R[i])) { L[i] = R[i] = 0; reset(); }
        }
    }

private:
    void distortion (float* L, float* R, int n, const float* p)
    {
        const float g = dbToGain (p[0]), out = dbToGain (p[5]); const int t = (int) p[1];
        setLowcut (p[4]); setTone (p[2]);
        for (int i = 0; i < n; ++i)
        {
            L[i] = post[0].lp (hp[0].hp (shape (L[i] * g + p[3] * 0.3f, t, p[3]) - shape (p[3] * 0.3f, t, p[3]))) * out;
            R[i] = post[1].lp (hp[1].hp (shape (R[i] * g + p[3] * 0.3f, t, p[3]) - shape (p[3] * 0.3f, t, p[3]))) * out;
        }
    }
    void filter (float* L, float* R, int n, const float* p)
    {
        const float g = dbToGain (p[3]); const int t = (int) p[0];
        lfo += p[4] * (float) n / sr; if (lfo >= 1) lfo -= 1;
        const float hz = p[1] * std::pow (2.0f, std::sin (2 * kPi * lfo) * p[5] * 3.0f);
        svf[0].set (hz, p[2], sr); svf[1].set (hz, p[2], sr);
        for (int i = 0; i < n; ++i)
        {
            L[i] = svf[0].process (p[3] > 0 ? softClip (L[i] * g) : L[i], t);
            R[i] = svf[1].process (p[3] > 0 ? softClip (R[i] * g) : R[i], t);
        }
    }
    float readDl (int c, float samples) const
    {
        float pos = (float) wr - samples;
        while (pos < 0) pos += (float) dlLen;
        const int a = (int) pos, b = (a + 1) % dlLen; const float f = pos - (float) a;
        return dl[c][(size_t) a] + (dl[c][(size_t) b] - dl[c][(size_t) a]) * f;
    }
    void modDelay (float* L, float* R, int n, float rate, float depthMs, float baseMs, float fb, float width, float lowcut)
    {
        setLowcut (lowcut);
        const float inc = rate / sr, ms = sr * 0.001f;
        for (int i = 0; i < n; ++i)
        {
            lfo += inc; if (lfo >= 1) lfo -= 1;
            const float a = std::sin (2 * kPi * lfo), b = std::sin (2 * kPi * (lfo + width * 0.5f));
            const float tl = std::max (1.0f, (baseMs + depthMs * 0.5f * (1 + a)) * ms);
            const float tr = std::max (1.0f, (baseMs + depthMs * 0.5f * (1 + b)) * ms);
            const float yl = readDl (0, tl), yr = readDl (1, tr);
            dl[0][(size_t) wr] = hp[0].hp (L[i]) + softClip (yl * fb);
            dl[1][(size_t) wr] = hp[1].hp (R[i]) + softClip (yr * fb);
            if (++wr >= dlLen) wr = 0;
            L[i] += yl; R[i] += yr;
            L[i] *= 0.71f; R[i] *= 0.71f;
        }
    }
    void destructor (float* L, float* R, int n, const float* p)
    {
        // Kette: Drive -> Wavefold -> Sample-Crush -> eingebauter Phaser
        const float g = dbToGain (p[0]), fold = p[1];
        const int every = 1 + (int) (p[2] * p[2] * 24.0f * sr / 44100.0f);
        for (int i = 0; i < n; ++i)
        {
            for (int c = 0; c < 2; ++c)
            {
                float x = (c ? R[i] : L[i]) * g;
                float y = softClip (x);
                if (fold > 0) y = y + fold * (std::sin (x * 2.2f) - y);
                (c ? R[i] : L[i]) = y;
            }
            if (holdCount++ % every == 0) { hold[0] = L[i]; hold[1] = R[i]; }
            L[i] = hold[0]; R[i] = hold[1];
        }
        if (p[3] > 0)
        {
            float wl[MAX_CHUNK], wr2[MAX_CHUNK];
            std::memcpy (wl, L, sizeof (float) * (size_t) n); std::memcpy (wr2, R, sizeof (float) * (size_t) n);
            phaser.process (wl, wr2, n, p[4], 0.85f, 900.0f, p[5], 8, 0.5f, sr);
            for (int i = 0; i < n; ++i) { L[i] += (wl[i] - L[i]) * p[3]; R[i] += (wr2[i] - R[i]) * p[3]; }
        }
    }
    void crush (float* L, float* R, int n, const float* p)
    {
        const float steps = std::pow (2.0f, p[0] - 1.0f), out = dbToGain (p[5]);
        const int every = std::max (1, (int) std::round (p[1] * sr / 44100.0f));
        setLowcut (p[4]); setTone (p[2]);
        for (int i = 0; i < n; ++i)
        {
            if (holdCount++ % every == 0)
            {
                const float d = p[3] * (noise() - 0.5f) / steps;
                hold[0] = std::round ((L[i] + d) * steps) / steps;
                hold[1] = std::round ((R[i] + d) * steps) / steps;
            }
            L[i] = post[0].lp (hp[0].hp (hold[0])) * out;
            R[i] = post[1].lp (hp[1].hp (hold[1])) * out;
        }
    }
    void delay (float* L, float* R, int n, const float* p)
    {
        setLowcut (p[3]); setTone (p[2]);
        float ms = p[0];
        if (p[6] > 0.5f && ctx != nullptr) ms = (float) (fxDivBeats ((int) p[7]) * 60000.0 / std::max (20.0, ctx->bpm));
        const float t = std::clamp (ms * 0.001f * sr, 1.0f, (float) dlLen - 4.0f), pp = p[4], width = p[5];
        for (int i = 0; i < n; ++i)
        {
            const float duck = duckGain (L[i], R[i], p[8]);
            const float yl = readDl (0, t), yr = readDl (1, t);
            const float inL = post[0].lp (hp[0].hp (L[i])), inR = post[1].lp (hp[1].hp (R[i]));
            const float m = (inL + inR) * 0.5f;
            dl[0][(size_t) wr] = (inL * (1 - pp) + m * pp) + softClip (((1 - pp) * yl + pp * yr) * p[1]);
            dl[1][(size_t) wr] = (inR * (1 - pp)) + softClip (((1 - pp) * yr + pp * yl) * p[1]);
            if (++wr >= dlLen) wr = 0;
            const float mid = (yl + yr) * 0.5f, side = (yl - yr) * 0.5f * width;
            L[i] = (mid + side) * duck; R[i] = (mid - side) * duck;
        }
    }
    void reverb (float* L, float* R, int n, const float* p)
    {
        const float fbk2 = 0.7f + p[0] * 0.28f, damp = p[1] * 0.6f, out = dbToGain (p[5]), w = p[2];
        setLowcut (p[3]); setTone (p[4]);
        const float pre = std::min (p[6] * 0.001f * sr, (float) dlLen - 4.0f);
        for (int i = 0; i < n; ++i)
        {
            const float duck = duckGain (L[i], R[i], p[7]);
            float in = (hp[0].hp (L[i]) + hp[1].hp (R[i])) * 0.5f * 0.03f * 2.0f;
            if (pre >= 1.0f) { dl[0][(size_t) wr] = in; in = readDl (0, pre); if (++wr >= dlLen) wr = 0; }
            float a = 0, b = 0;
            for (auto& c : comb[0]) a += c.run (in, fbk2, damp);
            for (auto& c : comb[1]) b += c.run (in, fbk2, damp);
            for (auto& x : ap[0]) a = x.run (a);
            for (auto& x : ap[1]) b = x.run (b);
            a = post[0].lp (a); b = post[1].lp (b);
            const float mid = (a + b) * 0.5f, side = (a - b) * 0.5f * w;
            L[i] = (mid + side) * out * duck; R[i] = (mid - side) * out * duck;
        }
    }
    /** Ducking fuer Hall und Delay: Solange das trockene Signal laut ist, wird der Effekt leiser. */
    float duckGain (float l, float r, float amount)
    {
        if (amount <= 0.0f) return 1.0f;
        const float lv = std::max (std::fabs (l), std::fabs (r));
        const float atk = std::exp (-1.0f / (0.003f * sr)), rel = std::exp (-1.0f / (0.18f * sr));
        duckEnv = lv > duckEnv ? atk * duckEnv + (1 - atk) * lv : rel * duckEnv + (1 - rel) * lv;
        return 1.0f - amount * std::min (1.0f, duckEnv * 3.0f);
    }
    void equalizer (float* L, float* R, int n, const float* p)
    {
        // 6 Baender im Aufbau des grossen EQ, so teilen sich beide Klang und Anzeige
        float ev[EQ_BANDS * E_COUNT] {};
        for (int b = 0; b < FX_EQ_BANDS; ++b)
        {
            const float* q = p + b * FX_EQ_STRIDE; float* e = ev + b * E_COUNT;
            e[E_ON] = q[0]; e[E_TYPE] = q[1]; e[E_FREQ] = q[2]; e[E_GAIN] = q[3]; e[E_Q] = q[4]; e[E_SLOPE] = p[30]; e[E_THR] = -24;
        }
        eqx.process (L, R, n, ev);
        const float out = dbToGain (p[31]);
        if (out != 1.0f) for (int i = 0; i < n; ++i) { L[i] *= out; R[i] *= out; }
    }
    void compressor (float* L, float* R, int n, const float* p)
    {
        const float at = std::exp (-1.0f / (p[2] * 0.001f * sr)), rl = std::exp (-1.0f / (p[3] * 0.001f * sr));
        const float thr = p[0], ratio = p[1], knee = p[4], mk = dbToGain (p[5]);
        const bool scHp = p[6] > 21.0f;
        if (scHp) setLowcut (p[6]);
        for (int i = 0; i < n; ++i)
        {
            const float dl0 = scHp ? hp[0].hp (L[i]) : L[i], dr0 = scHp ? hp[1].hp (R[i]) : R[i];
            const float lv = 20.0f * std::log10 (std::max (std::fabs (dl0), std::fabs (dr0)) + 1e-6f);
            float over = lv - thr, red = 0;
            if (knee > 0 && std::fabs (over) < knee * 0.5f) { const float o = over + knee * 0.5f; red = (1 / ratio - 1) * o * o / (2 * knee); }
            else if (over > 0) red = (1 / ratio - 1) * over;
            envDb = red < envDb ? at * envDb + (1 - at) * red : rl * envDb + (1 - rl) * red;
            const float g = dbToGain (envDb) * mk;
            L[i] *= g; R[i] *= g;
        }
    }
    void clipper (float* L, float* R, int n, const float* p)
    {
        const float g = dbToGain (p[0]), ceil = dbToGain (p[1]), s = p[2], out = dbToGain (p[5]);
        setLowcut (p[3]); setTone (p[4]);
        for (int i = 0; i < n; ++i)
        {
            for (int c = 0; c < 2; ++c)
            {
                const float x = (c ? R[i] : L[i]) * g / ceil;
                const float y = std::clamp (x, -1.0f, 1.0f) * (1 - s) + softClip (x) * s;
                (c ? R[i] : L[i]) = post[c].lp (hp[c].hp (y * ceil)) * out;
            }
        }
    }
    void sidechain (float* L, float* R, int n, const float* p)
    {
        const int source = (int) p[0];
        bool trig = false;
        if (ctx != nullptr)
        {
            if (source == 0) { const double b = std::floor (ctx->ppq); if (b != lastBeat) { lastBeat = b; trig = true; } }
            else if (source == 1) { if (ctx->notes != lastNotes) { lastNotes = ctx->notes; trig = true; } }
            else if (source == 2 || source >= 4)
            {
                const float lv = source == 2 ? ctx->sideLevel : ctx->layerLevel[std::min (source - 4, NUM_LAYERS - 1)];
                const bool over = lv > 0.01f + p[5] * 0.5f;
                trig = over && ! sideOver && duckTime > 0.03f;
                sideOver = over;
            }
        }
        if (trig) duckTime = 0;
        const float a = p[2] * 0.001f, len = p[3] * 0.001f, dt = 1.0f / sr, depth = p[1];
        const bool split = p[4] < 19000.0f;
        if (split) { setTone (p[4]); setLowcut (p[4]); }
        const float link = source == 3 ? p[5] : 0.0f;
        const bool drawn = p[6] > 0.5f && curve != nullptr;
        const double beats = fxDivBeats ((int) p[7]);
        for (int i = 0; i < n; ++i)
        {
            float e;
            if (drawn)
            {
                // Gezeichnete Kurve: im Takt ueber die Takt-Laenge, sonst ab dem Ausloeser ueber die Laenge
                float ph;
                if (source == 0 && ctx != nullptr) { const double q = (ctx->ppq + (double) i / sr * ctx->bpm / 60.0) / beats; ph = (float) (q - std::floor (q)); }
                else ph = std::min (1.0f, duckTime / (a + len));
                e = 1.0f - curveAt (ph);
            }
            else
            {
                e = duckTime < a ? duckTime / a : duckTime < a + len ? 1.0f - (duckTime - a) / len : 0.0f;
                e = e * e * (3.0f - 2.0f * e);
            }
            duckTime += dt;
            const float g = 1.0f - depth * std::max (e, link);
            if (split)
            {
                const float ll = hp[0].lp (post[0].lp (L[i])), lr = hp[1].lp (post[1].lp (R[i]));
                L[i] += ll * (g - 1.0f); R[i] += lr * (g - 1.0f);
            }
            else { L[i] *= g; R[i] *= g; }
        }
    }

    /** Drei Baender, jedes nach oben und unten komprimiert: der OTT-Sound */
    void ott (float* L, float* R, int n, const float* p)
    {
        const float amt = p[0], out = dbToGain (p[5]);
        const float rel = std::exp (-1.0f / ((0.25f - 0.2f * p[4]) * sr)), atk = std::exp (-1.0f / (0.004f * sr));
        xo[0].set (120, sr); xo[1].set (120, sr); xo[2].set (2500, sr); xo[3].set (2500, sr);
        for (int i = 0; i < n; ++i)
        {
            float bands[2][3];
            for (int c = 0; c < 2; ++c)
            {
                const float x = c ? R[i] : L[i];
                bands[c][0] = xo[c].lp (x);
                const float rest = x - bands[c][0];
                bands[c][1] = xo[c + 2].lp (rest);
                bands[c][2] = rest - bands[c][1];
            }
            float a = 0, b = 0;
            for (int k = 0; k < 3; ++k)
            {
                const float lv = std::max (std::fabs (bands[0][k]), std::fabs (bands[1][k]));
                ottEnv[k] = lv > ottEnv[k] ? atk * ottEnv[k] + (1 - atk) * lv : rel * ottEnv[k] + (1 - rel) * lv;
                const float db = 20.0f * std::log10 (ottEnv[k] + 1.0e-5f);
                float g = 0;
                if (db > -18.0f) g = (db + 18.0f) * (0.25f - 1.0f);
                else if (db > -60.0f) g = (-18.0f - db) * 0.45f;
                const float gain = dbToGain (std::clamp (g, -36.0f, 24.0f) * amt * p[1 + k]);
                a += bands[0][k] * gain; b += bands[1][k] * gain;
            }
            L[i] = a * out; R[i] = b * out;
        }
    }
    void transient (float* L, float* R, int n, const float* p)
    {
        const float fast = std::exp (-1.0f / (0.0007f * sr)), slow = std::exp (-1.0f / (p[2] * 0.001f * sr)), out = dbToGain (p[5]);
        setLowcut (p[3]);
        for (int i = 0; i < n; ++i)
        {
            const float lv = std::max (std::fabs (L[i]), std::fabs (R[i]));
            tFast = fast * tFast + (1 - fast) * lv; tSlow = slow * tSlow + (1 - slow) * lv;
            const float d = (tFast - tSlow) / (tSlow + 1.0e-4f);
            const float g = dbToGain (std::clamp (d > 0 ? p[0] * d * 18.0f : p[1] * (-d) * 18.0f, -24.0f, 24.0f));
            float a = L[i] * g, b = R[i] * g;
            if (p[4] > 0) { a += (softClip (a) - a) * p[4]; b += (softClip (b) - b) * p[4]; }
            L[i] = a * out; R[i] = b * out;
        }
    }
    void shaper (float* L, float* R, int n, const float* p)
    {
        const int t = (int) p[0]; const float g = dbToGain (p[1]), bias = p[2] * 0.5f, out = dbToGain (p[5]);
        setTone (p[3]); setLowcut (p[4]);
        const bool drawn = p[6] > 0.5f && curve != nullptr;
        const auto f = [&] (float x)
        {
            x = x * g + bias;
            if (drawn) return curveAt ((std::clamp (x, -1.0f, 1.0f) + 1.0f) * 0.5f) * 2.0f - 1.0f;
            switch (t)
            {
                case 0: return std::sin (std::clamp (x, -32.0f, 32.0f));
                case 1: return std::round (std::clamp (x, -1.0f, 1.0f) * 5.0f) / 5.0f;
                case 2: { const float a = std::clamp (x, -1.0f, 1.0f); return (a > 0 ? 1.0f : -1.0f) * (std::exp (std::fabs (a) * 2.0f) - 1.0f) / 6.39f; }
                case 3: { const float a = std::clamp (x, -1.0f, 1.0f); return a * a * a; }
                case 4: { const float a = softClip (x); return 4 * a * a * a - 3 * a; }
                default: return std::clamp (x * 2.0f, -1.0f, 1.0f);
            }
        };
        for (int i = 0; i < n; ++i)
        {
            L[i] = post[0].lp (hp[0].hp (f (L[i]))) * out;
            R[i] = post[1].lp (hp[1].hp (f (R[i]))) * out;
        }
    }
    void stereo (float* L, float* R, int n, const float* p)
    {
        const float width = p[0], out = dbToGain (p[5]), pan = p[3], side = dbToGain (p[4]);
        const float gl = std::min (1.0f, 1.0f - pan), gr = std::min (1.0f, 1.0f + pan);
        setLowcut (p[1]); setTone (2500);
        const float haas = p[2] * 0.001f * sr;
        for (int i = 0; i < n; ++i)
        {
            float a = L[i], b = R[i];
            if (haas > 1.0f) { dl[0][(size_t) wr] = b; b = readDl (0, haas); if (++wr >= dlLen) wr = 0; }
            const float m = 0.5f * (a + b), s = 0.5f * (a - b);
            const float low = hp[0].lp (s), high = s - low, highTop = high - post[0].lp (high);
            const float sNew = (high + highTop * (side - 1.0f)) * width;      // Unter der Mono-Grenze bleibt nichts in der Seite
            L[i] = (m + sNew) * gl * out; R[i] = (m - sNew) * gr * out;
        }
    }
    /** Allpass-Paar fuer eine 90-Grad-Verschiebung, Grundlage des Bode-Shifters */
    float hilbert (float x, float* z, const float* k)
    {
        for (int i = 0; i < 4; ++i) { const float y = k[i] * (x - z[i * 2 + 1]) + z[i * 2]; z[i * 2] = x; z[i * 2 + 1] = y; x = y; }
        return x;
    }
    void shifter (float* L, float* R, int n, const float* p)
    {
        static const float a[4] = { 0.6923878f, 0.9360654f, 0.9882295f, 0.9987488f }, b[4] = { 0.4021921f, 0.8561711f, 0.9722910f, 0.9952885f };
        const float out = dbToGain (p[5]);
        setLowcut (p[3]); setTone (p[4]);
        for (int c = 0; c < 2; ++c)
        {
            float* x = c ? R : L;
            const float hz = p[0] * (c ? 1.0f + p[1] : 1.0f - p[1]);
            float ph = shiftPh[c];
            for (int i = 0; i < n; ++i)
            {
                ph += hz / sr; ph -= std::floor (ph);
                const float in = hp[c].hp (x[i]) + shiftFb[c] * p[2];
                const float i0 = hilbert (in, shiftZ[c][0], a), q0 = hilbert (in, shiftZ[c][1], b);
                const float y = i0 * std::cos (2 * kPi * ph) - q0 * std::sin (2 * kPi * ph);
                shiftFb[c] = softClip (y);
                x[i] = post[c].lp (y) * out;
            }
            shiftPh[c] = ph;
        }
    }
    void ringMod (float* L, float* R, int n, const float* p)
    {
        const float out = dbToGain (p[5]);
        setLowcut (p[4]);
        for (int i = 0; i < n; ++i)
        {
            lfo += p[3] / sr; if (lfo >= 1) lfo -= 1;
            const float hz = p[0] * std::pow (2.0f, std::sin (2 * kPi * lfo) * p[2] * 2.0f);
            ringPh += hz / sr; ringPh -= std::floor (ringPh);
            const float s = std::sin (2 * kPi * ringPh), m = s * (1 - p[1]) + (s > 0 ? 1.0f : -1.0f) * p[1];
            L[i] = hp[0].hp (L[i]) * m * out; R[i] = hp[1].hp (R[i]) * m * out;
        }
    }
    /** Tiefe Hall-Fahne: Das Trockensignal bleibt, der Rumble wird verzerrt, gefiltert und vom Signal geduckt */
    void rumble (float* L, float* R, int n, const float* p)
    {
        const float fbk2 = 0.78f + p[1] * 0.2f, g = dbToGain (p[3]), out = dbToGain (p[5]);
        setTone (p[2]); setLowcut (30);
        const float atk = std::exp (-1.0f / (0.002f * sr)), rel = std::exp (-1.0f / (0.12f * sr));
        for (int i = 0; i < n; ++i)
        {
            const float dry = 0.5f * (L[i] + R[i]), in = dry * 0.06f;
            float a = 0;
            for (auto& c : comb[0]) a += c.run (in, fbk2, 0.3f);
            a = softClip (hp[0].hp (post[0].lp (post[1].lp (a))) * g);
            const float lv = std::fabs (dry);
            tSlow = lv > tSlow ? atk * tSlow + (1 - atk) * lv : rel * tSlow + (1 - rel) * lv;
            const float duck = 1.0f - p[4] * std::min (1.0f, tSlow * 2.5f);
            const float w = a * duck * p[0];
            L[i] = (L[i] + w) * out; R[i] = (R[i] + w) * out;
        }
    }
    void tape (float* L, float* R, int n, const float* p)
    {
        const float dr = 1.0f + p[0] * 8.0f, comp = 1.0f / (1.0f + p[0] * 1.5f), out = dbToGain (p[5]);
        setTone (p[3]);
        if (p[4] != tapeKey) { tapeKey = p[4]; for (int c = 0; c < 2; ++c) eq[c][0].set (Biquad::LOWSHELF, 90, p[4], 0.7f, sr); }
        for (int i = 0; i < n; ++i)
        {
            lfo += 0.7f / sr; if (lfo >= 1) lfo -= 1;
            ringPh += 11.0f / sr; ringPh -= std::floor (ringPh);
            const float t = (2.0f + p[1] * 3.0f * (1 + std::sin (2 * kPi * lfo)) + p[2] * 0.5f * (1 + std::sin (2 * kPi * ringPh))) * 0.001f * sr;
            dl[0][(size_t) wr] = L[i]; dl[1][(size_t) wr] = R[i];
            const float a = readDl (0, t), b = readDl (1, t);
            if (++wr >= dlLen) wr = 0;
            L[i] = post[0].lp (eq[0][0].process (softClip (a * dr) * comp)) * out;
            R[i] = post[1].lp (eq[1][0].process (softClip (b * dr) * comp)) * out;
        }
    }
    /** Rhythmisches Gate im Takt des Hosts */
    void gate (float* L, float* R, int n, const float* p)
    {
        static const unsigned pat[6] = { 0xAAAA, 0xFFFF, 0x9249, 0xB6DB, 0x4444, 0xCCCC };
        static const double rate[4] = { 0.5, 1, 2, 4 };
        if (ctx == nullptr) return;
        const unsigned bits = pat[(int) p[0]];
        const float out = dbToGain (p[5]), depth = p[1], soft = std::max (p[2], 0.01f) * 0.02f;
        const double steps = ctx->ppq * 4.0 * rate[(int) p[4]];
        const int st = ((int) std::floor (steps)) & 15;
        const float fr = (float) (steps - std::floor (steps));
        const float target = ((bits >> st) & 1u) && fr < p[3] ? 1.0f : 0.0f;
        const float co = std::exp (-1.0f / (soft * sr));
        for (int i = 0; i < n; ++i)
        {
            gateNow = co * gateNow + (1 - co) * target;
            const float g = 1.0f - depth * (1.0f - gateNow);
            L[i] *= g * out; R[i] *= g * out;
        }
    }

    float noise() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return (float) (rng & 0xffffff) / 16777216.0f; }

    float sr = 44100, duckTime = 1.0e6f;
    OnePole xo[4];
    float ottEnv[3] {}, tFast = 0, tSlow = 0, tapeKey = 1.0e9f, ringPh = 0, gateNow = 1, shiftZ[2][2][8] {}, shiftPh[2] {}, shiftFb[2] {};
    double lastBeat = -1.0e9;
    int lastNotes = -1;
    bool sideOver = false;
    int lastType = 0, dlLen = 1, wr = 0;
    unsigned holdCount = 0, rng = 0x9e3779b9u;
    float lfo = 0, hold[2] {}, envDb = 0, lastEqKey = 1e30f, duckEnv = 0;
    std::vector<float> dl[2];
    Comb comb[2][8]; AllPass ap[2][4];
    Svf svf[2]; OnePole hp[2], post[2];
    Biquad eq[2][3];
    Phaser phaser;
    Forge forge;
    ProEq eqx;
    float scPhaseStart = 0;
};
} // namespace tk
