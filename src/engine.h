// engine.h - Chimera's voice: oscillators with mutants, mixer, filters, envelopes, LFOs, mod matrix.
//
// Per voice, per sample:
//
//   OSC1 phase ─► M1 ─► M2 ─► table read (WaveScan crossfade) ─┐
//   OSC2 phase ─► M3 ─► M4 ─► table read (WaveScan crossfade) ─┤
//   OSC3 ───────────────────────────────────────────────────────┤
//   RING = OSC1 × OSC2 (after mutants) ─────────────────────────┼─ MIXER (level, F1/F2 route)
//   NOISE (white / pink) ───────────────────────────────────────┘
//   → Serial F1 → F2 | Parallel F1 + F2 | F1 only → × ENV1 → pan
//
// Mutants come in two kinds:
//   * phase warps (FM Linear, Osc Sync, PW Orig, PW Squeeze, PW Warp) bend the phase that the
//     oscillator reads its table with;
//   * combiners (Harmonic, Phase Diff, Wav Stack) mix extra reads / a sine into the signal.
// Stages run in order (M1 then M2). A warp after a combiner re-reads the table at the warped
// phase, so put warps first when chaining one of each. Wet < 100 % mixes the stage's input
// signal with its output.
//
// Everything the mod matrix touches is computed every <= 16 samples ("control tick"); levels,
// scan crossfade, mutant amounts and output gains are ramped per sample in between.

#pragma once

#include "mpc_plugin.h"
#include "dsp/math.h"
#include "dsp/svf.h"
#include "dsp/noise.h"

#include "params.h"
#include "wavetable.h"
#include "ladder.h"
#include "envelope.h"

#include <cmath>
#include <cstdint>

namespace chimera {

namespace dsp = mpc::dsp;

// ----------------------------------------------------------------------------- helpers
// 2^x, relative error < 2e-6 (0.003 cent). Control rate.
inline float fastExp2(float x)
{
    x = mpc::clamp(x, -60.0f, 60.0f);
    const float fi = std::floor(x);
    const float f = x - fi;
    const float p = 1.0f + f * (0.69314718f + f * (0.24022651f + f * (0.05550411f + f * (0.00961813f
                  + f * (0.00133336f + f * (0.00015404f + f * 0.00001525f))))));
    union { uint32_t u; float v; } b;
    b.u = (uint32_t)((int)fi + 127) << 23;
    return p * b.v;
}

constexpr float kInvPhase = 1.0f / 4294967296.0f;

inline uint32_t toPhase(float cycles01)
{
    cycles01 = mpc::clamp(cycles01, 0.0f, 0.99999994f);
    return (uint32_t)(cycles01 * 4294967296.0f);
}

// Shared 2048-point sine (FM modulator, Harmonic mutant).
struct SineTable
{
    float t[kTableSize + 1];
    SineTable()
    {
        for (int i = 0; i <= kTableSize; ++i) t[i] = (float)std::sin(2.0 * 3.14159265358979 * i / kTableSize);
    }
    static const SineTable& get() { static const SineTable s; return s; }
};

inline float sineAt(const float* t, uint32_t phase)
{
    const uint32_t i = phase >> kFracBits;
    const float frac = (float)(phase & kFracMask) * kFracScale;
    return t[i] + (t[i + 1] - t[i]) * frac;
}

// 2:1 decimator for the HQ oscillators: 31-tap half-band FIR (Blackman-windowed sinc), only the
// non-zero taps are computed (16 + centre). The taps are built once, shared.
struct HalfBandTaps
{
    static constexpr int kTaps = 31, kCentre = 15;
    float h[kTaps];
    HalfBandTaps()
    {
        double sum = 0.0, t[kTaps];
        for (int k = 0; k < kTaps; ++k)
        {
            const int n = k - kCentre;
            const double x = 0.5 * n;
            const double sinc = n == 0 ? 1.0 : std::sin(3.14159265358979 * x) / (3.14159265358979 * x);
            const double w = 0.42 - 0.5 * std::cos(2.0 * 3.14159265358979 * k / (kTaps - 1))
                           + 0.08 * std::cos(4.0 * 3.14159265358979 * k / (kTaps - 1));
            t[k] = 0.5 * sinc * w;
            sum += t[k];
        }
        for (int k = 0; k < kTaps; ++k) h[k] = (float)(t[k] / sum);
    }
    static const HalfBandTaps& get() { static const HalfBandTaps s; return s; }
};

struct HalfBand
{
    float buf[64] = {};
    int   pos = 0;
    void  reset() { for (float& b : buf) b = 0.0f; pos = 0; }
    // two input samples at 2x -> one output sample
    float process(float a, float b)
    {
        buf[pos] = a; buf[(pos + 1) & 63] = b;
        pos = (pos + 2) & 63;
        const float* h = HalfBandTaps::get().h;
        const int newest = (pos - 1) & 63;
        float y = h[HalfBandTaps::kCentre] * buf[(newest - HalfBandTaps::kCentre) & 63];
        for (int k = 0; k < HalfBandTaps::kTaps; k += 2)
            y += h[k] * buf[(newest - k) & 63];
        return y;
    }
};

// Formants for the Vowel filter: A E I O U, three bands each (Hz, gain).
struct Formant { float f[3]; float g[3]; };
constexpr Formant kVowels[5] = {
    { { 800.0f, 1150.0f, 2900.0f }, { 1.0f, 0.50f, 0.25f } },   // A
    { { 400.0f, 1600.0f, 2700.0f }, { 1.0f, 0.40f, 0.25f } },   // E
    { { 280.0f, 2250.0f, 2900.0f }, { 1.0f, 0.30f, 0.25f } },   // I
    { { 450.0f,  800.0f, 2830.0f }, { 1.0f, 0.60f, 0.10f } },   // O
    { { 325.0f,  700.0f, 2530.0f }, { 1.0f, 0.30f, 0.08f } },   // U
};

// ----------------------------------------------------------------------------- block snapshot
struct Patch
{
    int   voices = 8, mode = kPoly;
    float glideMs = 0.0f, spread = 0.0f;
    struct Osc { int wave[kSlots]; int slots; float scan; float semis; } osc[2];
    int   o3wave = 0;
    float o3semis = 0.0f;
    float level[5] = {}, route[5] = {};          // OSC1, OSC2, OSC3, Ring, Noise
    int   noiseType = kWhite;
    int   f1type = kLadder, routing = kF1Only;
    float f1cut = 1000.0f, f1res = 0.0f, f1drive = 0.0f, f1env = 0.0f, f1key = 0.0f;
    float f2morph = 0.0f, f2cut = 1000.0f, f2res = 0.0f, f2env = 0.0f, f2key = 0.0f;
    float ampVel = 0.5f;
    struct Lfo { int shape; float hz; bool trig; } lfo[kNumLfos];
    bool  envLoop[kNumEnvs] = {};
    bool  envUsed[kNumEnvs] = { true, true, true, true };   // unused envelopes are not run
    bool  hq = false;                                        // oscillators at 2x
    struct Mut { int mode, src; float depth, ratio, wet; } mut[kNumMutants];
    float macro[kNumMacros] = {};
    struct Slot { int src, dst; float amt; } slot[kModSlots];
    int   numActiveSlots = 0;
    // performance state
    float bendSemis = 0.0f, bendNorm = 0.0f, wheel = 0.0f, chanAT = 0.0f;
};

// ----------------------------------------------------------------------------- voice
struct Voice
{
    // One mutant stage.
    struct Stage
    {
        int      mode = mOff, src = msSine;
        float    a = 0.0f, aStep = 0.0f;           // main amount, ramped (meaning depends on mode)
        float    w = 1.0f, wStep = 0.0f;           // wet, ramped
        float    inv1 = 1.0f, inv2 = 1.0f;         // PW Orig slopes
        uint32_t h = 1;                            // Harmonic: harmonic number
        bool     harmOk = true;                    // Harmonic: below Nyquist
        uint32_t modPh = 0, modInc = 0;            // FM: sine modulator
        int      nStack = 1;                       // Wav Stack: copies
        uint32_t stOfs[kMaxStack] = {};
        int32_t  stInc[kMaxStack] = {};
        float    stNorm = 1.0f;
        bool     needDry = false;
        bool     fresh = true;                     // snap amounts on the next tick
    };

    // note state
    int      note = -1;
    float    vel = 0.0f, curNote = 60.0f, targetNote = 60.0f, rnd = 0.0f, polyAT = 0.0f, panOffset = 0.0f;
    uint32_t order = 0;
    bool     sustained = false;

    // oscillators
    uint32_t ph[3] = {0, 0, 0}, inc[3] = {0, 0, 0};
    const int16_t* tA[2] = {nullptr, nullptr};
    const int16_t* tB[2] = {nullptr, nullptr};
    const int16_t* t3 = nullptr;
    int      scanSlot[2] = {-1, -1};
    float    xf[2] = {0, 0}, xfStep[2] = {0, 0};
    Stage    st[2][2];                             // [osc][stage]
    float    lastOut[3] = {0, 0, 0};               // previous sample, for FM sources
    bool     needOsc[3] = {true, false, false};
    bool     needNoise = false;
    float    pink[3] = {0, 0, 0};
    int      noiseType = kWhite;

    // mixer and output (ramped)
    float lvl[5] = {}, lvlStep[5] = {};
    float route[5] = {};
    float gL = 0.0f, gR = 0.0f, gLStep = 0.0f, gRStep = 0.0f;

    // filters
    Ladder   ladder;
    dsp::SVF svf1, svf2, vowel[3];
    float    f1drive = 1.0f, morph = 0.0f, vowelK = 1.0f, vowelG[3] = {1, 0, 0};

    // envelopes and LFOs
    Envelope env[kNumEnvs];

    // HQ: oscillators at 2x, decimated before the filters
    int      oversample = 1;
    HalfBand hbSum, hbF2;
    float lfoPh[kNumLfos] = {}, lfoHeld[kNumLfos] = {}, lfoPrev[kNumLfos] = {};
    dsp::Xorshift32 rng;

    bool active() const { return env[0].isActive(); }

    void prepare(float sr)
    {
        ladder.setSampleRate(sr);
        svf1.setSampleRate(sr);
        svf2.setSampleRate(sr);
        for (dsp::SVF& v : vowel) v.setSampleRate(sr);
        for (Envelope& e : env) e.setSampleRate(sr);
    }

    void clear()
    {
        note = -1; sustained = false; polyAT = 0.0f;
        for (Envelope& e : env) e.reset();
        hbSum.reset(); hbF2.reset();
        resetFilters();
        for (int i = 0; i < 5; ++i) { lvl[i] = 0.0f; lvlStep[i] = 0.0f; }
        gL = gR = gLStep = gRStep = 0.0f;
        scanSlot[0] = scanSlot[1] = -1;
        tA[0] = tA[1] = tB[0] = tB[1] = t3 = nullptr;
        for (auto& o : st) for (Stage& s : o) s = Stage();
        lastOut[0] = lastOut[1] = lastOut[2] = 0.0f;
    }

    void resetFilters()
    {
        ladder.reset(); svf1.reset(); svf2.reset();
        for (dsp::SVF& v : vowel) v.reset();
        pink[0] = pink[1] = pink[2] = 0.0f;
    }

    // Called on a fresh note (not on legato changes).
    void startStages()
    {
        for (auto& o : st)
            for (Stage& s : o)
            {
                s.fresh = true;
                for (int k = 0; k < kMaxStack; ++k) s.stOfs[k] = rng.next();   // free-phase stack copies
            }
    }

    void gateOn()  { for (Envelope& e : env) e.noteOn(); }
    void gateOff() { for (Envelope& e : env) e.noteOff(); }

    static float lfoShape(int shape, float ph, float held, float prev)
    {
        switch (shape)
        {
            case kSine:   return dsp::fastSin01(ph);
            case kTri:    return ph < 0.5f ? 4.0f * ph - 1.0f : 3.0f - 4.0f * ph;
            case kSaw:    return 2.0f * ph - 1.0f;
            case kSquare: return ph < 0.5f ? 1.0f : -1.0f;
            case kSH:     return held;
            default:    { const float s = ph * ph * (3.0f - 2.0f * ph); return prev + (held - prev) * s; }
        }
    }

    // ------------------------------------------------------------------ control tick
    void control(const Patch& P, const WaveBank& bank, float sr, int len)
    {
        const float invLen = 1.0f / (float)len;

        // glide
        if (curNote != targetNote)
        {
            if (P.glideMs <= 0.0f) curNote = targetNote;
            else
            {
                const float c = 1.0f - std::exp(-(float)len / (P.glideMs * 0.001f * sr));
                curNote += (targetNote - curNote) * c;
                if (std::fabs(targetNote - curNote) < 0.001f) curNote = targetNote;
            }
        }

        // looping envelopes (Env 3 / Env 4): back to attack when the sustain stage is reached
        for (int e = 2; e < kNumEnvs; ++e)
            if (P.envLoop[e] && env[e].stage() == Envelope::Stage::Sustain) env[e].restartAttack();

        // sources
        float src[kNumSrc];
        src[sOff]   = 0.0f;
        src[sEnv1]  = env[0].level();
        src[sEnv2]  = env[1].level();
        src[sEnv3]  = env[2].level();
        src[sEnv4]  = env[3].level();
        src[sLfo1]  = lfoShape(P.lfo[0].shape, lfoPh[0], lfoHeld[0], lfoPrev[0]);
        src[sLfo2]  = lfoShape(P.lfo[1].shape, lfoPh[1], lfoHeld[1], lfoPrev[1]);
        src[sLfo3]  = lfoShape(P.lfo[2].shape, lfoPh[2], lfoHeld[2], lfoPrev[2]);
        src[sLfo4]  = lfoShape(P.lfo[3].shape, lfoPh[3], lfoHeld[3], lfoPrev[3]);
        src[sVel]   = vel;
        src[sWheel] = P.wheel;
        src[sAT]    = polyAT > P.chanAT ? polyAT : P.chanAT;
        src[sKey]   = (curNote - 60.0f) * (1.0f / 60.0f);
        src[sRand]  = rnd;
        src[sBend]  = P.bendNorm;
        for (int m = 0; m < kNumMacros; ++m) src[sMacro1 + m] = P.macro[m];

        float mod[kNumDst] = {};
        for (int s = 0; s < P.numActiveSlots; ++s)
            mod[P.slot[s].dst] += src[P.slot[s].src] * P.slot[s].amt;

        // LFOs advance with their (modulated) rate
        for (int l = 0; l < kNumLfos; ++l)
        {
            const float rm = mod[lfoRateDst(l)];
            const float hz = P.lfo[l].hz * (rm != 0.0f ? fastExp2(rm * kLfoRateModOct) : 1.0f);
            float p = lfoPh[l] + hz * (float)len / sr;
            if (p >= 1.0f)
            {
                p -= std::floor(p);
                lfoPrev[l] = lfoHeld[l];
                lfoHeld[l] = rng.nextBipolar();
            }
            lfoPh[l] = p;
        }

        // HQ: the oscillators run at 2x; every per-(sub)sample increment below is scaled by invOs
        if (oversample != (P.hq ? 2 : 1)) { oversample = P.hq ? 2 : 1; hbSum.reset(); hbF2.reset(); }
        const float invOs = 1.0f / (float)oversample;

        // pitch
        const float base = curNote + P.bendSemis + mod[dPitch] * kPitchModSemis;
        const float notes[3] = { base + P.osc[0].semis + mod[dO1Pitch] * kPitchModSemis,
                                 base + P.osc[1].semis + mod[dO2Pitch] * kPitchModSemis,
                                 base + P.o3semis      + mod[dO3Pitch] * kPitchModSemis };
        float cps[3];
        for (int o = 0; o < 3; ++o)
        {
            cps[o] = mpc::clamp(440.0f * fastExp2((notes[o] - 69.0f) * (1.0f / 12.0f)) / sr, 0.0f, 0.49f);
            inc[o] = (uint32_t)(cps[o] * invOs * 4294967296.0f);
        }

        // mixer levels (needed below to decide which oscillators run)
        float lvlTarget[5];
        for (int o = 0; o < 3; ++o) lvlTarget[o] = mpc::clamp(P.level[o] + mod[dO1Lvl + o], 0.0f, 1.0f);
        lvlTarget[3] = mpc::clamp(P.level[3] + mod[dRingLvl], 0.0f, 1.0f);
        lvlTarget[4] = mpc::clamp(P.level[4] + mod[dNoiseLvl], 0.0f, 1.0f);
        for (int i = 0; i < 5; ++i)
        {
            lvlStep[i] = (lvlTarget[i] - lvl[i]) * invLen;
            route[i] = P.route[i];
        }
        auto heard = [&](int i) { return lvlTarget[i] > 0.0f || lvl[i] > 0.0f; };
        needOsc[0] = heard(0) || heard(3);
        needOsc[1] = heard(1) || heard(3);
        needOsc[2] = heard(2);
        needNoise = heard(4);
        noiseType = P.noiseType;

        // mutants (M1, M2 on OSC1; M3, M4 on OSC2); they also decide the mip level
        float mipMult[2] = { 1.0f, 1.0f };
        for (int o = 0; o < 2; ++o)
            for (int s = 0; s < 2; ++s)
            {
                const int m = 2 * o + s;
                const Patch::Mut& M = P.mut[m];
                Stage& S = st[o][s];
                if (S.mode != M.mode) S.fresh = true;
                S.mode = M.mode;
                S.src = M.src;
                if (S.mode == mOff) continue;
                if (needOsc[o])
                {
                    if (S.mode == mFM && S.src >= msOsc1 && S.src <= msOsc3) needOsc[S.src - msOsc1] = true;
                    if (S.mode == mFM && S.src == msNoise) needNoise = true;
                }
                const float depth = mpc::clamp(M.depth + mod[dM1Depth + m], 0.0f, 1.0f);
                const float wet   = mpc::clamp(M.wet + mod[dM1Wet + m], 0.0f, 1.0f);
                float target = 0.0f;
                switch (S.mode)
                {
                    case mFM:
                    {
                        target = depth * 1.5f;                         // index in cycles of phase
                        const float r = S.src == msSine ? M.ratio : (S.src == msNoise ? 4.0f : 1.0f);
                        S.modInc = (uint32_t)(mpc::clamp(cps[o] * M.ratio * invOs, 0.0f, 0.49f) * 4294967296.0f);
                        mipMult[o] *= 1.0f + 2.0f * target * r;
                        break;
                    }
                    case mSync:
                        target = M.ratio * fastExp2(depth * 3.0f);    // slave ratio: Ratio .. 8 × Ratio
                        mipMult[o] *= target;
                        break;
                    case mPWOrig:
                    {
                        const float w = 0.5f - 0.48f * depth;
                        target = w;
                        S.inv1 = 0.5f / w;
                        S.inv2 = 0.5f / (1.0f - w);
                        mipMult[o] *= S.inv1;
                        break;
                    }
                    case mPWSqueeze:
                        target = 1.0f / (1.0f - 0.95f * depth);
                        mipMult[o] *= target;
                        break;
                    case mPWWarp:
                        target = 1.0f + 15.0f * depth;
                        mipMult[o] *= target;
                        break;
                    case mHarmonic:
                    {
                        target = depth;
                        S.h = (uint32_t)mpc::clamp((int)std::lround(M.ratio), 1, 16);
                        S.harmOk = (float)S.h * cps[o] * invOs < 0.45f;
                        break;
                    }
                    case mPhaseDiff:
                        target = depth;
                        break;
                    case mStack:
                    {
                        target = depth;
                        const int n = mpc::clamp((int)std::lround(M.ratio), 2, kMaxStack);
                        S.nStack = n;
                        const float spread = depth * 60.0f;            // cents at the outermost copy
                        const int half = n / 2;
                        for (int k = 1; k < n; ++k)
                        {
                            const float c = spread * (float)((k + 1) / 2) / (float)half * ((k & 1) ? 1.0f : -1.0f);
                            const float ratio = fastExp2(c * (1.0f / 1200.0f)) - 1.0f;
                            S.stInc[k] = (int32_t)(cps[o] * invOs * ratio * 4294967296.0f);
                        }
                        S.stNorm = 1.0f / std::sqrt((float)n);
                        break;
                    }
                    default: break;
                }
                if (S.fresh)
                {
                    S.a = target; S.aStep = 0.0f;
                    S.w = wet;    S.wStep = 0.0f;
                    S.fresh = false;
                }
                else
                {
                    S.aStep = (target - S.a) * invLen * invOs;
                    S.wStep = (wet - S.w) * invLen * invOs;
                }
                S.needDry = wet < 0.999f || S.w < 0.999f;
            }

        // wavescan tables
        for (int o = 0; o < 2; ++o)
        {
            const int mip = mipForIncrement(mpc::clamp(cps[o] * invOs * mpc::clamp(mipMult[o], 1.0f, 512.0f), 0.0f, 1.0f));
            const Patch::Osc& O = P.osc[o];
            const float pos = mpc::clamp(O.scan + mod[dO1Scan + o], 0.0f, 1.0f) * (float)(O.slots - 1);
            int a = (int)pos;
            if (a > O.slots - 1) a = O.slots - 1;
            const int b = a + 1 < O.slots ? a + 1 : a;
            const float frac = pos - (float)a;
            const int16_t* na = bank.table(O.wave[a], mip);
            const int16_t* nb = bank.table(O.wave[b], mip);
            if (a == scanSlot[o] && na == tA[o] && nb == tB[o])
                xfStep[o] = (frac - xf[o]) * invLen * invOs;
            else
            {
                xf[o] = frac;
                xfStep[o] = 0.0f;
            }
            tA[o] = na; tB[o] = nb; scanSlot[o] = a;
        }
        t3 = bank.table(P.o3wave, mipForIncrement(cps[2] * invOs));

        // filters
        const float keyOff = curNote - 60.0f;
        const float e2 = env[1].level();
        {
            const float semis = P.f1key * keyOff + P.f1env * e2 * kEnvCutoffSemis + mod[dF1Cut] * kCutoffModSemis;
            const float cut = P.f1cut * fastExp2(semis * (1.0f / 12.0f));
            const float res = mpc::clamp(P.f1res + mod[dF1Res], 0.0f, 1.0f);
            f1drive = 1.0f + 4.0f * mpc::clamp(P.f1drive + mod[dF1Drive], 0.0f, 1.0f);
            if (P.f1type == kLadder) ladder.set(cut, res);
            else if (P.f1type == kVowel) setVowel(cut, res);
            else { svf1.set(cut, res); svf1.setDrive(f1drive); }
        }
        if (P.routing != kF1Only)
        {
            const float semis = P.f2key * keyOff + P.f2env * e2 * kEnvCutoffSemis + mod[dF2Cut] * kCutoffModSemis;
            const float cut = P.f2cut * fastExp2(semis * (1.0f / 12.0f));
            svf2.set(cut, mpc::clamp(P.f2res + mod[dF2Res], 0.0f, 1.0f));
            morph = mpc::clamp(P.f2morph + mod[dF2Morph], 0.0f, 1.0f);
        }

        // amp and pan (equal power: cos / sin over a quarter turn)
        const float velGain = 1.0f - P.ampVel * (1.0f - vel);
        const float amp = mpc::clamp(1.0f + mod[dAmp], 0.0f, 2.0f) * velGain;
        const float t = (mpc::clamp(panOffset + mod[dPan], -1.0f, 1.0f) + 1.0f) * 0.125f;
        const float pl = dsp::fastSin01(t + 0.25f), pr = dsp::fastSin01(t);
        gLStep = (pl * amp - gL) * invLen;
        gRStep = (pr * amp - gR) * invLen;
    }

    // Vowel filter: the cutoff (with its envelope and modulation) moves through A-E-I-O-U,
    // 80 Hz = A ... 8 kHz = U; resonance narrows the formants.
    void setVowel(float cutoffHz, float res)
    {
        const float t = mpc::clamp(std::log2(mpc::clamp(cutoffHz, 80.0f, 8000.0f) / 80.0f) * (1.0f / 6.643856f), 0.0f, 1.0f);
        const float pos = t * 4.0f;
        const int i = mpc::clamp((int)pos, 0, 3);
        const float fr = pos - (float)i;
        const float r = 0.55f + 0.43f * res;
        vowelK = 2.0f - 1.98f * r;
        for (int b = 0; b < 3; ++b)
        {
            const float f = kVowels[i].f[b] + (kVowels[i + 1].f[b] - kVowels[i].f[b]) * fr;
            vowelG[b] = kVowels[i].g[b] + (kVowels[i + 1].g[b] - kVowels[i].g[b]) * fr;
            vowel[b].set(f, r);
        }
    }

    // ------------------------------------------------------------------ per-sample oscillator
    // One wavescan oscillator through its two mutant stages. Returns -1..1 (roughly).
    float runOsc(int o, uint32_t p, const int16_t* ta, const int16_t* tb, bool fade, float xfv,
                 float noise, const float* sine)
    {
        auto R = [&](uint32_t q) -> float {
            float s = readTable(ta, q);
            if (fade) s += (readTable(tb, q) - s) * xfv;
            return s * kInt16ToFloat;
        };
        float x = 0.0f;
        bool haveX = false;
        for (int s = 0; s < 2; ++s)
        {
            Stage& S = st[o][s];
            if (S.mode == mOff) continue;
            float dry = 0.0f;
            if (S.needDry) dry = haveX ? x : R(p);
            switch (S.mode)
            {
                case mFM:
                {
                    float m;
                    switch (S.src)
                    {
                        case msSine:  m = sineAt(sine, S.modPh); S.modPh += S.modInc; break;
                        case msOsc1:  m = lastOut[0]; break;
                        case msOsc2:  m = lastOut[1]; break;
                        case msOsc3:  m = lastOut[2]; break;
                        default:      m = noise; break;
                    }
                    p += (uint32_t)(int64_t)(m * S.a * 4294967296.0f);
                    haveX = false;
                    break;
                }
                case mSync:
                    p = (uint32_t)(((uint64_t)p * (uint64_t)(S.a * 65536.0f)) >> 16);
                    haveX = false;
                    break;
                case mPWOrig:
                {
                    const float f = (float)p * kInvPhase;
                    p = toPhase(f < S.a ? f * S.inv1 : 0.5f + (f - S.a) * S.inv2);
                    haveX = false;
                    break;
                }
                case mPWSqueeze:
                {
                    const float g = (float)p * kInvPhase * S.a;
                    p = g >= 1.0f ? 0u : toPhase(g);
                    haveX = false;
                    break;
                }
                case mPWWarp:
                {
                    const float f = (float)p * kInvPhase;
                    p = toPhase(f / (f + S.a * (1.0f - f)));
                    haveX = false;
                    break;
                }
                case mHarmonic:
                {
                    const float xin = haveX ? x : R(p);
                    x = S.harmOk ? xin + S.a * sineAt(sine, p * S.h) : xin;
                    haveX = true;
                    break;
                }
                case mPhaseDiff:
                {
                    const float xin = haveX ? x : R(p);
                    x = (xin - R(p + (uint32_t)(S.a * 4294967040.0f))) * 0.6f;
                    haveX = true;
                    break;
                }
                case mStack:
                {
                    float sum = haveX ? x : R(p);
                    for (int k = 1; k < S.nStack; ++k)
                    {
                        sum += R(p + S.stOfs[k]);
                        S.stOfs[k] += (uint32_t)S.stInc[k];
                    }
                    x = sum * S.stNorm;
                    haveX = true;
                    break;
                }
                default: break;
            }
            if (S.needDry)
            {
                const float wv = haveX ? x : R(p);
                x = dry + (wv - dry) * S.w;
                haveX = true;
            }
            S.a += S.aStep;
            S.w += S.wStep;
        }
        return haveX ? x : R(p);
    }

    // ------------------------------------------------------------------ render
    void render(const Patch& P, float* L, float* R, int len)
    {
        const float* sine = SineTable::get().t;
        const int routing = P.routing, f1type = P.f1type;
        const dsp::SVF::Mode svfMode = f1type == kBP12 ? dsp::SVF::Mode::Bandpass
                                     : f1type == kHP12 ? dsp::SVF::Mode::Highpass
                                     : f1type == kNotch ? dsp::SVF::Mode::Notch
                                     : dsp::SVF::Mode::Lowpass;
        const float m = morph;
        const bool fade0 = tA[0] != tB[0] && (xf[0] != 0.0f || xfStep[0] != 0.0f);
        const bool fade1 = tA[1] != tB[1] && (xf[1] != 0.0f || xfStep[1] != 0.0f);
        const bool n0 = needOsc[0], n1 = needOsc[1], n2 = needOsc[2], nn = needNoise;
        const bool pinkNoise = noiseType == kPink;
        const bool plain0 = st[0][0].mode == mOff && st[0][1].mode == mOff;
        const bool plain1 = st[1][0].mode == mOff && st[1][1].mode == mOff;
        const bool runE2 = P.envUsed[1], runE3 = P.envUsed[2], runE4 = P.envUsed[3];
        const bool parallel = routing == kParallel;
        const bool hq = oversample == 2;

        // One oscillator (sub)sample: OSC 1-3 after the mutants; advances the phases.
        auto tick = [&](float nz, float& o1, float& o2, float& o3) {
            o1 = o2 = o3 = 0.0f;
            if (n0)
            {
                if (plain0)
                {
                    const float sa = readTable(tA[0], ph[0]);
                    o1 = (fade0 ? sa + (readTable(tB[0], ph[0]) - sa) * xf[0] : sa) * kInt16ToFloat;
                }
                else o1 = runOsc(0, ph[0], tA[0], tB[0], fade0, xf[0], nz, sine);
            }
            if (n1)
            {
                if (plain1)
                {
                    const float sa = readTable(tA[1], ph[1]);
                    o2 = (fade1 ? sa + (readTable(tB[1], ph[1]) - sa) * xf[1] : sa) * kInt16ToFloat;
                }
                else o2 = runOsc(1, ph[1], tA[1], tB[1], fade1, xf[1], nz, sine);
            }
            if (n2) o3 = readTable(t3, ph[2]) * kInt16ToFloat;
            lastOut[0] = o1; lastOut[1] = o2; lastOut[2] = o3;
            ph[0] += inc[0]; ph[1] += inc[1]; ph[2] += inc[2];
            xf[0] += xfStep[0]; xf[1] += xfStep[1];
        };

        for (int i = 0; i < len; ++i)
        {
            float nz = 0.0f;
            if (nn)
            {
                const float w = rng.nextBipolar();
                if (pinkNoise)
                {   // Paul Kellet's economy pink filter
                    pink[0] = 0.99765f * pink[0] + w * 0.0990460f;
                    pink[1] = 0.96300f * pink[1] + w * 0.2965164f;
                    pink[2] = 0.57000f * pink[2] + w * 1.0526913f;
                    nz = (pink[0] + pink[1] + pink[2] + w * 0.1848f) * 0.3f;
                }
                else nz = w;
            }

            // oscillator part of the mix (and of the F2 send), at 1x or 2x
            float oscSum, oscF2 = 0.0f;
            {
                float o1, o2, o3;
                tick(nz, o1, o2, o3);
                float a0 = o1 * lvl[0], a1 = o2 * lvl[1], a2 = o3 * lvl[2], a3 = o1 * o2 * lvl[3];
                oscSum = a0 + a1 + a2 + a3;
                if (parallel) oscF2 = a0 * route[0] + a1 * route[1] + a2 * route[2] + a3 * route[3];
                if (hq)
                {
                    tick(nz, o1, o2, o3);
                    a0 = o1 * lvl[0]; a1 = o2 * lvl[1]; a2 = o3 * lvl[2]; a3 = o1 * o2 * lvl[3];
                    oscSum = hbSum.process(oscSum, a0 + a1 + a2 + a3);
                    if (parallel)
                        oscF2 = hbF2.process(oscF2, a0 * route[0] + a1 * route[1] + a2 * route[2] + a3 * route[3]);
                }
            }
            const float vn = nz * lvl[4];
            lvl[0] += lvlStep[0]; lvl[1] += lvlStep[1]; lvl[2] += lvlStep[2];
            lvl[3] += lvlStep[3]; lvl[4] += lvlStep[4];
            const float sum = (oscSum + vn) * 0.5f;

            float y;
            if (parallel)
            {
                const float toF2 = (oscF2 + vn * route[4]) * 0.5f;
                y = filter1(sum - toF2, f1type, svfMode) + filter2(toF2, m);
            }
            else
            {
                y = filter1(sum, f1type, svfMode);
                if (routing == kSerial) y = filter2(y, m);
            }

            const float e = env[0].process();
            if (runE2) env[1].process();
            if (runE3) env[2].process();
            if (runE4) env[3].process();
            y *= e;
            L[i] += y * gL;
            R[i] += y * gR;
            gL += gLStep; gR += gRStep;
        }
    }

    float filter1(float x, int type, dsp::SVF::Mode mode)
    {
        if (type == kLadder) return ladder.process(x, f1drive);
        if (type == kVowel)
        {
            const float d = f1drive > 1.0f ? dsp::fastTanh(x * f1drive) : x;
            float lp, bp, hp, y = 0.0f;
            for (int b = 0; b < 3; ++b)
            {
                vowel[b].processAll(d, lp, bp, hp);
                y += vowelG[b] * bp;
            }
            return y * vowelK * 1.6f;
        }
        return svf1.process(x, mode);
    }

    float filter2(float x, float m)
    {
        float lp, bp, hp;
        svf2.processAll(x, lp, bp, hp);
        return m < 0.5f ? lp + (bp - lp) * (2.0f * m) : bp + (hp - bp) * (2.0f * m - 1.0f);
    }
};

} // namespace chimera
