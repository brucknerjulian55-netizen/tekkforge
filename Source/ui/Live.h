// Tekkforge - Live-Hintergruende, uebernommen aus julicans nano basics.
// Ein Rauschfeld plus Farbtabelle; bewegte Designs schieben zwei kachelbare Felder gegeneinander
// und reagieren auf Kick (Puls, Ringwellen) und Lautstaerke.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace tk::live
{
enum Style { OFF = 0, AURORA, DARK_MATTER, NEON, CAMO, SPLITTER, CHROM, PLASMA, NUM_STYLES };
inline const char* styleName (int s)
{
    static const char* n[NUM_STYLES] = { "Aus", "Aurora", "Dark Matter", "Neon-Linien", "Camo", "Splitter", "Chrom", "Plasma" };
    return n[std::clamp (s, 0, NUM_STYLES - 1)];
}
struct Skin
{
    bool turbulence = false; float fx = 0.01f, fy = 0.02f; int octaves = 3; int seed = 1;
    bool discrete = false; std::vector<uint32_t> cols;
    bool reactive = true, stars = false; float speed = 1.0f;
};
inline uint32_t dimCol (uint32_t c, float k)
{
    const auto ch = [&] (int s) { return (uint32_t) std::lround (std::clamp ((float) ((c >> s) & 255u) * k, 0.0f, 255.0f)) << s; };
    return 0xff000000u | ch (16) | ch (8) | ch (0);
}
inline uint32_t mixCol (uint32_t a, uint32_t b, float t)
{
    const auto ch = [&] (int s) { const float x = (float) ((a >> s) & 255u), y = (float) ((b >> s) & 255u); return (uint32_t) std::lround (x + (y - x) * t) << s; };
    return 0xff000000u | ch (16) | ch (8) | ch (0);
}
/** Baut aus Stil und Palette des Designs die Farbtabelle. bg = Hintergrund, hi = helle Flaeche, a/b/c = Akzente */
inline Skin makeSkin (int style, uint32_t bg, uint32_t hi, uint32_t a, uint32_t b, uint32_t c, int seed)
{
    Skin s; s.seed = seed;
    switch (style)
    {
        case AURORA:      s.fx = 0.004f; s.fy = 0.009f; s.octaves = 3; s.cols = { bg, bg, dimCol (a, 0.45f), dimCol (b, 0.55f), dimCol (c, 0.45f), bg }; s.speed = 0.8f; break;
        case DARK_MATTER: s.fx = 0.009f; s.fy = 0.012f; s.octaves = 5; s.stars = true;
                          s.cols = { bg, bg, bg, bg, bg, bg, bg, bg, bg, mixCol (bg, a, 0.08f), mixCol (bg, a, 0.15f), b, mixCol (bg, a, 0.2f), dimCol (a, 0.25f), dimCol (a, 0.55f), a, b, b, b, 0xffffffff }; break;
        case NEON:        s.fx = 0.006f; s.fy = 0.01f; s.octaves = 2; s.speed = 1.3f; for (int i = 0; i < 45; ++i) s.cols.push_back (i % 5 == 4 ? a : bg); break;
        case CAMO:        s.fx = 0.02f; s.fy = 0.026f; s.octaves = 3; s.discrete = true; s.reactive = true; s.speed = 0.35f; s.cols = { bg, bg, bg, hi, mixCol (hi, a, 0.3f), a, a, a }; break;
        case SPLITTER:    s.turbulence = true; s.fx = 0.018f; s.fy = 0.024f; s.octaves = 1; s.discrete = true; s.speed = 0.5f; s.cols = { bg, hi, a, b, hi, a, bg, b, a }; break;
        case CHROM:       s.fx = 0.011f; s.fy = 0.016f; s.octaves = 3; s.speed = 0.6f; s.cols = { bg, hi, bg, mixCol (hi, 0xffffffff, 0.4f), bg, hi, bg }; break;
        case PLASMA:      s.fx = 0.005f; s.fy = 0.007f; s.octaves = 2; s.speed = 1.6f; s.cols = { dimCol (a, 0.5f), dimCol (b, 0.4f), dimCol (c, 0.5f), dimCol (a, 0.4f), dimCol (b, 0.5f), dimCol (c, 0.4f), dimCol (a, 0.5f) }; break;
        default:          s.reactive = false; s.cols = { bg, bg }; break;
    }
    return s;
}

// ---------------- Rauschen ---------------------------------------------------
/** Kachelbares Perlin-Rauschen in 2D. Gitter wiederholt sich nach px mal py Zellen. */
class Perlin
{
public:
    explicit Perlin (int seed)
    {
        uint32_t s = (uint32_t) seed * 2654435761u + 12345u;
        for (int i = 0; i < 256; ++i) p[(size_t) i] = (uint8_t) i;
        for (int i = 255; i > 0; --i) { s = s * 1664525u + 1013904223u; std::swap (p[(size_t) i], p[(size_t) ((s >> 8) % (uint32_t) (i + 1))]); }
        for (int i = 0; i < 256; ++i) { const float a = (float) p[(size_t) i] / 256.0f * 6.2831853f; gx[(size_t) i] = std::cos (a); gy[(size_t) i] = std::sin (a); }
    }
    float noise (float x, float y, int px, int py) const
    {
        const int x0 = (int) std::floor (x), y0 = (int) std::floor (y);
        const float fx = x - (float) x0, fy = y - (float) y0;
        const auto grad = [&] (int ix, int iy, float dx, float dy)
        {
            ix = ((ix % px) + px) % px; iy = ((iy % py) + py) % py;
            const int h = p[(size_t) ((p[(size_t) (ix & 255)] + iy) & 255)];
            return gx[(size_t) h] * dx + gy[(size_t) h] * dy;
        };
        const auto fade = [] (float t) { return t * t * t * (t * (t * 6 - 15) + 10); };
        const float u = fade (fx), v = fade (fy);
        const float a = grad (x0, y0, fx, fy), b = grad (x0 + 1, y0, fx - 1, fy);
        const float c = grad (x0, y0 + 1, fx, fy - 1), d = grad (x0 + 1, y0 + 1, fx - 1, fy - 1);
        return (a + (b - a) * u) + ((c + (d - c) * u) - (a + (b - a) * u)) * v;
    }
private:
    std::array<uint8_t, 256> p {}; std::array<float, 256> gx {}, gy {};
};

/** Vorberechnetes Feld in Pufferaufloesung, Werte 0..1, kachelbar in beide Richtungen. */
struct Field
{
    int w = 0, h = 0; std::vector<float> v;
    float at (float x, float y) const
    {
        x -= std::floor (x / (float) w) * (float) w; y -= std::floor (y / (float) h) * (float) h;
        const int x0 = std::min ((int) x, w - 1), y0 = std::min ((int) y, h - 1), x1 = (x0 + 1) % w, y1 = (y0 + 1) % h;
        const float fx = x - (float) x0, fy = y - (float) y0;
        const float a = v[(size_t) (y0 * w + x0)], b = v[(size_t) (y0 * w + x1)], c = v[(size_t) (y1 * w + x0)], d = v[(size_t) (y1 * w + x1)];
        return (a + (b - a) * fx) + ((c + (d - c) * fx) - (a + (b - a) * fx)) * fy;
    }
};

/** Das Feld deckt das ganze Fenster ab (gedacht als 325 x 244 Einheiten), Frequenzen je Einheit wie in nano basics. */
inline Field makeField (const Skin& s, int w, int h, int seedOffset = 0)
{
    Field f; f.w = w; f.h = h; f.v.assign ((size_t) (w * h), 0.0f);
    const Perlin pn (s.seed + seedOffset * 101);
    for (int o = 0; o < s.octaves; ++o)
    {
        const float m = (float) (1 << o), amp = 1.0f / m;
        const int px = std::max (1, (int) std::lround (s.fx * m * 325.0f)), py = std::max (1, (int) std::lround (s.fy * m * 244.0f));
        for (int j = 0; j < h; ++j)
            for (int i = 0; i < w; ++i)
            {
                const float n = pn.noise (((float) i + 0.5f) / (float) w * (float) px, ((float) j + 0.5f) / (float) h * (float) py, px, py);
                f.v[(size_t) (j * w + i)] += (s.turbulence ? std::fabs (n) : n) * amp;
            }
    }
    for (auto& x : f.v) x = std::clamp (s.turbulence ? x : (x + 1.0f) * 0.5f, 0.0f, 1.0f);
    return f;
}

/** Farbtabelle wie feComponentTransfer: diskret in Stufen oder linear zwischen den Eintraegen. */
inline uint32_t mapColour (const Skin& s, float x, float gain = 1.0f)
{
    const int n = (int) s.cols.size();
    x = std::clamp (x, 0.0f, 1.0f);
    float r, g, b;
    const auto rgb = [&] (uint32_t c, float& R, float& G, float& B) { R = (float) ((c >> 16) & 255u); G = (float) ((c >> 8) & 255u); B = (float) (c & 255u); };
    if (s.discrete) rgb (s.cols[(size_t) std::min (n - 1, (int) (x * (float) n))], r, g, b);
    else
    {
        const float f = x * (float) (n - 1); const int a = std::min ((int) f, n - 2); const float t = f - (float) a;
        float r2, g2, b2; rgb (s.cols[(size_t) a], r, g, b); rgb (s.cols[(size_t) a + 1], r2, g2, b2);
        r += (r2 - r) * t; g += (g2 - g) * t; b += (b2 - b) * t;
    }
    const auto c = [&] (float v) { return (uint32_t) std::clamp (v * gain, 0.0f, 255.0f); };
    return 0xff000000u | (c (r) << 16) | (c (g) << 8) | c (b);
}

// ---------------- Bewegung --------------------------------------------------
struct Wave { float x = 0, y = 0, age = 1; };      // x, y in Einheiten ab Fenstermitte, age 0..1
struct Motion
{
    float time = 0, pulse = 0, level = 0, flash = 0;
    std::array<Wave, 8> waves {};
};

/** Rechnet ein Bild des Hintergrunds. out ist ARGB, w mal h wie die Felder. react 0..1 = wie stark Kick und Pegel wirken. */
inline void render (const Skin& s, const Field& a, const Field& b, const Motion& m, float react, uint32_t* out)
{
    const int w = a.w, h = a.h;
    const float pxPerU = (float) w / 325.0f, halfW = 162.5f, halfH = 0.5f * (float) h / pxPerU;
    if (! s.reactive)
    {
        for (int j = 0; j < h; ++j) for (int i = 0; i < w; ++i) out[j * w + i] = mapColour (s, a.v[(size_t) (j * w + i)]);
        return;
    }
    const float t = m.time * s.speed;
    const float ax = t * 2.2f * pxPerU, ay = t * 0.7f * pxPerU, bx = -t * 1.4f * pxPerU, by = t * 1.1f * pxPerU;
    const float mixA = 0.62f + 0.12f * std::sin (t * 0.31f), mixB = 1.0f - mixA;
    const float norm = 1.0f / std::sqrt (mixA * mixA + mixB * mixB);
    const float baseGain = 1.0f + react * (0.15f * m.level + 0.9f * m.pulse) + 0.6f * m.flash;
    for (int j = 0; j < h; ++j)
    {
        const float yu = halfH - ((float) j + 0.5f) / pxPerU;
        for (int i = 0; i < w; ++i)
        {
            const float xu = ((float) i + 0.5f) / pxPerU - halfW;
            float push = 0, ring = 0;
            if (react > 0)
                for (const auto& wv : m.waves)
                {
                    if (wv.age >= 1.0f) continue;
                    const float dx = xu - wv.x, dy = yu - wv.y, r = std::sqrt (dx * dx + dy * dy);
                    const float front = wv.age * 180.0f, d = (r - front) / 9.0f;
                    const float k = std::exp (-d * d) * (1.0f - wv.age) * react;
                    ring += k; push += k * 3.0f;
                }
            const float x = (float) i + push, y = (float) j - push * 0.5f;
            const float va = a.at (x + ax, y + ay), vb = b.at (x + bx, y + by);
            const float v = 0.5f + ((va * mixA + vb * mixB) - 0.5f) * norm;
            out[j * w + i] = mapColour (s, v + ring * 0.04f, baseGain + ring * 1.4f);
        }
    }
}
} // namespace tk::live
