#include "ntsc.h"

#include <cmath>
#include <cstring>

#include "parallel.h"

namespace video {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kFs = 21477272.7 * 2.0;      // 12 samples per subcarrier cycle
constexpr double kFsc = kFs / 12.0;           // 3.579545 MHz
constexpr int SPD = NtscCodec::kSamplesPerDot;
constexpr int LINE = NtscCodec::kLineSamples;

// RP2C02G DAC output levels (volts, terminated), as measured on hardware.
constexpr float kSync = 0.048f, kBlank = 0.312f, kBurstLo = 0.148f, kBurstHi = 0.524f;
constexpr float kLo[4] = {0.228f, 0.312f, 0.552f, 0.880f};
constexpr float kHi[4] = {0.616f, 0.840f, 1.100f, 1.100f};
constexpr float kLoEm[4] = {0.192f, 0.256f, 0.448f, 0.712f};
constexpr float kHiEm[4] = {0.500f, 0.676f, 0.896f, 0.896f};
constexpr float kVoltsPerUnit = 0.716f;       // 100 IRE

// Line layout in dots, starting at the left border (see the PPU's 341-dot line):
// 15 left border | 256 picture | 11 right border | 9 front porch | 25 hsync |
// 4 back porch | 15 colorburst | 5 back porch | 1 pulse
constexpr int kDotLeft = 0, kDotPicture = 15, kDotRight = 271, kDotFrontPorch = 282, kDotSync = 291,
              kDotBackPorch = 316, kDotBurst = 320, kDotBackPorch2 = 335, kDotPulse = 340;

inline bool inColorPhase(int color, int phase) { return (color + phase) % 12 < 6; }

// Composite level of a PPU colour at a given subcarrier phase (0..11).
inline float level(uint16_t px, int phase) {
    int color = px & 0x0F, luma = (px >> 4) & 3;
    bool high;
    if (color == 0) high = true;
    else if (color < 13) high = inColorPhase(color, phase);
    else high = false;
    if (color >= 14) { luma = 1; high = false; }      // $xE/$xF: forced black
    bool atten = false;
    if (color < 14) {
        if ((px & 0x040) && inColorPhase(0xC, phase)) atten = true;
        if ((px & 0x080) && inColorPhase(0x4, phase)) atten = true;
        if ((px & 0x100) && inColorPhase(0x8, phase)) atten = true;
    }
    if (atten) return high ? kHiEm[luma] : kLoEm[luma];
    return high ? kHi[luma] : kLo[luma];
}

// RBJ biquads (analog-style IIR filters, as in the TV's discrete circuitry).
struct Biquad {
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    static Biquad make(int type, double f, double q) {
        double w = 2 * kPi * f / kFs, c = std::cos(w), s = std::sin(w), al = s / (2 * q);
        double b0, b1, b2, a0 = 1 + al, a1 = -2 * c, a2 = 1 - al;
        switch (type) {
        case 0: b0 = (1 - c) / 2; b1 = 1 - c; b2 = (1 - c) / 2; break;   // lowpass
        case 1: b0 = al; b1 = 0; b2 = -al; break;                        // bandpass (0 dB peak)
        default: b0 = 1; b1 = -2 * c; b2 = 1; break;                     // notch
        }
        Biquad q2; q2.b0 = float(b0 / a0); q2.b1 = float(b1 / a0); q2.b2 = float(b2 / a0);
        q2.a1 = float(a1 / a0); q2.a2 = float(a2 / a0);
        return q2;
    }
};

// Eight scanlines are filtered side by side, one per vector lane.
constexpr int LANES = 8;
typedef float V8 __attribute__((vector_size(32)));
inline V8 splat(float x) { return V8{x, x, x, x, x, x, x, x}; }
inline void store(float* p, V8 v) { memcpy(p, &v, sizeof v); }

struct Biquad8 {
    V8 b0, b1, b2, a1, a2, z1{}, z2{};
    Biquad8(const Biquad& q) : b0(splat(q.b0)), b1(splat(q.b1)), b2(splat(q.b2)), a1(splat(q.a1)), a2(splat(q.a2)) {}
    inline V8 operator()(V8 x) {
        V8 y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};
enum { LP = 0, BP = 1, NOTCH = 2 };

// Filter designs (computed once) and, per group of lines, their state.
struct FilterSet {
    Biquad chromaBp = Biquad::make(BP, kFsc, 1.6);
    Biquad lumaTrap = Biquad::make(NOTCH, kFsc, 0.9);
    Biquad lumaLp = Biquad::make(LP, 4.2e6, 0.707);
    Biquad peakLp = Biquad::make(LP, 1.8e6, 0.707);
    Biquad uvLp = Biquad::make(LP, 1.0e6, 0.6);
    Biquad rfIf1 = Biquad::make(LP, 4.0e6, 1.05);   // VSB/IF: band edge with overshoot
    Biquad rfIf2 = Biquad::make(LP, 5.0e6, 0.6);
};
const FilterSet& design() { static const FilterSet f; return f; }

struct Filters {
    Biquad8 chromaBp1, chromaBp2, lumaTrap, lumaLp, peakLp, uLp1, uLp2, vLp1, vLp2, rfIf1, rfIf2;
    Filters(const FilterSet& f) : chromaBp1(f.chromaBp), chromaBp2(f.chromaBp), lumaTrap(f.lumaTrap), lumaLp(f.lumaLp),
        peakLp(f.peakLp), uLp1(f.uvLp), uLp2(f.uvLp), vLp1(f.uvLp), vLp2(f.uvLp), rfIf1(f.rfIf1), rfIf2(f.rfIf2) {}
};

// level() for every colour over 12 + 7 consecutive phases: a dot is 8 samples
// copied from its starting phase.
struct LevelTable {
    float v[512][12 + SPD];
    LevelTable() { for (int px = 0; px < 512; px++) for (int p = 0; p < 12 + SPD; p++) v[px][p] = level(uint16_t(px), p % 12); }
};
const LevelTable& levels() { static const LevelTable t; return t; }

// Receiver snow: normally distributed values looked up from a uniform 12-bit
// index (inverse CDF, by bisection on erf).
struct GaussTable {
    float v[4096];
    GaussTable() {
        for (int i = 0; i < 4096; i++) {
            double p = (i + 0.5) / 4096, lo = -6, hi = 6;
            for (int k = 0; k < 50; k++) { double m = (lo + hi) / 2; (0.5 * (1 + std::erf(m / std::sqrt(2.0))) < p ? lo : hi) = m; }
            v[i] = float((lo + hi) / 2);
        }
    }
};
const GaussTable& gauss() { static const GaussTable t; return t; }

// Phase (0..11) of sample k of line L, k counted from the left border.
inline int samplePhase(int phase0, int line, int k) {
    int p = (phase0 + line * 4 + k - kDotPicture * SPD) % 12;
    return p < 0 ? p + 12 : p;
}

const float kCos[12] = {1.0f, 0.866025f, 0.5f, 0.0f, -0.5f, -0.866025f, -1.0f, -0.866025f, -0.5f, 0.0f, 0.5f, 0.866025f};
const float kSin[12] = {0.0f, 0.5f, 0.866025f, 1.0f, 0.866025f, 0.5f, 0.0f, -0.5f, -0.866025f, -1.0f, -0.866025f, -0.5f};

inline void yuvToRgb(float y, float u, float v, float* rgb) {
    rgb[0] = y + 1.140f * v;
    rgb[1] = y - 0.395f * u - 0.581f * v;
    rgb[2] = y + 2.032f * u;
}

} // namespace

NtscCodec::NtscCodec() {}

void NtscCodec::encodeLine(const uint16_t* row, int line, int phase0, float* sig) {
    // Borders show the backdrop; the leftmost picture pixel is the best proxy
    // available in the framebuffer (it is the backdrop whenever left clip is on).
    const LevelTable& lv = levels();
    const float* border = lv.v[row[0] & 0x1FF];
    int ph = samplePhase(phase0, line, 0);
    for (int dot = 0; dot < 341; dot++) {
        float* o = sig + dot * SPD;
        if (dot < kDotFrontPorch) {
            const float* src = dot >= kDotPicture && dot < kDotRight ? lv.v[row[dot - kDotPicture] & 0x1FF] : border;
            memcpy(o, src + ph, sizeof(float) * SPD);
        } else if (dot >= kDotBurst && dot < kDotBackPorch2) {
            for (int s = 0; s < SPD; s++) o[s] = inColorPhase(8, (ph + s) % 12) ? kBurstHi : kBurstLo;
        } else {
            const float v = dot >= kDotSync && dot < kDotBackPorch ? kSync : dot >= kDotPulse ? kLo[0] /* "pulse": a dark grey dot */ : kBlank;
            for (int s = 0; s < SPD; s++) o[s] = v;
        }
        ph = (ph + SPD) % 12;
    }
}

void NtscCodec::idealColor(uint16_t px, float rgb[3]) {
    // Full-period correlation = a perfect, infinite-bandwidth decoder.
    double y = 0, a = 0, b = 0, ba = 0, bb = 0;
    for (int p = 0; p < 12; p++) {
        double s = level(px, p), bs = inColorPhase(8, p) ? kBurstHi : kBurstLo;
        y += s; a += s * kCos[p]; b += s * kSin[p];
        ba += bs * kCos[p]; bb += bs * kSin[p];
    }
    y /= 12;
    double phiB = std::atan2(-bb, ba), ampB = 2 * std::sqrt(ba * ba + bb * bb) / 12;
    double ampC = 2 * std::sqrt(a * a + b * b) / 12, phiC = std::atan2(-b, a);
    // chroma = ampC cos(wt + phiC); express on axes relative to burst.
    double psi = phiC - phiB;  // chroma phase relative to burst
    double gain = 0.20 * kVoltsPerUnit / ampB;
    double c = ampC * gain / kVoltsPerUnit;
    // C = -U cos(psi) + V sin(psi) with psi measured from burst
    double u = -c * std::cos(psi), v = -c * std::sin(psi);
    yuvToRgb(float((y - kBlank) / kVoltsPerUnit), float(u), float(v), rgb);
}

void NtscCodec::process(const uint16_t* fb, int phase0, const float* audio, size_t audioN,
                        const NtscSettings& st, DecodedFrame& out) {
    const int kLines = 240;
    sig_.resize(size_t(kLines + 1) * LINE);
    out.rgb.resize(size_t(kLines) * DecodedFrame::kStride * 3);
    frameNo_++;

    auto& pool = ThreadPool::get();
    const FilterSet& fs = design();
    constexpr int kThreads = 4;
    if (st.rf) { humPhase_ += float(60.0 / 60.0988); humPhase_ -= std::floor(humPhase_); }

    // 2. RF modulator + channel: hum, buzz, noise and ghost on the composite.
    auto rfChannel = [&](int i) {
        float* s = &sig_[size_t(i) * LINE];
        const float hum = 1.0f + st.rfHum * std::sin(float(2 * kPi) * (float(i) / 262.5f + humPhase_));
        const double t0 = double(i) * LINE;
        const float a = audioN ? audio[std::min(audioN - 1, size_t(double(i) / (kLines + 1) * audioN))] : 0.0f;
        const double fm = 2 * kPi * (4.5e6 + 25e3 * a) / kFs;
        constexpr int kGhost = 70;
        static thread_local std::vector<float> tmpV;
        tmpV.assign(kGhost, kBlank);          // no echo yet at the start of the line
        tmpV.insert(tmpV.end(), s, s + LINE);
        const float* tmp = tmpV.data() + kGhost;
        // sound carrier: 8 phasors, each advanced 8 samples at a time
        V8 cr, ci;
        for (int l = 0; l < LANES; l++) {
            const double w = std::fmod(fm * (t0 + l), 2 * kPi);
            cr[l] = float(std::cos(w)); ci[l] = float(std::sin(w));
        }
        const V8 rr = splat(float(std::cos(fm * LANES))), ri = splat(float(std::sin(fm * LANES)));
        typedef uint32_t U8 __attribute__((vector_size(32)));
        U8 rng;                               // 8 xorshift generators
        uint32_t seed = frameNo_ * 7919u + uint32_t(i) * 104729u;
        for (int l = 0; l < LANES; l++) {
            seed += 0x9E3779B9u;
            uint32_t z = seed;
            z = (z ^ (z >> 16)) * 0x85EBCA6Bu; z = (z ^ (z >> 13)) * 0xC2B2AE35u;
            rng[l] = (z ^ (z >> 16)) | 1u;
        }
        const float* gt = gauss().v;
        static_assert(LINE % LANES == 0);
        for (int k = 0; k < LINE; k += LANES) {
            rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
            const U8 idx = rng >> 20;
            for (int l = 0; l < LANES; l++) {
                // Negative AM: the modulator clips whiter-than-white slightly.
                float v = std::min(tmp[k + l], 1.06f) * hum;
                v += st.rfGhost * (tmp[k + l - kGhost] - kBlank);
                v += st.rfBuzz * cr[l];
                v += st.rfNoise * gt[idx[l]];
                s[k + l] = v;
            }
            const V8 nr = cr * rr - ci * ri;
            ci = cr * ri + ci * rr;
            cr = nr;
        }
    };

    // 1-3. Encode lines -1..239 (line -1 = the line above the picture, backdrop
    //    only), pass them through the channel and measure the burst (chroma
    //    bandpass + burst gate) of the first 240; the burst is averaged over the
    //    frame and over frames like the TV's PLL/ACC time constants.
    constexpr int kGroups = 240 / LANES;
    double burstSum[kGroups][2] = {};
    pool.parallelFor(kGroups + 1, kThreads, [&](int g) {
        const int first = g * LANES, count = g < kGroups ? LANES : 1;
        for (int i = first; i < first + count; i++) {
            const int line = i - 1;
            const uint16_t* row = fb + std::max(line, 0) * 256;
            uint16_t blank[256];
            if (line < 0) { for (auto& p : blank) p = fb[0]; row = blank; }
            encodeLine(row, line, phase0, &sig_[size_t(i) * LINE]);
            if (st.rf) rfChannel(i);
        }
        if (g == kGroups) return;
        const float* src[LANES];
        V8 cs[12], sn[12];
        for (int l = 0; l < LANES; l++) {
            src[l] = &sig_[size_t(first + l) * LINE];
            for (int p = 0; p < 12; p++) { int ph = samplePhase(phase0, first + l - 1, p); cs[p][l] = kCos[ph]; sn[p][l] = kSin[ph]; }
        }
        Biquad8 b1(fs.chromaBp), b2(fs.chromaBp);
        Biquad8 if1(fs.rfIf1), if2(fs.rfIf2);   // the burst is gated after the tuner/IF, like the chroma itself
        V8 a{}, b{};
        for (int k = kDotFrontPorch * SPD - 200; k < (kDotBackPorch2 - 1) * SPD; k++) {
            V8 x;
            for (int l = 0; l < LANES; l++) x[l] = src[l][k];
            if (st.rf) x = if2(if1(x));
            const V8 c = b2(b1(x));
            if (k >= (kDotBurst + 2) * SPD) { a += c * cs[k % 12]; b += c * sn[k % 12]; }
        }
        for (int l = 0; l < LANES; l++) { burstSum[g][0] += a[l]; burstSum[g][1] += b[l]; }
    });
    double bi = 0, bq = 0;
    for (auto& g : burstSum) { bi += g[0]; bq += g[1]; }
    if (!burstInit_) { burstI_ = bi; burstQ_ = bq; burstInit_ = true; }
    else { burstI_ = 0.7 * burstI_ + 0.3 * bi; burstQ_ = 0.7 * burstQ_ + 0.3 * bq; }
    const double nBurst = double(kLines) * ((kDotBackPorch2 - 1 - kDotBurst - 2) * SPD);
    const double phiB = std::atan2(-burstQ_, burstI_);
    const double ampB = 2 * std::sqrt(burstI_ * burstI_ + burstQ_ * burstQ_) / nBurst;
    const float acc = float(0.20 * kVoltsPerUnit / std::max(ampB, 1e-4)) / kVoltsPerUnit; // ACC gain
    const double hueRot = phiB + st.tint * kPi / 180.0;
    float refC[12], refS[12];
    for (int p = 0; p < 12; p++) {
        double psi = 2 * kPi * p / 12 + hueRot;
        refC[p] = float(std::cos(psi)); refS[p] = float(std::sin(psi));
    }

    // 4. Decode every line (pre-rolled from the previous line's blanking).
    const int lumaDelay = 9;   // the TV's luma delay line vs. chroma group delay
    std::vector<float> jitter(kLines, 0.0f);
    if (st.rf) {
        std::mt19937 rng(frameNo_ * 31337u);
        std::normal_distribution<float> n(0.0f, 0.35f);
        float j = 0;
        for (int L = 0; L < kLines; L++) { j = 0.6f * j + n(rng); jitter[L] = j; }
    }
    pool.parallelFor(kGroups, kThreads, [&](int g) {
        const int first = g * LANES;
        Filters f(fs);
        constexpr int kPre0 = kDotFrontPorch * SPD;
        constexpr int pre = LINE - kPre0;                  // blanking of previous line
        constexpr int n = pre + kPre0;
        const float *prev[LANES], *cur[LANES], *above[LANES];
        V8 rc[12], rs[12];                                 // demodulator references by k % 12
        for (int l = 0; l < LANES; l++) {
            const int L = first + l;
            prev[l] = &sig_[size_t(L) * LINE];
            cur[l] = &sig_[size_t(L + 1) * LINE];
            above[l] = L > 0 ? prev[l] : cur[l];           // for the comb filter
        }
        auto setPhases = [&](int lineOffset) {
            for (int l = 0; l < LANES; l++) for (int p = 0; p < 12; p++) {
                int ph = samplePhase(phase0, first + l + lineOffset, p);
                rc[p][l] = -2.0f * refC[ph]; rs[p][l] = 2.0f * refS[ph];
            }
        };
        static thread_local std::vector<float> Yv, Uv, Vv; // n samples of 8 lanes
        Yv.resize(n * LANES); Uv.resize(n * LANES); Vv.resize(n * LANES);
        float *Y = Yv.data(), *U = Uv.data(), *V = Vv.data();
        const V8 sharp = splat(st.sharpness), half = splat(0.5f);
        const bool rf = st.rf;
        auto decode = [&](int i, int p12, V8 s, const V8* sa) __attribute__((always_inline)) {
            if (rf) s = f.rfIf2(f.rfIf1(s));
            V8 c, y;
            if (sa) {
                c = f.chromaBp1((s - *sa) * half);
                y = f.lumaLp((s + *sa) * half);
            } else {
                c = f.chromaBp2(f.chromaBp1(s));
                y = f.lumaLp(f.lumaTrap(s));
            }
            const V8 lowY = f.peakLp(y);
            y += sharp * (y - lowY);
            store(U + i * LANES, f.uLp2(f.uLp1(c * rc[p12])));
            store(V + i * LANES, f.vLp2(f.vLp1(c * rs[p12])));
            store(Y + i * LANES, y);
        };
        setPhases(-1);
        for (int i = 0, p = kPre0 % 12; i < pre; i++) {
            V8 s;
            for (int l = 0; l < LANES; l++) s[l] = prev[l][kPre0 + i];
            decode(i, p, s, nullptr);
            if (++p == 12) p = 0;
        }
        setPhases(0);
        for (int k = 0, p = 0; k < kPre0; k++) {
            V8 s, sa;
            for (int l = 0; l < LANES; l++) s[l] = cur[l][k];
            if (st.combFilter) { for (int l = 0; l < LANES; l++) sa[l] = above[l][k]; decode(pre + k, p, s, &sa); }
            else decode(pre + k, p, s, nullptr);
            if (++p == 12) p = 0;
        }
        const float sat = acc * st.color;
        for (int l = 0; l < LANES; l++) {
            const int L = first + l;
            float *R = out.plane(L, 0), *G = out.plane(L, 1), *B = out.plane(L, 2);
            const float x0 = float(pre) + 0.5f + jitter[L];
            const int x0i = int(x0);
            const float fr = x0 - float(x0i);
            auto sample = [&](const float* a, int i) {
                i = std::clamp(i, 0, n - 2);
                const float v = a[i * LANES + l];
                return v + (a[(i + 1) * LANES + l] - v) * fr;
            };
            for (int j = 0; j < DecodedFrame::kStride; j++) {
                const int xi = x0i + j * 2;
                const float y = (sample(Y, xi - lumaDelay) - kBlank) / kVoltsPerUnit;
                const float u = sample(U, xi) * sat, v = sample(V, xi) * sat;
                float rgb[3];
                yuvToRgb(y, u, v, rgb);
                R[j] = rgb[0] * st.contrast + st.brightness;
                G[j] = rgb[1] * st.contrast + st.brightness;
                B[j] = rgb[2] * st.contrast + st.brightness;
            }
        }
    });
}

} // namespace video
