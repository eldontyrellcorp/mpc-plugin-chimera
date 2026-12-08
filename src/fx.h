// fx.h - Chimera's effects (phase 3): Pre-FX → Delay → Reverb → Post-FX, stereo, after the voices.
//
// FxSlot (used for both Pre-FX and Post-FX):
//   Off, Chorus, Ensemble, Flanger, Phaser, Tremolo, Distortion, Lo-Fi.
//   Five controls whose meaning depends on the type (see the table in README.md):
//   Rate (LFO Hz), Depth, Amount (-1..1: feedback / shape / asymmetry / downsampling), Tone, Mix.
// Delay: Stereo, Ping-Pong, Tape (wow + saturation in the loop). Time in ms or tempo-synced,
//   feedback, tone (low-pass in the loop), mix. The time glides when changed (tape-style).
// Reverb: 8-line feedback delay network with a Hadamard matrix, 4 input diffusers, per-line
//   damping. Room / Hall / Plate / Cloud set size, diffusion and modulation; Time is RT60.
//
// Everything is allocated in prepare(); process() only reads and writes the buffers.
// Mix is an equal-power dry/wet crossfade.
//
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "mpc_plugin.h"
#include "dsp/math.h"

#include <cmath>
#include <cstdint>
#include <vector>

namespace chimera {

namespace fxd = mpc::dsp;

inline void wetDry(float mix, float& dryG, float& wetG)
{
    mix = mpc::clamp(mix, 0.0f, 1.0f);
    dryG = fxd::fastSin01(mix * 0.25f + 0.25f);   // cos
    wetG = fxd::fastSin01(mix * 0.25f);           // sin
}

// Power-of-two circular buffer with fractional reads.
struct DelayBuf
{
    std::vector<float> buf;
    uint32_t mask = 0, w = 0;

    void allocate(int minSize)
    {
        uint32_t n = 1;
        while ((int)n < minSize + 4) n <<= 1;
        buf.assign(n, 0.0f);
        mask = n - 1;
        w = 0;
    }
    void clear() { std::fill(buf.begin(), buf.end(), 0.0f); }
    void push(float x) { buf[w] = x; w = (w + 1) & mask; }
    // d = delay in samples (>= 1)
    float read(float d) const
    {
        const float pos = (float)w - d;
        const int   i = (int)std::floor(pos);
        const float f = pos - (float)i;
        const float a = buf[(uint32_t)i & mask], b = buf[(uint32_t)(i + 1) & mask];
        return a + (b - a) * f;
    }
    float readInt(uint32_t d) const { return buf[(w - d) & mask]; }
};

// ============================================================================= FX slot
enum FxType { fxOff = 0, fxChorus, fxEnsemble, fxFlanger, fxPhaser, fxTremolo, fxDistortion, fxLoFi, kNumFxTypes };

struct FxParams { int type = fxOff; float rate = 1.0f, depth = 0.5f, amount = 0.0f, tone = 0.5f, mix = 0.5f; };

class FxSlot
{
public:
    void prepare(float sr)
    {
        sr_ = sr;
        for (DelayBuf& d : dl_) d.allocate((int)(0.06f * sr));
        reset();
    }

    void reset()
    {
        for (DelayBuf& d : dl_) d.clear();
        for (auto& c : ap_) for (float& s : c) s = 0.0f;
        fbL_ = fbR_ = 0.0f; lpL_ = lpR_ = 0.0f; holdL_ = holdR_ = 0.0f; holdCount_ = 0.0f;
        phase_ = 0.0f;
        lastType_ = -1;
    }

    void process(float* L, float* R, int n, const FxParams& p)
    {
        if (p.type != lastType_) { if (lastType_ >= 0) reset(); lastType_ = p.type; }
        if (p.type == fxOff || p.mix <= 0.0f) return;
        float dryG, wetG;
        wetDry(p.mix, dryG, wetG);
        const float inc = p.rate / sr_;
        switch (p.type)
        {
            case fxChorus:
            case fxEnsemble:
            {
                const bool ens = p.type == fxEnsemble;
                const float base = (ens ? 9.0f : 6.0f + p.tone * 14.0f) * 0.001f * sr_;
                const float depth = (ens ? 2.5f : 4.0f) * p.depth * 0.001f * sr_;
                const float fb = p.amount * 0.5f;
                for (int i = 0; i < n; ++i)
                {
                    const float xl = L[i], xr = R[i];
                    float yl, yr;
                    if (ens)
                    {   // three taps 120 degrees apart per side, the right side offset by 60
                        yl = yr = 0.0f;
                        for (int k = 0; k < 3; ++k)
                        {
                            const float ph = phase_ + (float)k * (1.0f / 3.0f);
                            yl += dl_[0].read(base + depth * (0.5f + 0.5f * fxd::fastSin01(ph)));
                            yr += dl_[1].read(base + depth * (0.5f + 0.5f * fxd::fastSin01(ph + (1.0f / 6.0f))));
                        }
                        yl *= 0.4f; yr *= 0.4f;
                    }
                    else
                    {
                        yl = dl_[0].read(base + depth * (0.5f + 0.5f * fxd::fastSin01(phase_)));
                        yr = dl_[1].read(base + depth * (0.5f + 0.5f * fxd::fastSin01(phase_ + 0.25f)));
                    }
                    dl_[0].push(xl + yl * fb);
                    dl_[1].push(xr + yr * fb);
                    L[i] = xl * dryG + yl * wetG;
                    R[i] = xr * dryG + yr * wetG;
                    phase_ += inc; if (phase_ >= 1.0f) phase_ -= 1.0f;
                }
                break;
            }
            case fxFlanger:
            {
                const float base = (0.3f + p.tone * 4.0f) * 0.001f * sr_;
                const float depth = 3.0f * p.depth * 0.001f * sr_;
                const float fb = p.amount * 0.92f;
                for (int i = 0; i < n; ++i)
                {
                    const float xl = L[i], xr = R[i];
                    const float yl = dl_[0].read(1.0f + base + depth * (0.5f + 0.5f * fxd::fastSin01(phase_)));
                    const float yr = dl_[1].read(1.0f + base + depth * (0.5f + 0.5f * fxd::fastSin01(phase_ + 0.25f)));
                    dl_[0].push(fxd::softClip(xl + yl * fb));
                    dl_[1].push(fxd::softClip(xr + yr * fb));
                    L[i] = xl * dryG + (xl + yl) * 0.5f * wetG * 1.4f;
                    R[i] = xr * dryG + (xr + yr) * 0.5f * wetG * 1.4f;
                    phase_ += inc; if (phase_ >= 1.0f) phase_ -= 1.0f;
                }
                break;
            }
            case fxPhaser:
            {
                const float centre = 180.0f * std::exp2(p.tone * 5.0f);
                const float fb = p.amount * 0.85f;
                for (int i = 0; i < n; i += 16)
                {
                    const int m = n - i < 16 ? n - i : 16;
                    const float aL = apCoef(centre * std::exp2(p.depth * 2.0f * fxd::fastSin01(phase_)));
                    const float aR = apCoef(centre * std::exp2(p.depth * 2.0f * fxd::fastSin01(phase_ + 0.25f)));
                    for (int j = i; j < i + m; ++j)
                    {
                        const float xl = L[j], xr = R[j];
                        float yl = xl + fbL_ * fb, yr = xr + fbR_ * fb;
                        for (int s = 0; s < 6; ++s)
                        {
                            yl = allpass(yl, aL, ap_[0][s]);
                            yr = allpass(yr, aR, ap_[1][s]);
                        }
                        fbL_ = yl; fbR_ = yr;
                        L[j] = xl * dryG + (xl + yl) * 0.5f * wetG * 1.4f;
                        R[j] = xr * dryG + (xr + yr) * 0.5f * wetG * 1.4f;
                    }
                    phase_ += inc * (float)m; phase_ -= std::floor(phase_);
                }
                break;
            }
            case fxTremolo:
            {
                const float sharp = 1.0f + std::fmax(p.amount, 0.0f) * 10.0f;
                for (int i = 0; i < n; ++i)
                {
                    const float ml = mpc::clamp(fxd::fastSin01(phase_) * sharp, -1.0f, 1.0f);
                    const float mr = mpc::clamp(fxd::fastSin01(phase_ + p.tone * 0.5f) * sharp, -1.0f, 1.0f);
                    const float gl = 1.0f - p.depth * (0.5f - 0.5f * ml);
                    const float gr = 1.0f - p.depth * (0.5f - 0.5f * mr);
                    L[i] *= 1.0f - p.mix + p.mix * gl;     // linear: the wet signal is the dry one, scaled
                    R[i] *= 1.0f - p.mix + p.mix * gr;
                    phase_ += inc; if (phase_ >= 1.0f) phase_ -= 1.0f;
                }
                break;
            }
            case fxDistortion:
            {
                const float pre = 1.0f + p.depth * 39.0f;
                const float bias = p.amount * 0.8f;
                const float biasOut = fxd::fastTanh(bias);
                const float comp = 1.0f / (1.0f + p.depth * 1.5f);
                const float lp = onePoleCoef(500.0f * std::exp2(p.tone * 5.3f));
                for (int i = 0; i < n; ++i)
                {
                    const float yl = (fxd::fastTanh(L[i] * pre + bias) - biasOut) * comp;
                    const float yr = (fxd::fastTanh(R[i] * pre + bias) - biasOut) * comp;
                    lpL_ += lp * (yl - lpL_);
                    lpR_ += lp * (yr - lpR_);
                    L[i] = L[i] * dryG + lpL_ * wetG;
                    R[i] = R[i] * dryG + lpR_ * wetG;
                }
                break;
            }
            case fxLoFi:
            {
                const float hold = 1.0f + std::fmax(p.amount, 0.0f) * 39.0f;               // sample-rate reduction
                const float bits = 16.0f - p.depth * 13.0f;                              // 16 .. 3 bits
                const float q = std::exp2(bits - 1.0f), invQ = 1.0f / q;
                const float lp = onePoleCoef(400.0f * std::exp2(p.tone * 5.6f));
                for (int i = 0; i < n; ++i)
                {
                    holdCount_ += 1.0f;
                    if (holdCount_ >= hold)
                    {
                        holdCount_ -= hold;
                        holdL_ = std::round(L[i] * q) * invQ;
                        holdR_ = std::round(R[i] * q) * invQ;
                    }
                    lpL_ += lp * (holdL_ - lpL_);
                    lpR_ += lp * (holdR_ - lpR_);
                    L[i] = L[i] * dryG + lpL_ * wetG;
                    R[i] = R[i] * dryG + lpR_ * wetG;
                }
                break;
            }
            default: break;
        }
    }

private:
    float apCoef(float hz) const
    {
        const float t = std::tan(fxd::kPi * mpc::clamp(hz, 20.0f, 0.45f * sr_) / sr_);
        return (t - 1.0f) / (t + 1.0f);
    }
    static float allpass(float x, float a, float& s)
    {
        const float y = a * x + s;
        s = x - a * y;
        return y;
    }
    float onePoleCoef(float hz) const { return 1.0f - std::exp(-2.0f * fxd::kPi * mpc::clamp(hz, 10.0f, 0.45f * sr_) / sr_); }

    float sr_ = 44100.0f;
    DelayBuf dl_[2];
    float ap_[2][6] = {};
    float fbL_ = 0, fbR_ = 0, lpL_ = 0, lpR_ = 0, holdL_ = 0, holdR_ = 0, holdCount_ = 0, phase_ = 0;
    int   lastType_ = -1;
};

// ============================================================================= delay
enum DelayType { dlStereo = 0, dlPingPong, dlTape };

struct DelayParams { int type = dlStereo; float timeMs = 375.0f, feedback = 0.35f, tone = 0.7f, mix = 0.0f; };

class StereoDelay
{
public:
    static constexpr float kMaxMs = 2500.0f;

    void prepare(float sr)
    {
        sr_ = sr;
        l_.allocate((int)(kMaxMs * 1.05f * 0.001f * sr) + 64);   // + right-side offset and tape wow
        r_.allocate((int)(kMaxMs * 1.05f * 0.001f * sr) + 64);
        reset();
    }
    void reset() { l_.clear(); r_.clear(); lpL_ = lpR_ = 0.0f; curSamples_ = -1.0f; wow_ = 0.0f; }

    void process(float* L, float* R, int n, const DelayParams& p)
    {
        if (p.mix <= 0.0f) { if (!idle_) { reset(); idle_ = true; } return; }
        idle_ = false;
        float dryG, wetG;
        wetDry(p.mix, dryG, wetG);
        const float target = mpc::clamp(p.timeMs, 1.0f, kMaxMs) * 0.001f * sr_;
        if (curSamples_ < 0.0f) curSamples_ = target;
        const float glide = 1.0f - std::exp(-1.0f / (0.08f * sr_));     // ~80 ms time glide
        const float fb = mpc::clamp(p.feedback, 0.0f, 0.95f);
        const float lp = 1.0f - std::exp(-2.0f * fxd::kPi * (800.0f * std::exp2(p.tone * 4.5f)) / sr_);
        const bool tape = p.type == dlTape, ping = p.type == dlPingPong;
        const float wowInc = 0.6f / sr_, wowDepth = tape ? 0.0025f * sr_ : 0.0f;
        for (int i = 0; i < n; ++i)
        {
            curSamples_ += glide * (target - curSamples_);
            float d = curSamples_;
            if (tape)
            {
                wow_ += wowInc; if (wow_ >= 1.0f) wow_ -= 1.0f;
                d += wowDepth * fxd::fastSin01(wow_);
            }
            const float yl = l_.read(d);
            const float yr = r_.read(ping ? d : d * 1.013f);
            lpL_ += lp * (yl - lpL_);
            lpR_ += lp * (yr - lpR_);
            float inL, inR;
            if (ping)
            {   // mono input into the left line, the lines feed each other
                inL = (L[i] + R[i]) * 0.5f + lpR_ * fb;
                inR = lpL_ * fb;
            }
            else
            {
                inL = L[i] + lpL_ * fb;
                inR = R[i] + lpR_ * fb;
            }
            if (tape) { inL = fxd::fastTanh(inL * 1.2f) * 0.85f; inR = fxd::fastTanh(inR * 1.2f) * 0.85f; }
            l_.push(inL);
            r_.push(inR);
            L[i] = L[i] * dryG + yl * wetG;
            R[i] = R[i] * dryG + yr * wetG;
        }
    }

private:
    float sr_ = 44100.0f;
    DelayBuf l_, r_;
    float lpL_ = 0, lpR_ = 0, curSamples_ = -1.0f, wow_ = 0;
    bool  idle_ = true;
};

// ============================================================================= reverb
enum ReverbType { rvRoom = 0, rvHall, rvPlate, rvCloud };

struct ReverbParams { int type = rvHall; float time = 2.5f, predelayMs = 10.0f, tone = 0.6f, mix = 0.0f; };

class Reverb
{
public:
    static constexpr int kLines = 8;

    void prepare(float sr)
    {
        sr_ = sr;
        const float scale = sr / 44100.0f * 1.5f;     // room for the largest size
        for (int k = 0; k < kLines; ++k) lines_[k].allocate((int)(kBase[k] * scale) + 64);
        for (int k = 0; k < 4; ++k) diff_[k].allocate((int)(kDiff[k] * scale) + 8);
        pre_.allocate((int)(0.3f * sr) + 8);
        reset();
        lastType_ = -1;
    }

    void reset()
    {
        for (DelayBuf& d : lines_) d.clear();
        for (DelayBuf& d : diff_) d.clear();
        pre_.clear();
        for (float& s : damp_) s = 0.0f;
        modPh_ = 0.0f;
    }

    void process(float* L, float* R, int n, const ReverbParams& p)
    {
        if (p.mix <= 0.0f) { if (!idle_) { reset(); idle_ = true; } return; }
        idle_ = false;
        if (p.type != lastType_ || p.time != lastTime_ || p.tone != lastTone_) configure(p);
        float dryG, wetG;
        wetDry(p.mix, dryG, wetG);
        const float preSamples = mpc::clamp(p.predelayMs, 0.0f, 250.0f) * 0.001f * sr_ + 1.0f;
        const float modInc = (p.type == rvCloud ? 0.35f : 0.8f) / sr_;
        const float modDepth = p.type == rvCloud ? 14.0f : (p.type == rvHall ? 6.0f : 0.0f);
        for (int i = 0; i < n; ++i)
        {
            pre_.push((L[i] + R[i]) * 0.5f);
            float x = pre_.read(preSamples);
            for (int k = 0; k < 4; ++k)
            {   // Schroeder all-pass diffusers
                const float dly = diff_[k].readInt(diffLen_[k]);
                const float v = x + diffG_ * dly;
                diff_[k].push(v);
                x = dly - diffG_ * v;
            }
            // read the lines (two of them modulated)
            float y[kLines];
            modPh_ += modInc; if (modPh_ >= 1.0f) modPh_ -= 1.0f;
            const float m = modDepth * fxd::fastSin01(modPh_);
            for (int k = 0; k < kLines; ++k)
            {
                float v = (k == 0) ? lines_[k].read(len_[k] + m) : (k == 5) ? lines_[k].read(len_[k] - m) : lines_[k].readInt((uint32_t)len_[k]);
                damp_[k] += dampG_ * (v - damp_[k]);
                y[k] = damp_[k] * gain_[k];
            }
            // 8x8 Hadamard (fast Walsh-Hadamard), normalised
            hadamard(y);
            for (int k = 0; k < kLines; ++k) lines_[k].push(y[k] * 0.35355339f + ((k & 1) ? -x : x) * 0.5f);
            const float wl = (damp_[0] - damp_[2] + damp_[4] - damp_[6]) * 0.6f;
            const float wr = (damp_[1] - damp_[3] + damp_[5] - damp_[7]) * 0.6f;
            L[i] = L[i] * dryG + wl * wetG;
            R[i] = R[i] * dryG + wr * wetG;
        }
    }

private:
    static constexpr float kBase[kLines] = { 1031, 1327, 1523, 1801, 2053, 2311, 2633, 2903 };
    static constexpr float kDiff[4] = { 142, 107, 379, 277 };

    void configure(const ReverbParams& p)
    {
        lastType_ = p.type; lastTime_ = p.time; lastTone_ = p.tone;
        static const float kSize[4] = { 0.42f, 1.0f, 0.68f, 1.45f };
        static const float kDiffG[4] = { 0.62f, 0.7f, 0.78f, 0.75f };
        const float size = kSize[mpc::clamp(p.type, 0, 3)] * sr_ / 44100.0f;
        diffG_ = kDiffG[mpc::clamp(p.type, 0, 3)];
        const float t60 = mpc::clamp(p.time, 0.1f, 30.0f);
        for (int k = 0; k < kLines; ++k)
        {
            len_[k] = std::floor(kBase[k] * size);
            gain_[k] = std::pow(10.0f, -3.0f * len_[k] / (t60 * sr_));
        }
        for (int k = 0; k < 4; ++k) diffLen_[k] = (uint32_t)(kDiff[k] * size) + 1;
        const float cutoff = 1000.0f * std::exp2(p.tone * 4.0f);   // 1 .. 16 kHz
        dampG_ = 1.0f - std::exp(-2.0f * fxd::kPi * mpc::clamp(cutoff, 100.0f, 0.45f * sr_) / sr_);
    }

    static void hadamard(float* v)
    {
        for (int h = 1; h < kLines; h <<= 1)
            for (int i = 0; i < kLines; i += h << 1)
                for (int j = i; j < i + h; ++j)
                {
                    const float a = v[j], b = v[j + h];
                    v[j] = a + b; v[j + h] = a - b;
                }
    }

    float sr_ = 44100.0f;
    DelayBuf lines_[kLines], diff_[4], pre_;
    float len_[kLines] = {}, gain_[kLines] = {}, damp_[kLines] = {};
    uint32_t diffLen_[4] = {};
    float diffG_ = 0.7f, dampG_ = 0.5f, modPh_ = 0.0f;
    int   lastType_ = -1;
    float lastTime_ = -1.0f, lastTone_ = -1.0f;
    bool  idle_ = true;
};

} // namespace chimera
