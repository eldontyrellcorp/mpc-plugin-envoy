// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Stephane Schmitz
//
// Effect blocks (from Rack-95, same author): reverb, delay, chorus, flanger, pitch shifter, rotary speaker ("Lezlie") and auto pan.
// Each block is mono or stereo in, stereo out, and gives its wet signal only; the configurations (configs.h) chain
// them and mix. Everything is allocated in prepare(); process functions allocate nothing and use no locks.
// Per-sample work is plain arithmetic: LFOs are phase accumulators with a parabolic sine, coefficients are worked
// out once per block (setup()).
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace rack {

constexpr float kPi = 3.14159265358979f;
constexpr float kTwoPi = 6.28318530717959f;

inline float clampf(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }
inline float wrap01(float p) { return p - std::floor(p); }
// sine of phase in [0,1): parabola with one correction (error < 0.1 %)
inline float sin01(float ph)
{
    float x = 1.0f - 2.0f * wrap01(ph);                 // 1..-1
    float y = 4.0f * x * (1.0f - std::fabs(x));
    return 0.225f * (y * std::fabs(y) - y) + y;
}
inline float tri01(float ph) { const float p = wrap01(ph); return p < 0.5f ? 4.0f * p - 1.0f : 3.0f - 4.0f * p; }
inline float onePoleCoef(float hz, float sr) { return 1.0f - std::exp(-kTwoPi * clampf(hz, 1.0f, 0.45f * sr) / sr); }
inline float softclip(float x) { x = clampf(x, -3.0f, 3.0f); return x * (27.0f + x * x) / (27.0f + 9.0f * x * x); }

// A delay buffer, a power of two long. write() then read(d): d samples ago (fractional: linear interpolation).
class Line
{
public:
    void allocate(int minLen)
    {
        int n = 1;
        while (n < minLen + 4) n <<= 1;
        buf_.assign((size_t)n, 0.0f);
        mask_ = n - 1;
        pos_ = 0;
    }
    void clear() { std::fill(buf_.begin(), buf_.end(), 0.0f); }
    int size() const { return mask_ + 1; }
    void write(float x) { pos_ = (pos_ + 1) & mask_; buf_[(size_t)pos_] = x; }
    float tap(int d) const { return buf_[(size_t)((pos_ - d) & mask_)]; }
    float read(float d) const
    {
        d = clampf(d, 0.0f, (float)(mask_ - 2));
        const int i = (int)d;
        const float f = d - (float)i;
        const float a = buf_[(size_t)((pos_ - i) & mask_)], b = buf_[(size_t)((pos_ - i - 1) & mask_)];
        return a + (b - a) * f;
    }

private:
    std::vector<float> buf_;
    int mask_ = 0, pos_ = 0;
};

struct OnePole
{
    float z = 0.0f;
    float lp(float x, float a) { z += a * (x - z); return z; }
    float hp(float x, float a) { z += a * (x - z); return x - z; }
};

// A Schroeder allpass on its own line.
struct Allpass
{
    Line line;
    int d = 1;
    float process(float x, float g)
    {
        const float v = line.tap(d - 1);
        const float w = x + g * v;
        line.write(w);
        return v - g * w;
    }
};

// ------------------------------------------------------------------------------------------- reverb
// Five types: Concert Hall, Real Room, Ambience, Plate (dense diffusion, no early reflections) and Reverse
// (a rising cloud of taps that stops: the sound swells and cuts). An 8-line feedback delay network with a
// Householder matrix, a low-pass in each line (HF damping), two lines slowly modulated, early reflections
// from the pre-delay line.
class Reverb
{
public:
    enum Type { Hall = 0, Room, Ambience, Plate, Reverse };
    struct Params { int type; float preMs, decayS, size, diffusion, dampHz, loCutHz, hiCutHz; };

    void prepare(float sr)
    {
        sr_ = sr;
        pre_.allocate((int)(sr * 1.8f));                // pre-delay (250 ms) + the reverse cloud (1.5 s)
        for (int i = 0; i < 8; ++i) fdn_[i].allocate((int)(kBase[i] * 1.6f * sr / 44100.0f) + 64);
        for (int i = 0; i < 4; ++i) { inAp_[i].line.allocate((int)(kAp[i] * 1.6f * sr / 44100.0f) + 4); }
        for (int i = 0; i < 2; ++i) { outAp_[i].line.allocate((int)(kOutAp[i] * 1.6f * sr / 44100.0f) + 4); }
        reset();
    }
    void reset()
    {
        pre_.clear();
        for (auto& l : fdn_) l.clear();
        for (auto& a : inAp_) a.line.clear();
        for (auto& a : outAp_) a.line.clear();
        for (auto& f : damp_) f.z = 0.0f;
        lo_.z = hi_.z = 0.0f;
        lfo_ = 0.0f;
    }

    void setup(const Params& p)
    {
        p_ = p;
        // the type's room: line lengths' scale, early reflections, diffusion
        static const float kScale[5] = {1.25f, 0.62f, 0.34f, 0.85f, 0.5f};
        static const float kEr[5] = {0.35f, 0.75f, 0.9f, 0.0f, 0.0f};
        const float scale = kScale[p.type] * (0.55f + 0.9f * clampf(p.size, 0.0f, 1.0f)) * sr_ / 44100.0f;
        erLevel_ = kEr[p.type];
        for (int i = 0; i < 8; ++i)
        {
            len_[i] = clampf(kBase[i] * scale, 16.0f, (float)fdn_[i].size() - 40.0f);
            gain_[i] = std::pow(10.0f, -3.0f * len_[i] / (clampf(p.decayS, 0.1f, 30.0f) * sr_));
        }
        const float apScale = (p.type == Plate ? 1.0f : 0.7f) * sr_ / 44100.0f;
        for (int i = 0; i < 4; ++i) inAp_[i].d = (int)clampf(kAp[i] * apScale, 2.0f, (float)inAp_[i].line.size() - 4);
        for (int i = 0; i < 2; ++i) outAp_[i].d = (int)clampf(kOutAp[i] * apScale, 2.0f, (float)outAp_[i].line.size() - 4);
        apG_ = clampf(p.diffusion, 0.0f, 1.0f) * (p.type == Plate ? 0.78f : 0.7f);
        dampA_ = onePoleCoef(p.dampHz, sr_);
        loA_ = onePoleCoef(p.loCutHz, sr_);
        hiA_ = onePoleCoef(p.hiCutHz, sr_);
        preD_ = clampf(p.preMs, 0.0f, 250.0f) * 0.001f * sr_ + 1.0f;
        lfoInc_ = 0.7f / sr_;
        modDepth_ = (p.type == Plate ? 6.0f : 12.0f) * sr_ / 44100.0f;
        // the reverse cloud: 24 taps from the pre-delay over the length "decay" (0.1..1.5 s), louder and louder
        revLen_ = clampf(p.decayS, 0.1f, 1.5f) * sr_;
        for (int k = 0; k < kRevTaps; ++k)
        {
            const float t = (k + 0.5f) / kRevTaps;
            revD_[k] = preD_ + revLen_ * (1.0f - t) * (0.96f + 0.08f * kJit[k % 8]);
            revG_[k] = (0.15f + 0.85f * t * t) * 0.32f * ((k & 1) ? 1.0f : -1.0f);
        }
    }

    // mono in, stereo wet out
    void process(float in, float& outL, float& outR)
    {
        float x = hi_.lp(in, hiA_);
        x = lo_.hp(x, loA_);
        pre_.write(x);
        if (p_.type == Reverse)
        {
            float l = 0.0f, r = 0.0f;
            for (int k = 0; k < kRevTaps; k += 2) { l += revG_[k] * pre_.read(revD_[k]); r += revG_[k + 1] * pre_.read(revD_[k + 1]); }
            l = inAp_[0].process(l, apG_ * 0.8f);
            r = inAp_[1].process(r, apG_ * 0.8f);
            outL = l;
            outR = r;
            return;
        }
        const float d = pre_.read(preD_);
        // early reflections: eight taps after the pre-delay, panned
        float erL = 0.0f, erR = 0.0f;
        if (erLevel_ > 0.0f)
        {
            const float sc = len_[0] / kBase[0];
            for (int k = 0; k < 8; ++k)
            {
                const float v = pre_.read(preD_ + kErT[k] * sc) * kErG[k];
                if (k & 1) erR += v; else erL += v;
            }
            erL *= erLevel_;
            erR *= erLevel_;
        }
        // input diffusion
        float s = d;
        for (int i = 0; i < 4; ++i) s = inAp_[i].process(s, apG_);
        // the network
        lfo_ += lfoInc_;
        if (lfo_ >= 1.0f) lfo_ -= 1.0f;
        float y[8];
        y[0] = fdn_[0].read(len_[0] + modDepth_ * (1.0f + sin01(lfo_)));
        y[1] = fdn_[1].read(len_[1] + modDepth_ * (1.0f + sin01(lfo_ + 0.33f)));
        for (int i = 2; i < 8; ++i) y[i] = fdn_[i].tap((int)len_[i]);
        float sum = 0.0f;
        for (int i = 0; i < 8; ++i) { y[i] = damp_[i].lp(y[i], dampA_) * gain_[i]; sum += y[i]; }
        sum *= 0.25f;                                        // Householder: y - 2/N sum
        for (int i = 0; i < 8; ++i) fdn_[i].write(y[i] - sum + s * kInG[i]);
        float l = (y[0] - y[2] + y[4] - y[6] + 0.6f * (y[1] + y[5])) * 0.5f;
        float r = (y[1] - y[3] + y[5] - y[7] + 0.6f * (y[2] + y[6])) * 0.5f;
        l = outAp_[0].process(l, 0.5f);
        r = outAp_[1].process(r, 0.5f);
        outL = l + erL;
        outR = r + erR;
    }

private:
    static constexpr float kBase[8] = {1557, 1617, 1491, 1422, 1277, 1356, 1188, 1116};   // Freeverb's combs
    static constexpr float kAp[4] = {142, 107, 379, 277};
    static constexpr float kOutAp[2] = {556, 441};
    static constexpr float kInG[8] = {0.5f, -0.5f, 0.5f, 0.5f, -0.5f, 0.5f, -0.5f, -0.5f};
    static constexpr float kErT[8] = {190, 360, 520, 760, 950, 1190, 1440, 1730};
    static constexpr float kErG[8] = {0.84f, 0.75f, 0.66f, 0.58f, 0.5f, 0.42f, 0.35f, 0.28f};
    static constexpr float kJit[8] = {0.1f, 0.9f, 0.4f, 0.7f, 0.2f, 1.0f, 0.5f, 0.0f};
    static constexpr int kRevTaps = 24;

    Params p_{};
    float sr_ = 44100.0f;
    Line pre_, fdn_[8];
    Allpass inAp_[4], outAp_[2];
    OnePole damp_[8], lo_, hi_;
    float len_[8]{}, gain_[8]{}, apG_ = 0.6f, dampA_ = 1.0f, loA_ = 0.0f, hiA_ = 1.0f, preD_ = 1.0f, erLevel_ = 0.0f;
    float lfo_ = 0.0f, lfoInc_ = 0.0f, modDepth_ = 0.0f, revLen_ = 1.0f;
    float revD_[kRevTaps]{}, revG_[kRevTaps]{};
};

// ------------------------------------------------------------------------------------------- delay
// Mono, stereo, ping-pong and three-tap. Times glide to their new value (no clicks while turning). Feedback
// through a high cut and a low cut.
class Delay
{
public:
    enum Mode { Mono = 0, Stereo, PingPong, MultiTap };
    struct Params { int mode; float timeL, timeR, time3, fbL, fbR, hiCutHz, loCutHz; };   // times in samples

    void prepare(float sr, float maxSeconds)
    {
        sr_ = sr;
        maxD_ = maxSeconds * sr;
        l_.allocate((int)maxD_ + 8);
        r_.allocate((int)maxD_ + 8);
        reset();
    }
    void reset()
    {
        l_.clear();
        r_.clear();
        for (auto& f : f_) f.z = 0.0f;
        primed_ = false;
    }
    void setup(const Params& p)
    {
        p_ = p;
        hiA_ = onePoleCoef(p.hiCutHz, sr_);
        loA_ = onePoleCoef(p.loCutHz, sr_);
        if (!primed_) { dL_ = p.timeL; dR_ = p.timeR; d3_ = p.time3; primed_ = true; }
    }
    float maxSamples() const { return maxD_; }

    void process(float inL, float inR, float& outL, float& outR)
    {
        const float g = 0.0007f;                              // glide: ~35 ms
        dL_ += g * (clampf(p_.timeL, 1.0f, maxD_) - dL_);
        dR_ += g * (clampf(p_.timeR, 1.0f, maxD_) - dR_);
        d3_ += g * (clampf(p_.time3, 1.0f, maxD_) - d3_);
        const float fbL = clampf(p_.fbL, 0.0f, 0.97f), fbR = clampf(p_.fbR, 0.0f, 0.97f);
        switch (p_.mode)
        {
            case Mono:
            {
                const float y = l_.read(dL_);
                l_.write(0.5f * (inL + inR) + fbL * tone(0, y));
                outL = outR = y;
                break;
            }
            case Stereo:
            {
                const float yl = l_.read(dL_), yr = r_.read(dR_);
                l_.write(inL + fbL * tone(0, yl));
                r_.write(inR + fbR * tone(1, yr));
                outL = yl;
                outR = yr;
                break;
            }
            case PingPong:
            {
                // the input goes to the left line; each line feeds the other: echoes bounce left, right, left...
                const float yl = l_.read(dL_), yr = r_.read(dR_);
                l_.write(0.5f * (inL + inR) + fbL * tone(1, yr));
                r_.write(fbL * tone(0, yl));
                outL = yl;
                outR = yr;
                break;
            }
            default:
            {
                // three taps: left, right, centre; the longest one feeds back
                const float t1 = l_.read(dL_), t2 = l_.read(dR_), t3 = l_.read(d3_);
                const float longest = dL_ > dR_ ? (dL_ > d3_ ? t1 : t3) : (dR_ > d3_ ? t2 : t3);
                l_.write(0.5f * (inL + inR) + fbL * tone(0, longest));
                outL = t1 + 0.7f * t3;
                outR = t2 + 0.7f * t3;
                break;
            }
        }
    }

private:
    float tone(int k, float y)
    {
        y = f_[k].lp(y, hiA_);
        return f_[k + 2].hp(y, loA_);
    }

    Params p_{};
    float sr_ = 44100.0f, maxD_ = 1.0f, hiA_ = 1.0f, loA_ = 0.0f;
    float dL_ = 1.0f, dR_ = 1.0f, d3_ = 1.0f;
    bool primed_ = false;
    Line l_, r_;
    OnePole f_[4];
};

// ------------------------------------------------------------------------------------------- chorus
// Mono (one voice), stereo (two voices in quadrature) and quad (four voices, each with its own pre-delay).
class Chorus
{
public:
    enum Mode { Mono = 0, Stereo, Quad };
    struct Params { int mode; float rateHz, depth, delayMs, feedback, width; };

    void prepare(float sr)
    {
        sr_ = sr;
        line_.allocate((int)(0.12f * sr));
        reset();
    }
    void reset() { line_.clear(); fb_ = 0.0f; }
    void setup(const Params& p)
    {
        p_ = p;
        inc_ = clampf(p.rateHz, 0.01f, 20.0f) / sr_;
        base_ = clampf(p.delayMs, 0.5f, 50.0f) * 0.001f * sr_;
        depth_ = clampf(p.depth, 0.0f, 1.0f) * std::fmin(base_ * 0.9f, 0.006f * sr_);
    }
    void process(float inL, float inR, float& outL, float& outR)
    {
        ph_ += inc_;
        if (ph_ >= 1.0f) ph_ -= 1.0f;
        line_.write(0.5f * (inL + inR) + clampf(p_.feedback, -0.95f, 0.95f) * fb_);
        const float w = clampf(p_.width, 0.0f, 1.0f);
        if (p_.mode == Mono)
        {
            const float y = line_.read(base_ + depth_ * (1.0f + sin01(ph_)) * 0.5f);
            fb_ = y;
            outL = outR = y;
            return;
        }
        if (p_.mode == Stereo)
        {
            const float a = line_.read(base_ + depth_ * (1.0f + sin01(ph_)) * 0.5f);
            const float b = line_.read(base_ + depth_ * (1.0f + sin01(ph_ + 0.25f)) * 0.5f);
            fb_ = 0.5f * (a + b);
            outL = a + (1.0f - w) * (b - a) * 0.5f;
            outR = b + (1.0f - w) * (a - b) * 0.5f;
            return;
        }
        static const float kPre[4] = {1.0f, 1.31f, 1.73f, 2.11f};
        float v[4];
        for (int k = 0; k < 4; ++k) v[k] = line_.read(base_ * kPre[k] + depth_ * (1.0f + sin01(ph_ + 0.25f * k)) * 0.5f);
        fb_ = 0.25f * (v[0] + v[1] + v[2] + v[3]);
        const float a = 0.5f * (v[0] + v[2]), b = 0.5f * (v[1] + v[3]);
        outL = a + (1.0f - w) * (b - a) * 0.5f;
        outR = b + (1.0f - w) * (a - b) * 0.5f;
    }

private:
    Params p_{};
    float sr_ = 44100.0f, ph_ = 0.0f, inc_ = 0.0f, base_ = 1.0f, depth_ = 0.0f, fb_ = 0.0f;
    Line line_;
};

// ------------------------------------------------------------------------------------------- flanger
// A short swept delay with resonance (feedback, either sign), triangle sweep. Through zero: the swept tap is
// added to the input delayed by the sweep's middle, so the comb's notches pass through zero delay.
class Flanger
{
public:
    struct Params { float rateHz, depth, manualMs, resonance; bool throughZero; bool stereo; };

    void prepare(float sr)
    {
        sr_ = sr;
        line_.allocate((int)(0.03f * sr));
        reset();
    }
    void reset() { line_.clear(); fbL_ = fbR_ = 0.0f; }
    void setup(const Params& p)
    {
        p_ = p;
        inc_ = clampf(p.rateHz, 0.01f, 20.0f) / sr_;
        manual_ = clampf(p.manualMs, 0.05f, 12.0f) * 0.001f * sr_;
    }
    void process(float inL, float inR, float& outL, float& outR)
    {
        ph_ += inc_;
        if (ph_ >= 1.0f) ph_ -= 1.0f;
        const float x = 0.5f * (inL + inR);
        const float res = clampf(p_.resonance, -0.95f, 0.95f), dep = clampf(p_.depth, 0.0f, 1.0f);
        line_.write(x + res * 0.5f * (fbL_ + fbR_));
        auto sweep = [&](float ph) {
            const float t = 0.5f * (1.0f + tri01(ph));                         // 0..1
            return p_.throughZero ? manual_ * (1.0f + dep * (2.0f * t - 1.0f)) : 1.0f + manual_ * (1.0f - dep + dep * 2.0f * t);
        };
        const float dl = sweep(ph_), dr = sweep(p_.stereo ? ph_ + 0.25f : ph_);
        float yl = line_.read(dl), yr = line_.read(dr);
        fbL_ = yl;
        fbR_ = yr;
        if (p_.throughZero)
        {
            const float ref = line_.read(manual_);
            outL = 0.7f * (yl - ref);                                          // equal delays cancel: the notch at zero
            outR = 0.7f * (yr - ref);
            return;
        }
        outL = 0.5f * (x + yl);
        outR = 0.5f * (x + yr);
    }

private:
    Params p_{};
    float sr_ = 44100.0f, ph_ = 0.0f, inc_ = 0.0f, manual_ = 1.0f, fbL_ = 0.0f, fbR_ = 0.0f;
    Line line_;
};

// ------------------------------------------------------------------------------------------- pitch shifter
// Two read heads move through a 40 ms span of the past at the rate the pitch needs and are cross-faded (raised
// cosines that add up to one), half a span apart. When a head has crossed the span it starts again; its new start
// is the one, within 5 ms, that is most alike to the other head's sound (a cross-correlation of 3 ms), so the
// splice adds no beating on steady tones. Then a pre-delay with feedback. One channel; the plugin uses two.
class PitchShifter
{
public:
    struct Params { float ratio, delaySamples, feedback; };

    void prepare(float sr)
    {
        sr_ = sr;
        span_ = 0.04f * sr;
        search_ = (int)(0.005f * sr);
        corrLen_ = (int)(0.003f * sr);
        line_.allocate((int)span_ + 2 * search_ + corrLen_ + 16);
        pre_.allocate((int)(0.6f * sr));
        reset();
    }
    void reset()
    {
        line_.clear();
        pre_.clear();
        fb_ = 0.0f;
        ph_ = 0.0f;
        off_[0] = off_[1] = 0.0f;
    }
    void setup(const Params& p) { p_ = p; }
    float process(float x)
    {
        const float d = pre_.read(clampf(p_.delaySamples, 1.0f, (float)pre_.size() - 8.0f));
        pre_.write(x + clampf(p_.feedback, 0.0f, 0.9f) * fb_);
        line_.write(d);
        const float rate = 1.0f - clampf(p_.ratio, 0.25f, 4.0f);       // the delay's change a sample
        const float lo = 2.0f + (float)search_, hi = lo + span_;
        if (std::fabs(rate) < 1e-6f)
        {
            fb_ = line_.read(lo);
            return fb_;
        }
        // the heads' places in their crossing of the span: always half a crossing apart, whatever the ratio was
        // before (a head's delay follows from its place, so a new ratio cannot bring the heads into step)
        const float prev = ph_;
        ph_ += std::fabs(rate) / span_;
        if (ph_ >= 1.0f) ph_ -= 1.0f;
        float y = 0.0f;
        for (int k = 0; k < 2; ++k)
        {
            float t = ph_ + 0.5f * (float)k, t0 = prev + 0.5f * (float)k;
            if (t >= 1.0f) t -= 1.0f;
            if (t0 >= 1.0f) t0 -= 1.0f;
            const float start = rate < 0.0f ? hi : lo;
            if (t < t0)                                                // this head starts again: from where it fits
                off_[k] = splice(start, delayOf(1 - k, rate, lo, hi)) - start;
            d_[k] = start + (rate < 0.0f ? -span_ : span_) * t + off_[k];
            const float g = 0.5f - 0.5f * sin01(t + 0.25f);                    // 0 at either end, 1 halfway
            y += g * line_.read(d_[k]);
        }
        fb_ = y;
        return y;
    }

private:
    float delayOf(int k, float, float, float) const { return d_[k]; }

    // the start near base (within the search) whose sound is most like the other head's, at delay other
    float splice(float base, float other) const
    {
        const int o = (int)other, b = (int)base;
        float best = -1e30f;
        int at = b;
        for (int s = -search_; s <= search_; s += 2)
        {
            float c = 0.0f;
            const int dn = b + s;
            for (int j = 0; j < corrLen_; j += 2) c += line_.tap(o + j) * line_.tap(dn + j);
            if (c > best) { best = c; at = dn; }
        }
        return (float)at + (base - (float)b);
    }

    Params p_{1.0f, 1.0f, 0.0f};
    float sr_ = 44100.0f, span_ = 1764.0f, fb_ = 0.0f, ph_ = 0.0f;
    float d_[2]{}, off_[2]{};
    int search_ = 220, corrLen_ = 132;
    Line line_, pre_;
};

// ------------------------------------------------------------------------------------------- rotary speaker
// A horn (above 800 Hz) and a drum (below), each turning: the horn's sound moves in pitch (a swept delay) and
// level, the drum's mostly in level. Two microphones on either side. The motor speeds up and slows down at
// RAMP (the heavy drum takes 2.5 times as long). DRIVE: the amplifier's overdrive, before the speaker.
class Rotary
{
public:
    struct Params { bool fast; float slowHz, fastHz, rampS, balance, drive, width; };

    void prepare(float sr)
    {
        sr_ = sr;
        line_.allocate((int)(0.01f * sr) + 8);
        reset();
    }
    void reset() { line_.clear(); xo_.z = 0.0f; }
    void setup(const Params& p, int blockFrames)
    {
        p_ = p;
        const float target = p.fast ? p.fastHz : p.slowHz;
        const float ramp = clampf(p.rampS, 0.05f, 10.0f);
        const float kh = 1.0f - std::exp(-(float)blockFrames / (ramp * sr_ * 0.35f));
        const float kd = 1.0f - std::exp(-(float)blockFrames / (2.5f * ramp * sr_ * 0.35f));
        if (hornHz_ <= 0.0f) { hornHz_ = target; drumHz_ = target * 0.85f; }
        hornHz_ += kh * (target - hornHz_);
        drumHz_ += kd * (target * 0.85f - drumHz_);
        xoA_ = onePoleCoef(800.0f, sr_);
        depthS_ = 0.00025f * sr_;
    }
    void process(float inL, float inR, float& outL, float& outR)
    {
        float x = 0.5f * (inL + inR);
        const float dr = clampf(p_.drive, 0.0f, 1.0f);
        if (dr > 0.0f) x = softclip(x * (1.0f + 6.0f * dr)) / (1.0f + 1.5f * dr);
        const float lo = xo_.lp(x, xoA_), hi = x - lo;
        hph_ = wrap01(hph_ + hornHz_ / sr_);
        dph_ = wrap01(dph_ + drumHz_ / sr_);
        line_.write(hi);
        const float w = clampf(p_.width, 0.0f, 1.0f) * 0.25f;          // the microphones' angle apart
        const float sL = sin01(hph_), sR = sin01(hph_ + w + 0.25f);
        const float hL = line_.read(2.0f + depthS_ * (1.0f + sL)) * (1.0f + 0.35f * sin01(hph_ + 0.25f));
        const float hR = line_.read(2.0f + depthS_ * (1.0f + sR)) * (1.0f + 0.35f * sin01(hph_ + w + 0.5f));
        const float dL = lo * (1.0f + 0.25f * sin01(dph_)), dR = lo * (1.0f + 0.25f * sin01(dph_ + w + 0.25f));
        const float b = clampf(p_.balance, -1.0f, 1.0f);              // -1 drum only .. +1 horn only
        const float gh = 0.5f * (1.0f + b), gd = 0.5f * (1.0f - b);
        outL = 1.2f * (gh * hL + gd * dL);
        outR = 1.2f * (gh * hR + gd * dR);
    }

private:
    Params p_{};
    float sr_ = 44100.0f, hornHz_ = 0.0f, drumHz_ = 0.0f, hph_ = 0.0f, dph_ = 0.3f, xoA_ = 0.1f, depthS_ = 10.0f;
    Line line_;
    OnePole xo_;
};

// ------------------------------------------------------------------------------------------- auto pan
class AutoPan
{
public:
    struct Params { float rateHz, depth; int shape; };   // shape: 0 sine, 1 triangle, 2 square (softened)
    void prepare(float sr) { sr_ = sr; }
    void reset() { sq_ = 0.0f; }
    void setup(const Params& p) { p_ = p; inc_ = clampf(p.rateHz, 0.01f, 30.0f) / sr_; sqA_ = onePoleCoef(60.0f, sr_); }
    void process(float inL, float inR, float& outL, float& outR)
    {
        ph_ += inc_;
        if (ph_ >= 1.0f) ph_ -= 1.0f;
        float m;
        if (p_.shape == 0) m = sin01(ph_);
        else if (p_.shape == 1) m = tri01(ph_);
        else { sq_ += sqA_ * ((ph_ < 0.5f ? 1.0f : -1.0f) - sq_); m = sq_; }
        const float pos = clampf(p_.depth, 0.0f, 1.0f) * m;            // -1 left .. +1 right
        // constant power: cos/sin of (pos+1)*pi/4, from the sine of a phase
        const float t = (pos + 1.0f) * 0.125f;                        // 0..0.25 of a turn
        const float gl = sin01(t + 0.25f), gr = sin01(t);
        const float x = 0.5f * (inL + inR);
        outL = 1.4142f * gl * x;
        outR = 1.4142f * gr * x;
    }

private:
    Params p_{};
    float sr_ = 44100.0f, ph_ = 0.0f, inc_ = 0.0f, sq_ = 0.0f, sqA_ = 0.1f;
};

}  // namespace rack
