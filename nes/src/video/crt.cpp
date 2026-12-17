#include "crt.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <tuple>

#include "parallel.h"

namespace video {

namespace {

constexpr int kSrcW = DecodedFrame::kStride;  // samples per line (4 per dot)
constexpr int kLines = 240;

inline float clamp01(float x) { return x < 0 ? 0 : (x > 1 ? 1 : x); }

// Schraudolph-style fast exp, accurate to ~2% (fine for beam profiles).
inline float fastExp(float x) {
    const float y = std::bit_cast<float>(int32_t(12102203.0f * std::max(x, -40.0f) + 1064866805.0f));
    return x < -30.0f ? 0.0f : y;
}

inline float linToSrgb(float x) {
    x = x < 0 ? 0 : x;
    // Soft shoulder so mask-boosted highlights roll off instead of clipping hard.
    if (x > 0.8f) x = 0.8f + 0.2f * (1.0f - std::exp(-(x - 0.8f) / 0.2f));
    return x <= 0.0031308f ? 12.92f * x : 1.055f * std::pow(x, 1.0f / 2.4f) - 0.055f;
}

// Approximate white point gains for a phosphor set balanced at `k` kelvin,
// relative to D65 (6500 K). 9300 K sets (common in 80s TVs) are bluish.
void whiteGains(float k, float g[3]) {
    float t = std::clamp((k - 6500.0f) / (9300.0f - 6500.0f), -0.5f, 1.5f);
    g[0] = 1.0f - 0.12f * t;
    g[1] = 1.0f - 0.025f * t;
    g[2] = 1.0f + 0.13f * t;
}

// SMPTE-C (P22 phosphors) linear RGB -> sRGB/Rec.709 linear RGB (D65).
constexpr float kPhosphor[3][3] = {
    {0.939542f, 0.050181f, 0.010277f},
    {0.017772f, 0.965793f, 0.016435f},
    {-0.001622f, -0.004370f, 1.005991f}};

} // namespace

CrtSettings presetRf() {
    CrtSettings s;
    s.mask = MaskType::SlotMask;
    s.beamMin = 0.19f; s.beamMax = 0.45f; s.beamH = 0.42f;
    s.convergenceR = 0.18f; s.convergenceB = -0.15f;
    s.halation = 0.08f; s.curvature = 0.045f; s.vignette = 0.22f;
    s.colorTempK = 8500.0f; s.visibleDots = 260.0f; s.visibleLines = 226.0f;
    return s;
}

CrtSettings presetComposite() {
    CrtSettings s;
    s.mask = MaskType::SlotMask;
    s.beamMin = 0.17f; s.beamMax = 0.42f; s.beamH = 0.36f;
    s.halation = 0.065f; s.curvature = 0.04f;
    s.colorTempK = 8000.0f;
    return s;
}

CrtSettings presetRgb() {
    // A broadcast/PVM-class monitor: fine aperture grille, tight focus, flat-ish tube.
    CrtSettings s;
    s.mask = MaskType::ApertureGrille;
    s.maskStrength = 0.5f;
    s.beamMin = 0.14f; s.beamMax = 0.33f; s.beamH = 0.24f;
    s.convergenceR = 0.05f; s.convergenceB = -0.04f;
    s.halation = 0.03f; s.persistence = 0.05f;
    s.curvature = 0.015f; s.vignette = 0.10f; s.cornerRadius = 0.015f;
    s.colorTempK = 6500.0f; s.visibleDots = 270.0f; s.visibleLines = 232.0f;
    return s;
}

void CrtDisplay::fromRgb(const uint16_t* fb, DecodedFrame& out) {
    static const auto pal = [] {
        std::array<std::array<float, 3>, 512> p;
        for (int i = 0; i < 512; i++) NtscCodec::idealColor(uint16_t(i), p[size_t(i)].data());
        return p;
    }();
    out.rgb.resize(size_t(kLines) * kSrcW * 3);
    for (int y = 0; y < kLines; y++) {
        const uint16_t* row = fb + y * 256;
        for (int c = 0; c < 3; c++) {
            float* o = out.plane(y, c);
            for (int j = 0; j < kSrcW; j++) {
                int dot = j / 4 - DecodedFrame::kLeftBorder;
                o[j] = pal[(dot < 0 || dot >= 256 ? row[0] : row[dot]) & 0x1FF][size_t(c)];
            }
        }
    }
}

// All inner loops below run over plain float planes so that the compiler can
// vectorise them; check with src/tools/video_check.cpp after changes.
void CrtDisplay::render(const DecodedFrame& in, const CrtSettings& s, uint32_t* out, int w, int h) {
    auto& pool = ThreadPool::get();
    // Enough threads to finish well within a frame, but no more: waking
    // threads costs more than the work for small windows.
    const int threads = std::clamp(2 + int(int64_t(w) * h / 500000), 3, 8);
    static const bool profile = getenv("CRT_PROFILE") != nullptr;
    auto T0 = std::chrono::steady_clock::now(); double tms[4]; int ti = 0;
    auto tick = [&] {
        if (!profile) return;
        auto t = std::chrono::steady_clock::now();
        tms[ti++] = std::chrono::duration<double, std::milli>(t - T0).count(); T0 = t;
    };
    float wg[3];
    whiteGains(s.colorTempK, wg);

    // ---- 1. Gun gamma -> phosphor light, horizontal beam spot, per line.
    // lines_: linear light, already in sRGB primaries, with kPad dark lines
    // above and below the picture.
    constexpr int kPad = 4;
    if (lines_.empty()) lines_.assign(size_t(kLines + 2 * kPad) * kSrcW * 3, 0.0f);
    constexpr int kGunSteps = 1024;               // per unit of drive
    constexpr float kGunMax = 4.0f;
    if (gunLutGamma_ != s.gunGamma) {
        gunLutGamma_ = s.gunGamma;
        gunLut_.resize(size_t(kGunSteps * kGunMax) + 2);
        for (size_t i = 0; i < gunLut_.size(); i++) gunLut_[i] = float(std::pow(double(i) / kGunSteps, double(s.gunGamma)));
    }
    const float sigH = s.beamH * 4.0f;            // in source samples
    const int rad = std::max(1, int(std::ceil(sigH * 3)));
    std::vector<float> kern(2 * rad + 1);
    float ks = 0;
    for (int i = -rad; i <= rad; i++) ks += kern[i + rad] = std::exp(-0.5f * i * i / (sigH * sigH));
    for (auto& k : kern) k /= ks;
    pool.parallelFor(kLines / 8, threads, [&](int group) {
        static thread_local std::vector<float> buf;
        buf.resize(size_t(kSrcW) * 4 + 2 * rad);
        float* __restrict e = buf.data();          // electron gun transfer, 3 planes
        float* lin = e + kSrcW * 3 + rad;          // one padded plane of light
        const float* lut = gunLut_.data();
        for (int y = group * 8; y < group * 8 + 8; y++) {
            for (int c = 0; c < 3; c++) {
                const float* src = in.plane(y, c);
                float* __restrict o = e + c * kSrcW;
#pragma clang loop vectorize(assume_safety)   // table lookups: the source and target never overlap
                for (int j = 0; j < kSrcW; j++) {
                    const float v = std::min(std::max(src[j], 0.0f), kGunMax) * float(kGunSteps);
                    const int i = int(v);
                    o[j] = lut[i] + (lut[i + 1] - lut[i]) * (v - float(i));
                }
            }
            for (int c = 0; c < 3; c++) {
                const float p0 = kPhosphor[c][0], p1 = kPhosphor[c][1], p2 = kPhosphor[c][2], g = wg[c], ex = s.exposure;
                const float *e0 = e, *e1 = e + kSrcW, *e2 = e + 2 * kSrcW;
                float* __restrict l = lin;
                for (int j = 0; j < kSrcW; j++) l[j] = g * (p0 * e0[j] + p1 * e1[j] + p2 * e2[j]) * ex;
                for (int i = 1; i <= rad; i++) { l[-i] = l[0]; l[kSrcW - 1 + i] = l[kSrcW - 1]; }
                float* __restrict o = &lines_[(size_t(y + kPad) * 3 + size_t(c)) * kSrcW];
                for (int j = 0; j < kSrcW; j++) o[j] = 0;
                for (int i = 0; i <= 2 * rad; i++) {
                    const float k = kern[i]; const float* q = l + i - rad;
                    for (int j = 0; j < kSrcW; j++) o[j] += k * q[j];
                }
                for (int j = 0; j < kSrcW; j++) o[j] = std::max(o[j], 0.0f);
            }
        }
    });

    tick();
    // ---- 2. Geometry: 4:3 tube centred in the window.
    int tw = w, th = h;
    if (tw * 3 > th * 4) tw = th * 4 / 3; else th = tw * 3 / 4;
    const int ox = (w - tw) / 2, oy = (h - th) / 2;
    const size_t W = size_t(w);
    if (pw_ != w || ph_ != h) { prev_.assign(W * h * 3, 0.0f); beam_.assign(W * h * 3, 0.0f); pw_ = w; ph_ = h; }
    else prev_.swap(beam_);          // last field's light, for the afterglow

    // normalised tube coords [-1,1], barrel distortion of a convex faceplate
    auto inside = [&](int px, int py) {
        float nx = ((px + 0.5f - ox) / tw) * 2 - 1, ny = ((py + 0.5f - oy) / th) * 2 - 1;
        float r2 = nx * nx * 0.75f + ny * ny * 0.5f;
        float sx = nx * (1 + s.curvature * r2 * 1.33f), sy = ny * (1 + s.curvature * r2);
        if (std::fabs(sx) > 1 || std::fabs(sy) > 1) return false;
        // rounded corners
        float cx = std::max(std::fabs(sx) - (1 - s.cornerRadius), 0.0f) / s.cornerRadius;
        float cy = std::max(std::fabs(sy) - (1 - s.cornerRadius * 1.33f), 0.0f) / (s.cornerRadius * 1.33f);
        return cx * cx + cy * cy <= 1;
    };
    if (spanKey_ != std::make_tuple(w, h, s.curvature, s.cornerRadius)) {
        spanKey_ = std::make_tuple(w, h, s.curvature, s.cornerRadius);
        span_.assign(size_t(h) * 2, 0);
        // the tube outline is convex: each row is lit in one run of pixels
        for (int py = oy; py < oy + th; py++) {
            int a = ox, b = ox + tw;
            while (a < b && !inside(a, py)) a++;
            while (b > a && !inside(b - 1, py)) b--;
            span_[size_t(py) * 2] = a; span_[size_t(py) * 2 + 1] = b;
        }
        std::fill(beam_.begin(), beam_.end(), 0.0f);    // pixels outside the runs stay black
        std::fill(prev_.begin(), prev_.end(), 0.0f);
    }

    const float centreDot = DecodedFrame::kLeftBorder + 128.0f;
    const float firstLine = 120.0f - s.visibleLines * 0.5f;
    const float conv[3] = {s.convergenceR * 4.0f, 0.0f, s.convergenceB * 4.0f};
    const float pitch = s.maskPitch > 0 ? s.maskPitch : std::max(3.0f, tw / 400.0f);

    // ---- 3. Beam: scanlines with intensity-dependent spot size, curvature;
    // plus the P22 afterglow still decaying from the previous field.
    constexpr int kRows = 8;         // rows per work item
    const int rowGroups = (h + kRows - 1) / kRows;
    pool.parallelFor(rowGroups, threads, [&](int group) {
        static thread_local std::vector<float> fbuf; static thread_local std::vector<int> ibuf;
        fbuf.resize(W * 6); ibuf.resize(W * 3);
        float *__restrict uA = fbuf.data(), *__restrict vigA = uA + W, *__restrict acc = uA + 2 * W;
        float *__restrict d0 = uA + 3 * W, *__restrict d1 = uA + 4 * W, *__restrict d2 = uA + 5 * W;
        int *__restrict l0A = ibuf.data(), *__restrict l1A = l0A + W, *__restrict l2A = l0A + 2 * W;
        for (int py = group * kRows; py < std::min(h, (group + 1) * kRows); py++) {
            const int x0 = span_[size_t(py) * 2], x1 = span_[size_t(py) * 2 + 1], n = x1 - x0;
            if (n <= 0) continue;    // stays black
            const float ny = ((py + 0.5f - oy) / th) * 2 - 1;
            const float curv = s.curvature, vis = s.visibleDots, visL = s.visibleLines, vign = s.vignette;
            for (int i = 0; i < n; i++) {
                const float nx = ((float(x0 + i) + 0.5f - ox) / tw) * 2 - 1;
                const float r2 = nx * nx * 0.75f + ny * ny * 0.5f;
                const float sx = nx * (1 + curv * r2 * 1.33f), sy = ny * (1 + curv * r2);
                uA[i] = (centreDot + sx * vis * 0.5f) * 4.0f;                // source sample
                const float v = firstLine + (sy + 1) * 0.5f * visL;          // in scanlines
                vigA[i] = 1.0f - vign * (sx * sx * sy * sy * 0.6f + 0.25f * (sx * sx + sy * sy) * (sx * sx + sy * sy));
                const float fl = std::floor(v - 0.5f);
                const int l0 = int(fl);
                // the two straddling scanlines plus the next nearest (beyond that < 0.5%)
                const int lx = (v - 0.5f - fl) < 0.5f ? l0 - 1 : l0 + 2;
                d0[i] = v - (float(l0) + 0.5f); d1[i] = v - (float(l0 + 1) + 0.5f); d2[i] = v - (float(lx) + 0.5f);
                l0A[i] = (std::clamp(l0, -kPad, kLines + kPad - 1) + kPad) * 3 * kSrcW;
                l1A[i] = (std::clamp(l0 + 1, -kPad, kLines + kPad - 1) + kPad) * 3 * kSrcW;
                l2A[i] = (std::clamp(lx, -kPad, kLines + kPad - 1) + kPad) * 3 * kSrcW;
            }
            const float bMin = s.beamMin, bRange = s.beamMax - s.beamMin, pers = s.persistence;
            for (int c = 0; c < 3; c++) {
                const float* src = lines_.data() + size_t(c) * kSrcW;
                const float cv = conv[c];
#pragma clang loop vectorize(assume_safety)   // table lookups: the source and target never overlap
                for (int i = 0; i < n; i++) {
                    const float uu = uA[i] + cv, fl = std::floor(uu), f = uu - fl;
                    const int ui = int(fl);
                    const int a = std::clamp(ui, 0, kSrcW - 1), b = std::clamp(ui + 1, 0, kSrcW - 1);
                    auto spot = [&](int line, float d) __attribute__((always_inline)) {
                        const float A = src[line + a];
                        const float I = A + (src[line + b] - A) * f;
                        const float rs = 1.0f / (bMin + bRange * std::sqrt(std::min(I, 1.5f) * (1.0f / 1.5f)));
                        return I * fastExp(-0.5f * (d * d) * (rs * rs)) * (0.39894228f * rs);
                    };
                    acc[i] = spot(l0A[i], d0[i]) + spot(l1A[i], d1[i]) + spot(l2A[i], d2[i]);
                }
                float* __restrict o = &beam_[(size_t(py) * 3 + size_t(c)) * W + size_t(x0)];
                const float* p = &prev_[(size_t(py) * 3 + size_t(c)) * W + size_t(x0)];
                for (int i = 0; i < n; i++) o[i] = acc[i] * vigA[i] + p[i] * pers;
            }
        }
    });

    tick();
    // ---- 4. Faceplate halation: a wide, dim blur of the beam image, worked
    // out at reduced resolution (the blur is much wider than a cell).
    constexpr int cell = 4;
    const int gw = std::max(1, w / cell), gh = std::max(1, h / cell);
    const size_t GW = size_t(gw);
    glow_.resize(GW * gh * 3); glowTmp_.resize(GW * gh * 3);
    const float gs = std::max(8.0f / cell, gw / 40.0f);
    const int gr = std::max(1, int(gs * 3));
    std::vector<float> gk(2 * gr + 1); float gsum = 0;
    for (int i = -gr; i <= gr; i++) gsum += gk[i + gr] = std::exp(-0.5f * i * i / (gs * gs));
    for (auto& k : gk) k /= gsum;
    pool.parallelFor(gh, threads, [&](int gy) {       // downsample, blur across
        static thread_local std::vector<float> buf;
        buf.resize(W + GW + 2 * size_t(gr));
        float *__restrict sum = buf.data(), *g = sum + W + gr;
        const float inv = 1.0f / float(cell * cell);
        for (int c = 0; c < 3; c++) {
            std::fill(sum, sum + W, 0.0f);
            for (int yy = 0; yy < cell; yy++) {
                const float* b = &beam_[(size_t(std::min(gy * cell + yy, h - 1)) * 3 + size_t(c)) * W];
                for (int x = 0; x < w; x++) sum[x] += b[x];
            }
            for (int gx = 0; gx < gw; gx++) {
                float a = 0;
                for (int xx = 0; xx < cell; xx++) a += sum[std::min(gx * cell + xx, w - 1)];
                g[gx] = a * inv;
            }
            for (int i = 1; i <= gr; i++) { g[-i] = g[0]; g[gw - 1 + i] = g[gw - 1]; }
            float* __restrict o = &glowTmp_[(size_t(gy) * 3 + size_t(c)) * GW];
            for (int x = 0; x < gw; x++) o[x] = 0;
            for (int i = 0; i <= 2 * gr; i++) {
                const float k = gk[i]; const float* q = g + i - gr;
                for (int x = 0; x < gw; x++) o[x] += k * q[x];
            }
        }
    });
    pool.parallelFor(gh, threads, [&](int y) {        // blur down
        float* __restrict o = &glow_[size_t(y) * 3 * GW];
        std::fill(o, o + 3 * GW, 0.0f);
        for (int i = -gr; i <= gr; i++) {
            const float k = gk[i + gr]; const float* q = &glowTmp_[size_t(std::clamp(y + i, 0, gh - 1)) * 3 * GW];
            for (int x = 0; x < 3 * gw; x++) o[x] += k * q[x];
        }
    });

    tick();
    // ---- 5. Mask, halation, output encoding.
    if (maskKey_ != std::make_tuple(w, h, int(s.mask), pitch, s.maskStrength)) {
        maskKey_ = std::make_tuple(w, h, int(s.mask), pitch, s.maskStrength);
        mask_.resize(W * h * 3);
        pool.parallelFor(h, 8, [&](int py) {
            float* mr = &mask_[size_t(py) * 3 * W];
            for (int px = 0; px < w; px++) {
                mr[px] = mr[W + px] = mr[2 * W + px] = 1.0f;
                if (s.mask == MaskType::None) continue;
                float acc[3] = {0, 0, 0};
                for (int ss = 0; ss < 3; ss++) {   // 3 sub-samples per pixel against aliasing
                    float x = (px + (ss + 0.5f) / 3.0f) / pitch, y = (py + 0.5f) / pitch;
                    int col = int(std::floor(x * 3));
                    int ch = ((col % 3) + 3) % 3;
                    float lit = 1.0f;
                    if (s.mask == MaskType::SlotMask) {
                        // vertical slots in triad columns, rows staggered by half a period
                        int triad = int(std::floor(x));
                        float yy = y * 0.5f + ((triad & 1) ? 0.5f : 0.0f);
                        float fy = yy - std::floor(yy);
                        lit = fy < 0.82f ? 1.0f : 0.15f;
                    } else if (s.mask == MaskType::ShadowMask) {
                        int rowi = int(std::floor(y * 1.15f));
                        ch = (((col + (rowi & 1)) % 3) + 3) % 3;
                        float fy = y * 1.15f - std::floor(y * 1.15f);
                        lit = (fy > 0.12f && fy < 0.88f) ? 1.0f : 0.3f;
                    }
                    acc[ch] += lit * 3.0f;
                }
                for (size_t c = 0; c < 3; c++) mr[c * W + size_t(px)] = 1.0f - s.maskStrength + s.maskStrength * (acc[c] / 3.0f);
            }
        });
    }
    static const auto srgbLut = [] {
        std::array<uint32_t, 4097> t;
        for (int i = 0; i <= 4096; i++) t[size_t(i)] = uint32_t(clamp01(linToSrgb(i / 2048.0f)) * 255.0f + 0.5f);
        return t;
    }();
    // bilinear positions of the output columns in the glow image
    std::vector<int> gx0(W); std::vector<float> gfx(W);
    for (int px = 0; px < w; px++) {
        const float gxf = std::max(0.0f, (px + 0.5f) / cell - 0.5f);
        gx0[px] = std::min(int(gxf), gw - 1);
        gfx[px] = gxf - gx0[px];
    }
    pool.parallelFor(rowGroups, threads, [&](int group) {
        static thread_local std::vector<float> buf;
        buf.resize(GW + 1);
        float* __restrict gl = buf.data();
        const uint32_t* lut = srgbLut.data();
        const int* gxi = gx0.data(); const float* gxf = gfx.data();
        for (int py = group * kRows; py < std::min(h, (group + 1) * kRows); py++) {
            uint32_t* __restrict o = out + size_t(py) * W;
            const float gyf = std::max(0.0f, (py + 0.5f) / cell - 0.5f);
            const int gy0 = std::min(int(gyf), gh - 1), gy1 = std::min(gy0 + 1, gh - 1);
            const float fy = gyf - gy0;
            for (int c = 0; c < 3; c++) {
                const float *g0 = &glow_[(size_t(gy0) * 3 + size_t(c)) * GW], *g1 = &glow_[(size_t(gy1) * 3 + size_t(c)) * GW];
                for (int x = 0; x < gw; x++) gl[x] = g0[x] * (1 - fy) + g1[x] * fy;
                gl[gw] = gl[gw - 1];
                const float *b = &beam_[(size_t(py) * 3 + size_t(c)) * W], *m = &mask_[(size_t(py) * 3 + size_t(c)) * W];
                const float hal = s.halation;
                const int shift = 16 - 8 * c, width = w;
                const uint32_t keep = c == 0 ? 0u : ~0u;
#pragma clang loop vectorize(assume_safety)   // table lookups: the source and target never overlap
                for (int px = 0; px < width; px++) {
                    const int gx = gxi[px];
                    const float g = gl[gx] + (gl[gx + 1] - gl[gx]) * gxf[px];
                    const float v = b[px] * m[px] + hal * g;
                    const int i = int(std::min(std::max(v, 0.0f), 2.0f) * 2048.0f);
                    o[px] = (o[px] & keep) | (lut[i] << shift);
                }
            }
        }
    });
    tick();
    if (profile) fprintf(stderr, "crt: lines %.2f beam %.2f glow %.2f mask %.2f ms\n", tms[0], tms[1], tms[2], tms[3]);
}

} // namespace video
