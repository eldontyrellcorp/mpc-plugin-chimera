// arp.h - Chimera's arpeggiator (phase 3).
//
// Held keys are collected here instead of going to the voices; the arp plays them back in steps
// of `Division` at the MPC's tempo (120 BPM when the host gives none). Its clock starts with the
// first key; when the MPC transport is playing the first step waits for the next grid line.
//
// Modes: Up, Down, Up-Down, Down-Up, Played (key order), Random, Chord (all keys every step).
// Octaves 1-4 repeat the pattern an octave higher each time. Gate is the note length in % of
// a step; Swing delays every second step. Hold latches the keys: releasing them keeps the arp
// running, the next key pressed after all were released starts a new set.
//
// The plugin asks samplesToEvent() to cut its render chunks at arp events and calls fire() at the
// start of each chunk; fire() calls on(note, velocity) / off(note).

#pragma once

#include <cstdint>
#include <cmath>
#include <cstring>

namespace chimera {

enum ArpMode { apUp = 0, apDown, apUpDown, apDownUp, apPlayed, apRandom, apChord, kNumArpModes };

class Arpeggiator
{
public:
    static constexpr int kMaxKeys = 16;

    void configure(int mode, float stepSamples, int octaves, float gate, float swing, bool hold)
    {
        mode_ = mode; stepSamples_ = stepSamples < 16.0f ? 16.0f : stepSamples;
        octaves_ = octaves < 1 ? 1 : (octaves > 4 ? 4 : octaves);
        gate_ = gate; swing_ = swing; hold_ = hold;
        if (!hold_ && physical_ == 0 && numKeys_ > 0) numKeys_ = 0;   // Hold switched off with no key down
    }

    void reset() { numKeys_ = 0; physical_ = 0; numSounding_ = 0; running_ = false; offPending_ = false; latchedSetDone_ = false; }

    bool running() const { return running_; }

    // gridSamples: samples to the next grid line if the transport is playing, else -1.
    template <class On> void keyDown(int note, float vel, float gridSamples, On&& /*on*/)
    {
        if (hold_ && physical_ == 0 && numKeys_ > 0) numKeys_ = 0;   // a new latched chord
        ++physical_;
        for (int i = 0; i < numKeys_; ++i) if (keys_[i].note == note) { keys_[i].vel = vel; return; }
        if (numKeys_ < kMaxKeys) keys_[numKeys_++] = { note, vel, order_++ };
        if (!running_)
        {
            running_ = true;
            pos_ = 0;
            stepIndex_ = 0;
            toStep_ = gridSamples >= 0.0f ? gridSamples : 0.0f;
        }
    }

    template <class Off> void keyUp(int note, Off&& off)
    {
        if (physical_ > 0) --physical_;
        if (hold_) return;
        for (int i = 0; i < numKeys_; ++i)
            if (keys_[i].note == note)
            {
                std::memmove(keys_ + i, keys_ + i + 1, sizeof(Key) * (size_t)(numKeys_ - i - 1));
                --numKeys_;
                break;
            }
        if (numKeys_ == 0) stop(off);
    }

    template <class Off> void stop(Off&& off)
    {
        for (int i = 0; i < numSounding_; ++i) off(sounding_[i]);
        numSounding_ = 0;
        offPending_ = false;
        running_ = false;
    }

    template <class Off> void allOff(Off&& off) { stop(off); numKeys_ = 0; physical_ = 0; }

    // Samples until the next step or gate-off (a large number when idle).
    int samplesToEvent() const
    {
        if (!running_) return 1 << 30;
        float t = toStep_;
        if (offPending_ && toOff_ < t) t = toOff_;
        return t <= 0.0f ? 0 : (int)std::ceil(t);
    }

    void advance(int n)
    {
        if (!running_) return;
        toStep_ -= (float)n;
        if (offPending_) toOff_ -= (float)n;
    }

    template <class On, class Off> void fire(On&& on, Off&& off)
    {
        if (!running_) return;
        if (offPending_ && toOff_ <= 0.0f)
        {
            for (int i = 0; i < numSounding_; ++i) off(sounding_[i]);
            numSounding_ = 0;
            offPending_ = false;
        }
        if (toStep_ > 0.0f) return;
        // a step: end anything still sounding, then play the next note(s)
        for (int i = 0; i < numSounding_; ++i) off(sounding_[i]);
        numSounding_ = 0;
        if (numKeys_ > 0) playStep(on);
        const float len = stepSamples_ * ((stepIndex_ & 1) ? 1.0f - swing_ : 1.0f + swing_);
        ++stepIndex_;
        toStep_ += len;
        if (toStep_ < 1.0f) toStep_ = 1.0f;
        toOff_ = len * gate_;
        if (toOff_ < 1.0f) toOff_ = 1.0f;
        if (toOff_ > len - 1.0f) toOff_ = len - 1.0f;
        offPending_ = numSounding_ > 0;
    }

private:
    struct Key { int note; float vel; uint32_t order; };

    template <class On> void playStep(On&& on)
    {
        // sorted copy (by pitch) or key order
        Key sorted[kMaxKeys];
        std::memcpy(sorted, keys_, sizeof(Key) * (size_t)numKeys_);
        const bool byOrder = mode_ == apPlayed;
        for (int i = 1; i < numKeys_; ++i)
        {
            Key k = sorted[i];
            int j = i - 1;
            while (j >= 0 && (byOrder ? sorted[j].order > k.order : sorted[j].note > k.note)) { sorted[j + 1] = sorted[j]; --j; }
            sorted[j + 1] = k;
        }
        const int n = numKeys_, len = n * octaves_;
        if (mode_ == apChord)
        {
            const int oct = (int)(pos_ % (uint32_t)octaves_);
            for (int i = 0; i < n; ++i) emit(sorted[i].note + 12 * oct, sorted[i].vel, on);
            ++pos_;
            return;
        }
        int k = 0;
        switch (mode_)
        {
            case apUp: case apPlayed: k = (int)(pos_ % (uint32_t)len); break;
            case apDown:              k = len - 1 - (int)(pos_ % (uint32_t)len); break;
            case apUpDown:
            case apDownUp:
            {
                if (len == 1) { k = 0; break; }
                const int cyc = 2 * len - 2;
                int p = (int)(pos_ % (uint32_t)cyc);
                k = p < len ? p : cyc - p;
                if (mode_ == apDownUp) k = len - 1 - k;
                break;
            }
            default: rng_ = rng_ * 1664525u + 1013904223u; k = (int)((rng_ >> 8) % (uint32_t)len); break;
        }
        ++pos_;
        emit(sorted[k % n].note + 12 * (k / n), sorted[k % n].vel, on);
    }

    template <class On> void emit(int note, float vel, On&& on)
    {
        if (note > 127 || numSounding_ >= kMaxKeys) return;
        on(note, vel);
        sounding_[numSounding_++] = note;
    }

    Key      keys_[kMaxKeys] = {};
    int      numKeys_ = 0, physical_ = 0;
    uint32_t order_ = 0, pos_ = 0, stepIndex_ = 0, rng_ = 0x2545F491u;
    int      sounding_[kMaxKeys] = {};
    int      numSounding_ = 0;
    int      mode_ = apUp, octaves_ = 1;
    float    stepSamples_ = 5512.5f, gate_ = 0.5f, swing_ = 0.0f;
    bool     hold_ = false, running_ = false, offPending_ = false, latchedSetDone_ = false;
    float    toStep_ = 0.0f, toOff_ = 0.0f;
};

} // namespace chimera
