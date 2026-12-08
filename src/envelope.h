// envelope.h - DAHDSR envelope with an adjustable curve (Chimera phase 3).
//
// Delay → Attack → Hold → Decay → Sustain → Release. Attack, decay and release are one-pole
// segments aimed past their target (the usual analogue-style trick). Curve sets how far past:
//   Curve 0   = the SDK ADSR's shape (attack overshoot 0.3, decay/release undershoot 0.0001),
//               so patches from 0.1 / 0.2 sound the same;
//   Curve +100 = nearly linear segments;  Curve -100 = strongly exponential / snappy.
// Delay and hold are sample counters. Per sample: one multiply-add. Coefficients are recomputed
// only by set() (a few exp()/log(), at block rate when a parameter changes).
//
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cmath>
#include <cstdint>

namespace chimera {

class Envelope
{
public:
    enum class Stage { Idle = 0, Delay, Attack, Hold, Decay, Sustain, Release };

    void setSampleRate(float sr) { sr_ = sr; recompute(); }

    // times in ms, sustain 0..1, curve -1..1
    void set(float delayMs, float attackMs, float holdMs, float decayMs, float sustain, float releaseMs, float curve)
    {
        delayMs_ = delayMs; attackMs_ = attackMs; holdMs_ = holdMs; decayMs_ = decayMs;
        sustain_ = sustain < 0.0f ? 0.0f : (sustain > 1.0f ? 1.0f : sustain);
        releaseMs_ = releaseMs; curve_ = curve < -1.0f ? -1.0f : (curve > 1.0f ? 1.0f : curve);
        recompute();
    }

    void noteOn()
    {
        if (delaySamples_ > 0) { stage_ = Stage::Delay; counter_ = delaySamples_; }
        else stage_ = Stage::Attack;
    }
    void noteOff() { if (stage_ != Stage::Idle) stage_ = Stage::Release; }
    void reset()   { stage_ = Stage::Idle; level_ = 0.0f; }
    void restartAttack() { stage_ = Stage::Attack; }   // for looping (no delay)

    bool  isActive() const    { return stage_ != Stage::Idle; }
    bool  isReleasing() const { return stage_ == Stage::Release; }
    bool  isHeld() const      { return stage_ != Stage::Idle && stage_ != Stage::Release; }
    Stage stage() const       { return stage_; }
    float level() const       { return level_; }

    float process()
    {
        switch (stage_)
        {
            case Stage::Idle: break;
            case Stage::Delay:
                if (--counter_ <= 0) stage_ = Stage::Attack;
                break;
            case Stage::Attack:
                level_ = attackBase_ + level_ * attackCoef_;
                if (level_ >= 1.0f)
                {
                    level_ = 1.0f;
                    if (holdSamples_ > 0) { stage_ = Stage::Hold; counter_ = holdSamples_; }
                    else stage_ = Stage::Decay;
                }
                break;
            case Stage::Hold:
                if (--counter_ <= 0) stage_ = Stage::Decay;
                break;
            case Stage::Decay:
                level_ = decayBase_ + level_ * decayCoef_;
                if (level_ <= sustain_) { level_ = sustain_; stage_ = Stage::Sustain; }
                break;
            case Stage::Sustain:
                level_ = sustain_;
                break;
            case Stage::Release:
                level_ = releaseBase_ + level_ * releaseCoef_;
                if (level_ <= kSilence) { level_ = 0.0f; stage_ = Stage::Idle; }
                break;
        }
        return level_;
    }

private:
    static constexpr float kSilence = 0.0005f;

    float coef(float ms, float ratio) const
    {
        const float samples = ms * 0.001f * sr_;
        if (samples < 1.0f) return 0.0f;
        return std::exp(-std::log((1.0f + ratio) / ratio) / samples);
    }

    void recompute()
    {
        // curve 0 reproduces dsp::ADSR exactly
        const float attackRatio = 0.3f * std::pow(10.0f, curve_ * 1.5f);
        const float decayRatio  = 0.0001f * std::pow(10.0f, curve_ * (curve_ > 0.0f ? 4.0f : 3.0f));
        attackCoef_  = coef(attackMs_, attackRatio);
        attackBase_  = (1.0f + attackRatio) * (1.0f - attackCoef_);
        decayCoef_   = coef(decayMs_, decayRatio);
        decayBase_   = (sustain_ - decayRatio) * (1.0f - decayCoef_);
        releaseCoef_ = coef(releaseMs_, decayRatio);
        releaseBase_ = -decayRatio * (1.0f - releaseCoef_);
        delaySamples_ = (int32_t)(delayMs_ * 0.001f * sr_);
        holdSamples_  = (int32_t)(holdMs_ * 0.001f * sr_);
    }

    float sr_ = 44100.0f;
    float delayMs_ = 0.0f, attackMs_ = 5.0f, holdMs_ = 0.0f, decayMs_ = 100.0f, sustain_ = 0.8f, releaseMs_ = 100.0f, curve_ = 0.0f;
    float attackCoef_ = 0.0f, attackBase_ = 1.3f, decayCoef_ = 0.0f, decayBase_ = 0.8f, releaseCoef_ = 0.0f, releaseBase_ = 0.0f;
    int32_t delaySamples_ = 0, holdSamples_ = 0, counter_ = 0;
    Stage stage_ = Stage::Idle;
    float level_ = 0.0f;
};

} // namespace chimera
