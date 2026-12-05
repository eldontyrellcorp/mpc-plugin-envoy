// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Stephane Schmitz
//
// The effects (as Noema's, same author): 38 types for each of the four slots, all original code (the reverb, delay, chorus, flanger,
// pitch shifter, rotary speaker and auto pan blocks come from Rack-95, same author: fx_blocks.h).
//
// Each type has a MIX and two parameters (P1, P2); the reverbs and delays add their wet sound to the dry one
// (MIX: how much), the others blend (MIX: dry to wet, equal power). Every block is allocated in prepare(): changing
// a type allocates nothing.
#pragma once

#include "fx_blocks.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>

namespace envfx {

enum FxType
{
    FxOff = 0, FxChorus, FxEnsemble, FxFlanger, FxPhaser, FxDelay, FxPingPong, FxHall, FxPlate, FxRoom, FxDrive,
    FxDeepVerb, FxAmbience, FxVintageRoom, FxChamber, FxRichPlate, FxGatedVerb, FxReverseVerb,
    FxChorusVerb, FxDelayVerb, FxFlangeVerb, FxModDelayVerb,
    Fx3Tap, Fx4Tap, FxTapeEcho, FxDecimator,
    FxDimension, FxMoodFilter, FxDualPitch, FxVintagePitch, FxRotary,
    FxEq, FxEnhancer, FxCompressor, FxMultiDist, FxAmp, FxWidth, FxAutoPan, FxGate,
    kNumFx
};

inline const char* const* fxNames()
{
    static const char* const n[kNumFx] = {
        "Off", "Chorus", "Ensemble", "Flanger", "Phaser", "Delay", "Ping-Pong", "Hall", "Plate", "Room", "Drive",
        "Deep Verb", "Ambience", "Vintage Room", "Chamber", "Rich Plate", "Gated Verb", "Reverse Verb",
        "Chorus Verb", "Delay Verb", "Flange Verb", "Mod Dly Verb",
        "3-Tap Delay", "4-Tap Delay", "Tape Echo", "Decimator Dly",
        "Dimension", "Mood Filter", "Dual Pitch", "Vintage Pitch", "Rotary",
        "EQ", "Enhancer", "Compressor", "Multi Dist", "Amp", "Stereo Width", "Auto Pan", "Noise Gate"};
    return n;
}

// the delays' note values (P1 of the tempo delays), in quarter notes
constexpr int kDelayDivs = 12;
inline const char* const* delayDivNames()
{
    static const char* const n[kDelayDivs] = {"1/32", "1/16T", "1/16", "1/8T", "1/16D", "1/8", "1/4T", "1/8D", "1/4", "1/2T", "1/4D", "1/2"};
    return n;
}
inline double delayDivQ(float p1)
{
    static const double q[kDelayDivs] = {0.125, 1.0 / 6.0, 0.25, 1.0 / 3.0, 0.375, 0.5, 2.0 / 3.0, 0.75, 1.0, 4.0 / 3.0, 1.5, 2.0};
    return q[std::min(kDelayDivs - 1, std::max(0, (int)(p1 * kDelayDivs)))];
}
inline bool isTempoDelay(int t)
{
    return t == FxDelay || t == FxPingPong || t == FxDelayVerb || t == FxModDelayVerb || t == Fx3Tap || t == Fx4Tap || t == FxDecimator;
}
inline bool isReverb(int t) { return (t >= FxHall && t <= FxRoom) || (t >= FxDeepVerb && t <= FxReverseVerb) || t == FxChorusVerb || t == FxFlangeVerb; }
inline bool addsWet(int t)
{
    return isReverb(t) || isTempoDelay(t) || t == FxTapeEcho;
}
// a reverb type's decay (P1) in seconds
inline float reverbDecay(int t, float p1)
{
    switch (t)
    {
        case FxRoom: return 0.3f * std::pow(12.0f, p1);
        case FxDeepVerb: return 1.0f * std::pow(20.0f, p1);
        case FxAmbience: return 0.2f * std::pow(8.0f, p1);
        case FxVintageRoom: return 0.3f * std::pow(10.0f, p1);
        case FxChamber: case FxChorusVerb: case FxFlangeVerb: return 0.4f * std::pow(10.0f, p1);
        case FxRichPlate: return 0.8f * std::pow(15.0f, p1);
        case FxGatedVerb: return 0.05f + 0.55f * p1;                     // the gate's time
        case FxReverseVerb: return 0.2f + 1.3f * p1;                      // the swell's length
        default: return 0.6f * std::pow(16.0f, p1);
    }
}
inline int pitchSemis(float p1) { return (int)std::lround(-12.0f + 24.0f * std::min(1.0f, std::max(0.0f, p1))); }
inline float tapeMs(float p1) { return 60.0f * std::pow(12.0f, p1); }

// what P1 and P2 show for a type (x: 0..1)
inline void fxParamText(int t, int which, float x, char* b, size_t n)
{
    const float pc = 100.0f * x;
    auto secs = [&](float s) { if (s < 1.0f) std::snprintf(b, n, "%.0f ms", s * 1000.0f); else std::snprintf(b, n, "%.2f s", s); };
    if (which == 0)
    {
        if (isTempoDelay(t)) { std::snprintf(b, n, "%s", delayDivNames()[std::min(kDelayDivs - 1, (int)(x * kDelayDivs))]); return; }
        if (isReverb(t)) { secs(reverbDecay(t, x)); return; }
        switch (t)
        {
            case FxTapeEcho: std::snprintf(b, n, "%.0f ms", tapeMs(x)); return;
            case FxDualPitch: case FxVintagePitch: std::snprintf(b, n, "%+d st", pitchSemis(x)); return;
            case FxRotary: std::snprintf(b, n, "%s", x < 0.5f ? "Slow" : "Fast"); return;
            case FxEq: std::snprintf(b, n, "Bass %+.1f dB", (x - 0.5f) * 24.0f); return;
            case FxDimension: std::snprintf(b, n, "Mode %d", std::min(4, 1 + (int)(x * 4.0f))); return;
            case FxMoodFilter: std::snprintf(b, n, "%.0f Hz", 60.0f * std::pow(133.0f, x)); return;
            case FxCompressor: std::snprintf(b, n, "%.0f dB", -36.0f * x); return;
            case FxGate: std::snprintf(b, n, "%.0f dB", -80.0f + 60.0f * x); return;
            case FxWidth: std::snprintf(b, n, "Width %.0f%%", 200.0f * x); return;
            case FxAutoPan: std::snprintf(b, n, "%.2f Hz", 0.1f * std::pow(100.0f, x)); return;
            default: break;
        }
        static const char* const name[kNumFx] = {"", "Rate", "Rate", "Rate", "Rate", "", "", "", "", "", "Drive", "", "", "", "", "", "", "",
                                                 "", "", "", "", "", "", "", "", "", "", "", "", "", "", "Highs", "", "Drive", "Drive", "", "", ""};
        std::snprintf(b, n, "%s %.0f%%", name[std::min(kNumFx - 1, std::max(0, t))], pc);
        return;
    }
    if (isReverb(t) && t != FxChorusVerb && t != FxFlangeVerb) { std::snprintf(b, n, "Tone %.0f%%", pc); return; }
    switch (t)
    {
        case FxDualPitch: std::snprintf(b, n, "%+.0f ct", -50.0f + 100.0f * x); return;
        case FxEq: std::snprintf(b, n, "Treble %+.1f dB", (x - 0.5f) * 24.0f); return;
        case FxCompressor: std::snprintf(b, n, "%.0f ms", 50.0f * std::pow(16.0f, x)); return;
        case FxGate: std::snprintf(b, n, "%.0f ms", 20.0f * std::pow(25.0f, x)); return;
        case FxWidth: std::snprintf(b, n, "Mono < %.0f Hz", 40.0f * std::pow(10.0f, x)); return;
        default: break;
    }
    static const char* const name[kNumFx] = {"", "Depth", "Depth", "Feedback", "Feedback", "Feedback", "Feedback", "", "", "", "Tone", "", "", "", "", "",
                                             "", "", "Chorus", "Feedback", "Flange", "Feedback", "Feedback", "Feedback", "Sustain", "Decimate",
                                             "Width", "Sweep", "", "Feedback", "Drive", "", "Bass", "", "Tone", "Tone", "", "Depth", ""};
    std::snprintf(b, n, "%s %.0f%%", name[std::min(kNumFx - 1, std::max(0, t))], pc);
}

// ------------------------------------------------------------------------------------------------- small blocks
struct Biquad
{
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    float tick(float x)
    {
        const float y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
    // RBJ shelves (S = 1)
    void shelf(bool high, float hz, float db, float sr)
    {
        const float A = std::pow(10.0f, db / 40.0f), w = 2.0f * 3.14159265f * hz / sr, c = std::cos(w), s = std::sin(w);
        const float al = s / 2.0f * std::sqrt(2.0f), sa = 2.0f * std::sqrt(A) * al;
        float B0, B1, B2, A0, A1, A2;
        if (!high)
        {
            B0 = A * ((A + 1) - (A - 1) * c + sa); B1 = 2 * A * ((A - 1) - (A + 1) * c); B2 = A * ((A + 1) - (A - 1) * c - sa);
            A0 = (A + 1) + (A - 1) * c + sa; A1 = -2 * ((A - 1) + (A + 1) * c); A2 = (A + 1) + (A - 1) * c - sa;
        }
        else
        {
            B0 = A * ((A + 1) + (A - 1) * c + sa); B1 = -2 * A * ((A - 1) + (A + 1) * c); B2 = A * ((A + 1) + (A - 1) * c - sa);
            A0 = (A + 1) - (A - 1) * c + sa; A1 = 2 * ((A - 1) - (A + 1) * c); A2 = (A + 1) - (A - 1) * c - sa;
        }
        b0 = B0 / A0; b1 = B1 / A0; b2 = B2 / A0; a1 = A1 / A0; a2 = A2 / A0;
    }
    void reset() { z1 = z2 = 0.0f; }
};

inline float fxSat(float x)
{
    if (x > 3.0f) return 1.0f;
    if (x < -3.0f) return -1.0f;
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

// a phaser: six all-passes swept together (200 Hz .. 3.2 kHz), with feedback; the right a quarter turn later
class Phaser
{
public:
    void prepare(float sr) { sr_ = sr; reset(); }
    void reset() { for (auto& c : z_) for (float& v : c) v = 0.0f; fb_[0] = fb_[1] = 0.0f; }
    void setup(float rateHz, float feedback) { inc_ = rack::clampf(rateHz, 0.02f, 10.0f) / sr_; fbk_ = rack::clampf(feedback, 0.0f, 0.92f); }
    void process(float inL, float inR, float& outL, float& outR)
    {
        ph_ += inc_;
        if (ph_ >= 1.0f) ph_ -= 1.0f;
        float in[2] = {inL, inR}, out[2];
        for (int c = 0; c < 2; ++c)
        {
            const float l = 0.5f + 0.5f * rack::sin01(ph_ + 0.25f * (float)c);
            const float fc = 200.0f * std::exp2(4.0f * l);
            const float t = std::tan(3.14159265f * fc / sr_);
            const float a = (t - 1.0f) / (t + 1.0f);
            float x = in[c] + fbk_ * fb_[c];
            for (int s = 0; s < 6; ++s)
            {
                const float y = a * x + z_[c][s];
                z_[c][s] = x - a * y;
                x = y;
            }
            fb_[c] = x;
            out[c] = x;
        }
        outL = out[0];
        outR = out[1];
    }

private:
    float sr_ = 44100.0f, ph_ = 0.0f, inc_ = 0.0f, fbk_ = 0.0f;
    float z_[2][6] = {}, fb_[2] = {};
};

// a string ensemble: three taps swept by a slow and a fast sine at 120 degrees
class Ensemble
{
public:
    void prepare(float sr) { sr_ = sr; line_.allocate((int)(0.05f * sr)); reset(); }
    void reset() { line_.clear(); }
    void setup(float rate, float depth) { slow_ = (0.3f + 1.2f * rate) / sr_; fast_ = (4.0f + 4.0f * rate) / sr_; depth_ = rack::clampf(depth, 0.0f, 1.0f); }
    void process(float inL, float inR, float& outL, float& outR)
    {
        line_.write(0.5f * (inL + inR));
        ps_ += slow_; if (ps_ >= 1.0f) ps_ -= 1.0f;
        pf_ += fast_; if (pf_ >= 1.0f) pf_ -= 1.0f;
        float t[3];
        for (int k = 0; k < 3; ++k)
        {
            const float o = (float)k / 3.0f;
            const float ms = 7.0f + depth_ * (3.2f * rack::sin01(ps_ + o) + 0.45f * rack::sin01(pf_ + o));
            t[k] = line_.read(ms * 0.001f * sr_);
        }
        outL = 0.6f * t[0] + 0.5f * t[1] - 0.1f * t[2];
        outR = 0.6f * t[2] + 0.5f * t[1] - 0.1f * t[0];
    }

private:
    rack::Line line_;
    float sr_ = 44100.0f, ps_ = 0, pf_ = 0.33f, slow_ = 0, fast_ = 0, depth_ = 0.5f;
};

// a dimension chorus: one line, two taps moving in opposite directions on one slow triangle (left and right),
// shallow and wide; four modes (rate and depth), the wet added in phase so mono stays whole
class Dimension
{
public:
    void prepare(float sr) { sr_ = sr; line_.allocate((int)(0.03f * sr)); reset(); }
    void reset() { line_.clear(); lpL_.z = lpR_.z = 0.0f; }
    void setup(int mode, float width)
    {
        static const float kRate[4] = {0.25f, 0.4f, 0.5f, 0.55f}, kDepth[4] = {0.35f, 0.6f, 0.9f, 1.25f};
        const int m = std::min(3, std::max(0, mode));
        inc_ = kRate[m] / sr_;
        depth_ = kDepth[m] * 0.001f * sr_;
        width_ = width;
        a_ = rack::onePoleCoef(9000.0f, sr_);
    }
    void process(float inL, float inR, float& outL, float& outR)
    {
        line_.write(0.5f * (inL + inR));
        ph_ += inc_; if (ph_ >= 1.0f) ph_ -= 1.0f;
        const float t = rack::tri01(ph_);
        const float base = 0.0065f * sr_;
        const float a = lpL_.lp(line_.read(base + depth_ * t), a_), b = lpR_.lp(line_.read(base - depth_ * t), a_);
        outL = a + (1.0f - width_) * b;
        outR = b + (1.0f - width_) * a;
        outL *= 0.8f;
        outR *= 0.8f;
        (void)inL; (void)inR;
    }

private:
    rack::Line line_;
    rack::OnePole lpL_, lpR_;
    float sr_ = 44100.0f, ph_ = 0, inc_ = 0, depth_ = 0, width_ = 0.5f, a_ = 0.5f;
};

// a tape echo: one head on a wandering tape (wow and flutter), the feedback darkened and saturated, so it can be
// pushed past one and stays in hand
class TapeEcho
{
public:
    void prepare(float sr) { sr_ = sr; line_.allocate((int)(0.8f * sr)); reset(); }
    void reset() { line_.clear(); lp_.z = hp_.z = 0.0f; d_ = 0.0f; }
    void setup(float ms, float sustain)
    {
        target_ = rack::clampf(ms, 20.0f, 760.0f) * 0.001f * sr_;
        if (d_ <= 0.0f) d_ = target_;
        fb_ = 1.1f * sustain;
        lpA_ = rack::onePoleCoef(2600.0f, sr_);
        hpA_ = rack::onePoleCoef(140.0f, sr_);
        wow_ = 0.6f / sr_;
        flt_ = 7.0f / sr_;
    }
    void process(float inL, float inR, float& outL, float& outR)
    {
        d_ += 0.0004f * (target_ - d_);
        pw_ += wow_; if (pw_ >= 1.0f) pw_ -= 1.0f;
        pf_ += flt_; if (pf_ >= 1.0f) pf_ -= 1.0f;
        const float m = 1.0f + 0.0035f * rack::sin01(pw_) + 0.0012f * rack::sin01(pf_);
        const float y = line_.read(d_ * m);
        float f = lp_.lp(y, lpA_);
        f = hp_.hp(f, hpA_);
        line_.write(fxSat(0.5f * (inL + inR) + fb_ * f));
        const float y2 = line_.read(d_ * m * 1.012f);
        outL = y;
        outR = 0.85f * y2 + 0.15f * y;
    }

private:
    rack::Line line_;
    rack::OnePole lp_, hp_;
    float sr_ = 44100.0f, target_ = 1, d_ = 0, fb_ = 0, lpA_ = 0.3f, hpA_ = 0.01f, wow_ = 0, flt_ = 0, pw_ = 0, pf_ = 0.4f;
};

// four taps on one line (a quarter, a half, three quarters and all of the time), panned left and right
class FourTap
{
public:
    void prepare(float sr) { sr_ = sr; line_.allocate((int)(2.1f * sr)); reset(); }
    void reset() { line_.clear(); lp_.z = 0.0f; d_ = 0.0f; }
    void setup(float samples, float fb) { t_ = samples; if (d_ <= 0.0f) d_ = samples; fb_ = 0.85f * fb; a_ = rack::onePoleCoef(6000.0f, sr_); }
    void process(float inL, float inR, float& outL, float& outR)
    {
        d_ += 0.0007f * (t_ - d_);
        const float a = line_.read(0.25f * d_), b = line_.read(0.5f * d_), c = line_.read(0.75f * d_), e = line_.read(d_);
        line_.write(0.5f * (inL + inR) + fb_ * lp_.lp(e, a_));
        outL = 0.45f * a + 0.75f * c + 0.6f * e;
        outR = 0.6f * b + 0.6f * e;
    }

private:
    rack::Line line_;
    rack::OnePole lp_;
    float sr_ = 44100.0f, t_ = 1, d_ = 0, fb_ = 0, a_ = 0.5f;
};

// a mood filter: a four-pole low-pass per channel, its cutoff moved by an envelope of the input and a slow sine
class MoodFilter
{
public:
    void prepare(float sr) { sr_ = sr; reset(); }
    void reset() { for (auto& c : s_) for (float& v : c) v = 0.0f; env_ = 0.0f; }
    void setup(float baseHz, float sweep) { base_ = baseHz; sweep_ = sweep; inc_ = 0.25f / sr_; atk_ = rack::onePoleCoef(60.0f, sr_); rel_ = rack::onePoleCoef(6.0f, sr_); }
    void process(float inL, float inR, float& outL, float& outR)
    {
        const float lvl = std::fabs(inL) + std::fabs(inR);
        env_ += (lvl > env_ ? atk_ : rel_) * (lvl - env_);
        ph_ += inc_; if (ph_ >= 1.0f) ph_ -= 1.0f;
        const float oct = sweep_ * (4.0f * std::min(1.0f, env_ * 2.0f) + 1.0f * rack::sin01(ph_));
        const float fc = rack::clampf(base_ * std::exp2(oct), 30.0f, 0.42f * sr_);
        const float g = std::tan(3.14159265f * fc / sr_), G = g / (1.0f + g), k = 2.4f;
        float in[2] = {inL, inR}, out[2];
        for (int c = 0; c < 2; ++c)
        {
            const float b = 1.0f - G;
            const float S = G * G * G * b * s_[c][0] + G * G * b * s_[c][1] + G * b * s_[c][2] + b * s_[c][3];
            float u = fxSat((in[c] - k * S) / (1.0f + k * G * G * G * G));
            for (int i = 0; i < 4; ++i)
            {
                const float v = (u - s_[c][i]) * G;
                const float lp = v + s_[c][i];
                s_[c][i] = lp + v;
                u = lp;
            }
            out[c] = u * (1.0f + 0.5f * k);
        }
        outL = out[0];
        outR = out[1];
    }

private:
    float sr_ = 44100.0f, base_ = 500, sweep_ = 0, inc_ = 0, ph_ = 0, env_ = 0, atk_ = 0.1f, rel_ = 0.01f;
    float s_[2][4] = {};
};

// ------------------------------------------------------------------------------------------------- one slot
// every kind of effect ready (allocated once), the chosen type runs
class FxSlot
{
public:
    int type = FxOff;
    float mix = 0.0f;

    void prepare(float sr)
    {
        sr_ = sr;
        reverb_.prepare(sr);
        delay_.prepare(sr, 2.1f);
        chorus_.prepare(sr);
        flanger_.prepare(sr);
        phaser_.prepare(sr);
        ensemble_.prepare(sr);
        dimension_.prepare(sr);
        tape_.prepare(sr);
        fourTap_.prepare(sr);
        mood_.prepare(sr);
        pitchA_.prepare(sr);
        pitchB_.prepare(sr);
        rotary_.prepare(sr);
        autopan_.prepare(sr);
        reset();
    }
    void reset()
    {
        reverb_.reset(); delay_.reset(); chorus_.reset(); flanger_.reset(); phaser_.reset(); ensemble_.reset();
        dimension_.reset(); tape_.reset(); fourTap_.reset(); mood_.reset(); pitchA_.reset(); pitchB_.reset(); rotary_.reset(); autopan_.reset();
        for (auto* f : {&lp1_, &lp2_, &hp1_, &hp2_, &bL_, &bR_, &hL_, &hR_, &mL_, &mR_, &sLo_}) f->z = 0.0f;
        for (auto& q : eq_) q.reset();
        env_ = 0.0f; gate_ = 0.0f; hold_ = 0; held_[0] = held_[1] = 0.0f; count_ = 0; gr_ = 1.0f;
    }

    void setup(int t, float m, float p1, float p2, double bpm, int blockFrames)
    {
        if (t != type) { type = t; reset(); }
        mix = m;
        p1_ = p1;
        p2_ = p2;
        const float sr = sr_;
        const float divT = rack::clampf((float)(delayDivQ(p1) * 60.0 / std::max(30.0, bpm)) * sr, 1.0f, 2.0f * sr);
        auto verb = [&](int rt, float pre, float size, float diff, float damp) {
            reverb_.setup({rt, pre, reverbDecay(t, p1), size, diff, damp, 70.0f, 12000.0f});
        };
        switch (t)
        {
            case FxChorus:
                chorus_.setup({rack::Chorus::Stereo, 0.15f + 2.5f * p1 * p1, 0.25f + 0.75f * p2, 4.5f, 0.0f, 1.0f});
                bbdA_ = rack::onePoleCoef(7000.0f, sr);
                break;
            case FxEnsemble: ensemble_.setup(p1, p2); bbdA_ = rack::onePoleCoef(9000.0f, sr); break;
            case FxFlanger: flanger_.setup({0.05f + 3.0f * p1 * p1, 0.8f, 1.2f, -0.2f + 1.1f * p2, false, true}); break;
            case FxPhaser: phaser_.setup(0.05f + 4.0f * p1 * p1, 0.85f * p2); break;
            case FxDelay: delay_.setup({rack::Delay::Stereo, divT, divT, divT, 0.9f * p2, 0.9f * p2, 6500.0f, 90.0f}); break;
            case FxPingPong: delay_.setup({rack::Delay::PingPong, divT, divT, divT, 0.9f * p2, 0.9f * p2, 6500.0f, 90.0f}); break;
            case FxHall: verb(rack::Reverb::Hall, 20.0f, 0.8f, 0.75f, 1500.0f * std::pow(8.0f, p2)); break;
            case FxPlate: verb(rack::Reverb::Plate, 8.0f, 0.8f, 0.75f, 1500.0f * std::pow(8.0f, p2)); break;
            case FxRoom: verb(rack::Reverb::Room, 10.0f, 0.8f, 0.75f, 1500.0f * std::pow(8.0f, p2)); break;
            case FxDrive: drive_ = 1.0f + 15.0f * p1 * p1; toneA_ = rack::onePoleCoef(1200.0f * std::pow(12.0f, p2), sr); break;
            case FxDeepVerb:
                verb(rack::Reverb::Hall, 35.0f, 1.0f, 0.88f, 1000.0f * std::pow(10.0f, p2));
                chorus_.setup({rack::Chorus::Stereo, 0.3f, 0.5f, 6.0f, 0.0f, 1.0f});
                break;
            case FxAmbience: verb(rack::Reverb::Ambience, 4.0f, 0.7f, 0.8f, 2000.0f * std::pow(6.0f, p2)); break;
            case FxVintageRoom: verb(rack::Reverb::Room, 12.0f, 0.45f, 0.5f, 800.0f * std::pow(6.0f, p2)); break;
            case FxChamber: verb(rack::Reverb::Hall, 15.0f, 0.45f, 0.8f, 1500.0f * std::pow(8.0f, p2)); break;
            case FxRichPlate: verb(rack::Reverb::Plate, 22.0f, 1.0f, 0.9f, 2000.0f * std::pow(6.0f, p2)); break;
            case FxGatedVerb:
                reverb_.setup({rack::Reverb::Room, 5.0f, 2.5f, 0.9f, 0.85f, 1500.0f * std::pow(8.0f, p2), 90.0f, 12000.0f});
                holdN_ = (int)(reverbDecay(t, p1) * sr);
                gateA_ = rack::onePoleCoef(60.0f, sr);
                break;
            case FxReverseVerb: verb(rack::Reverb::Reverse, 5.0f, 0.8f, 0.7f, 2000.0f * std::pow(6.0f, p2)); break;
            case FxChorusVerb:
                chorus_.setup({rack::Chorus::Stereo, 0.6f, 0.2f + 0.8f * p2, 5.0f, 0.0f, 1.0f});
                verb(rack::Reverb::Hall, 15.0f, 0.45f, 0.8f, 3500.0f);
                break;
            case FxDelayVerb:
                delay_.setup({rack::Delay::Stereo, divT, divT * 1.0f, divT, 0.85f * p2, 0.85f * p2, 5500.0f, 100.0f});
                reverb_.setup({rack::Reverb::Hall, 10.0f, 1.6f, 0.5f, 0.8f, 3500.0f, 90.0f, 12000.0f});
                break;
            case FxFlangeVerb:
                flanger_.setup({0.1f + 1.5f * p2 * p2, 0.8f, 1.5f, 0.5f, false, true});
                verb(rack::Reverb::Hall, 15.0f, 0.45f, 0.8f, 3500.0f);
                break;
            case FxModDelayVerb:
                delay_.setup({rack::Delay::PingPong, divT, divT, divT, 0.85f * p2, 0.85f * p2, 5000.0f, 100.0f});
                chorus_.setup({rack::Chorus::Stereo, 0.8f, 0.6f, 6.0f, 0.0f, 1.0f});
                reverb_.setup({rack::Reverb::Plate, 10.0f, 1.8f, 0.6f, 0.8f, 4000.0f, 90.0f, 12000.0f});
                break;
            case Fx3Tap: delay_.setup({rack::Delay::MultiTap, 0.5f * divT, 0.75f * divT, divT, 0.85f * p2, 0.85f * p2, 6000.0f, 90.0f}); break;
            case Fx4Tap: fourTap_.setup(divT, p2); break;
            case FxTapeEcho: tape_.setup(tapeMs(p1), p2); break;
            case FxDecimator:
                delay_.setup({rack::Delay::Stereo, divT, divT, divT, 0.6f, 0.6f, 9000.0f, 90.0f});
                decimN_ = 1 + (int)(15.0f * p2 * p2);
                bits_ = std::exp2(12.0f - 8.0f * p2);
                break;
            case FxDimension: dimension_.setup(std::min(3, (int)(p1 * 4.0f)), p2); break;
            case FxMoodFilter: mood_.setup(60.0f * std::pow(133.0f, p1), p2); break;
            case FxDualPitch:
            {
                const float semis = (float)pitchSemis(p1), cents = -50.0f + 100.0f * p2;
                pitchA_.setup({std::exp2(semis / 12.0f), 1.0f, 0.0f});
                pitchB_.setup({std::exp2((semis + cents * 0.01f) / 12.0f), 0.004f * sr, 0.0f});
                break;
            }
            case FxVintagePitch:
            {
                const float semis = (float)pitchSemis(p1);
                pitchA_.setup({std::exp2((semis + 0.06f) / 12.0f), 0.05f * sr, 0.85f * p2});
                pitchB_.setup({std::exp2((semis - 0.06f) / 12.0f), 0.07f * sr, 0.85f * p2});
                hcA_ = rack::onePoleCoef(6000.0f, sr);
                break;
            }
            case FxRotary: rotary_.setup({p1 >= 0.5f, 0.75f, 6.6f, 1.1f, 0.5f, p2, 1.0f}, std::max(1, blockFrames)); break;
            case FxEq:
                eq_[0].shelf(false, 120.0f, (p1 - 0.5f) * 24.0f, sr); eq_[1].shelf(false, 120.0f, (p1 - 0.5f) * 24.0f, sr);
                eq_[2].shelf(true, 6000.0f, (p2 - 0.5f) * 24.0f, sr); eq_[3].shelf(true, 6000.0f, (p2 - 0.5f) * 24.0f, sr);
                break;
            case FxEnhancer: hpA_ = rack::onePoleCoef(3000.0f, sr); lpA_ = rack::onePoleCoef(110.0f, sr); break;
            case FxCompressor:
                thr_ = std::pow(10.0f, -36.0f * p1 / 20.0f);
                atkC_ = rack::onePoleCoef(1.0f / (2.0f * 3.14159265f * 0.006f), sr);
                relC_ = rack::onePoleCoef(1.0f / (2.0f * 3.14159265f * 0.05f * std::pow(16.0f, p2)), sr);
                makeup_ = std::pow(10.0f, 36.0f * p1 * 0.5f * 0.75f / 20.0f);
                break;
            case FxMultiDist: drive_ = 1.0f + 24.0f * p1 * p1; lpA_ = rack::onePoleCoef(250.0f, sr); hpA_ = rack::onePoleCoef(2500.0f, sr);
                toneA_ = rack::onePoleCoef(2000.0f * std::pow(4.0f, p2), sr); break;
            case FxAmp: drive_ = 1.0f + 30.0f * p1 * p1; hpA_ = rack::onePoleCoef(90.0f, sr); toneA_ = rack::onePoleCoef(1800.0f * std::pow(4.0f, p2), sr); break;
            case FxWidth: width_ = 2.0f * p1; lpA_ = rack::onePoleCoef(40.0f * std::pow(10.0f, p2), sr); break;
            case FxAutoPan: autopan_.setup({0.1f * std::pow(100.0f, p1), p2, 0}); break;
            case FxGate:
                thr_ = std::pow(10.0f, (-80.0f + 60.0f * p1) / 20.0f);
                relC_ = rack::onePoleCoef(1.0f / (2.0f * 3.14159265f * 0.001f * 20.0f * std::pow(25.0f, p2)), sr);
                atkC_ = rack::onePoleCoef(1.0f / (2.0f * 3.14159265f * 0.0005f), sr);
                break;
            default: break;
        }
    }

    void process(float& L, float& R)
    {
        if (type == FxOff || mix <= 0.0f) return;
        float wl = 0.0f, wr = 0.0f;
        const float x = 0.5f * (L + R);
        switch (type)
        {
            case FxChorus: chorus_.process(L, R, wl, wr); wl = bL_.lp(wl, bbdA_); wr = bR_.lp(wr, bbdA_); break;
            case FxEnsemble: ensemble_.process(L, R, wl, wr); wl = bL_.lp(wl, bbdA_); wr = bR_.lp(wr, bbdA_); break;
            case FxFlanger: flanger_.process(L, R, wl, wr); break;
            case FxPhaser: phaser_.process(L, R, wl, wr); break;
            case FxDelay: case FxPingPong: case Fx3Tap: delay_.process(L, R, wl, wr); break;
            case FxHall: case FxPlate: case FxRoom: case FxAmbience: case FxVintageRoom: case FxChamber: case FxRichPlate: case FxReverseVerb:
                reverb_.process(x, wl, wr);
                break;
            case FxDrive:
            {
                const float comp = 1.0f / std::sqrt(drive_);
                wl = hL_.lp(fxSat(L * drive_) * comp, toneA_);
                wr = hR_.lp(fxSat(R * drive_) * comp, toneA_);
                break;
            }
            case FxDeepVerb:
            {
                float a, b;
                reverb_.process(x, a, b);
                chorus_.process(a, b, wl, wr);
                wl = 0.6f * a + 0.7f * wl;
                wr = 0.6f * b + 0.7f * wr;
                break;
            }
            case FxGatedVerb:
            {
                reverb_.process(x, wl, wr);
                // the gate: open while the input plays and for the time set after it, then shut in 15 ms
                const float lvl = std::fabs(x);
                env_ += (lvl > env_ ? 0.3f : 0.002f) * (lvl - env_);
                if (env_ > 0.01f) hold_ = holdN_;
                else if (hold_ > 0) --hold_;
                gate_ += gateA_ * ((hold_ > 0 ? 1.0f : 0.0f) - gate_);
                wl *= gate_ * 1.4f;
                wr *= gate_ * 1.4f;
                break;
            }
            case FxChorusVerb:
            {
                float cl, cr, rl, rr;
                chorus_.process(L, R, cl, cr);
                reverb_.process(0.5f * (L + R + cl + cr), rl, rr);
                wl = 0.5f * cl + rl;
                wr = 0.5f * cr + rr;
                break;
            }
            case FxDelayVerb:
            {
                float dl, dr, rl, rr;
                delay_.process(L, R, dl, dr);
                reverb_.process(0.5f * (dl + dr) + 0.25f * x, rl, rr);
                wl = 0.8f * dl + 0.7f * rl;
                wr = 0.8f * dr + 0.7f * rr;
                break;
            }
            case FxFlangeVerb:
            {
                float fl, fr, rl, rr;
                flanger_.process(L, R, fl, fr);
                reverb_.process(0.5f * (fl + fr), rl, rr);
                wl = 0.5f * fl + rl;
                wr = 0.5f * fr + rr;
                break;
            }
            case FxModDelayVerb:
            {
                float dl, dr, cl, cr, rl, rr;
                delay_.process(L, R, dl, dr);
                chorus_.process(dl, dr, cl, cr);
                reverb_.process(0.5f * (cl + cr) + 0.2f * x, rl, rr);
                wl = 0.7f * cl + 0.6f * rl;
                wr = 0.7f * cr + 0.6f * rr;
                break;
            }
            case Fx4Tap: fourTap_.process(L, R, wl, wr); break;
            case FxTapeEcho: tape_.process(L, R, wl, wr); break;
            case FxDecimator:
            {
                float dl, dr;
                delay_.process(L, R, dl, dr);
                // sample and hold at a lower rate, fewer bits
                if (++count_ >= decimN_) { count_ = 0; held_[0] = std::round(dl * bits_) / bits_; held_[1] = std::round(dr * bits_) / bits_; }
                wl = held_[0];
                wr = held_[1];
                break;
            }
            case FxDimension: dimension_.process(L, R, wl, wr); break;
            case FxMoodFilter: mood_.process(L, R, wl, wr); break;
            case FxDualPitch: wl = pitchA_.process(x); wr = pitchB_.process(x); break;
            case FxVintagePitch: wl = lp1_.lp(pitchA_.process(x), hcA_); wr = lp2_.lp(pitchB_.process(x), hcA_); break;
            case FxRotary: rotary_.process(L, R, wl, wr); break;
            case FxEq: wl = eq_[2].tick(eq_[0].tick(L)); wr = eq_[3].tick(eq_[1].tick(R)); break;
            case FxEnhancer:
            {
                // the highs a little driven (new harmonics up there), the bass a little louder
                const float hl = L - lp1_.lp(L, hpA_), hr = R - lp2_.lp(R, hpA_);
                wl = L + p1_ * 0.6f * fxSat(3.0f * hl) + p2_ * 1.2f * bL_.lp(L, lpA_);
                wr = R + p1_ * 0.6f * fxSat(3.0f * hr) + p2_ * 1.2f * bR_.lp(R, lpA_);
                break;
            }
            case FxCompressor:
            {
                const float lvl = std::max(std::fabs(L), std::fabs(R));
                env_ += (lvl > env_ ? atkC_ : relC_) * (lvl - env_);
                const float over = env_ > thr_ ? std::pow(env_ / thr_, 1.0f / 4.0f - 1.0f) : 1.0f;     // 4:1
                gr_ = over;
                wl = L * gr_ * makeup_;
                wr = R * gr_ * makeup_;
                break;
            }
            case FxMultiDist:
            {
                // three bands, each driven, put back together, then the cabinet's high cut
                float in[2] = {L, R}, out[2];
                rack::OnePole* lo[2] = {&lp1_, &lp2_};
                rack::OnePole* hi[2] = {&hp1_, &hp2_};
                rack::OnePole* cab[2] = {&hL_, &hR_};
                for (int c = 0; c < 2; ++c)
                {
                    const float low = lo[c]->lp(in[c], lpA_);
                    const float high = in[c] - (c ? mR_ : mL_).lp(in[c], hpA_);
                    const float mid = in[c] - low - high;
                    (void)hi;
                    const float y = 0.8f * fxSat(low * drive_ * 0.5f) + fxSat(mid * drive_) + 0.6f * fxSat(high * drive_ * 1.5f);
                    out[c] = cab[c]->lp(y, toneA_) * 0.5f;
                }
                wl = out[0];
                wr = out[1];
                break;
            }
            case FxAmp:
            {
                float in[2] = {L, R}, out[2];
                rack::OnePole* h[2] = {&hp1_, &hp2_};
                rack::OnePole* cab[2] = {&hL_, &hR_};
                for (int c = 0; c < 2; ++c)
                {
                    float y = h[c]->hp(in[c], hpA_);
                    y = fxSat(y * drive_);                                  // the preamp
                    y = fxSat(1.6f * y + 0.1f) - fxSat(0.1f);               // the power stage, a little uneven
                    out[c] = cab[c]->lp(y, toneA_) * 0.45f;
                }
                wl = out[0];
                wr = out[1];
                break;
            }
            case FxWidth:
            {
                const float m = 0.5f * (L + R);
                float s = 0.5f * (L - R);
                s -= sLo_.lp(s, lpA_);                                       // the bass mono
                s *= width_;
                wl = m + s;
                wr = m - s;
                break;
            }
            case FxAutoPan: autopan_.process(L, R, wl, wr); break;
            case FxGate:
            {
                const float lvl = std::max(std::fabs(L), std::fabs(R));
                env_ += (lvl > env_ ? 0.5f : 0.002f) * (lvl - env_);
                gate_ += (env_ > thr_ ? atkC_ : relC_) * ((env_ > thr_ ? 1.0f : 0.0f) - gate_);
                wl = L * gate_;
                wr = R * gate_;
                break;
            }
            default: return;
        }
        const float m = mix;
        if (addsWet(type))
        {
            const float wet = m * (isReverb(type) ? 0.9f : 0.8f);
            L = L * (1.0f - 0.35f * m) + wl * wet;
            R = R * (1.0f - 0.35f * m) + wr * wet;
        }
        else
        {
            const float dry = std::cos(0.5f * 3.14159265f * m), wet = std::sin(0.5f * 3.14159265f * m);
            L = L * dry + wl * wet;
            R = R * dry + wr * wet;
        }
    }

private:
    float sr_ = 44100.0f, p1_ = 0.5f, p2_ = 0.5f;
    rack::Reverb reverb_;
    rack::Delay delay_;
    rack::Chorus chorus_;
    rack::Flanger flanger_;
    rack::PitchShifter pitchA_, pitchB_;
    rack::Rotary rotary_;
    rack::AutoPan autopan_;
    Phaser phaser_;
    Ensemble ensemble_;
    Dimension dimension_;
    TapeEcho tape_;
    FourTap fourTap_;
    MoodFilter mood_;
    Biquad eq_[4];
    rack::OnePole lp1_, lp2_, hp1_, hp2_, bL_, bR_, hL_, hR_, mL_, mR_, sLo_;
    float bbdA_ = 0.5f, toneA_ = 0.5f, drive_ = 1.0f, hpA_ = 0.1f, lpA_ = 0.1f, hcA_ = 0.5f, gateA_ = 0.1f;
    float env_ = 0, gate_ = 0, thr_ = 0.1f, atkC_ = 0.1f, relC_ = 0.01f, makeup_ = 1, gr_ = 1, width_ = 1;
    int hold_ = 0, holdN_ = 1000, decimN_ = 1, count_ = 0;
    float bits_ = 4096.0f, held_[2] = {0, 0};
};

}  // namespace envfx
