#include "os_shell/core/wallpaper_panel.hpp"

#include "Scene/ImageContent.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
#include <immintrin.h>
#define OS_SHELL_HAS_X86_AVX2_DISPATCH 1
#else
#define OS_SHELL_HAS_X86_AVX2_DISPATCH 0
#endif

namespace os_shell::core {
namespace {

using Rgb = std::array<float, 3>; // 0 to 255

struct Pool {
    float x, y, radius; // in widths
    Rgb color;
    float alpha;
};
struct FoldLook {
    Rgb lit, tint;
    float litAlpha, tintAlpha;
};
struct Look {
    Rgb top, bottom;
    std::array<Pool, 4> pools;
    Rgb shadow;
    float shadowAlpha;
    std::array<FoldLook, 4> folds;
    float ambient, edge;
};

// Pearl, sky and a soft lavender-silver
constexpr Look kLight{
    {243, 245, 249},
    {232, 237, 245},
    {{{0.14f, 0.08f, 0.50f, {254, 254, 255}, 0.72f},
      {0.88f, 0.04f, 0.52f, {190, 212, 242}, 0.62f},
      {0.04f, 0.90f, 0.46f, {212, 205, 241}, 0.60f},
      {0.72f, 1.00f, 0.50f, {194, 220, 239}, 0.55f}}},
    {96, 114, 164},
    0.20f,
    {{{{255, 255, 255}, {205, 220, 243}, 0.92f, 0.46f},
      {{255, 255, 255}, {217, 213, 243}, 0.94f, 0.50f},
      {{255, 255, 255}, {203, 222, 240}, 0.94f, 0.48f},
      {{255, 255, 255}, {214, 216, 242}, 0.92f, 0.46f}}},
    0.62f,
    0.95f,
};

// Deep obsidian, indigo and teal
constexpr Look kDark{
    {9, 10, 15},
    {17, 20, 32},
    {{{0.12f, 0.04f, 0.46f, {38, 46, 84}, 0.50f},
      {0.90f, 0.08f, 0.50f, {20, 62, 76}, 0.52f},
      {0.02f, 0.94f, 0.44f, {16, 54, 66}, 0.46f},
      {0.76f, 1.00f, 0.50f, {52, 50, 100}, 0.50f}}},
    {3, 4, 8},
    0.62f,
    {{{{112, 128, 184}, {34, 44, 86}, 0.40f, 0.34f},
      {{104, 156, 172}, {16, 56, 70}, 0.38f, 0.38f},
      {{142, 150, 194}, {42, 46, 94}, 0.38f, 0.38f},
      {{150, 168, 192}, {22, 46, 68}, 0.34f, 0.34f}}},
    0.26f,
    0.32f,
};

// Back to front, in screen heights. The lip runs `from` -> `to`, swayed by a slow wave; `depth` is how far
// the cloth reaches below it, `twist` how much that swells and narrows. `glint` is where along the lip the
// light catches, `reach` how far it spreads.
struct Curve {
    float from, to, sway, phase, depth, twist, glint, reach;
};
constexpr std::array<Curve, 4> kCurves{{
    {0.50f, -0.02f, 0.075f, 0.4f, 0.60f, 0.24f, 0.60f, 0.44f},
    {0.74f, 0.20f, 0.090f, 1.1f, 0.58f, 0.28f, 0.46f, 0.40f},
    {0.90f, 0.50f, 0.085f, 2.0f, 0.60f, 0.26f, 0.74f, 0.42f},
    {1.06f, 0.78f, 0.070f, 2.7f, 0.55f, 0.20f, 0.56f, 0.40f},
}};
constexpr size_t kFolds = kCurves.size();
constexpr size_t kPools = 4;
constexpr float kCastHeight = 0.17f; // shadow a fold casts on the cloth behind it
constexpr float kInvCastHeight = 1.0f / kCastHeight;
constexpr float kLipWidth = 1.1f;    // of the hairline of light along each lip, in points at a height of 800
constexpr float kInvTintIn = 1.0f / 0.30f;
constexpr float kInvTintOut = 1.0f / (1.15f - 0.34f);
constexpr float kInvLitFall = 1.0f / (0.50f - (-0.12f));

inline float rampScaled(float v, float a, float invSpan) {
    const float t = std::clamp((v - a) * invSpan, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

float lipAt(const Curve &c, float x) {
    return c.from + (c.to - c.from) * (0.35f * x + 0.65f * x * x * (3.0f - 2.0f * x)) +
           c.sway * std::sin(x * 4.4f + c.phase);
}

float glowAt(const Curve &c, float x, float ambient) {
    const float d = (x - c.glint) / c.reach;
    return ambient + (1.0f - ambient) * std::exp(-d * d);
}

// Per-column precomputed quantities in Structure-of-Arrays layout so row loops stream contiguously.
struct Columns {
    size_t stride = 0;
    std::unique_ptr<float[]> data;

    explicit Columns(int width) : stride(size_t(width)), data(std::make_unique_for_overwrite<float[]>(stride * (1 + kPools + kFolds * 5))) {}

    float *blendX() { return data.get(); }
    const float *blendX() const { return data.get(); }
    float *poolDx2(size_t p) { return data.get() + stride * (1 + p); }
    const float *poolDx2(size_t p) const { return data.get() + stride * (1 + p); }
    float *lip(size_t f) { return data.get() + stride * (1 + kPools + f); }
    const float *lip(size_t f) const { return data.get() + stride * (1 + kPools + f); }
    float *invDepth(size_t f) { return data.get() + stride * (1 + kPools + kFolds + f); }
    const float *invDepth(size_t f) const { return data.get() + stride * (1 + kPools + kFolds + f); }
    float *litGlow(size_t f) { return data.get() + stride * (1 + kPools + kFolds * 2 + f); }
    const float *litGlow(size_t f) const { return data.get() + stride * (1 + kPools + kFolds * 2 + f); }
    float *edge(size_t f) { return data.get() + stride * (1 + kPools + kFolds * 3 + f); }
    const float *edge(size_t f) const { return data.get() + stride * (1 + kPools + kFolds * 3 + f); }
    float *slopeH(size_t f) { return data.get() + stride * (1 + kPools + kFolds * 4 + f); }
    const float *slopeH(size_t f) const { return data.get() + stride * (1 + kPools + kFolds * 4 + f); }
};

// Half a step of noise breaks up the last 8-bit steps of the gradients. Fixed, so the same size always gives
// the same picture.
inline float dither(uint32_t x, uint32_t yHash) {
    uint32_t h = x * 0x9E3779B1u ^ yHash;
    h = (h ^ (h >> 15)) * 0xC2B2AE3Du;
    return float((h ^ (h >> 13)) & 0xffff) * (1.0f / 65536.0f);
}

void shadeRowScalar(
    uint8_t *out,
    const Look &look,
    const Columns &cols,
    int xStart,
    int xEnd,
    int xOffset,
    float y,
    float lipHalfH,
    const std::array<float, kPools> &poolDy2,
    uint32_t yHash
) {
    const float blendY = 0.78f * y;
    const float topR = look.top[0], topG = look.top[1], topB = look.top[2];
    const float dR = look.bottom[0] - topR, dG = look.bottom[1] - topG, dB = look.bottom[2] - topB;
    const float *blendX = cols.blendX();

    for (int px = xStart; px < xEnd; ++px, out += 4) {
        const size_t idx = size_t(px);
        const float blend = std::clamp(blendX[idx] + blendY, 0.0f, 1.0f);
        float r = topR + dR * blend;
        float g = topG + dG * blend;
        float b = topB + dB * blend;

        for (size_t p = 0; p < kPools; ++p) {
            if (poolDy2[p] >= 1.0f) continue;
            const float q = cols.poolDx2(p)[idx] - poolDy2[p];
            if (q > 0.0f) {
                const Pool &pool = look.pools[p];
                const float a = pool.alpha * q * q;
                r += (pool.color[0] - r) * a;
                g += (pool.color[1] - g) * a;
                b += (pool.color[2] - b) * a;
            }
        }
        for (size_t i = 0; i < kFolds; ++i) {
            const float below = y - cols.lip(i)[idx];
            if (below < 0.0f) {
                const float u = 1.0f + below * kInvCastHeight;
                if (u > 0.0f) {
                    const float a = look.shadowAlpha * std::min(1.0f, u * u * u);
                    r += (look.shadow[0] - r) * a;
                    g += (look.shadow[1] - g) * a;
                    b += (look.shadow[2] - b) * a;
                }
            } else {
                const FoldLook &fold = look.folds[i];
                const float d = below * cols.invDepth(i)[idx];
                if (d < 1.15f) {
                    const float ta =
                        fold.tintAlpha * rampScaled(d, 0.0f, kInvTintIn) * (1.0f - rampScaled(d, 0.34f, kInvTintOut));
                    r += (fold.tint[0] - r) * ta;
                    g += (fold.tint[1] - g) * ta;
                    b += (fold.tint[2] - b) * ta;
                }
                if (d < 0.50f) {
                    const float fall = 1.0f - rampScaled(d, -0.12f, kInvLitFall);
                    const float la = cols.litGlow(i)[idx] * fall * fall;
                    r += (fold.lit[0] - r) * la;
                    g += (fold.lit[1] - g) * la;
                    b += (fold.lit[2] - b) * la;
                }
            }
            const float coverage = std::clamp(lipHalfH - std::abs(below) * cols.slopeH(i)[idx], 0.0f, 1.0f);
            if (coverage > 0.0f) {
                const float ea = cols.edge(i)[idx] * coverage;
                r += (255.0f - r) * ea;
                g += (255.0f - g) * ea;
                b += (255.0f - b) * ea;
            }
        }
        const float noise = dither(uint32_t(xOffset + px), yHash);
        out[0] = uint8_t(std::clamp(b + noise, 0.0f, 255.0f));
        out[1] = uint8_t(std::clamp(g + noise, 0.0f, 255.0f));
        out[2] = uint8_t(std::clamp(r + noise, 0.0f, 255.0f));
        out[3] = 255;
    }
}

#if OS_SHELL_HAS_X86_AVX2_DISPATCH
[[gnu::target("avx2,fma")]] inline __m256 rampVecAvx2(__m256 v, __m256 a, __m256 invSpan, __m256 vZero, __m256 vOne, __m256 vTwo, __m256 vThree) {
    __m256 t = _mm256_mul_ps(_mm256_sub_ps(v, a), invSpan);
    t = _mm256_min_ps(_mm256_max_ps(t, vZero), vOne);
    return _mm256_mul_ps(_mm256_mul_ps(t, t), _mm256_fnmadd_ps(vTwo, t, vThree));
}

[[gnu::target("avx2,fma")]] inline __m256 rampZeroVecAvx2(__m256 v, __m256 invSpan, __m256 vZero, __m256 vOne, __m256 vTwo, __m256 vThree) {
    __m256 t = _mm256_mul_ps(v, invSpan);
    t = _mm256_min_ps(_mm256_max_ps(t, vZero), vOne);
    return _mm256_mul_ps(_mm256_mul_ps(t, t), _mm256_fnmadd_ps(vTwo, t, vThree));
}

[[gnu::target("avx2,fma")]] void shadeRowAvx2(
    uint8_t *out,
    const Look &look,
    const Columns &cols,
    int regionW,
    int xOffset,
    float y,
    float lipHalfH,
    const std::array<float, kPools> &poolDy2,
    uint32_t yHash
) {
    const __m256 vZero = _mm256_setzero_ps();
    const __m256 vOne = _mm256_set1_ps(1.0f);
    const __m256 vTwo = _mm256_set1_ps(2.0f);
    const __m256 vThree = _mm256_set1_ps(3.0f);
    const __m256 v255 = _mm256_set1_ps(255.0f);
    const __m256 vSignMask = _mm256_set1_ps(-0.0f);

    const __m256 vY = _mm256_set1_ps(y);
    const __m256 vBlendY = _mm256_set1_ps(0.78f * y);
    const __m256 vTopR = _mm256_set1_ps(look.top[0]);
    const __m256 vTopG = _mm256_set1_ps(look.top[1]);
    const __m256 vTopB = _mm256_set1_ps(look.top[2]);
    const __m256 vDR = _mm256_set1_ps(look.bottom[0] - look.top[0]);
    const __m256 vDG = _mm256_set1_ps(look.bottom[1] - look.top[1]);
    const __m256 vDB = _mm256_set1_ps(look.bottom[2] - look.top[2]);

    const __m256 vShR = _mm256_set1_ps(look.shadow[0]);
    const __m256 vShG = _mm256_set1_ps(look.shadow[1]);
    const __m256 vShB = _mm256_set1_ps(look.shadow[2]);
    const __m256 vShAlpha = _mm256_set1_ps(look.shadowAlpha);
    const __m256 vInvCast = _mm256_set1_ps(kInvCastHeight);
    const __m256 vLipHalfH = _mm256_set1_ps(lipHalfH);

    const __m256 vInvTintIn = _mm256_set1_ps(kInvTintIn);
    const __m256 vTintOutA = _mm256_set1_ps(0.34f);
    const __m256 vInvTintOut = _mm256_set1_ps(kInvTintOut);
    const __m256 vTintEnd = _mm256_set1_ps(1.15f);
    const __m256 vLitA = _mm256_set1_ps(-0.12f);
    const __m256 vInvLitFall = _mm256_set1_ps(kInvLitFall);
    const __m256 vLitEnd = _mm256_set1_ps(0.50f);

    // Active pools for this row (skip pools where dy^2 >= 1 for the entire row)
    size_t activePools[kPools];
    size_t activePoolCount = 0;
    __m256 vPoolDy2[kPools], vPoolAlpha[kPools], vPoolR[kPools], vPoolG[kPools], vPoolB[kPools];
    for (size_t p = 0; p < kPools; ++p) {
        if (poolDy2[p] < 1.0f) {
            activePools[activePoolCount] = p;
            vPoolDy2[activePoolCount] = _mm256_set1_ps(poolDy2[p]);
            vPoolAlpha[activePoolCount] = _mm256_set1_ps(look.pools[p].alpha);
            vPoolR[activePoolCount] = _mm256_set1_ps(look.pools[p].color[0]);
            vPoolG[activePoolCount] = _mm256_set1_ps(look.pools[p].color[1]);
            vPoolB[activePoolCount] = _mm256_set1_ps(look.pools[p].color[2]);
            ++activePoolCount;
        }
    }

    const __m256i vYHash = _mm256_set1_epi32(int(yHash));
    const __m256i vMulC = _mm256_set1_epi32(int(0xC2B2AE3Du));
    const __m256i vMask16 = _mm256_set1_epi32(0xffff);
    const __m256i vAlphaFF = _mm256_set1_epi32(int(0xFF000000u));
    const __m256 vInv65536 = _mm256_set1_ps(1.0f / 65536.0f);
    const __m256i vXStep = _mm256_set1_epi32(int(8u * 0x9E3779B1u));
    const uint32_t xBase = uint32_t(xOffset);
    __m256i vXMul = _mm256_setr_epi32(
        int((xBase + 0u) * 0x9E3779B1u), int((xBase + 1u) * 0x9E3779B1u),
        int((xBase + 2u) * 0x9E3779B1u), int((xBase + 3u) * 0x9E3779B1u),
        int((xBase + 4u) * 0x9E3779B1u), int((xBase + 5u) * 0x9E3779B1u),
        int((xBase + 6u) * 0x9E3779B1u), int((xBase + 7u) * 0x9E3779B1u)
    );

    const float *blendX = cols.blendX();
    const int simdEnd = regionW & ~7;

    for (int px = 0; px < simdEnd; px += 8, out += 32) {
        __m256 blend = _mm256_add_ps(_mm256_loadu_ps(blendX + px), vBlendY);
        blend = _mm256_min_ps(_mm256_max_ps(blend, vZero), vOne);
        __m256 r = _mm256_fmadd_ps(vDR, blend, vTopR);
        __m256 g = _mm256_fmadd_ps(vDG, blend, vTopG);
        __m256 b = _mm256_fmadd_ps(vDB, blend, vTopB);

        for (size_t ap = 0; ap < activePoolCount; ++ap) {
            const __m256 q = _mm256_sub_ps(_mm256_loadu_ps(cols.poolDx2(activePools[ap]) + px), vPoolDy2[ap]);
            const __m256 qPos = _mm256_max_ps(q, vZero);
            const __m256 a = _mm256_mul_ps(vPoolAlpha[ap], _mm256_mul_ps(qPos, qPos));
            r = _mm256_fmadd_ps(_mm256_sub_ps(vPoolR[ap], r), a, r);
            g = _mm256_fmadd_ps(_mm256_sub_ps(vPoolG[ap], g), a, g);
            b = _mm256_fmadd_ps(_mm256_sub_ps(vPoolB[ap], b), a, b);
        }

        for (size_t i = 0; i < kFolds; ++i) {
            const __m256 below = _mm256_sub_ps(vY, _mm256_loadu_ps(cols.lip(i) + px));
            const __m256 aboveCmp = _mm256_cmp_ps(below, vZero, _CMP_LT_OQ);
            const int aboveMask = _mm256_movemask_ps(aboveCmp);

            if (aboveMask == 0xFF) {
                const __m256 u = _mm256_fmadd_ps(below, vInvCast, vOne);
                if (_mm256_movemask_ps(_mm256_cmp_ps(u, vZero, _CMP_GT_OQ)) != 0) {
                    const __m256 uClamped = _mm256_max_ps(u, vZero);
                    const __m256 u3 = _mm256_mul_ps(_mm256_mul_ps(uClamped, uClamped), uClamped);
                    const __m256 a = _mm256_mul_ps(vShAlpha, u3);
                    r = _mm256_fmadd_ps(_mm256_sub_ps(vShR, r), a, r);
                    g = _mm256_fmadd_ps(_mm256_sub_ps(vShG, g), a, g);
                    b = _mm256_fmadd_ps(_mm256_sub_ps(vShB, b), a, b);
                }
                const __m256 covRaw = _mm256_fmadd_ps(below, _mm256_loadu_ps(cols.slopeH(i) + px), vLipHalfH);
                if (_mm256_movemask_ps(_mm256_cmp_ps(covRaw, vZero, _CMP_GT_OQ)) != 0) {
                    const __m256 cov = _mm256_min_ps(_mm256_max_ps(covRaw, vZero), vOne);
                    const __m256 ea = _mm256_mul_ps(_mm256_loadu_ps(cols.edge(i) + px), cov);
                    r = _mm256_fmadd_ps(_mm256_sub_ps(v255, r), ea, r);
                    g = _mm256_fmadd_ps(_mm256_sub_ps(v255, g), ea, g);
                    b = _mm256_fmadd_ps(_mm256_sub_ps(v255, b), ea, b);
                }
            } else if (aboveMask == 0) {
                const FoldLook &fold = look.folds[i];
                const __m256 d = _mm256_mul_ps(below, _mm256_loadu_ps(cols.invDepth(i) + px));
                if (_mm256_movemask_ps(_mm256_cmp_ps(d, vTintEnd, _CMP_LT_OQ)) != 0) {
                    const __m256 r1 = rampZeroVecAvx2(d, vInvTintIn, vZero, vOne, vTwo, vThree);
                    const __m256 r2 = _mm256_sub_ps(vOne, rampVecAvx2(d, vTintOutA, vInvTintOut, vZero, vOne, vTwo, vThree));
                    const __m256 ta = _mm256_mul_ps(_mm256_set1_ps(fold.tintAlpha), _mm256_mul_ps(r1, r2));
                    r = _mm256_fmadd_ps(_mm256_sub_ps(_mm256_set1_ps(fold.tint[0]), r), ta, r);
                    g = _mm256_fmadd_ps(_mm256_sub_ps(_mm256_set1_ps(fold.tint[1]), g), ta, g);
                    b = _mm256_fmadd_ps(_mm256_sub_ps(_mm256_set1_ps(fold.tint[2]), b), ta, b);
                }
                if (_mm256_movemask_ps(_mm256_cmp_ps(d, vLitEnd, _CMP_LT_OQ)) != 0) {
                    const __m256 fall = _mm256_sub_ps(vOne, rampVecAvx2(d, vLitA, vInvLitFall, vZero, vOne, vTwo, vThree));
                    const __m256 la = _mm256_mul_ps(_mm256_loadu_ps(cols.litGlow(i) + px), _mm256_mul_ps(fall, fall));
                    r = _mm256_fmadd_ps(_mm256_sub_ps(_mm256_set1_ps(fold.lit[0]), r), la, r);
                    g = _mm256_fmadd_ps(_mm256_sub_ps(_mm256_set1_ps(fold.lit[1]), g), la, g);
                    b = _mm256_fmadd_ps(_mm256_sub_ps(_mm256_set1_ps(fold.lit[2]), b), la, b);
                }
                const __m256 covRaw = _mm256_fnmadd_ps(below, _mm256_loadu_ps(cols.slopeH(i) + px), vLipHalfH);
                if (_mm256_movemask_ps(_mm256_cmp_ps(covRaw, vZero, _CMP_GT_OQ)) != 0) {
                    const __m256 cov = _mm256_min_ps(_mm256_max_ps(covRaw, vZero), vOne);
                    const __m256 ea = _mm256_mul_ps(_mm256_loadu_ps(cols.edge(i) + px), cov);
                    r = _mm256_fmadd_ps(_mm256_sub_ps(v255, r), ea, r);
                    g = _mm256_fmadd_ps(_mm256_sub_ps(v255, g), ea, g);
                    b = _mm256_fmadd_ps(_mm256_sub_ps(v255, b), ea, b);
                }
            } else {
                // Vector straddles the fold lip (<1% of vectors): blend shadow (above) and cloth (below) by mask
                const __m256 u = _mm256_min_ps(_mm256_max_ps(_mm256_fmadd_ps(below, vInvCast, vOne), vZero), vOne);
                const __m256 shA = _mm256_and_ps(aboveCmp, _mm256_mul_ps(vShAlpha, _mm256_mul_ps(_mm256_mul_ps(u, u), u)));
                r = _mm256_fmadd_ps(_mm256_sub_ps(vShR, r), shA, r);
                g = _mm256_fmadd_ps(_mm256_sub_ps(vShG, g), shA, g);
                b = _mm256_fmadd_ps(_mm256_sub_ps(vShB, b), shA, b);

                const FoldLook &fold = look.folds[i];
                const __m256 d = _mm256_mul_ps(_mm256_max_ps(below, vZero), _mm256_loadu_ps(cols.invDepth(i) + px));
                const __m256 r1 = rampZeroVecAvx2(d, vInvTintIn, vZero, vOne, vTwo, vThree);
                const __m256 r2 = _mm256_sub_ps(vOne, rampVecAvx2(d, vTintOutA, vInvTintOut, vZero, vOne, vTwo, vThree));
                const __m256 ta = _mm256_andnot_ps(aboveCmp, _mm256_mul_ps(_mm256_set1_ps(fold.tintAlpha), _mm256_mul_ps(r1, r2)));
                r = _mm256_fmadd_ps(_mm256_sub_ps(_mm256_set1_ps(fold.tint[0]), r), ta, r);
                g = _mm256_fmadd_ps(_mm256_sub_ps(_mm256_set1_ps(fold.tint[1]), g), ta, g);
                b = _mm256_fmadd_ps(_mm256_sub_ps(_mm256_set1_ps(fold.tint[2]), b), ta, b);

                const __m256 fall = _mm256_sub_ps(vOne, rampVecAvx2(d, vLitA, vInvLitFall, vZero, vOne, vTwo, vThree));
                const __m256 la = _mm256_andnot_ps(aboveCmp, _mm256_mul_ps(_mm256_loadu_ps(cols.litGlow(i) + px), _mm256_mul_ps(fall, fall)));
                r = _mm256_fmadd_ps(_mm256_sub_ps(_mm256_set1_ps(fold.lit[0]), r), la, r);
                g = _mm256_fmadd_ps(_mm256_sub_ps(_mm256_set1_ps(fold.lit[1]), g), la, g);
                b = _mm256_fmadd_ps(_mm256_sub_ps(_mm256_set1_ps(fold.lit[2]), b), la, b);

                const __m256 absBelow = _mm256_andnot_ps(vSignMask, below);
                const __m256 covRaw = _mm256_fnmadd_ps(absBelow, _mm256_loadu_ps(cols.slopeH(i) + px), vLipHalfH);
                const __m256 cov = _mm256_min_ps(_mm256_max_ps(covRaw, vZero), vOne);
                const __m256 ea = _mm256_mul_ps(_mm256_loadu_ps(cols.edge(i) + px), cov);
                r = _mm256_fmadd_ps(_mm256_sub_ps(v255, r), ea, r);
                g = _mm256_fmadd_ps(_mm256_sub_ps(v255, g), ea, g);
                b = _mm256_fmadd_ps(_mm256_sub_ps(v255, b), ea, b);
            }
        }

        __m256i h = _mm256_xor_si256(vXMul, vYHash);
        vXMul = _mm256_add_epi32(vXMul, vXStep);
        h = _mm256_mullo_epi32(_mm256_xor_si256(h, _mm256_srli_epi32(h, 15)), vMulC);
        h = _mm256_and_si256(_mm256_xor_si256(h, _mm256_srli_epi32(h, 13)), vMask16);
        const __m256 noise = _mm256_mul_ps(_mm256_cvtepi32_ps(h), vInv65536);

        const __m256 bOut = _mm256_min_ps(_mm256_max_ps(_mm256_add_ps(b, noise), vZero), v255);
        const __m256 gOut = _mm256_min_ps(_mm256_max_ps(_mm256_add_ps(g, noise), vZero), v255);
        const __m256 rOut = _mm256_min_ps(_mm256_max_ps(_mm256_add_ps(r, noise), vZero), v255);

        const __m256i ib = _mm256_cvttps_epi32(bOut);
        const __m256i ig = _mm256_slli_epi32(_mm256_cvttps_epi32(gOut), 8);
        const __m256i ir = _mm256_slli_epi32(_mm256_cvttps_epi32(rOut), 16);
        const __m256i packed = _mm256_or_si256(_mm256_or_si256(ib, ig), _mm256_or_si256(ir, vAlphaFF));
        _mm256_storeu_si256(reinterpret_cast<__m256i *>(out), packed);
    }

    if (simdEnd < regionW) {
        shadeRowScalar(out, look, cols, simdEnd, regionW, xOffset, y, lipHalfH, poolDy2, yHash);
    }
}
#endif

void renderSilkRect(
    std::span<uint8_t> bgra, int fullWidth, int fullHeight, int x0, int y0, int regionW, int regionH, int stride, bool light
) {
    if (fullWidth <= 0 || fullHeight <= 0 || regionW <= 0 || regionH <= 0 || x0 < 0 || y0 < 0 ||
        x0 + regionW > fullWidth || y0 + regionH > fullHeight || stride < regionW * 4 ||
        bgra.size() < size_t(stride) * size_t(regionH - 1) + size_t(regionW) * 4) {
        return;
    }

    const Look &look = light ? kLight : kDark;
    const float w = float(fullWidth), h = float(fullHeight), aspect = h / w;
    const float invW = 1.0f / w, invH = 1.0f / h;
    const float lipHalfH = (kLipWidth / 800.0f / 2.0f) * h + 0.5f;

    Columns cols(regionW);
    for (int px = 0; px < regionW; ++px) {
        const size_t idx = size_t(px);
        const float x = (float(x0 + px) + 0.5f) * invW;
        cols.blendX()[idx] = 0.22f * x;
        for (size_t p = 0; p < kPools; ++p) {
            const Pool &pool = look.pools[p];
            const float dx = (x - pool.x) / pool.radius;
            cols.poolDx2(p)[idx] = 1.0f - dx * dx;
        }
        for (size_t i = 0; i < kFolds; ++i) {
            const Curve &c = kCurves[i];
            cols.lip(i)[idx] = lipAt(c, x);
            const float depth = c.depth * (1.0f + c.twist * std::sin(x * 5.2f + c.phase * 1.7f));
            cols.invDepth(i)[idx] = 1.0f / depth;
            cols.litGlow(i)[idx] = look.folds[i].litAlpha * glowAt(c, x, look.ambient);
            cols.edge(i)[idx] = look.edge * glowAt(c, x, 0.08f);
            const float rise = (lipAt(c, x + 0.5f * invW) - lipAt(c, x - 0.5f * invW)) * h;
            cols.slopeH(i)[idx] = h / std::sqrt(1.0f + rise * rise);
        }
    }

#if OS_SHELL_HAS_X86_AVX2_DISPATCH
    static const bool kUseAvx2 = __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma");
#endif

    const auto paint = [&](int from, int to) {
        std::array<float, kPools> poolDy2;
        for (int py = from; py < to; ++py) {
            uint8_t *out = bgra.data() + size_t(py) * size_t(stride);
            const float y = (float(y0 + py) + 0.5f) * invH;
            for (size_t p = 0; p < kPools; ++p) {
                const float dy = (y - look.pools[p].y) * aspect / look.pools[p].radius;
                poolDy2[p] = dy * dy;
            }
            const uint32_t yHash = uint32_t(y0 + py) * 0x85EBCA77u;
#if OS_SHELL_HAS_X86_AVX2_DISPATCH
            if (kUseAvx2 && regionW >= 8) {
                shadeRowAvx2(out, look, cols, regionW, x0, y, lipHalfH, poolDy2, yHash);
                continue;
            }
#endif
            shadeRowScalar(out, look, cols, 0, regionW, x0, y, lipHalfH, poolDy2, yHash);
        }
    };

    // Parallel row striping only for large surfaces (>= 512px scale); tiny thumbnails run single-threaded
    // without thread-spawn overhead. Workers finish before return so zero idle threads remain.
    const bool parallelize = int64_t(regionW) * int64_t(regionH) >= 512 * 512 && regionH >= 64;
    const int parts = parallelize ? std::max(1, int(std::min(4u, std::thread::hardware_concurrency()))) : 1;
    if (parts <= 1) {
        paint(0, regionH);
        return;
    }
    std::vector<std::jthread> helpers;
    helpers.reserve(size_t(parts - 1));
    for (int part = 1; part < parts; ++part) {
        helpers.emplace_back(paint, regionH * part / parts, regionH * (part + 1) / parts);
    }
    paint(0, regionH / parts);
}

// Paints on demand: keeping 9 MB of pixels beside the ones on the GPU would be for nothing.
class SilkSource final : public ipr::ImageSource {
public:
    SilkSource(int width, int height, bool light) : width_(width), height_(height), light_(light) {}

    ipr::Size pixelSize() const override { return {double(width_), double(height_)}; }
    bool isOpaque() const override { return true; }

    bool rasterize(size_t width, size_t height, ipr::Size contentSize, std::vector<uint8_t> &pixels) const override {
        if (contentSize != pixelSize() || width < size_t(width_) || height < size_t(height_)) return false;
        const size_t bytes = width * height * 4;
        if (width == size_t(width_) && height == size_t(height_)) {
            pixels.resize(bytes);
        } else {
            pixels.assign(bytes, 0);
        }
        renderSilkRect(pixels, width_, height_, 0, 0, width_, height_, int(width * 4), light_);
        return true;
    }

    bool rasterizeRegion(ipr::Rect region, std::vector<uint8_t> &pixels) const override {
        const int x0 = int(region.origin.x), y0 = int(region.origin.y);
        const int rw = int(region.size.width), rh = int(region.size.height);
        if (x0 < 0 || y0 < 0 || rw <= 0 || rh <= 0 || x0 + rw > width_ || y0 + rh > height_) return false;
        pixels.resize(size_t(rw) * size_t(rh) * 4);
        renderSilkRect(pixels, width_, height_, x0, y0, rw, rh, rw * 4, light_);
        return true;
    }

private:
    int width_, height_;
    bool light_;
};

class SilkView final : public uiui::View {
public:
    static std::shared_ptr<SilkView> create() {
        auto view = std::make_shared<SilkView>();
        view->setUserInteractionEnabled(false);
        view->setClipsToBounds(true);
        view->addSubview(view->picture_);
        return view;
    }

    const std::shared_ptr<uiui::ImageView> &picture() const { return picture_; }

protected:
    void layoutSubviews() override {
        const auto bounds = this->bounds();
        const double scale = traitCollection().displayScale > 0 ? traitCollection().displayScale : 1;
        const int width = int(std::lround(bounds.size.width * scale)), height = int(std::lround(bounds.size.height * scale));
        const bool light = traitCollection().userInterfaceStyle != uiui::UserInterfaceStyle::Dark;
        if (width <= 0 || height <= 0) return;
        // Not its frame: it may be zoomed
        picture_->setBounds({0, 0, bounds.size.width, bounds.size.height});
        picture_->setCenter({bounds.size.width / 2, bounds.size.height / 2});
        if (width == width_ && height == height_ && light == light_) return;
        width_ = width;
        height_ = height;
        light_ = light;
        picture_->setImage(uiui::Image::fromSource(std::make_shared<SilkSource>(width, height, light), scale));
    }

    void traitCollectionDidChange(const uiui::TraitCollection &previous) override {
        View::traitCollectionDidChange(previous);
        setNeedsLayout();
    }

private:
    std::shared_ptr<uiui::ImageView> picture_ = std::make_shared<uiui::ImageView>();
    int width_ = 0, height_ = 0;
    bool light_ = true;
};

} // namespace

void renderSilk(std::span<uint8_t> bgra, int width, int height, int stride, bool light) {
    renderSilkRect(bgra, width, height, 0, 0, width, height, stride, light);
}

// ---- Panel ----

WallpaperPanel::WallpaperPanel(ShellContext &context) : context_(context), light_(context.isLight()) {
    syncOutputs();
}

WallpaperPanel::~WallpaperPanel() {
    shutdown();
}

void WallpaperPanel::syncOutputs() {
    const auto outputs = context_.app.outputs();
    std::erase_if(hosts_, [&](const auto &entry) {
        return std::ranges::find(outputs, entry.first, &uiui::wayland::OutputInfo::name) == outputs.end();
    });
    std::erase_if(pictures_, [&](const auto &entry) {
        return hosts_.find(entry.first) == hosts_.end();
    });
    for (const auto &output : outputs) {
        auto &host = hosts_[output.name];
        if (!host) {
            using namespace uiui::wayland;
            host = uiui::LinuxHost::createPanel(
                context_.app,
                {.nameSpace = "os-wallpaper",
                 .output = output.name,
                 .layer = Layer::Background,
                 .anchors = AnchorTop | AnchorBottom | AnchorLeft | AnchorRight,
                 .size = {0, 0},
                 .exclusiveZone = -1,
                 .margins = {},
                 .keyboard = KeyboardInteractivity::None},
                context_.makeBackend(),
                [this, outputName = output.name] {
                    auto controller = std::make_shared<uiui::ViewController>();
                    auto silk = SilkView::create();
                    pictures_[outputName] = silk->picture();
                    controller->setView(std::move(silk));
                    return controller;
                }
            );
            host->surface().setInputRegion(std::vector<Rect>{});
            host->setAppearance(light_ ? uiui::UserInterfaceStyle::Light : uiui::UserInterfaceStyle::Dark);
        }
        // Also one that the compositor closed when its output went away for a moment
        if (visible_) host->show();
    }
}

void WallpaperPanel::setAppearance(bool lightMode) {
    light_ = lightMode;
    for (const auto &[name, host] : hosts_) {
        host->setAppearance(lightMode ? uiui::UserInterfaceStyle::Light : uiui::UserInterfaceStyle::Dark);
    }
}

void WallpaperPanel::setVisible(bool visible) {
    visible_ = visible;
    for (const auto &[name, host] : hosts_) visible ? host->show() : host->hide();
}

void WallpaperPanel::shutdown() {
    pictures_.clear();
    hosts_.clear();
}

void WallpaperPanel::prepareUnlockReveal() {
    uiui::View::performWithoutAnimation([this] {
        for (const auto &[name, weak] : pictures_) {
            if (const auto picture = weak.lock()) picture->setTransform(ipr::Transform3D::scale(kLockZoom, kLockZoom));
        }
    });
}

void WallpaperPanel::playUnlockReveal() {
    for (const auto &[name, weak] : pictures_) {
        if (const auto picture = weak.lock()) {
            uiui::View::animateSpring(kLockZoomSettle, 0, 0, 0, {}, [&] { picture->setTransform(ipr::Transform3D::identity); });
        }
    }
}

uiui::LinuxHost *WallpaperPanel::host(const std::string &output) const {
    const auto found = output.empty() ? hosts_.begin() : hosts_.find(output);
    return found == hosts_.end() ? nullptr : found->second.get();
}

} // namespace os_shell::core
