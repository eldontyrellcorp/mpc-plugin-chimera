// Chimera - a wavescanning polysynth for the MPC, by Stephane Schmitz.
//
// This file: parameters, MIDI and voice allocation, programs. The sound engine is in engine.h
// (signal flow at its top), parameter indices in params.h, the wave bank in wavetable.h.
//
// Phase 1 (0.1.0): 3 oscillators with WaveScan, 2 filters, Amp Env / Env 2, LFO 1-2, 8 mod slots.
// Phase 2 (0.2.0): 4 mutants, ring mod, noise, Env 3-4 (with loop), LFO 3-4, 8 macros,
//                  mod slots 9-16, Vowel filter.
// Phase 3 (0.3.0): DAHDSR envelopes with curves, Pre-FX / Delay / Reverb / Post-FX, arpeggiator,
//                  user wavetables, HQ (2x) oscillators, 100 programs (src/presets_gen.h,
//                  made by tools/make_presets.py). See DESIGN.md.

#include "mpc_plugin.h"
#include "dsp/math.h"
#include "dsp/smoother.h"

#include "params.h"
#include "engine.h"
#include "wavetable.h"
#include "wavetable_names.h"
#include "fx.h"
#include "arp.h"
#include "presets_gen.h"

#include <array>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

using namespace chimera;

namespace {

std::vector<std::string> waveNameList()
{
    std::vector<std::string> v;
    for (int i = 0; i < kNumWaveNames; ++i) v.push_back(kWaveNames[i]);
    return v;
}

int waveIndex(const char* name)
{
    for (int i = 0; i < kNumWaveNames; ++i)
        if (std::strcmp(kWaveNames[i], name) == 0) return i;
    return 0;
}

} // namespace

class Chimera : public mpc::Plugin
{
public:
    Chimera() : mpc::Plugin(makeInfo()), bank_(WaveBank::shared())
    {
        SineTable::get();   // build the shared sine table here, not on the audio thread

        const std::vector<std::string> waves = waveNameList();
        const std::vector<std::string> lfoShapes = { "Sine", "Triangle", "Saw", "Square", "S&H", "Smooth" };

        // ------------------------------------------------------------ phase 1 (never reorder)
        addParam(mpc::floatParam ("vol",    "Volume",     -40.0f, 6.0f, -6.0f, "dB", 1));
        addParam(mpc::intParam   ("voices", "Voices",     1, kMaxVoices, kMaxVoices));
        addParam(mpc::choiceParam("vmode",  "Voice Mode", { "Poly", "Mono", "Legato" }, kPoly));
        addParam(mpc::floatParam ("glide",  "Glide",      0.0f, 2000.0f, 0.0f, "ms", 0, 0.35f));
        addParam(mpc::intParam   ("bend",   "Bend Range", 0, 24, 2, "st"));
        addParam(mpc::floatParam ("spread", "Spread",     0.0f, 100.0f, 30.0f, "%", 0));

        const int o1Defaults[kSlots] = { waveIndex("Saw"), waveIndex("Sync 1.5"), waveIndex("Sync 2.3"), waveIndex("Sync 3.7"),
                                         waveIndex("Vowel A"), waveIndex("Vowel O"), waveIndex("Glass"), waveIndex("Sine") };
        const int o2Defaults[kSlots] = { waveIndex("Square"), waveIndex("Pulse 25"), waveIndex("Pulse 12"), waveIndex("Pulse 6"),
                                         waveIndex("Organ 1"), waveIndex("Hollow"), waveIndex("Fold 1"), waveIndex("Fold 2") };
        for (int o = 0; o < 2; ++o)
        {
            const std::string pre = "o" + std::to_string(o + 1);
            const std::string name = "O" + std::to_string(o + 1);
            for (int s = 0; s < kSlots; ++s)
                addParam(mpc::choiceParam((pre + "w" + std::to_string(s + 1)).c_str(),
                                          (name + " Wave " + std::to_string(s + 1)).c_str(), waves,
                                          o == 0 ? o1Defaults[s] : o2Defaults[s]));
            addParam(mpc::intParam  ((pre + "slots").c_str(),  (name + " Slots").c_str(), 1, kSlots, 1));
            addParam(mpc::floatParam((pre + "scan").c_str(),   (name + " Scan").c_str(), 0.0f, 100.0f, 0.0f, "%", 1));
            addParam(mpc::intParam  ((pre + "coarse").c_str(), (name + " Coarse").c_str(), -36, 36, 0, "st"));
            addParam(mpc::floatParam((pre + "fine").c_str(),   (name + " Fine").c_str(), -100.0f, 100.0f, 0.0f, "ct", 0));
        }
        addParam(mpc::choiceParam("o3wave",   "O3 Wave",   waves, waveIndex("Square")));
        addParam(mpc::intParam   ("o3coarse", "O3 Coarse", -36, 36, -12, "st"));
        addParam(mpc::floatParam ("o3fine",   "O3 Fine",   -100.0f, 100.0f, 0.0f, "ct", 0));

        addParam(mpc::floatParam("o1lvl",   "O1 Level", 0.0f, 100.0f, 100.0f, "%", 0));
        addParam(mpc::floatParam("o2lvl",   "O2 Level", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam("o3lvl",   "O3 Level", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam("o1route", "O1 Route", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam("o2route", "O2 Route", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam("o3route", "O3 Route", 0.0f, 100.0f, 0.0f, "%", 0));

        addParam(mpc::choiceParam("f1type",  "F1 Type",   { "Ladder 24", "LP 12", "BP 12", "HP 12", "Notch", "Vowel" }, kLadder));
        addParam(mpc::logParam   ("f1cut",   "F1 Cutoff", 20.0f, 20000.0f, 12000.0f, "Hz", 0));
        addParam(mpc::floatParam ("f1res",   "F1 Reso",   0.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam ("f1drive", "F1 Drive",  0.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam ("f1env",   "F1 Env",    -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam ("f1key",   "F1 Key",    0.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam ("f2morph", "F2 Morph",  0.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::logParam   ("f2cut",   "F2 Cutoff", 20.0f, 20000.0f, 20000.0f, "Hz", 0));
        addParam(mpc::floatParam ("f2res",   "F2 Reso",   0.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam ("f2env",   "F2 Env",    -100.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam ("f2key",   "F2 Key",    0.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::choiceParam("routing", "Routing",   { "Serial", "Parallel", "F1 Only" }, kF1Only));

        addEnv("e1", "Amp", { "Attack", "Decay", "Sustain", "Release" }, 2.0f, 300.0f, 100.0f, 200.0f);
        addParam(mpc::floatParam("ampvel", "Amp Vel", 0.0f, 100.0f, 50.0f, "%", 0));
        addEnv("e2", "Env2", { "Attack", "Decay", "Sust", "Rel" }, 2.0f, 500.0f, 0.0f, 300.0f);

        addLfo(0, lfoShapes, kTri, 0.5f);
        addLfo(1, lfoShapes, kSine, 5.0f);
        for (int s = 0; s < 8; ++s) addModSlot(s);

        // ------------------------------------------------------------ phase 2 (appended)
        for (int m = 0; m < kNumMutants; ++m)
        {
            const std::string pre = "mu" + std::to_string(m + 1);
            const std::string name = "M" + std::to_string(m + 1);
            addParam(mpc::choiceParam((pre + "mode").c_str(),  (name + " Mode").c_str(), mutModeNames(), mOff));
            addParam(mpc::floatParam ((pre + "depth").c_str(), (name + " Depth").c_str(), 0.0f, 100.0f, 50.0f, "%", 1));
            addParam(mpc::floatParam ((pre + "ratio").c_str(), (name + " Ratio").c_str(), 0.25f, 16.0f, 1.0f, "", 2, 0.4f));
            addParam(mpc::choiceParam((pre + "src").c_str(),   (name + " Source").c_str(),
                                      { "Sine", "OSC 1", "OSC 2", "OSC 3", "Noise" }, msSine));
            addParam(mpc::floatParam ((pre + "wet").c_str(),   (name + " Wet").c_str(), 0.0f, 100.0f, 100.0f, "%", 0));
        }
        addParam(mpc::floatParam ("ringlvl",   "Ring Level",  0.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam ("ringroute", "Ring Route",  0.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam ("noiselvl",  "Noise Level", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::floatParam ("noiseroute","Noise Route", 0.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::choiceParam("noisetype", "Noise Type",  { "White", "Pink" }, kWhite));

        addEnv("e3", "Env3", { "Attack", "Decay", "Sust", "Rel" }, 2.0f, 500.0f, 0.0f, 300.0f);
        addParam(mpc::boolParam("e3loop", "Env3 Loop", false));
        addEnv("e4", "Env4", { "Attack", "Decay", "Sust", "Rel" }, 2.0f, 500.0f, 0.0f, 300.0f);
        addParam(mpc::boolParam("e4loop", "Env4 Loop", false));

        addLfo(2, lfoShapes, kSine, 1.0f);
        addLfo(3, lfoShapes, kSmooth, 0.25f);

        for (int m = 0; m < kNumMacros; ++m)
            addParam(mpc::floatParam(("macro" + std::to_string(m + 1)).c_str(),
                                     ("Macro " + std::to_string(m + 1)).c_str(), 0.0f, 100.0f, 0.0f, "%", 0));
        for (int s = 8; s < kModSlots; ++s) addModSlot(s);

        // ------------------------------------------------------------ phase 3 (appended)
        for (int e = 0; e < kNumEnvs; ++e)
        {
            const std::string pre = "e" + std::to_string(e + 1);
            const std::string name = e == 0 ? "Amp" : "Env" + std::to_string(e + 1);
            addParam(mpc::floatParam((pre + "dly").c_str(),   (name + " Delay").c_str(), 0.0f, 5000.0f, 0.0f, "ms", 0, 0.35f));
            addParam(mpc::floatParam((pre + "hold").c_str(),  (name + " Hold").c_str(),  0.0f, 5000.0f, 0.0f, "ms", 0, 0.35f));
            addParam(mpc::floatParam((pre + "curve").c_str(), (name + " Curve").c_str(), -100.0f, 100.0f, 0.0f, "%", 0));
        }
        for (int f = 0; f < 2; ++f)
        {
            const std::string pre = f == 0 ? "pre" : "post";
            const std::string name = f == 0 ? "PreFX" : "PostFX";
            addParam(mpc::choiceParam((pre + "type").c_str(), (name + " Type").c_str(), fxTypeNames(), fxOff));
            addParam(mpc::logParam   ((pre + "rate").c_str(), (name + " Rate").c_str(), 0.05f, 10.0f, 0.8f, "Hz", 2));
            addParam(mpc::floatParam ((pre + "depth").c_str(), (name + " Depth").c_str(), 0.0f, 100.0f, 50.0f, "%", 0));
            addParam(mpc::floatParam ((pre + "amt").c_str(),  (name + " Amount").c_str(), -100.0f, 100.0f, 0.0f, "%", 0));
            addParam(mpc::floatParam ((pre + "tone").c_str(), (name + " Tone").c_str(), 0.0f, 100.0f, 50.0f, "%", 0));
            addParam(mpc::floatParam ((pre + "mix").c_str(),  (name + " Mix").c_str(), 0.0f, 100.0f, 50.0f, "%", 0));
        }
        addParam(mpc::choiceParam("dlytype", "Dly Type",  { "Stereo", "Ping-Pong", "Tape" }, dlStereo));
        addParam(mpc::logParam   ("dlytime", "Dly Time",  10.0f, 2000.0f, 375.0f, "ms", 0));
        addParam(mpc::choiceParam("dlysync", "Dly Sync",  delaySyncNames(), 7));
        addParam(mpc::floatParam ("dlyfb",   "Dly Fdbk",  0.0f, 95.0f, 35.0f, "%", 0));
        addParam(mpc::floatParam ("dlytone", "Dly Tone",  0.0f, 100.0f, 65.0f, "%", 0));
        addParam(mpc::floatParam ("dlymix",  "Dly Mix",   0.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::choiceParam("revtype", "Rev Type",  { "Room", "Hall", "Plate", "Cloud" }, rvHall));
        addParam(mpc::logParam   ("revtime", "Rev Time",  0.2f, 20.0f, 2.5f, "s", 1));
        addParam(mpc::floatParam ("revpre",  "Rev Predly", 0.0f, 250.0f, 12.0f, "ms", 0));
        addParam(mpc::floatParam ("revtone", "Rev Tone",  0.0f, 100.0f, 60.0f, "%", 0));
        addParam(mpc::floatParam ("revmix",  "Rev Mix",   0.0f, 100.0f, 0.0f, "%", 0));
        addParam(mpc::boolParam  ("arpon",   "Arp On",    false));
        addParam(mpc::choiceParam("arpmode", "Arp Mode",  { "Up", "Down", "Up-Down", "Down-Up", "Played", "Random", "Chord" }, apUp));
        addParam(mpc::choiceParam("arpdiv",  "Arp Div",   arpDivNames(), 4));
        addParam(mpc::intParam   ("arpoct",  "Arp Octaves", 1, 4, 1));
        addParam(mpc::floatParam ("arpgate", "Arp Gate",  5.0f, 100.0f, 50.0f, "%", 0));
        addParam(mpc::floatParam ("arpswing","Arp Swing", 0.0f, 75.0f, 0.0f, "%", 0));
        addParam(mpc::boolParam  ("arphold", "Arp Hold",  false));
        addParam(mpc::boolParam  ("hq",      "HQ Osc",    false));

        buildCcMap();
        addPresets();
    }

    void prepare(double sampleRate, int maxBlockSize) override
    {
        sr_ = (float)sampleRate;
        for (Voice& v : voices_) v.prepare(sr_);
        preFx_.prepare(sr_); postFx_.prepare(sr_); delay_.prepare(sr_); reverb_.prepare(sr_);
        scratchR_.assign((size_t)(maxBlockSize > 0 ? maxBlockSize : 512) + 16, 0.0f);
        volume_.setTime(20.0f, sampleRate);
        reset();
    }

    void reset() override
    {
        for (int i = 0; i < kMaxVoices; ++i)
        {
            voices_[i].rng = mpc::dsp::Xorshift32(0x9E3779B9u * (uint32_t)(i + 1));
            voices_[i].clear();
        }
        numHeld_ = 0;
        sustain_ = false;
        lastNote_ = -1;
        envKey_[0] = -1.0f;   // force the envelope times to be pushed again
        volume_.snap(mpc::dsp::dbToGain(get(kVolume)));
        bendRaw_ = 0; wheel_ = 0.0f; chanAT_ = 0.0f;
        for (float& p : globalLfoPh_) p = 0.0f;
        preFx_.reset(); postFx_.reset(); delay_.reset(); reverb_.reset();
        arp_.reset();
        arpWasOn_ = false;
    }

    void process(mpc::ProcessContext& ctx) override
    {
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : nullptr;
        const int n = ctx.numFrames;
        // mono host: render the right channel into a scratch buffer (the effects are stereo)
        float* R = outR;
        if (!R)
        {
            if ((int)scratchR_.size() < n) return;   // never happens: the block size is a maximum
            R = scratchR_.data();
            std::fill(R, R + n, 0.0f);
        }

        readPatch(ctx);
        updateArp(ctx);
        volume_.setTarget(mpc::dsp::dbToGain(get(kVolume)));

        // Voices above the Voices setting are released.
        if (P_.mode == kPoly)
            for (int i = P_.voices; i < kMaxVoices; ++i)
                if (voices_[i].active()) voices_[i].gateOff();

        int frame = 0, ev = 0;
        while (frame < n)
        {
            while (ev < ctx.numMidiEvents && ctx.midi[ev].sampleOffset <= frame)
                handleMidi(ctx.midi[ev++]);
            if (arpOn_) arp_.fire([this](int note, float vel) { playNoteOn(note, vel); },
                                  [this](int note) { playNoteOff(note); });
            int end = frame + kControlLen;
            if (end > n) end = n;
            if (ev < ctx.numMidiEvents && ctx.midi[ev].sampleOffset < end)
                end = ctx.midi[ev].sampleOffset > frame ? ctx.midi[ev].sampleOffset : frame + 1;
            if (arpOn_)
            {
                const int toArp = arp_.samplesToEvent();
                if (frame + toArp < end) end = frame + (toArp > 0 ? toArp : 1);
            }
            const int len = end - frame;
            if (arpOn_) arp_.advance(len);

            P_.bendSemis = (float)bendRaw_ / 8192.0f * (float)getInt(kBendRange);
            P_.bendNorm = (float)bendRaw_ / 8192.0f;
            P_.wheel = wheel_;
            P_.chanAT = chanAT_;

            for (Voice& v : voices_)
            {
                if (!v.active()) continue;
                v.control(P_, *bank_, sr_, len);
                v.render(P_, outL + frame, R + frame, len);
            }
            frame = end;
        }

        // free-running LFO phase for voices that start without key trigger
        for (int l = 0; l < kNumLfos; ++l)
        {
            globalLfoPh_[l] += P_.lfo[l].hz * (float)n / sr_;
            globalLfoPh_[l] -= std::floor(globalLfoPh_[l]);
        }

        // effects: Pre-FX -> Delay -> Reverb -> Post-FX
        preFx_.process(outL, R, n, fxPre_);
        delay_.process(outL, R, n, fxDelay_);
        reverb_.process(outL, R, n, fxReverb_);
        postFx_.process(outL, R, n, fxPost_);

        for (int i = 0; i < n; ++i)
        {
            const float g = volume_.process() * kOutputScale;
            if (outR) { outL[i] *= g; outR[i] *= g; }
            else      outL[i] = (outL[i] + R[i]) * 0.5f * g;
        }
    }

    bool formatValue(int index, float plain, std::string& out) override
    {
        if (index == kO1Route || index == kO2Route || index == kO3Route || index == kRingRoute || index == kNoiseRoute)
        {
            const int f2 = (int)std::lround(plain);
            if (f2 <= 0)        out = "F1";
            else if (f2 >= 100) out = "F2";
            else                out = std::to_string(100 - f2) + ":" + std::to_string(f2);
            return true;
        }
        if (index == kGlide && plain < 0.5f) { out = "Off"; return true; }
        if (index >= kMutFirst && index < kMutFirst + 5 * kNumMutants && (index - kMutFirst) % 5 == kMutRatio)
        {
            // Ratio means different things per mode.
            const int mode = getInt(index - kMutRatio + kMutMode);
            char buf[32];
            if (mode == mHarmonic)  std::snprintf(buf, sizeof(buf), "H%d", mpc::clamp((int)std::lround(plain), 1, 16));
            else if (mode == mStack) std::snprintf(buf, sizeof(buf), "%d x", mpc::clamp((int)std::lround(plain), 2, kMaxStack));
            else                    std::snprintf(buf, sizeof(buf), "%.2f", (double)plain);
            out = buf;
            return true;
        }
        return false;
    }

private:
    static constexpr float kOutputScale = 0.45f;

    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name         = "Chimera";
        info.vendor       = "Stephane Schmitz";
        info.uniqueId     = MPC_FOURCC('S', 'V', 'i', 'g');   // == plugin.json "uid"
        info.version      = 400;      // 0.4.0.0
        info.isInstrument = true;
        info.numInputs    = 0;
        info.numOutputs   = 2;
        info.tailSamples  = 0;
        return info;
    }

    // ------------------------------------------------------------------ declaration helpers
    void addEnv(const char* idPre, const char* namePre, std::initializer_list<const char*> stageNames,
                float a, float d, float s, float r)
    {
        const char* ids[4] = { "a", "d", "s", "r" };
        int k = 0;
        for (const char* st : stageNames)
        {
            const std::string id = std::string(idPre) + ids[k];
            const std::string name = std::string(namePre) + " " + st;
            if (k == 2) addParam(mpc::floatParam(id.c_str(), name.c_str(), 0.0f, 100.0f, s, "%", 0));
            else        addParam(mpc::logParam(id.c_str(), name.c_str(), 1.0f, 10000.0f, k == 0 ? a : k == 1 ? d : r, "ms", 0));
            ++k;
        }
    }

    void addLfo(int l, const std::vector<std::string>& shapes, int shape, float rate)
    {
        const std::string pre = "l" + std::to_string(l + 1);
        const std::string name = "LFO" + std::to_string(l + 1);
        addParam(mpc::choiceParam((pre + "shape").c_str(), (name + " Shape").c_str(), shapes, shape));
        addParam(mpc::logParam   ((pre + "rate").c_str(),  (name + " Rate").c_str(), 0.02f, 50.0f, rate, "Hz", 2));
        addParam(mpc::choiceParam((pre + "sync").c_str(),  (name + " Sync").c_str(), syncNames(), 0));
        addParam(mpc::boolParam  ((pre + "trig").c_str(),  (name + " Trig").c_str(), false));
    }

    void addModSlot(int s)
    {
        const std::string pre = "m" + std::to_string(s + 1);
        const std::string name = "Mod" + std::to_string(s + 1);
        addParam(mpc::choiceParam((pre + "src").c_str(), (name + " Src").c_str(), srcNames(), sOff));
        addParam(mpc::choiceParam((pre + "dst").c_str(), (name + " Dest").c_str(), dstNames(), dOff));
        addParam(mpc::floatParam ((pre + "amt").c_str(), (name + " Amt").c_str(), -100.0f, 100.0f, 0.0f, "%", 1));
    }

    // ------------------------------------------------------------------ block-rate parameter read
    void readPatch(const mpc::ProcessContext& ctx)
    {
        Patch& P = P_;
        P.voices  = getInt(kVoices);
        P.mode    = getInt(kVoiceMode);
        P.glideMs = get(kGlide);
        P.spread  = get(kSpread) * 0.01f;
        const int nWaves = bank_->numWaves() > 0 ? bank_->numWaves() : 1;
        for (int o = 0; o < 2; ++o)
        {
            const int base = o == 0 ? kO1Wave1 : kO2Wave1;
            for (int s = 0; s < kSlots; ++s) P.osc[o].wave[s] = getInt(base + s) % nWaves;
            P.osc[o].slots = getInt(base + kSlots);
            P.osc[o].scan  = get(base + kSlots + 1) * 0.01f;
            P.osc[o].semis = (float)getInt(base + kSlots + 2) + get(base + kSlots + 3) * 0.01f;
        }
        P.o3wave  = getInt(kO3Wave);
        P.o3semis = (float)getInt(kO3Coarse) + get(kO3Fine) * 0.01f;
        for (int o = 0; o < 3; ++o)
        {
            P.level[o] = get(kO1Level + o) * 0.01f;
            P.route[o] = get(kO1Route + o) * 0.01f;
        }
        P.level[3] = get(kRingLevel) * 0.01f;
        P.route[3] = get(kRingRoute) * 0.01f;
        P.level[4] = get(kNoiseLevel) * 0.01f;
        P.route[4] = get(kNoiseRoute) * 0.01f;
        P.noiseType = getInt(kNoiseType);

        P.f1type  = getInt(kF1Type);
        P.f1cut   = get(kF1Cutoff);
        P.f1res   = get(kF1Res) * 0.01f;
        P.f1drive = get(kF1Drive) * 0.01f;
        P.f1env   = get(kF1Env) * 0.01f;
        P.f1key   = get(kF1Key) * 0.01f;
        P.f2morph = get(kF2Morph) * 0.01f;
        P.f2cut   = get(kF2Cutoff);
        P.f2res   = get(kF2Res) * 0.01f;
        P.f2env   = get(kF2Env) * 0.01f;
        P.f2key   = get(kF2Key) * 0.01f;
        P.routing = getInt(kRouting);
        P.ampVel  = get(kAmpVel) * 0.01f;

        const float bpm = (ctx.transport.tempoValid && ctx.transport.bpm > 1.0) ? (float)ctx.transport.bpm : 120.0f;
        const int numSync = (int)syncNames().size();
        for (int l = 0; l < kNumLfos; ++l)
        {
            const int base = lfoParam(l);
            P.lfo[l].shape = getInt(base);
            const int sync = mpc::clamp(getInt(base + 2), 0, numSync - 1);
            P.lfo[l].hz    = sync == 0 ? get(base + 1) : bpm / 60.0f / kSyncBeats[sync];
            P.lfo[l].trig  = getBool(base + 3);
        }
        P.envLoop[2] = getBool(kE3Loop);
        P.envLoop[3] = getBool(kE4Loop);

        for (int m = 0; m < kNumMutants; ++m)
        {
            P.mut[m].mode  = mpc::clamp(getInt(mutParam(m, kMutMode)), 0, kNumMutModes - 1);
            P.mut[m].depth = get(mutParam(m, kMutDepth)) * 0.01f;
            P.mut[m].ratio = get(mutParam(m, kMutRatio));
            P.mut[m].src   = getInt(mutParam(m, kMutSource));
            P.mut[m].wet   = get(mutParam(m, kMutWet)) * 0.01f;
        }
        for (int m = 0; m < kNumMacros; ++m) P.macro[m] = get(kMacro1 + m) * 0.01f;

        P.numActiveSlots = 0;
        for (int s = 0; s < kModSlots; ++s)
        {
            const int base = modParam(s);
            const int src = getInt(base), dst = getInt(base + 1);
            const float amt = get(base + 2) * 0.01f;
            if (src <= sOff || src >= kNumSrc || dst <= dOff || dst >= kNumDst || amt == 0.0f) continue;
            P.slot[P.numActiveSlots++] = { src, dst, amt };
        }

        // Which envelopes have to run: Amp always, Env 2 when a filter uses it, others when routed.
        P.envUsed[0] = true;
        P.envUsed[1] = P.f1env != 0.0f || (P.routing != kF1Only && P.f2env != 0.0f);
        P.envUsed[2] = P.envUsed[3] = false;
        for (int s = 0; s < P.numActiveSlots; ++s)
        {
            const int src = P.slot[s].src;
            if (src == sEnv2) P.envUsed[1] = true;
            if (src == sEnv3) P.envUsed[2] = true;
            if (src == sEnv4) P.envUsed[3] = true;
        }

        // Envelope times: push to the voices only when they change (set() costs a few exp()).
        const int envBase[kNumEnvs] = { kE1Attack, kE2Attack, kE3Attack, kE4Attack };
        float key[7 * kNumEnvs];
        for (int e = 0; e < kNumEnvs; ++e)
        {
            for (int k = 0; k < 4; ++k) key[7 * e + k] = get(envBase[e] + k);           // A D S R
            for (int k = 0; k < 3; ++k) key[7 * e + 4 + k] = get(envExtParam(e, k));    // delay hold curve
        }
        if (std::memcmp(key, envKey_, sizeof(key)) != 0)
        {
            std::memcpy(envKey_, key, sizeof(key));
            for (Voice& v : voices_)
                for (int e = 0; e < kNumEnvs; ++e)
                {
                    const float* k = key + 7 * e;
                    v.env[e].set(k[4], k[0], k[5], k[1], k[2] * 0.01f, k[3], k[6] * 0.01f);
                }
        }
        P.hq = getBool(kHQ);

        // Effects, with the global modulation (Mod Wheel, channel aftertouch, Bend, Macros).
        float gmod[kNumDst] = {};
        for (int s = 0; s < P.numActiveSlots; ++s)
        {
            const Patch::Slot& sl = P.slot[s];
            if (sl.dst < kFirstGlobalDst) continue;
            float v = 0.0f;
            if (sl.src >= sMacro1)      v = P.macro[sl.src - sMacro1];
            else if (sl.src == sWheel)  v = wheel_;
            else if (sl.src == sAT)     v = chanAT_;
            else if (sl.src == sBend)   v = (float)bendRaw_ / 8192.0f;
            gmod[sl.dst] += v * sl.amt;
        }
        auto readFx = [&](FxParams& f, int base, int dDepth, int dMix) {
            f.type   = getInt(base);
            f.rate   = get(base + 1);
            f.depth  = mpc::clamp(get(base + 2) * 0.01f + gmod[dDepth], 0.0f, 1.0f);
            f.amount = get(base + 3) * 0.01f;
            f.tone   = get(base + 4) * 0.01f;
            f.mix    = mpc::clamp(get(base + 5) * 0.01f + gmod[dMix], 0.0f, 1.0f);
        };
        readFx(fxPre_, kPreType, dPreDepth, dPreMix);
        readFx(fxPost_, kPostType, dPostDepth, dPostMix);
        fxDelay_.type = getInt(kDlyType);
        const int dsync = mpc::clamp(getInt(kDlySync), 0, (int)delaySyncNames().size() - 1);
        fxDelay_.timeMs = dsync == 0 ? get(kDlyTime) : 60000.0f / bpm * kDelaySyncBeats[dsync];
        fxDelay_.feedback = mpc::clamp(get(kDlyFdbk) * 0.01f + gmod[dDlyFdbk], 0.0f, 0.95f);
        fxDelay_.tone = get(kDlyTone) * 0.01f;
        fxDelay_.mix = mpc::clamp(get(kDlyMix) * 0.01f + gmod[dDlyMix], 0.0f, 1.0f);
        fxReverb_.type = getInt(kRevType);
        fxReverb_.time = get(kRevTime);
        fxReverb_.predelayMs = get(kRevPredelay);
        fxReverb_.tone = mpc::clamp(get(kRevTone) * 0.01f + gmod[dRevTone], 0.0f, 1.0f);
        fxReverb_.mix = mpc::clamp(get(kRevMix) * 0.01f + gmod[dRevMix], 0.0f, 1.0f);
        bpm_ = bpm;
    }

    // ------------------------------------------------------------------ MIDI and voices
    // MIDI CC -> control, by the control's name (README: "MIDI controllers"). The standard "sound controller" numbers
    // where one fits (5 glide, 7 volume, 71 resonance, 72/73/75 amp release/attack/decay, 74 cutoff, 76 LFO rate, 91-95
    // effect depths), the rest on numbers the MIDI spec leaves undefined or general purpose. CC 1 (mod wheel) and 64
    // (sustain) are handled apart. Keep README.md's table in step.
    struct CcMap { int cc; const char* name; };
    static const CcMap* ccMap(int& n)
    {
        static const CcMap map[] = {
            {2, "Dly Time"},
            {3, "Macro 1"},
            {4, "Dly Fdbk"},
            {5, "Glide"},
            {7, "Volume"},
            {8, "Rev Time"},
            {9, "Macro 2"},
            {10, "Arp On"},
            {12, "Arp Mode"},
            {13, "Arp Div"},
            {14, "Macro 3"},
            {15, "Macro 4"},
            {16, "Macro 5"},
            {17, "Macro 6"},
            {18, "Macro 7"},
            {19, "Macro 8"},
            {20, "Amp Sustain"},
            {21, "F1 Drive"},
            {22, "F1 Env"},
            {23, "F1 Key"},
            {24, "F1 Type"},
            {25, "F2 Morph"},
            {26, "F2 Cutoff"},
            {27, "F2 Reso"},
            {28, "F2 Env"},
            {29, "Routing"},
            {30, "O1 Scan"},
            {31, "O2 Scan"},
            {70, "HQ Osc"},
            {71, "F1 Reso"},
            {72, "Amp Release"},
            {73, "Amp Attack"},
            {74, "F1 Cutoff"},
            {75, "Amp Decay"},
            {76, "LFO1 Rate"},
            {80, "O1 Level"},
            {81, "O2 Level"},
            {82, "O3 Level"},
            {83, "O1 Coarse"},
            {85, "O1 Fine"},
            {86, "O2 Coarse"},
            {87, "O2 Fine"},
            {89, "O3 Coarse"},
            {90, "O3 Fine"},
            {91, "Rev Mix"},
            {92, "Dly Mix"},
            {93, "PreFX Mix"},
            {95, "PostFX Mix"},
            {102, "Noise Level"},
            {103, "Ring Level"},
            {104, "Env2 Attack"},
            {105, "Env2 Decay"},
            {106, "Env2 Sust"},
            {107, "Env2 Rel"},
            {108, "LFO1 Shape"},
            {109, "LFO2 Rate"},
            {110, "LFO2 Shape"},
            {111, "Spread"},
            {112, "Bend Range"},
            {113, "Voices"},
            {114, "Voice Mode"},
            {115, "Amp Vel"},
            {116, "M1 Depth"},
            {117, "M1 Wet"},
            {118, "M2 Depth"},
            {119, "M2 Wet"}
        };
        n = (int)(sizeof(map) / sizeof(map[0]));
        return map;
    }
    void buildCcMap()
    {
        ccParam_.fill(-1);
        int n = 0;
        const CcMap* map = ccMap(n);
        for (int k = 0; k < n; ++k)
        {
            ccParam_[(size_t)map[k].cc] = (short)indexOfName(map[k].name);
            if (ccParam_[(size_t)map[k].cc] < 0) mpc::log("Chimera: CC %d: no parameter %s", map[k].cc, map[k].name);
        }
    }

    // A controller moves its control (and the host's screen with it); a switch takes its position from an equal part
    // of 0..127. The sound reads it at the next block.
    void controlChange(int cc, int value)
    {
        if (cc < 0 || cc > 127 || ccParam_[(size_t)cc] < 0) return;
        const int i = ccParam_[(size_t)cc];
        const mpc::Param& p = param(i);
        const int steps = p.kind == mpc::Param::Kind::Choice ? (int)p.choices.size() : (p.kind == mpc::Param::Kind::Bool ? 2 : 0);
        const float x = (float)mpc::clamp(value, 0, 127) / 127.0f;
        setNormalised(i, steps >= 2 ? (float)mpc::clamp((int)(x * (float)steps), 0, steps - 1) / (float)(steps - 1) : x);
        notifyHostParameterChanged(i);
    }

    void handleMidi(const mpc::MidiEvent& e)
    {
        const uint8_t status = e.status();
        if (e.isNoteOn())            keyDown(e.note(), e.velocity() / 127.0f);
        else if (e.isNoteOff())      keyUp(e.note());
        else if (e.isAllNotesOff())  allNotesOff();
        else if (e.isPitchBend())    bendRaw_ = e.pitchBend();
        else if (e.isAftertouch())   chanAT_ = e.data[1] / 127.0f;
        else if (status == 0xA0)     // poly aftertouch (MPC pads)
        {
            for (Voice& v : voices_)
                if (v.note == e.data[1] && v.active()) v.polyAT = e.data[2] / 127.0f;
        }
        else if (e.isController())
        {
            if (e.controller() == 1) wheel_ = e.controllerValue() / 127.0f;
            else if (e.controller() == 64) setSustain(e.controllerValue() >= 64);
            else controlChange(e.controller(), e.controllerValue());
        }
    }

    void startVoice(Voice& v, int note, float vel, bool retrigger)
    {
        const bool wasActive = v.active();
        v.note = note;
        v.targetNote = (float)note;
        if (P_.glideMs <= 0.0f || lastNote_ < 0) v.curNote = (float)note;
        else if (!wasActive || P_.mode != kPoly) v.curNote = (float)lastNote_;
        if (retrigger)
        {
            v.vel = vel;
            v.rnd = v.rng.nextBipolar();
            v.polyAT = 0.0f;
            v.sustained = false;
            v.order = ++orderCounter_;
            const float side = (orderCounter_ & 1) ? 1.0f : -1.0f;
            v.panOffset = side * P_.spread * (0.6f + 0.4f * v.rng.nextFloat());
            for (int l = 0; l < kNumLfos; ++l)
            {
                if (P_.lfo[l].trig) { v.lfoPh[l] = 0.0f; v.lfoPrev[l] = v.lfoHeld[l]; v.lfoHeld[l] = v.rng.nextBipolar(); }
                else                 v.lfoPh[l] = globalLfoPh_[l];
            }
            if (!wasActive)
            {
                v.resetFilters();
                v.gL = v.gR = 0.0f;
                for (float& l : v.lvl) l = 0.0f;
                v.scanSlot[0] = v.scanSlot[1] = -1;
                v.startStages();
            }
            v.gateOn();
        }
        lastNote_ = note;
    }

    // Keys: to the arpeggiator when it is on, else straight to the voices.
    void keyDown(int note, float vel)
    {
        if (arpOn_) arp_.keyDown(note, vel, gridSamples_, [](int, float) {});
        else        playNoteOn(note, vel);
    }

    void keyUp(int note)
    {
        if (arpOn_) arp_.keyUp(note, [this](int n) { playNoteOff(n); });
        else        playNoteOff(note);
    }

    void updateArp(const mpc::ProcessContext& ctx)
    {
        const bool on = getBool(kArpOn);
        if (!on && arpWasOn_) arp_.allOff([this](int n) { playNoteOff(n); });
        if (on && !arpWasOn_) allNotesOff();
        arpOn_ = arpWasOn_ = on;
        if (!on) return;
        const int div = mpc::clamp(getInt(kArpDiv), 0, (int)arpDivNames().size() - 1);
        const float beats = kArpDivBeats[div];
        const float stepSamples = 60.0f / bpm_ * beats * sr_;
        arp_.configure(getInt(kArpMode), stepSamples, getInt(kArpOct), get(kArpGate) * 0.01f,
                       get(kArpSwing) * 0.01f * 0.5f, getBool(kArpHold));
        gridSamples_ = -1.0f;
        if (ctx.transport.playing && ctx.transport.ppqValid)
        {
            const double pos = ctx.transport.ppqPos / beats;
            gridSamples_ = (float)((std::ceil(pos) - pos) * stepSamples);
        }
    }

    void playNoteOn(int note, float vel)
    {
        if (P_.mode != kPoly)
        {
            pushHeld(note);
            Voice& v = voices_[0];
            const bool legato = P_.mode == kLegato && v.active() && v.env[0].isHeld();
            startVoice(v, note, legato ? v.vel : vel, !legato);
            return;
        }
        startVoice(findVoice(note), note, vel, true);
    }

    void playNoteOff(int note)
    {
        if (P_.mode != kPoly)
        {
            removeHeld(note);
            Voice& v = voices_[0];
            if (v.note != note) return;
            if (numHeld_ > 0) startVoice(v, held_[numHeld_ - 1], v.vel, P_.mode == kMono);   // back to the previous key
            else              v.gateOff();
            return;
        }
        for (Voice& v : voices_)
        {
            if (v.note != note || !v.active() || !v.env[0].isHeld()) continue;
            if (sustain_) v.sustained = true;
            else          v.gateOff();
        }
    }

    void allNotesOff()
    {
        arp_.allOff([](int) {});
        numHeld_ = 0;
        for (Voice& v : voices_) { v.gateOff(); v.sustained = false; }
    }

    void setSustain(bool down)
    {
        sustain_ = down;
        if (down) return;
        for (Voice& v : voices_)
            if (v.sustained) { v.sustained = false; v.gateOff(); }
    }

    Voice& findVoice(int note)
    {
        const int limit = mpc::clamp(P_.voices, 1, kMaxVoices);
        for (int i = 0; i < limit; ++i)   // same key still sounding: reuse it
            if (voices_[i].active() && voices_[i].note == note) return voices_[i];
        for (int i = 0; i < limit; ++i)
            if (!voices_[i].active()) return voices_[i];
        Voice* best = nullptr;           // steal: oldest released voice, else oldest
        for (int i = 0; i < limit; ++i)
            if (voices_[i].env[0].isReleasing() && (!best || voices_[i].order < best->order)) best = &voices_[i];
        if (best) return *best;
        best = &voices_[0];
        for (int i = 1; i < limit; ++i)
            if (voices_[i].order < best->order) best = &voices_[i];
        return *best;
    }

    void pushHeld(int note)
    {
        removeHeld(note);
        if (numHeld_ < kMaxHeld) held_[numHeld_++] = note;
        else { std::memmove(held_, held_ + 1, sizeof(int) * (kMaxHeld - 1)); held_[kMaxHeld - 1] = note; }
    }

    void removeHeld(int note)
    {
        for (int i = 0; i < numHeld_; ++i)
            if (held_[i] == note)
            {
                std::memmove(held_ + i, held_ + i + 1, sizeof(int) * (size_t)(numHeld_ - i - 1));
                --numHeld_;
                return;
            }
    }

    // ------------------------------------------------------------------ presets
    // The programs live in src/presets_gen.h (written by tools/make_presets.py): each one is a list of
    // (parameter name, plain value) on top of the defaults, so the table survives parameter appends.
    void addPresets()
    {
        std::vector<float> base((size_t)numParams());
        for (int i = 0; i < numParams(); ++i) base[(size_t)i] = param(i).def;
        for (int p = 0; p < kNumPresets; ++p)
        {
            const PresetDef& def = kPresets[p];
            std::vector<float> v = base;
            for (int k = 0; k < def.count; ++k)
            {
                const int idx = indexOfName(def.values[k].name);
                if (idx >= 0) v[(size_t)idx] = def.values[k].value;
                else mpc::log("Chimera: preset %s: unknown parameter %s", def.name, def.values[k].name);
            }
            addProgram(def.name, v);
        }
    }

    int indexOfName(const char* name) const
    {
        for (int i = 0; i < numParams(); ++i)
            if (param(i).name == name) return i;
        return -1;
    }

    // ------------------------------------------------------------------ state
    std::shared_ptr<const WaveBank> bank_;
    Voice  voices_[kMaxVoices];
    Patch  P_;
    float  sr_ = 44100.0f;
    mpc::dsp::Smoother volume_;

    static constexpr int kMaxHeld = 16;
    int      held_[kMaxHeld] = {};
    int      numHeld_ = 0;
    bool     sustain_ = false;
    int      lastNote_ = -1;
    uint32_t orderCounter_ = 0;
    int      bendRaw_ = 0;
    std::array<short, 128> ccParam_{};     // CC -> parameter, -1 for none
    float    wheel_ = 0.0f, chanAT_ = 0.0f;
    float    globalLfoPh_[kNumLfos] = {};
    float    envKey_[7 * kNumEnvs] = { -1 };

    FxSlot       preFx_, postFx_;
    StereoDelay  delay_;
    Reverb       reverb_;
    FxParams     fxPre_, fxPost_;
    DelayParams  fxDelay_;
    ReverbParams fxReverb_;
    std::vector<float> scratchR_;
    float        bpm_ = 120.0f;

    Arpeggiator  arp_;
    bool         arpOn_ = false, arpWasOn_ = false;
    float        gridSamples_ = -1.0f;
};

MPC_PLUGIN_ENTRY(Chimera)
