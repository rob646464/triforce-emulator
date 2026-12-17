// Physically based CRT display model. Takes gamma-encoded R'G'B' scanlines
// (from the NTSC decoder or an RGB source) and produces what the glass emits:
// electron-gun gamma, SMPTE-C phosphor primaries, intensity-dependent beam
// spot (bloom), convergence error, shadow/slot mask or aperture grille,
// halation in the faceplate, phosphor afterglow, tube curvature and vignette.
#pragma once
#include <cstdint>
#include <tuple>
#include <vector>

#include "ntsc.h"

namespace video {

enum class MaskType { None, ApertureGrille, SlotMask, ShadowMask };

struct CrtSettings {
    MaskType mask = MaskType::SlotMask;
    float maskPitch = 3.0f;       // triad pitch in output pixels (auto-scaled if 0)
    float maskStrength = 0.55f;
    float gunGamma = 2.45f;
    float beamMin = 0.20f;        // vertical beam sigma (scanline pitches) at black
    float beamMax = 0.42f;        //   ... at full white (bloom)
    float beamH = 0.32f;          // horizontal beam sigma in dots
    float convergenceR = 0.12f;   // red/blue gun misconvergence in dots
    float convergenceB = -0.10f;
    float halation = 0.06f;
    float persistence = 0.06f;    // P22 afterglow carried into the next frame
    float curvature = 0.035f;
    float cornerRadius = 0.03f;
    float vignette = 0.18f;
    float colorTempK = 8000.0f;   // white point of the set
    float visibleDots = 264.0f;   // horizontal overscan: dots visible across the tube
    float visibleLines = 228.0f;  // vertical overscan
    float exposure = 1.0f;
};

CrtSettings presetRf();
CrtSettings presetComposite();
CrtSettings presetRgb();

class CrtDisplay {
public:
    // Render into a 32-bit BGRX buffer of w x h (any size; picture is 4:3 and centred).
    void render(const DecodedFrame& in, const CrtSettings& s, uint32_t* out, int w, int h);
    // Build a DecodedFrame from an RGB source (ideal palette, no composite artifacts).
    static void fromRgb(const uint16_t* fb, DecodedFrame& out);

private:
    // Images are stored as rows of three planes (R, G, B).
    std::vector<float> lines_;      // linear-light, horizontally beam-filtered lines
    std::vector<float> beam_, prev_;// linear beam image of this field and the last one
    std::vector<float> glow_, glowTmp_;
    std::vector<float> mask_;
    std::tuple<int, int, int, float, float> maskKey_{-1, -1, -1, 0.0f, 0.0f};
    std::vector<int> span_;         // per row: first and last+1 lit pixel
    std::tuple<int, int, float, float> spanKey_{-1, -1, 0.0f, 0.0f};
    std::vector<float> gunLut_;     // gun transfer curve
    float gunLutGamma_ = -1;
    int pw_ = 0, ph_ = 0;
};

} // namespace video
