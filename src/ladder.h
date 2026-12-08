// ladder.h - 4-pole (24 dB/oct) ladder lowpass for Chimera's Filter 1.
//
// Four TPT one-pole stages with the global feedback solved linearly (zero-delay feedback), then
// one fastTanh on the stage input for drive and to keep resonance bounded. Stable under fast
// cutoff modulation. Self-oscillates near resonance 1.
//
//   set(cutoffHz, res01)   one tan(); call at control rate
//   process(x)             per sample, ~25 flops + one fastTanh
//
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "mpc_plugin.h"
#include "dsp/math.h"

#include <cmath>

namespace chimera {

class Ladder
{
public:
    void setSampleRate(float sr) { sr_ = sr; nyq_ = 0.45f * sr; }
    void reset() { s1_ = s2_ = s3_ = s4_ = 0.0f; }

    void set(float cutoffHz, float res01)
    {
        cutoffHz = mpc::clamp(cutoffHz, 10.0f, nyq_);
        const float g = std::tan(mpc::dsp::kPi * cutoffHz / sr_);
        G_ = g / (1.0f + g);
        k_ = 4.0f * mpc::clamp(res01, 0.0f, 1.0f) * 0.98f;
        G2_ = G_ * G_;
        G3_ = G2_ * G_;
        G4_ = G3_ * G_;
        comp_ = 1.0f + 0.6f * k_;            // gain make-up: resonance thins the passband
    }

    // drive >= 1
    float process(float x, float drive)
    {
        const float b = 1.0f - G_;
        // Sum of the stages' state contributions to the 4th output.
        const float S = b * (G3_ * s1_ + G2_ * s2_ + G_ * s3_ + s4_);
        const float y4est = (G4_ * x + S) / (1.0f + k_ * G4_);
        const float u = mpc::dsp::fastTanh(drive * (x - k_ * y4est));
        const float y1 = stage(u,  s1_);
        const float y2 = stage(y1, s2_);
        const float y3 = stage(y2, s3_);
        const float y4 = stage(y3, s4_);
        return y4 * comp_;
    }

private:
    float stage(float x, float& s)
    {
        const float v = (x - s) * G_;
        const float y = v + s;
        s = y + v;
        return y;
    }

    float sr_ = 44100.0f, nyq_ = 19845.0f;
    float G_ = 0.5f, G2_ = 0.25f, G3_ = 0.125f, G4_ = 0.0625f, k_ = 0.0f, comp_ = 1.0f;
    float s1_ = 0.0f, s2_ = 0.0f, s3_ = 0.0f, s4_ = 0.0f;
};

} // namespace chimera
