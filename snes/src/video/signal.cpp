#include "signal.h"

#include <algorithm>
#include <cmath>

#include "parallel.h"

namespace video {
namespace {
constexpr int kW = DecodedFrame::kStride, kX0 = DecodedFrame::kLeftBorder * 4;

// running mean over 2*r+1 or 2*r samples, centred (even widths: the two end samples count half)
void box(const float* in, float* out, int n, int width) {
    const int r = width / 2; const bool odd = width & 1; const float k = 1.0f / float(width);
    double sum = 0; auto at = [&](int i) { return i < 0 || i >= n ? 0.0f : in[i]; };
    for (int i = -r; i <= r; i++) sum += at(i) * (odd || (i != -r && i != r) ? 1.0 : 0.5);
    for (int x = 0; x < n; x++) {
        out[x] = float(sum) * k;
        if (odd) sum += double(at(x + r + 1)) - at(x - r); else sum += 0.5 * (double(at(x + r + 1)) + at(x + r) - at(x - r) - at(x - r + 1));
    }
}
void lineRgb(const uint16_t* row, float* r, float* g, float* b) {
    for (int c = 0; c < 3; c++) { float* o = c == 0 ? r : c == 1 ? g : b; std::fill(o, o + kW, 0.0f); for (int x = 0; x < 512; x++) { const float v = float(row[x] >> (c * 5) & 31) * (1.0f / 31.0f); o[kX0 + x * 2] = o[kX0 + x * 2 + 1] = v; } }
}
const uint16_t* rowOf(const uint16_t* frame, int rows, int field, int line) { const int y = line - (rows > 224 ? 0 : 8); return y < 0 || y >= rows ? nullptr : frame + (y * 2 + field) * 512; }
void black(DecodedFrame& out, int l) { std::fill(out.plane(l, 0), out.plane(l, 0) + 3 * kW, 0.0f); }
} // namespace

void decodeRgb(const uint16_t* frame, int rows, int field, DecodedFrame& out) {
    out.rgb.resize(size_t(240) * kW * 3);
    for (int l = 0; l < 240; l++) { if (const uint16_t* q = rowOf(frame, rows, field, l)) lineRgb(q, out.plane(l, 0), out.plane(l, 1), out.plane(l, 2)); else black(out, l); }
}

void decodeComposite(const uint16_t* frame, int rows, int field, int phase, bool pal, DecodedFrame& out) {
    out.rgb.resize(size_t(240) * kW * 3);
    static const auto wave = [] { struct { float c[6], s[6]; } w; for (int i = 0; i < 6; i++) { w.c[i] = std::cos(float(i) * 3.14159265f / 3); w.s[i] = std::sin(float(i) * 3.14159265f / 3); } return w; }();
    ThreadPool::get().parallelFor(30, 8, [&](int grp) {
        static thread_local std::vector<float> buf; buf.resize(size_t(kW) * 10);
        float *R = buf.data(), *G = R + kW, *B = G + kW, *Y = B + kW, *U = Y + kW, *V = U + kW, *S = V + kW, *T = S + kW, *I = T + kW, *Q = I + kW;
        for (int l = grp * 8; l < grp * 8 + 8; l++) {
            const uint16_t* q = rowOf(frame, rows, field, l); if (!q) { black(out, l); continue; }
            lineRgb(q, R, G, B);
            for (int x = 0; x < kW; x++) { const float y = 0.299f * R[x] + 0.587f * G[x] + 0.114f * B[x]; S[x] = y; U[x] = 0.492f * (B[x] - y); V[x] = 0.877f * (R[x] - y); }
            box(S, Y, kW, 3);                                       // brightness leaves the encoder through a 4 MHz or so filter
            box(U, T, kW, 8); std::copy(T, T + kW, U); box(V, T, kW, 8); std::copy(T, T + kW, V);     // colour through one of about 1.3 MHz
            if (pal) { box(U, T, kW, 10); std::copy(T, T + kW, U); box(V, T, kW, 10); std::copy(T, T + kW, V); }
            else {
                const int p0 = ((phase + l * 1364) % 6 + 6) % 6;    // a line is 227 1/3 cycles
                for (int x = 0; x < kW; x++) { const int k = (p0 + x) % 6; S[x] = Y[x] + U[x] * wave.s[k] + V[x] * wave.c[k]; }
                // the television: bring the colour down to 0, filter, and take what it found out of the brightness again
                for (int x = 0; x < kW; x++) { const int k = (p0 + x) % 6; I[x] = 2 * S[x] * wave.s[k]; Q[x] = 2 * S[x] * wave.c[k]; }
                box(I, T, kW, 12); box(T, U, kW, 6); box(Q, T, kW, 12); box(T, V, kW, 6);
                for (int x = 0; x < kW; x++) { const int k = (p0 + x) % 6; Y[x] = S[x] - U[x] * wave.s[k] - V[x] * wave.c[k]; }
            }
            float *o0 = out.plane(l, 0), *o1 = out.plane(l, 1), *o2 = out.plane(l, 2);
            for (int x = 0; x < kW; x++) { const float y = Y[x], u = U[x], v = V[x]; o0[x] = std::clamp(y + 1.140f * v, 0.0f, 1.2f); o1[x] = std::clamp(y - 0.395f * u - 0.581f * v, 0.0f, 1.2f); o2[x] = std::clamp(y + 2.032f * u, 0.0f, 1.2f); }
        }
    });
}
} // namespace video
