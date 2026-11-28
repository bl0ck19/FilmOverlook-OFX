// ============================================================================
//  Film Overlook  -  OpenFX plugin for DaVinci Resolve (CPU, float RGBA)
//  Over-contrast, saturated colors, bright bloom + halation, heavy film grain.
// ============================================================================
#include "ofxsImageEffect.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <thread>
#include <vector>

#define kPluginName        "Film Overlook"
#define kPluginGrouping    "Film Overlook"
#define kPluginIdentifier  "com.userfx.FilmOverlook"
#define kPluginVersionMajor 1
#define kPluginVersionMinor 0

// ---------------------------------------------------------------------------
//  Параметры
// ---------------------------------------------------------------------------
namespace {

struct Params {
    // Tone
    float contrast, pivot, blackCrush;
    // Color
    float saturation, vibrance;
    float shTint[3], shAmt;
    float hiTint[3], hiAmt;
    // Bloom
    float bloomThr, bloomInt, bloomRad, bloomWarm;
    float halAmt, halCol[3];
    // Grain
    float grAmt, grSize, grChroma, grShadow, grHigh;
    bool  grAnimate;
    int   grSeed;
    // Look
    float softness, vigAmt, vigRad, vigSoft, mix;
};

// ---------------------------------------------------------------------------
//  Мелкие утилиты
// ---------------------------------------------------------------------------
inline float clampf(float x, float a, float b) { return x < a ? a : (x > b ? b : x); }
inline int   clampi(int x, int a, int b)       { return x < a ? a : (x > b ? b : x); }
inline float lerpf(float a, float b, float t)  { return a + (b - a) * t; }
inline float smoothstepf(float e0, float e1, float x)
{
    float t = clampf((x - e0) / (e1 - e0), 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}
inline float lumaOf(const float* c) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; }

// Простой parallel-for по строкам [y0, y1)
template <class F>
void parallelRows(int y0, int y1, F fn)
{
    const int total = y1 - y0;
    if (total <= 0) return;
    int n = (int)std::max(1u, std::thread::hardware_concurrency());
    n = std::min(n, total);
    if (n == 1) { fn(y0, y1); return; }

    std::vector<std::thread> th;
    th.reserve(n);
    const int per = (total + n - 1) / n;
    for (int i = 0; i < n; ++i) {
        const int a = y0 + i * per;
        const int b = std::min(y1, a + per);
        if (a >= b) break;
        th.emplace_back([a, b, &fn]() { fn(a, b); });
    }
    for (auto& t : th) t.join();
}

// RGB-буфер (float, 3 канала)
struct Buf {
    int w = 0, h = 0;
    std::vector<float> d;
    void alloc(int W, int H) { w = W; h = H; d.assign((size_t)W * H * 3, 0.f); }
    float*       px(int x, int y)       { return &d[((size_t)y * w + x) * 3]; }
    const float* px(int x, int y) const { return &d[((size_t)y * w + x) * 3]; }
};

inline void sampleBilinear(const Buf& b, float u, float v, float* out)
{
    u = clampf(u, 0.f, (float)(b.w - 1));
    v = clampf(v, 0.f, (float)(b.h - 1));
    const int x0 = (int)u, y0 = (int)v;
    const int x1 = std::min(x0 + 1, b.w - 1), y1 = std::min(y0 + 1, b.h - 1);
    const float tx = u - x0, ty = v - y0;
    const float* p00 = b.px(x0, y0);
    const float* p10 = b.px(x1, y0);
    const float* p01 = b.px(x0, y1);
    const float* p11 = b.px(x1, y1);
    for (int c = 0; c < 3; ++c)
        out[c] = lerpf(lerpf(p00[c], p10[c], tx), lerpf(p01[c], p11[c], tx), ty);
}

// Гауссоподобный блюр 9 тапов (бином), раздельный
void blur9(Buf& b)
{
    static const float K[5] = { 70.f / 256, 56.f / 256, 28.f / 256, 8.f / 256, 1.f / 256 };
    Buf tmp;
    tmp.alloc(b.w, b.h);

    parallelRows(0, b.h, [&](int ya, int yb) {
        for (int y = ya; y < yb; ++y)
            for (int x = 0; x < b.w; ++x) {
                float acc[3] = { 0, 0, 0 };
                for (int k = -4; k <= 4; ++k) {
                    const float* p = b.px(clampi(x + k, 0, b.w - 1), y);
                    const float w = K[k < 0 ? -k : k];
                    acc[0] += p[0] * w; acc[1] += p[1] * w; acc[2] += p[2] * w;
                }
                float* o = tmp.px(x, y);
                o[0] = acc[0]; o[1] = acc[1]; o[2] = acc[2];
            }
    });
    parallelRows(0, b.h, [&](int ya, int yb) {
        for (int y = ya; y < yb; ++y)
            for (int x = 0; x < b.w; ++x) {
                float acc[3] = { 0, 0, 0 };
                for (int k = -4; k <= 4; ++k) {
                    const float* p = tmp.px(x, clampi(y + k, 0, b.h - 1));
                    const float w = K[k < 0 ? -k : k];
                    acc[0] += p[0] * w; acc[1] += p[1] * w; acc[2] += p[2] * w;
                }
                float* o = b.px(x, y);
                o[0] = acc[0]; o[1] = acc[1]; o[2] = acc[2];
            }
    });
}

// Даунсэмпл 2x2 (box)
void downsample(const Buf& s, Buf& d)
{
    d.alloc((s.w + 1) / 2, (s.h + 1) / 2);
    parallelRows(0, d.h, [&](int ya, int yb) {
        for (int y = ya; y < yb; ++y)
            for (int x = 0; x < d.w; ++x) {
                const int x0 = std::min(2 * x, s.w - 1), x1 = std::min(2 * x + 1, s.w - 1);
                const int y0 = std::min(2 * y, s.h - 1), y1 = std::min(2 * y + 1, s.h - 1);
                const float* a = s.px(x0, y0);
                const float* b = s.px(x1, y0);
                const float* c = s.px(x0, y1);
                const float* e = s.px(x1, y1);
                float* o = d.px(x, y);
                for (int k = 0; k < 3; ++k) o[k] = 0.25f * (a[k] + b[k] + c[k] + e[k]);
            }
    });
}

// ---------------------------------------------------------------------------
//  Тоновая кривая (S-кривая + black crush), зашитая в LUT
// ---------------------------------------------------------------------------
struct ToneLUT {
    static constexpr int N = 4096;
    std::vector<float> t;
    float crush = 0.f;

    void build(float pivot, float contrast, float crushAmt)
    {
        crush = crushAmt;
        t.resize(N + 1);
        for (int k = 0; k <= N; ++k) {
            const float x = (float)k / N;
            float y;
            if (x <= 0.f)        y = 0.f;
            else if (x >= 1.f)   y = 1.f;
            else if (x < pivot)  y = pivot * std::pow(x / pivot, contrast);
            else                 y = pivot + (1.f - pivot) * (1.f - std::pow(1.f - (x - pivot) / (1.f - pivot), contrast));
            y = (y - crush) / (1.f - crush);
            t[k] = y < 0.f ? 0.f : y;
        }
    }
    float operator()(float x) const
    {
        if (x <= 0.f) return 0.f;
        if (x >= 1.f) return (x - crush) / (1.f - crush);
        const float f = x * N;
        const int i = (int)f;
        return t[i] + (t[i + 1] - t[i]) * (f - i);
    }
};

// ---------------------------------------------------------------------------
//  Шум для зерна (hash, без состояния -> зависит только от кадра и координат)
// ---------------------------------------------------------------------------
inline uint32_t hash32(uint32_t x)
{
    x ^= x >> 16; x *= 0x7feb352dU;
    x ^= x >> 15; x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}
inline float rand01(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    uint32_t h = hash32(a + 0x9E3779B9U);
    h = hash32(h ^ (b + 0x85EBCA6BU));
    h = hash32(h ^ (c + 0xC2B2AE35U));
    h = hash32(h ^ (d + 0x27D4EB2FU));
    return (h >> 8) * (1.0f / 16777216.0f);
}
// сумма 3 равномерных -> почти гауссово, sigma ~ 1
inline float gauss(uint32_t a, uint32_t b, uint32_t c, uint32_t ch)
{
    const float s = rand01(a, b, c, ch * 3u + 0u) + rand01(a, b, c, ch * 3u + 1u) + rand01(a, b, c, ch * 3u + 2u);
    return (s - 1.5f) * 2.f;
}

// ---------------------------------------------------------------------------
//  Основная обработка кадра
// ---------------------------------------------------------------------------
void processFrame(const char* srcBase, ptrdiff_t srcRB, OfxRectI sb,
                  char* dstBase, ptrdiff_t dstRB, OfxRectI db,
                  OfxRectI rw, const Params& P, uint32_t seed, double renderScale)
{
    const int W = sb.x2 - sb.x1;
    const int H = sb.y2 - sb.y1;
    if (W <= 0 || H <= 0) return;

    auto srcRow = [&](int j) -> const float* { return (const float*)(srcBase + (ptrdiff_t)j * srcRB); };

    const bool needBloom = (P.bloomInt > 0.001f) || (P.halAmt > 0.001f);
    const bool needSoft  = P.softness > 0.001f;
    const bool needGrain = P.grAmt > 0.001f;

    // ---- 1. half-res копия исходника ----
    const int halfW = (W + 1) / 2, halfH = (H + 1) / 2;
    Buf half;
    if (needBloom || needSoft) {
        half.alloc(halfW, halfH);
        parallelRows(0, halfH, [&](int ya, int yb) {
            for (int j = ya; j < yb; ++j) {
                const float* r0 = srcRow(std::min(2 * j, H - 1));
                const float* r1 = srcRow(std::min(2 * j + 1, H - 1));
                for (int i = 0; i < halfW; ++i) {
                    const int x0 = std::min(2 * i, W - 1), x1 = std::min(2 * i + 1, W - 1);
                    float* o = half.px(i, j);
                    for (int c = 0; c < 3; ++c)
                        o[c] = 0.25f * (r0[x0 * 4 + c] + r0[x1 * 4 + c] + r1[x0 * 4 + c] + r1[x1 * 4 + c]);
                }
            }
        });
    }

    // ---- 2. пирамида bloom: bright pass -> blur -> downsample -> blur ... ----
    const int kMaxLevels = 7;
    std::vector<Buf> lv;
    int NL = 0;
    if (needBloom) {
        lv.resize(kMaxLevels);
        lv[0].alloc(halfW, halfH);
        const float thr = P.bloomThr, knee = 0.1f;
        parallelRows(0, halfH, [&](int ya, int yb) {
            for (int j = ya; j < yb; ++j)
                for (int i = 0; i < halfW; ++i) {
                    const float* s = half.px(i, j);
                    float* o = lv[0].px(i, j);
                    const float br = std::max(s[0], std::max(s[1], s[2]));
                    float soft = clampf(br - thr + knee, 0.f, 2.f * knee);
                    soft = soft * soft / (4.f * knee + 1e-5f);
                    const float contrib = std::max(soft, br - thr) / std::max(br, 1e-5f);
                    o[0] = s[0] * contrib; o[1] = s[1] * contrib; o[2] = s[2] * contrib;
                }
        });
        blur9(lv[0]);
        NL = 1;
        while (NL < kMaxLevels && lv[NL - 1].w > 2 && lv[NL - 1].h > 2) {
            downsample(lv[NL - 1], lv[NL]);
            blur9(lv[NL]);
            ++NL;
        }
    }
    if (needSoft) blur9(half);   // half теперь = размытая версия исходника

    // ---- 3. веса уровней ----
    float bw[kMaxLevels] = { 0 }, hwgt[kMaxLevels] = { 0 };
    if (needBloom) {
        const float k = (clampf(P.bloomRad, 0.f, 100.f) / 100.f - 0.5f) * 2.f;
        float sum = 0.f;
        for (int l = 0; l < NL; ++l) { bw[l] = std::exp(k * l); sum += bw[l]; }
        for (int l = 0; l < NL; ++l) bw[l] /= sum;

        const int start = std::min(2, NL - 1);
        sum = 0.f;
        for (int l = start; l < NL; ++l) { hwgt[l] = std::exp(0.7f * (l - start)); sum += hwgt[l]; }
        for (int l = start; l < NL; ++l) hwgt[l] /= sum;
    }
    const float warm = clampf(P.bloomWarm, 0.f, 1.f);
    const float bloomTint[3] = { 1.f, 1.f - 0.22f * warm, 1.f - 0.55f * warm };

    // ---- 4. тоновая кривая ----
    ToneLUT tone;
    tone.build(clampf(P.pivot, 0.05f, 0.95f), std::max(P.contrast, 0.1f), clampf(P.blackCrush, 0.f, 0.5f));

    // ---- 5. тонировка: дельты с сохранением яркости ----
    const float shL = lumaOf(P.shTint), hiL = lumaOf(P.hiTint);
    float shDelta[3], hiDelta[3];
    for (int k = 0; k < 3; ++k) { shDelta[k] = P.shTint[k] - shL; hiDelta[k] = P.hiTint[k] - hiL; }

    // ---- 6. сетка зерна (шум на сетке, потом билинейно) ----
    const float gs = std::max(1.0f, (float)(P.grSize * renderScale));
    const int gw = (int)(W / gs) + 3, gh = (int)(H / gs) + 3;
    std::vector<float> grid;
    float grainGain = 1.f;
    if (needGrain) {
        grid.resize((size_t)gw * gh * 3);
        const float ch = clampf(P.grChroma, 0.f, 1.f);
        const float norm = 1.f / std::sqrt((1.f - ch) * (1.f - ch) + ch * ch);
        parallelRows(0, gh, [&](int ya, int yb) {
            for (int gy = ya; gy < yb; ++gy)
                for (int gx = 0; gx < gw; ++gx) {
                    const float nl = gauss((uint32_t)gx, (uint32_t)gy, seed, 0);
                    float* o = &grid[((size_t)gy * gw + gx) * 3];
                    for (int k = 0; k < 3; ++k) {
                        const float nc = gauss((uint32_t)gx, (uint32_t)gy, seed, 1 + k);
                        o[k] = (nl * (1.f - ch) + nc * ch) * norm;
                    }
                }
        });
        // билинейная интерполяция уменьшает дисперсию шума - компенсируем
        grainGain = 1.f + 0.5f * clampf(gs - 1.f, 0.f, 1.f);
    }

    // ---- 7. виньетка ----
    const float cx = W * 0.5f, cy = H * 0.5f;
    const float invDiag = 1.f / std::sqrt(cx * cx + cy * cy);
    const float vigSoft = std::max(P.vigSoft, 0.01f);

    // ---- 8. финальный проход ----
    parallelRows(rw.y1, rw.y2, [&](int ya, int yb) {
        for (int y = ya; y < yb; ++y) {
            const int j = clampi(y - sb.y1, 0, H - 1);
            const float* srow = srcRow(j);
            float* drow = (float*)(dstBase + (ptrdiff_t)(y - db.y1) * dstRB);

            for (int x = rw.x1; x < rw.x2; ++x) {
                const int i = clampi(x - sb.x1, 0, W - 1);
                const float* sp = srow + i * 4;
                float* dp = drow + (x - db.x1) * 4;

                const float orig[3] = { sp[0], sp[1], sp[2] };
                float c[3] = { orig[0], orig[1], orig[2] };

                const float nu = (i + 0.5f) / W;
                const float nv = (j + 0.5f) / H;

                // softness
                if (needSoft) {
                    float s[3];
                    sampleBilinear(half, nu * half.w - 0.5f, nv * half.h - 0.5f, s);
                    const float m = clampf(P.softness, 0.f, 1.f) * 0.7f;
                    for (int k = 0; k < 3; ++k) c[k] += (s[k] - c[k]) * m;
                }

                // bloom + halation
                if (NL > 0) {
                    float bl[3] = { 0, 0, 0 }, ha[3] = { 0, 0, 0 };
                    for (int l = 0; l < NL; ++l) {
                        float s[3];
                        sampleBilinear(lv[l], nu * lv[l].w - 0.5f, nv * lv[l].h - 0.5f, s);
                        for (int k = 0; k < 3; ++k) { bl[k] += s[k] * bw[l]; ha[k] += s[k] * hwgt[l]; }
                    }
                    for (int k = 0; k < 3; ++k)
                        c[k] += bl[k] * P.bloomInt * bloomTint[k] + ha[k] * P.halAmt * P.halCol[k];
                }

                // контраст + black crush
                for (int k = 0; k < 3; ++k) c[k] = tone(c[k]);

                // saturation + vibrance
                {
                    const float L = lumaOf(c);
                    const float mx = std::max(c[0], std::max(c[1], c[2]));
                    const float mn = std::min(c[0], std::min(c[1], c[2]));
                    const float satPix = mx > 1e-5f ? clampf((mx - mn) / mx, 0.f, 1.f) : 0.f;
                    const float sat = P.saturation * (1.f + P.vibrance * (1.f - satPix));
                    for (int k = 0; k < 3; ++k) c[k] = L + (c[k] - L) * sat;
                }

                // teal/orange тонировка
                {
                    const float Lc = clampf(lumaOf(c), 0.f, 1.f);
                    const float sw = 1.f - smoothstepf(0.f, 0.55f, Lc);
                    const float hw = smoothstepf(0.45f, 1.f, Lc);
                    for (int k = 0; k < 3; ++k) {
                        c[k] += shDelta[k] * P.shAmt * sw + hiDelta[k] * P.hiAmt * hw;
                        if (c[k] < 0.f) c[k] = 0.f;
                    }
                }

                // виньетка
                if (P.vigAmt > 0.001f) {
                    const float dx = i + 0.5f - cx, dy = j + 0.5f - cy;
                    const float d = std::sqrt(dx * dx + dy * dy) * invDiag;
                    const float vv = smoothstepf(P.vigRad, P.vigRad + vigSoft, d);
                    const float vm = 1.f - clampf(P.vigAmt, 0.f, 1.f) * vv;
                    c[0] *= vm; c[1] *= vm; c[2] *= vm;
                }

                // зерно
                if (needGrain) {
                    const float Lg = clampf(lumaOf(c), 0.f, 1.f);
                    const float resp = P.grShadow + (P.grHigh - P.grShadow) * Lg;
                    const float amp = P.grAmt * 0.25f * resp * grainGain;

                    const float gx = i / gs, gy = j / gs;
                    const int ix = (int)gx, iy = (int)gy;
                    const float tx = gx - ix, ty = gy - iy;
                    const float* g00 = &grid[((size_t)iy * gw + ix) * 3];
                    const float* g10 = g00 + 3;
                    const float* g01 = g00 + (size_t)gw * 3;
                    const float* g11 = g01 + 3;
                    for (int k = 0; k < 3; ++k) {
                        const float n = lerpf(lerpf(g00[k], g10[k], tx), lerpf(g01[k], g11[k], tx), ty);
                        c[k] += n * amp;
                    }
                }

                // mix + запись
                const float mixv = clampf(P.mix, 0.f, 1.f);
                for (int k = 0; k < 3; ++k) {
                    float v = lerpf(orig[k], c[k], mixv);
                    if (!std::isfinite(v) || v < 0.f) v = 0.f;
                    dp[k] = v;
                }
                dp[3] = sp[3];
            }
        }
    });
}

} // namespace

// ---------------------------------------------------------------------------
//  OFX: экземпляр плагина
// ---------------------------------------------------------------------------
class FilmOverlookPlugin : public OFX::ImageEffect
{
public:
    explicit FilmOverlookPlugin(OfxImageEffectHandle handle)
        : OFX::ImageEffect(handle)
    {
        dstClip_ = fetchClip(kOfxImageEffectOutputClipName);
        srcClip_ = fetchClip(kOfxImageEffectSimpleSourceClipName);

        contrast_   = fetchDoubleParam("contrast");
        pivot_      = fetchDoubleParam("pivot");
        blackCrush_ = fetchDoubleParam("blackCrush");

        saturation_ = fetchDoubleParam("saturation");
        vibrance_   = fetchDoubleParam("vibrance");
        shTint_     = fetchRGBParam("shadowTint");
        shAmt_      = fetchDoubleParam("shadowAmount");
        hiTint_     = fetchRGBParam("highlightTint");
        hiAmt_      = fetchDoubleParam("highlightAmount");

        bloomThr_   = fetchDoubleParam("bloomThreshold");
        bloomInt_   = fetchDoubleParam("bloomIntensity");
        bloomRad_   = fetchDoubleParam("bloomRadius");
        bloomWarm_  = fetchDoubleParam("bloomWarmth");
        halAmt_     = fetchDoubleParam("halationAmount");
        halCol_     = fetchRGBParam("halationColor");

        grAmt_      = fetchDoubleParam("grainAmount");
        grSize_     = fetchDoubleParam("grainSize");
        grChroma_   = fetchDoubleParam("grainChroma");
        grShadow_   = fetchDoubleParam("grainShadow");
        grHigh_     = fetchDoubleParam("grainHighlight");
        grAnimate_  = fetchBooleanParam("grainAnimate");
        grSeed_     = fetchIntParam("grainSeed");

        softness_   = fetchDoubleParam("softness");
        vigAmt_     = fetchDoubleParam("vignetteAmount");
        vigRad_     = fetchDoubleParam("vignetteRadius");
        vigSoft_    = fetchDoubleParam("vignetteSoftness");
        mix_        = fetchDoubleParam("mix");
    }

    virtual void render(const OFX::RenderArguments& args);

private:
    OFX::Clip* dstClip_;
    OFX::Clip* srcClip_;

    OFX::DoubleParam *contrast_, *pivot_, *blackCrush_;
    OFX::DoubleParam *saturation_, *vibrance_, *shAmt_, *hiAmt_;
    OFX::RGBParam    *shTint_, *hiTint_;
    OFX::DoubleParam *bloomThr_, *bloomInt_, *bloomRad_, *bloomWarm_, *halAmt_;
    OFX::RGBParam    *halCol_;
    OFX::DoubleParam *grAmt_, *grSize_, *grChroma_, *grShadow_, *grHigh_;
    OFX::BooleanParam* grAnimate_;
    OFX::IntParam*     grSeed_;
    OFX::DoubleParam *softness_, *vigAmt_, *vigRad_, *vigSoft_, *mix_;
};

void FilmOverlookPlugin::render(const OFX::RenderArguments& args)
{
    std::unique_ptr<OFX::Image> dst(dstClip_->fetchImage(args.time));
    std::unique_ptr<OFX::Image> src(srcClip_->fetchImage(args.time));
    if (!dst || !src)
        OFX::throwSuiteStatusException(kOfxStatFailed);

    if (dst->getPixelDepth() != OFX::eBitDepthFloat || dst->getPixelComponents() != OFX::ePixelComponentRGBA ||
        src->getPixelDepth() != OFX::eBitDepthFloat || src->getPixelComponents() != OFX::ePixelComponentRGBA)
        OFX::throwSuiteStatusException(kOfxStatErrFormat);

    const double t = args.time;
    Params P;
    double r, g, b;

    P.contrast   = (float)contrast_->getValueAtTime(t);
    P.pivot      = (float)pivot_->getValueAtTime(t);
    P.blackCrush = (float)blackCrush_->getValueAtTime(t);

    P.saturation = (float)saturation_->getValueAtTime(t);
    P.vibrance   = (float)vibrance_->getValueAtTime(t);
    shTint_->getValueAtTime(t, r, g, b); P.shTint[0] = (float)r; P.shTint[1] = (float)g; P.shTint[2] = (float)b;
    P.shAmt      = (float)shAmt_->getValueAtTime(t);
    hiTint_->getValueAtTime(t, r, g, b); P.hiTint[0] = (float)r; P.hiTint[1] = (float)g; P.hiTint[2] = (float)b;
    P.hiAmt      = (float)hiAmt_->getValueAtTime(t);

    P.bloomThr   = (float)bloomThr_->getValueAtTime(t);
    P.bloomInt   = (float)bloomInt_->getValueAtTime(t);
    P.bloomRad   = (float)bloomRad_->getValueAtTime(t);
    P.bloomWarm  = (float)bloomWarm_->getValueAtTime(t);
    P.halAmt     = (float)halAmt_->getValueAtTime(t);
    halCol_->getValueAtTime(t, r, g, b); P.halCol[0] = (float)r; P.halCol[1] = (float)g; P.halCol[2] = (float)b;

    P.grAmt      = (float)grAmt_->getValueAtTime(t);
    P.grSize     = (float)grSize_->getValueAtTime(t);
    P.grChroma   = (float)grChroma_->getValueAtTime(t);
    P.grShadow   = (float)grShadow_->getValueAtTime(t);
    P.grHigh     = (float)grHigh_->getValueAtTime(t);
    P.grAnimate  = grAnimate_->getValueAtTime(t);
    P.grSeed     = grSeed_->getValueAtTime(t);

    P.softness   = (float)softness_->getValueAtTime(t);
    P.vigAmt     = (float)vigAmt_->getValueAtTime(t);
    P.vigRad     = (float)vigRad_->getValueAtTime(t);
    P.vigSoft    = (float)vigSoft_->getValueAtTime(t);
    P.mix        = (float)mix_->getValueAtTime(t);

    // зерно меняется каждый кадр (seed зависит от номера кадра)
    uint32_t seed = (uint32_t)P.grSeed * 7919u;
    if (P.grAnimate) seed += (uint32_t)(int)std::floor(t + 0.5);

    const OfxRectI sb = src->getBounds();
    const OfxRectI db = dst->getBounds();
    const char* srcBase = (const char*)src->getPixelAddress(sb.x1, sb.y1);
    char*       dstBase = (char*)dst->getPixelAddress(db.x1, db.y1);
    if (!srcBase || !dstBase)
        OFX::throwSuiteStatusException(kOfxStatFailed);

    processFrame(srcBase, (ptrdiff_t)src->getRowBytes(), sb,
                 dstBase, (ptrdiff_t)dst->getRowBytes(), db,
                 args.renderWindow, P, seed, args.renderScale.x);
}

// ---------------------------------------------------------------------------
//  OFX: описание плагина и параметров
// ---------------------------------------------------------------------------
namespace {

OFX::GroupParamDescriptor* defGroup(OFX::ImageEffectDescriptor& d, const char* name, const char* label)
{
    OFX::GroupParamDescriptor* g = d.defineGroupParam(name);
    g->setLabels(label, label, label);
    g->setOpen(true);
    return g;
}

void defD(OFX::ImageEffectDescriptor& d, OFX::GroupParamDescriptor* grp, const char* name, const char* label,
          double def, double mn, double mx, const char* hint)
{
    OFX::DoubleParamDescriptor* p = d.defineDoubleParam(name);
    p->setLabels(label, label, label);
    p->setHint(hint);
    p->setDefault(def);
    p->setRange(mn, mx);
    p->setDisplayRange(mn, mx);
    p->setIncrement(0.01);
    if (grp) p->setParent(*grp);
}

void defC(OFX::ImageEffectDescriptor& d, OFX::GroupParamDescriptor* grp, const char* name, const char* label,
          double r, double g, double b, const char* hint)
{
    OFX::RGBParamDescriptor* p = d.defineRGBParam(name);
    p->setLabels(label, label, label);
    p->setHint(hint);
    p->setDefault(r, g, b);
    if (grp) p->setParent(*grp);
}

} // namespace

class FilmOverlookFactory : public OFX::PluginFactoryHelper<FilmOverlookFactory>
{
public:
    FilmOverlookFactory()
        : OFX::PluginFactoryHelper<FilmOverlookFactory>(kPluginIdentifier, kPluginVersionMajor, kPluginVersionMinor) {}

    virtual void load() {}
    virtual void unload() {}
    virtual void describe(OFX::ImageEffectDescriptor& desc);
    virtual void describeInContext(OFX::ImageEffectDescriptor& desc, OFX::ContextEnum context);
    virtual OFX::ImageEffect* createInstance(OfxImageEffectHandle handle, OFX::ContextEnum context);
};

void FilmOverlookFactory::describe(OFX::ImageEffectDescriptor& desc)
{
    desc.setLabels(kPluginName, kPluginName, kPluginName);
    desc.setPluginGrouping(kPluginGrouping);
    desc.setPluginDescription("Over-contrast film look: saturated colors, bloom + halation, heavy film grain.");

    desc.addSupportedContext(OFX::eContextFilter);
    desc.addSupportedContext(OFX::eContextGeneral);
    desc.addSupportedBitDepth(OFX::eBitDepthFloat);

    desc.setSingleInstance(false);
    desc.setHostFrameThreading(false);
    desc.setSupportsMultiResolution(true);
    desc.setSupportsTiles(false);            // bloom нужен весь кадр
    desc.setTemporalClipAccess(false);
    desc.setRenderTwiceAlways(false);
    desc.setSupportsMultipleClipPARs(false);
    desc.setRenderThreadSafety(OFX::eRenderFullySafe);
}

void FilmOverlookFactory::describeInContext(OFX::ImageEffectDescriptor& desc, OFX::ContextEnum /*context*/)
{
    OFX::ClipDescriptor* srcClip = desc.defineClip(kOfxImageEffectSimpleSourceClipName);
    srcClip->addSupportedComponent(OFX::ePixelComponentRGBA);
    srcClip->setTemporalClipAccess(false);
    srcClip->setSupportsTiles(false);
    srcClip->setIsMask(false);

    OFX::ClipDescriptor* dstClip = desc.defineClip(kOfxImageEffectOutputClipName);
    dstClip->addSupportedComponent(OFX::ePixelComponentRGBA);
    dstClip->setSupportsTiles(false);

    // --- Tone ---
    OFX::GroupParamDescriptor* gTone = defGroup(desc, "grpTone", "Tone");
    defD(desc, gTone, "contrast",   "Contrast",    1.60, 0.5, 4.0,  "Крутизна S-кривой вокруг Pivot");
    defD(desc, gTone, "pivot",      "Pivot",       0.45, 0.05, 0.95, "Точка, вокруг которой растёт контраст");
    defD(desc, gTone, "blackCrush", "Black Crush", 0.04, 0.0, 0.3,   "Раздавить чёрные");

    // --- Color ---
    OFX::GroupParamDescriptor* gCol = defGroup(desc, "grpColor", "Color");
    defD(desc, gCol, "saturation",      "Saturation",       1.50, 0.0, 3.0, "Общая насыщенность");
    defD(desc, gCol, "vibrance",        "Vibrance",         0.30, 0.0, 1.0, "Доп. насыщенность для тусклых цветов");
    defC(desc, gCol, "shadowTint",      "Shadow Tint",      0.00, 0.50, 0.65, "Цвет теней (teal)");
    defD(desc, gCol, "shadowAmount",    "Shadow Amount",    0.50, 0.0, 1.0, "Сила тонировки теней");
    defC(desc, gCol, "highlightTint",   "Highlight Tint",   1.00, 0.55, 0.15, "Цвет светов (orange)");
    defD(desc, gCol, "highlightAmount", "Highlight Amount", 0.50, 0.0, 1.0, "Сила тонировки светов");

    // --- Bloom ---
    OFX::GroupParamDescriptor* gBloom = defGroup(desc, "grpBloom", "Bloom");
    defD(desc, gBloom, "bloomThreshold", "Threshold",      0.65, 0.0, 2.0,   "С какой яркости начинается свечение");
    defD(desc, gBloom, "bloomIntensity", "Intensity",      1.50, 0.0, 5.0,   "Сила bloom");
    defD(desc, gBloom, "bloomRadius",    "Radius",         55.0, 0.0, 100.0, "Размер свечения");
    defD(desc, gBloom, "bloomWarmth",    "Warmth",         0.40, 0.0, 1.0,   "Тёплый оттенок bloom");
    defD(desc, gBloom, "halationAmount", "Halation",       0.50, 0.0, 3.0,   "Красно-оранжевый ореол вокруг светов");
    defC(desc, gBloom, "halationColor",  "Halation Color", 1.00, 0.25, 0.05, "Цвет halation");

    // --- Grain ---
    OFX::GroupParamDescriptor* gGrain = defGroup(desc, "grpGrain", "Grain");
    defD(desc, gGrain, "grainAmount",    "Amount",             0.60, 0.0, 2.0, "Сила зерна");
    defD(desc, gGrain, "grainSize",      "Size",               2.00, 0.5, 8.0, "Размер зерна в пикселях");
    defD(desc, gGrain, "grainChroma",    "Chroma",             0.60, 0.0, 1.0, "0 = ч/б зерно, 1 = цветной шум");
    defD(desc, gGrain, "grainShadow",    "Shadow Response",    1.10, 0.0, 2.0, "Сила зерна в тенях");
    defD(desc, gGrain, "grainHighlight", "Highlight Response", 0.50, 0.0, 2.0, "Сила зерна в светах");

    OFX::BooleanParamDescriptor* animate = desc.defineBooleanParam("grainAnimate");
    animate->setLabels("Animate", "Animate", "Animate");
    animate->setHint("Менять зерно каждый кадр");
    animate->setDefault(true);
    animate->setParent(*gGrain);

    OFX::IntParamDescriptor* seed = desc.defineIntParam("grainSeed");
    seed->setLabels("Seed", "Seed", "Seed");
    seed->setDefault(0);
    seed->setRange(0, 9999);
    seed->setDisplayRange(0, 9999);
    seed->setParent(*gGrain);

    // --- Look ---
    OFX::GroupParamDescriptor* gLook = defGroup(desc, "grpLook", "Look");
    defD(desc, gLook, "softness",         "Softness",          0.20, 0.0, 1.0, "Лёгкая мягкость картинки");
    defD(desc, gLook, "vignetteAmount",   "Vignette Amount",   0.40, 0.0, 1.0, "Сила виньетки");
    defD(desc, gLook, "vignetteRadius",   "Vignette Radius",   0.50, 0.0, 1.0, "Где начинается затемнение");
    defD(desc, gLook, "vignetteSoftness", "Vignette Softness", 0.60, 0.01, 1.5, "Плавность перехода");
    defD(desc, gLook, "mix",              "Mix",               1.00, 0.0, 1.0, "Смешивание с оригиналом");
}

OFX::ImageEffect* FilmOverlookFactory::createInstance(OfxImageEffectHandle handle, OFX::ContextEnum /*context*/)
{
    return new FilmOverlookPlugin(handle);
}

namespace OFX {
namespace Plugin {
void getPluginIDs(OFX::PluginFactoryArray& ids)
{
    static FilmOverlookFactory p;
    ids.push_back(&p);
}
} // namespace Plugin
} // namespace OFX
