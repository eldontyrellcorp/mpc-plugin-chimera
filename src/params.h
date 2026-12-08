// params.h - Chimera's parameter indices, choice lists and modulation scaling.
//
// The parameter order is the index the MPC sees and must never change: phase 1 is indices 0..91,
// phase 2 is appended from 92, phase 3 from 167. Choice lists may only grow at the end (projects save the choice
// index as a plain value).

#pragma once

#include <string>
#include <vector>

namespace chimera {

constexpr int kMaxVoices   = 8;
constexpr int kSlots       = 8;     // wave slots per wavescan oscillator
constexpr int kModSlots    = 16;    // 8 in phase 1 + 8 in phase 2
constexpr int kNumLfos     = 4;
constexpr int kNumEnvs     = 4;
constexpr int kNumMacros   = 8;
constexpr int kNumMutants  = 4;     // M1, M2 on OSC 1; M3, M4 on OSC 2
constexpr int kControlLen  = 16;    // samples per control tick (maximum)

#if defined(__arm__) && !defined(__aarch64__)
constexpr int kMaxStack = 4;        // Wav Stack copies on 32-bit MPCs (Cortex-A17)
#else
constexpr int kMaxStack = 6;
#endif

enum ParamIndex
{
    // ---------------------------------------------------------------- phase 1 (0..91)
    kVolume = 0,                                   // dB (parameter 0: harmless when nudged)
    kVoices, kVoiceMode, kGlide, kBendRange, kSpread,
    kO1Wave1, kO1Slots = kO1Wave1 + kSlots, kO1Scan, kO1Coarse, kO1Fine,
    kO2Wave1, kO2Slots = kO2Wave1 + kSlots, kO2Scan, kO2Coarse, kO2Fine,
    kO3Wave, kO3Coarse, kO3Fine,
    kO1Level, kO2Level, kO3Level, kO1Route, kO2Route, kO3Route,
    kF1Type, kF1Cutoff, kF1Res, kF1Drive, kF1Env, kF1Key,
    kF2Morph, kF2Cutoff, kF2Res, kF2Env, kF2Key, kRouting,
    kE1Attack, kE1Decay, kE1Sustain, kE1Release, kAmpVel,
    kE2Attack, kE2Decay, kE2Sustain, kE2Release,
    kL1Shape, kL1Rate, kL1Sync, kL1Trig,           // LFO 2 follows at +4
    kL2Shape, kL2Rate, kL2Sync, kL2Trig,
    kModFirst,                                     // slots 1-8: src, dst, amount
    kPhase1End = kModFirst + 3 * 8,                // 92

    // ---------------------------------------------------------------- phase 2 (92..166)
    kMutFirst = kPhase1End,                        // 4 × { mode, depth, ratio, source, wet }
    kRingLevel = kMutFirst + 5 * kNumMutants, kRingRoute, kNoiseLevel, kNoiseRoute, kNoiseType,
    kE3Attack, kE3Decay, kE3Sustain, kE3Release, kE3Loop,
    kE4Attack, kE4Decay, kE4Sustain, kE4Release, kE4Loop,
    kL3Shape, kL3Rate, kL3Sync, kL3Trig,
    kL4Shape, kL4Rate, kL4Sync, kL4Trig,
    kMacro1,
    kMod9First = kMacro1 + kNumMacros,             // slots 9-16
    kPhase2End = kMod9First + 3 * 8,               // 167

    // ---------------------------------------------------------------- phase 3 (167..209)
    kEnvExtFirst = kPhase2End,                     // 4 envelopes × { delay, hold, curve }
    kPreType = kEnvExtFirst + 3 * kNumEnvs, kPreRate, kPreDepth, kPreAmount, kPreTone, kPreMix,
    kPostType, kPostRate, kPostDepth, kPostAmount, kPostTone, kPostMix,
    kDlyType, kDlyTime, kDlySync, kDlyFdbk, kDlyTone, kDlyMix,
    kRevType, kRevTime, kRevPredelay, kRevTone, kRevMix,
    kArpOn, kArpMode, kArpDiv, kArpOct, kArpGate, kArpSwing, kArpHold,
    kHQ,
    kNumParams                                     // 210
};
static_assert(kPhase1End == 92, "phase 1 parameter indices must not move");
static_assert(kPhase2End == 167, "phase 2 parameter indices must not move");
static_assert(kNumParams == 210, "phase 3 parameter count");

enum EnvExtField { kEnvDelay = 0, kEnvHold, kEnvCurve };
inline int envExtParam(int e, int field) { return kEnvExtFirst + 3 * e + field; }

enum MutField { kMutMode = 0, kMutDepth, kMutRatio, kMutSource, kMutWet };
inline int mutParam(int m, int field) { return kMutFirst + 5 * m + field; }
inline int lfoParam(int l) { return l < 2 ? kL1Shape + 4 * l : kL3Shape + 4 * (l - 2); }
inline int modParam(int s) { return s < 8 ? kModFirst + 3 * s : kMod9First + 3 * (s - 8); }

enum VoiceMode { kPoly = 0, kMono, kLegato };
enum Routing   { kSerial = 0, kParallel, kF1Only };
enum F1Type    { kLadder = 0, kLP12, kBP12, kHP12, kNotch, kVowel };
enum LfoShape  { kSine = 0, kTri, kSaw, kSquare, kSH, kSmooth };
enum NoiseType { kWhite = 0, kPink };

enum MutMode { mOff = 0, mFM, mSync, mPWOrig, mPWSqueeze, mPWWarp, mHarmonic, mPhaseDiff, mStack, kNumMutModes };
enum MutSrc  { msSine = 0, msOsc1, msOsc2, msOsc3, msNoise };

enum ModSrc
{
    sOff = 0, sEnv1, sEnv2, sLfo1, sLfo2, sVel, sWheel, sAT, sKey, sRand, sBend,   // phase 1
    sEnv3, sEnv4, sLfo3, sLfo4,                                                    // phase 2
    sMacro1, sMacro2, sMacro3, sMacro4, sMacro5, sMacro6, sMacro7, sMacro8,
    kNumSrc
};

enum ModDst
{
    dOff = 0, dPitch, dO1Pitch, dO2Pitch, dO3Pitch, dO1Scan, dO2Scan, dO1Lvl, dO2Lvl, dO3Lvl,
    dF1Cut, dF1Res, dF1Drive, dF2Cut, dF2Res, dF2Morph, dAmp, dPan, dL1Rate, dL2Rate,     // phase 1
    dM1Depth, dM2Depth, dM3Depth, dM4Depth, dM1Wet, dM2Wet, dM3Wet, dM4Wet,
    dRingLvl, dNoiseLvl, dL3Rate, dL4Rate,                                                // phase 2
    dPreDepth, dPreMix, dPostDepth, dPostMix, dDlyFdbk, dDlyMix, dRevMix, dRevTone,       // phase 3 (global)
    kNumDst
};
// FX destinations act on the shared effects, not on a voice: only global sources reach them
// (Mod Wheel, channel Aftertouch, Bend, Macros). Per-voice sources there are ignored.
constexpr int kFirstGlobalDst = dPreDepth;

inline int lfoRateDst(int l) { return l < 2 ? dL1Rate + l : dL3Rate + (l - 2); }

inline const std::vector<std::string>& srcNames()
{
    static const std::vector<std::string> v = {
        "Off", "Amp Env", "Env 2", "LFO 1", "LFO 2", "Velocity", "Mod Wheel", "Aftertouch", "Key Track",
        "Random", "Bend", "Env 3", "Env 4", "LFO 3", "LFO 4",
        "Macro 1", "Macro 2", "Macro 3", "Macro 4", "Macro 5", "Macro 6", "Macro 7", "Macro 8" };
    return v;
}

inline const std::vector<std::string>& dstNames()
{
    static const std::vector<std::string> v = {
        "Off", "Pitch", "O1 Pitch", "O2 Pitch", "O3 Pitch", "O1 Scan", "O2 Scan", "O1 Level", "O2 Level",
        "O3 Level", "F1 Cutoff", "F1 Reso", "F1 Drive", "F2 Cutoff", "F2 Reso", "F2 Morph", "Amp", "Pan",
        "LFO1 Rate", "LFO2 Rate",
        "M1 Depth", "M2 Depth", "M3 Depth", "M4 Depth", "M1 Wet", "M2 Wet", "M3 Wet", "M4 Wet",
        "Ring Level", "Noise Level", "LFO3 Rate", "LFO4 Rate",
        "PreFX Depth", "PreFX Mix", "PostFX Depth", "PostFX Mix", "Dly Fdbk", "Dly Mix", "Rev Mix", "Rev Tone" };
    return v;
}

inline const std::vector<std::string>& fxTypeNames()
{
    static const std::vector<std::string> v = { "Off", "Chorus", "Ensemble", "Flanger", "Phaser", "Tremolo",
                                                "Distortion", "Lo-Fi" };
    return v;
}

// Delay sync divisions in quarter notes ("Free" = use the Time knob).
inline const std::vector<std::string>& delaySyncNames()
{
    static const std::vector<std::string> v = { "Free", "1/32", "1/16T", "1/16", "1/16.", "1/8T", "1/8", "1/8.",
                                                "1/4T", "1/4", "1/4.", "1/2", "1 Bar" };
    return v;
}
constexpr float kDelaySyncBeats[] = { 0.0f, 0.125f, 1.0f / 6.0f, 0.25f, 0.375f, 1.0f / 3.0f, 0.5f, 0.75f,
                                      2.0f / 3.0f, 1.0f, 1.5f, 2.0f, 4.0f };

inline const std::vector<std::string>& arpDivNames()
{
    static const std::vector<std::string> v = { "1/4", "1/4T", "1/8", "1/8T", "1/16", "1/16T", "1/32" };
    return v;
}
constexpr float kArpDivBeats[] = { 1.0f, 2.0f / 3.0f, 0.5f, 1.0f / 3.0f, 0.25f, 1.0f / 6.0f, 0.125f };

inline const std::vector<std::string>& mutModeNames()
{
    static const std::vector<std::string> v = { "Off", "FM Linear", "Osc Sync", "PW Orig", "PW Squeeze",
                                                "PW Warp", "Harmonic", "Phase Diff", "Wav Stack" };
    return v;
}

inline const std::vector<std::string>& syncNames()
{
    static const std::vector<std::string> v = { "Free", "1/32", "1/16T", "1/16", "1/8T", "1/8", "1/4T",
                                                "1/4", "1/2", "1 Bar", "2 Bars", "4 Bars" };
    return v;
}
// LFO sync divisions in quarter notes, matching syncNames() ("Free" = use the Rate knob).
constexpr float kSyncBeats[] = { 0.0f, 0.125f, 1.0f / 6.0f, 0.25f, 1.0f / 3.0f, 0.5f, 2.0f / 3.0f,
                                 1.0f, 2.0f, 4.0f, 8.0f, 16.0f };

// Modulation scaling: what an amount of 100 % does at each destination.
constexpr float kPitchModSemis  = 12.0f;   // pitch destinations: ±12 semitones
constexpr float kCutoffModSemis = 72.0f;   // cutoff destinations: ±6 octaves
constexpr float kEnvCutoffSemis = 84.0f;   // F1 Env / F2 Env at 100 %: +7 octaves
constexpr float kLfoRateModOct  = 4.0f;    // LFO rate destinations: ±4 octaves

static_assert(kNumSrc == 23, "source list and enum disagree");
static_assert(kNumDst == 40, "destination list and enum disagree");

} // namespace chimera
