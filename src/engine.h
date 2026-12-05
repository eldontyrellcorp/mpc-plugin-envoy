// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Stephane Schmitz
//
// Envoy's sound: a monophonic analogue-style synthesizer, all original code.
//
//   OSC 1 (WAVESHAPE: folded triangle .. triangle .. saw .. square .. narrow pulse) ─┐
//   SUB OSC (OSC 1 an octave down: triangle .. square .. narrow pulse)              ├ MIXER ─ FB ─ ladder filter ─ VCA ─ out
//   OSC 2 (as OSC 1; FREQ, sync, FM from OSC 1, the filter envelope on it)          │  (4P LP, 2P LP, BP, HP; RES BASS)
//   NOISE ──────────────────────────────────────────────────────────────────────────┘        ▲ OSC 2 → CUTOFF
//   LFO 1 (four waves, DEPTH to one of four places, synced, key reset, fade), LFO 2 (triangle, by the mod wheel)
//   two loopable ADSRs, glide, eight modulation assignments, the arpeggiator and a 64-step sequencer on the MPC's tempo.
//
// The voice runs at twice the sample rate (a half-band filter brings it down):
//   - the oscillators are band-limited: every jump and every corner is smoothed at its exact time by a band-limited
//     step or ramp, including sync restarts, a pulse edge moving across the phase and a changed shape; the folded
//     triangles come from tables kept under the band's top for every pitch (one table per octave, 33 fold depths);
//   - the filter is a transistor ladder solved with zero-delay feedback and a saturating stage at every pole, the
//     modes mixed from its poles; it self-oscillates in a sine at the top of RESONANCE;
//   - the mixer is clean at unity; its feedback (FB) drives it into a soft clip, as a patch cable from the output
//     into the input of a classic monosynth.
// After the voice: four effect slots (38 types each, fx.h, as Noema's), in series or side by side, in stereo.
#pragma once

#include "fx.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstring>
#include <vector>

namespace envoy {

constexpr float kPi = 3.14159265358979f;
constexpr int kFx = 4;
enum FxRouting { Route1234 = 0, Route12p34, Route12x34, RouteAll, kNumRoutings };

enum Octave { Oct32 = 0, Oct16, Oct8, Oct4 };
enum LfoWave { LwTri = 0, LwSaw, LwRamp, LwSquare };
enum LfoDest { LdCutoff = 0, LdOsc2Freq, LdOsc1Wave, LdSubWave };
enum ModDest { MdFm = 0, MdEnvFreq, MdEnvWave, MdEnvSub };
enum FilterMode { FmLp4 = 0, FmLp2, FmBp, FmHp };
enum Direction { DirRnd = 0, DirPat, DirSeq };
enum GlideType { GlExp = 0, GlRate, GlTime };
enum Priority { PrioLast = 0, PrioLow, PrioHigh };
enum SeqMode { SeqAtKey = 0, SeqAtPlay };
enum ClockSrc { ClkMpc = 0, ClkTempo };
enum LfoRange { LrLow = 0, LrMid, LrHigh };

// the knobs that modulation reaches (their positions, 0..1; the bipolar ones 0.5 in the middle)
enum Knob
{
    KLfo1Rate = 0, KLfo1Depth, KTune, KSubWave, KWave1, KOsc2Freq, KModAmt, KWave2,
    KLvl1, KLvlSub, KLvl2, KNoise, KFb, KOsc2Cut, KCutoff, KEgAmt, KRes,
    KFA, KFD, KFS, KFR, KAA, KAD, KAS, KAR, KVolume, KGlide, KLfo2Rate, kNumK
};
// the modulation sources that can be assigned (each to one knob)
enum Source { SrcLfo1 = 0, SrcKb, SrcFEnv, SrcAEnv, SrcSh, SrcVel, SrcAft, SrcExpr, kNumSrc };

constexpr int kSeqSteps = 64;
constexpr int kSeqRest = -1, kSeqTie = -2;
constexpr int kArpPatterns = 13, kArpOctaves = 10;
// the SEQ/ARP's clock divisions: a step's length in quarter notes
constexpr int kClockDivs = 16;
constexpr double kClockDivQ[kClockDivs] = {0.125, 1.0 / 6, 0.1875, 0.25, 1.0 / 3, 0.375, 0.5, 2.0 / 3, 0.75, 1.0,
                                           4.0 / 3, 1.5, 2.0, 8.0 / 3, 3.0, 4.0};
// LFO 1's divisions when it follows the tempo: a cycle's length in bars
constexpr int kLfoDivs = 21;
constexpr double kLfoDivBars[kLfoDivs] = {4.0, 3.0, 2.0, 1.5, 1.0, 0.5, 0.375, 1.0 / 3, 0.25, 0.2, 0.1875, 1.0 / 6, 1.0 / 7,
                                          0.125, 0.09375, 1.0 / 12, 1.0 / 16, 1.0 / 24, 1.0 / 32, 1.0 / 48, 1.0 / 64};

// ------------------------------------------------------------------------------------------------- the knobs' laws
inline float clamp01(float x) { return std::max(0.0f, std::min(1.0f, x)); }
inline float bip(float v) { return 2.0f * v - 1.0f; }                                           // 0..1 to -1..1
inline float cutoffHz(float v) { return 20.0f * std::pow(1000.0f, clamp01(v)); }               // 20 Hz .. 20 kHz
inline float attackTime(float v) { return 0.001f * std::pow(10000.0f, clamp01(v)); }           // 1 ms .. 10 s
inline float decayTime(float v) { return 0.003f * std::pow(5000.0f, clamp01(v)); }             // 3 ms .. 15 s
inline float lfoHz(float v, int range)                                                         // 0.05 .. 12 Hz (x10, x100)
{
    static const float mul[3] = {1.0f, 10.0f, 100.0f};
    return 0.05f * std::pow(240.0f, clamp01(v)) * mul[std::max(0, std::min(2, range))];
}
inline float lfo2Hz(float v) { return 0.05f * std::pow(240.0f, clamp01(v)); }                  // 0.05 .. 12 Hz
inline float glideTime(float v) { return v < 0.004f ? 0.0f : 0.003f * std::pow(1500.0f, clamp01(v)); }   // off, 3 ms .. 4.5 s
inline float gateFrac(float v) { return 0.0625f + 0.9375f * clamp01(v); }                      // 6.25 % .. 100 %
inline int zoneOf(float v, int n) { return std::max(0, std::min(n - 1, (int)(v * (float)n))); }
inline float level(float v) { return v * v; }                                                  // the mixer's audio taper

// tanh's Padé approximant, exact at +-3 and flat beyond
inline float sat(float x)
{
    if (x > 3.0f) return 1.0f;
    if (x < -3.0f) return -1.0f;
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}
// linear up to T, then bending softly towards L
inline float knee(float x, float T, float L)
{
    const float a = std::fabs(x);
    if (a <= T) return x;
    const float y = T + (L - T) * sat((a - T) / (L - T));
    return x < 0.0f ? -y : y;
}

// ------------------------------------------------------------------------------------------------- the settings
struct Settings
{
    float k[kNumK] = {};                       // the knobs (0..1)
    int lfoWave = LwTri, lfoDest = LdCutoff;
    bool lfoSync = false, kbReset = false;
    float lfoFade = 0;                         // -1 (fade in) .. 1 (fade out)
    int lfoRange = LrLow;
    int oct[2] = {Oct8, Oct8};
    bool sync = false;
    int modDest = MdFm;
    int fMode = FmLp4;
    bool kbTrack = false, resBass = false;
    bool multiTrig = false, fVel = false, fLoop = false, aVel = false, aLoop = false, fReset = false, aReset = false;
    bool lfo2Pitch = true, lfo2Cut = false, lfo2Amp = false;
    int kbOct = 0;                             // -2..2
    bool hold = false;
    float tempo = 120;
    bool play = false, record = false;
    int dir = DirPat;
    int arpPattern = 0, arpOct = 0;
    float gate = 0.5f, noteProb = 0, gateProb = 1, swing = 0.5f;
    int seqLen = 16, clockDiv = 3;
    bool rhythm[16] = {true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true};
    bool arpSkip = false;
    int seqMode = SeqAtKey, clockSrc = ClkMpc;
    int asgDest[kNumSrc] = {};                 // 0: none, else 1 + the knob
    float asgAmt[kNumSrc] = {};                // -1..1
    int bendUp = 2, bendDown = 2;
    int glideType = GlExp;
    bool legatoGlide = false;
    int priority = PrioLast;
    int fxType[kFx] = {};
    float fxMix[kFx] = {}, fxP1[kFx] = {}, fxP2[kFx] = {};
    int fxRouting = Route1234;
};

struct Transport
{
    bool playing = false, ppqValid = false;
    double ppq = 0, ppqPerSample = 0, bpm = 120;
};

// the sequence: 64 steps, each a note (0..127), a rest or a tie; written by the pages and by recording, read by the
// sound (atomics: any thread may write a step)
using SeqStore = std::array<std::atomic<int>, kSeqSteps>;

// ------------------------------------------------------------------------------------------------- band-limited steps
// the band-limited step and ramp (a Kaiser-windowed sinc of Z samples either side, cut at 0.36 of the oversampled
// rate: flat to 20 kHz, -80 dB where an alias would come back into the audible band). Stored whole: the naive step
// and ramp are taken away where they are used.
struct BlepTable
{
    static constexpr int Z = 8, R = 128, N = 2 * Z * R + 1;
    float step[N + 1], ramp[N + 1];
    BlepTable()
    {
        const double fc = 0.36, beta = 8.0, pi = 3.14159265358979323846;
        auto i0 = [](double v) {
            double s = 1, t = 1;
            for (int k = 1; k < 40; ++k) { t *= (v / (2.0 * k)) * (v / (2.0 * k)); s += t; }
            return s;
        };
        std::vector<double> h((size_t)N);
        for (int i = 0; i < N; ++i)
        {
            const double t = (double)(i - Z * R) / R;
            const double x = 2.0 * fc * t;
            const double sinc = std::fabs(x) < 1e-12 ? 1.0 : std::sin(pi * x) / (pi * x);
            const double r = t / Z;
            h[(size_t)i] = 2.0 * fc * sinc * i0(beta * std::sqrt(std::max(0.0, 1.0 - r * r))) / i0(beta);
        }
        double acc = 0;
        std::vector<double> st((size_t)N);
        for (int i = 1; i < N; ++i) { acc += 0.5 * (h[(size_t)i - 1] + h[(size_t)i]) / R; st[(size_t)i] = acc; }
        double ra = 0;
        for (int i = 0; i < N; ++i)
        {
            st[(size_t)i] /= acc;
            if (i) ra += 0.5 * (st[(size_t)i - 1] + st[(size_t)i]) / R;
            step[i] = (float)st[(size_t)i];
            ramp[i] = (float)ra;
        }
        const double endErr = ra - Z;
        for (int i = 0; i < N; ++i) ramp[i] = (float)(ramp[i] - endErr * (double)i / (N - 1));
        step[N] = step[N - 1];
        ramp[N] = ramp[N - 1];
    }
    static const BlepTable& get() { static const BlepTable t; return t; }
};

// ------------------------------------------------------------------------------------------------- the wavefolder
// The folded triangles, as tables: for each of 33 fold depths and each octave of pitch, one cycle holding only the
// harmonics that stay under the band's top at that pitch. Between depths and between octaves the tables are blended,
// so the sound changes smoothly as the knob turns or the pitch glides. The fold: the triangle, raised and offset a
// little (the even harmonics of a diode-transistor folder), reflected at the rails, its corners rounded more as the
// depth grows.
struct FoldTables
{
    static constexpr int kDepths = 33, kMips = 21;        // depth 0 (a clean triangle) .. 1; 1 .. 1024 harmonics
    static constexpr int kSrc = 8192;
    int size[kMips] = {}, harm[kMips] = {}, offset[kDepths][kMips] = {};
    std::vector<float> data;

    static float fold(float x, float a)
    {
        const float u = (1.0f + 4.6f * a) * x + 0.14f * a;
        const float m = std::fmod(u + 1.0f, 4.0f);
        const float hard = 1.0f - std::fabs((m < 0.0f ? m + 4.0f : m) - 2.0f);
        const float soft = std::sin(0.5f * kPi * u);
        const float k = 0.6f * a;
        return (1.0f - k) * hard + k * soft;
    }
    static void fft(std::vector<std::complex<double>>& f, bool inverse)
    {
        const size_t n = f.size();
        for (size_t j = 1, k = 0; j < n; ++j)
        {
            size_t bit = n >> 1;
            for (; k & bit; bit >>= 1) k ^= bit;
            k ^= bit;
            if (j < k) std::swap(f[j], f[k]);
        }
        for (size_t len = 2; len <= n; len <<= 1)
        {
            const std::complex<double> wl = std::polar(1.0, (inverse ? 2.0 : -2.0) * 3.14159265358979323846 / (double)len);
            for (size_t i = 0; i < n; i += len)
            {
                std::complex<double> w = 1;
                for (size_t j = 0; j < len / 2; ++j)
                {
                    const auto u = f[i + j], v = f[i + j + len / 2] * w;
                    f[i + j] = u + v;
                    f[i + j + len / 2] = u - v;
                    w *= wl;
                }
            }
        }
    }
    FoldTables()
    {
        size_t total = 0;
        // a table every half octave: floor(2^(m/2)) harmonics, 16 samples a harmonic or more (8 at the top)
        for (int m = 0; m < kMips; ++m)
        {
            harm[m] = (int)std::floor(std::pow(2.0, m * 0.5) + 1e-9);
            int n = 256;
            while (n < 16 * harm[m] && n < 8192) n <<= 1;
            size[m] = n;
        }
        for (int d = 0; d < kDepths; ++d)
            for (int m = 0; m < kMips; ++m) { offset[d][m] = (int)total + 1; total += (size_t)size[m] + 3; }
        data.assign(total, 0.0f);
        std::vector<std::complex<double>> src((size_t)kSrc), t;
        for (int d = 0; d < kDepths; ++d)
        {
            const float a = (float)d / (kDepths - 1);
            for (int i = 0; i < kSrc; ++i)
            {
                const float ph = (float)i / kSrc;
                const float tri = ph < 0.5f ? 4.0f * ph - 1.0f : 3.0f - 4.0f * ph;
                src[(size_t)i] = fold(tri, a);
            }
            fft(src, false);
            for (int m = 0; m < kMips; ++m)
            {
                const int n = size[m];
                t.assign((size_t)n, 0.0);
                for (int h = 1; h <= harm[m] && h < n / 2; ++h)
                {
                    t[(size_t)h] = src[(size_t)h] / (double)kSrc;
                    t[(size_t)(n - h)] = src[(size_t)(kSrc - h)] / (double)kSrc;
                }
                fft(t, true);                                  // (no DC: the mean is left out)
                float* o = &data[(size_t)offset[d][m]];
                for (int i = 0; i < n; ++i) o[i] = (float)t[(size_t)i].real();
                o[-1] = o[n - 1];
                o[n] = o[0];
                o[n + 1] = o[1];
            }
        }
        // each depth's loudest table to a peak of one (the folds are as loud as the triangle)
        for (int d = 0; d < kDepths; ++d)
        {
            float pk = 1e-6f;
            const int m = kMips - 1;
            for (int i = 0; i < size[m]; ++i) pk = std::max(pk, std::fabs(data[(size_t)offset[d][m] + (size_t)i]));
            for (int mm = 0; mm < kMips; ++mm)
                for (int i = -1; i < size[mm] + 2; ++i) data[(size_t)(offset[d][mm] + i)] /= pk;
        }
    }
    float read(int d, int m, double ph) const
    {
        const float* o = &data[(size_t)offset[d][m]];
        const double x = ph * size[m];
        const int i = (int)x;
        const float f = (float)(x - i);
        const float y0 = o[i - 1], y1 = o[i], y2 = o[i + 1], y3 = o[i + 2];
        const float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
        return ((c3 * f + c2) * f + c1) * f + y1;
    }
    float slope(int d, int m, double ph) const                // per unit of phase
    {
        const float* o = &data[(size_t)offset[d][m]];
        const double x = ph * size[m];
        const int i = (int)x;
        return (o[i + 1] - o[i]) * (float)size[m];
    }
    static const FoldTables& get() { static const FoldTables t; return t; }
};

// ------------------------------------------------------------------------------------------------- the oscillator
// One phase, four waves mixed by weights: triangle, saw (a negative weight: a falling saw), pulse (its duty pw, its
// mean taken away so a narrow pulse stays centred) and the folded triangle (tables). Every jump and every corner of
// the first three gets a band-limited step or ramp at its exact time; the tables are band-limited already. Its
// output is Z - 1 samples late, so an edge between two samples is smoothed on both sides of it.
struct ShapeOsc
{
    static constexpr int Z = BlepTable::Z, L = 64, M = L - 1;
    double p = 0;
    float naive[L] = {}, corr[L] = {};
    int n = 0;
    float wt = 0, ws = 1, wp = 0, wf = 0, pw = 0.5f;
    // the fold tables' blend: two depths (d0, d0 + 1 by df), two octaves (m0, m0 + 1 by mf)
    int d0 = 0, m0 = 0;
    float df = 0, mf = 0;
    static_assert((L & M) == 0, "the ring's size is a power of two");

    float table(double ph) const
    {
        const FoldTables& T = FoldTables::get();
        const int d1 = std::min(FoldTables::kDepths - 1, d0 + 1), m1 = std::min(FoldTables::kMips - 1, m0 + 1);
        const float a = T.read(d0, m0, ph) + df * (T.read(d1, m0, ph) - T.read(d0, m0, ph));
        if (mf <= 0.0f) return a;
        const float b = T.read(d0, m1, ph) + df * (T.read(d1, m1, ph) - T.read(d0, m1, ph));
        return a + mf * (b - a);
    }
    float tableSlope(double ph) const
    {
        const FoldTables& T = FoldTables::get();
        return T.slope(d0, m0, ph);
    }
    float value(double ph) const
    {
        const float f = (float)ph;
        float v = 0.0f;
        if (wt != 0.0f) v += wt * (f < 0.5f ? 4.0f * f - 1.0f : 3.0f - 4.0f * f);
        if (ws != 0.0f) v += ws * (2.0f * f - 1.0f);
        if (wp != 0.0f) v += wp * ((ph < pw ? 1.0f : -1.0f) - (2.0f * pw - 1.0f));
        if (wf != 0.0f) v += wf * table(ph);
        return v;
    }
    float slope(double ph) const
    {
        const float f = (float)ph;
        float s = wt * (f < 0.5f ? 4.0f : -4.0f) + ws * 2.0f;
        if (wf != 0.0f) s += wf * tableSlope(ph);
        return s;
    }
    void event(float d, float J, float D)
    {
        if (J == 0.0f && D == 0.0f) return;
        const BlepTable& T = BlepTable::get();
        d = std::max(0.0f, std::min(0.999999f, d));
        for (int k = -Z + 1; k < Z; ++k)
        {
            const float t = (float)k + d;
            const float u = (t + (float)Z) * (float)BlepTable::R;
            const int i = (int)u;
            if (i < 0 || i >= BlepTable::N - 1) continue;
            const float fr = u - (float)i;
            const float st = T.step[i] + (T.step[i + 1] - T.step[i]) * fr - (t >= 0.0f ? 1.0f : 0.0f);
            const float rp = T.ramp[i] + (T.ramp[i + 1] - T.ramp[i]) * fr - std::max(0.0f, t);
            corr[(n + k) & M] += J * st + D * rp;
        }
    }
    // the waves' changes at the wrap, at a half and at the pulse's edge
    float wrapJump() const { return ws * -2.0f + wp * 2.0f; }
    float wrapSlope() const { return wt * 8.0f; }
    float halfSlope() const { return wt * -8.0f; }
    float edgeJump() const { return wp * -2.0f; }

    void segment(double inc, float dt, float end)
    {
        const double a = p, b = p + inc;
        const double q2 = pw;
        auto cross = [&](double q, float J, float Dph) { event((float)((b - q) / dt) + end, J, Dph * dt); };
        const float hs = halfSlope(), ej = edgeJump();
        if (b < 1.0)
        {
            if (a < 0.5 && b >= 0.5) cross(0.5, 0.0f, hs);
            if (a < q2 && b >= q2) cross(q2, ej, 0.0f);
            p = b;
            return;
        }
        if (a < 0.5) cross(0.5, 0.0f, hs);
        if (a < q2) cross(q2, ej, 0.0f);
        cross(1.0, wrapJump(), wrapSlope());
        const double c = b - 1.0;
        p = c;
        if (c >= 0.5) cross(1.5, 0.0f, hs);
        if (c >= q2) cross(1.0 + q2, ej, 0.0f);
    }
    // a new shape: the wave changes under the phase (a jump where it has to)
    void setWave(float nt, float ns, float np, float nf, float npw, float dt)
    {
        if (nt == wt && ns == ws && np == wp && nf == wf && std::fabs(npw - pw) < 1e-9f) return;
        const float v0 = value(p), s0 = slope(p);
        wt = nt; ws = ns; wp = np; wf = nf; pw = npw;
        event(0.0f, value(p) - v0, (slope(p) - s0) * dt);
    }
    // the fold tables for a depth (0..1) and a phase increment
    void setFold(float depth, float dt)
    {
        const float x = clamp01(depth) * (FoldTables::kDepths - 1);
        d0 = std::min(FoldTables::kDepths - 2, (int)x);
        df = x - (float)d0;
        // the most harmonics that stay under half the rate (nothing folds back, even through the ladder's
        // saturation), in half octaves; between two tables, the lower one blended into the higher
        const float lim = 2.0f * std::log2(0.5f / std::max(1e-7f, dt));
        if (lim >= (float)FoldTables::kMips) { m0 = FoldTables::kMips - 1; mf = 0.0f; return; }
        if (lim < 1.0f) { m0 = 0; mf = 0.0f; return; }
        const int m = (int)lim;                        // table m is allowed; blend m - 1 into it
        m0 = m - 1;
        mf = lim - (float)m;
    }
    void jump(double q, float d, float dt)
    {
        const float v0 = value(p), s0 = slope(p);
        event(d, value(q) - v0, (slope(q) - s0) * dt);
        p = q;
    }
    float tick(float dt, bool& wrapped, float& wrapAgo)
    {
        const double before = p;
        segment(dt, dt, 0.0f);
        wrapped = p < before;
        wrapAgo = wrapped ? (float)(p / dt) : 0.0f;
        return finish();
    }
    float tickSynced(float dt, bool sync, float wrapAgo)
    {
        if (!sync) { segment(dt, dt, 0.0f); return finish(); }
        const float pre = std::max(0.0f, 1.0f - wrapAgo);
        segment((double)dt * pre, dt, wrapAgo);
        jump(0.0, wrapAgo, dt);
        segment((double)dt * wrapAgo, dt, 0.0f);
        return finish();
    }
    float finish()
    {
        naive[n & M] = value(p);
        const int o = (n - Z + 1) & M;
        const float out = naive[o] + corr[o];
        corr[o] = 0.0f;
        ++n;
        return out;
    }
};

// WAVESHAPE (0..1) to the oscillator's waves: the fold from full (0) to none (0.4, the triangle), the triangle to the
// saw (0.5), the saw to the square (0.6), then the square narrowing to a 2 % pulse (1)
struct Shape { float wt, ws, wp, wf, pw, fold; };
inline Shape oscShape(float v)
{
    v = clamp01(v);
    if (v < 0.38f) return {0, 0, 0, 1, 0.5f, (0.4f - v) / 0.4f};
    if (v < 0.4f) { const float f = (v - 0.38f) / 0.02f; return {f, 0, 0, 1.0f - f, 0.5f, 0.05f * (1.0f - f)}; }
    if (v < 0.5f) { const float f = (v - 0.4f) / 0.1f; return {1.0f - f, f, 0, 0, 0.5f, 0}; }
    if (v < 0.6f) { const float f = (v - 0.5f) / 0.1f; return {0, 1.0f - f, f, 0, 0.5f, 0}; }
    return {0, 0, 1, 0, 0.5f - 0.48f * (v - 0.6f) / 0.4f, 0};
}
// SUB WAVE: triangle (0) to square (0.4), then the pulse narrowing to 2 % (1)
inline Shape subShape(float v)
{
    v = clamp01(v);
    if (v < 0.4f) { const float f = v / 0.4f; return {1.0f - f, 0, f, 0, 0.5f, 0}; }
    return {0, 0, 1, 0, 0.5f - 0.48f * (v - 0.4f) / 0.6f, 0};
}

// ------------------------------------------------------------------------------------------------- the ladder filter
// four one-pole stages, each a saturating transistor pair, the fourth fed back to the input; solved with zero-delay
// feedback by taking each stage's gain (tanh(x)/x) at its state (a cheap, stable solution of the non-linear loop).
// The outputs of the poles are mixed for the four modes.
struct Ladder
{
    double s[4] = {0, 0, 0, 0}, zi = 0;
    static double tdx(double x)
    {
        const double a = x * x;
        return ((a + 105.0) * a + 945.0) / ((15.0 * a + 420.0) * a + 945.0);
    }
    // x: the input; f: tan(pi fc / fs); r: the feedback (4: the edge of self-oscillation); returns the mode's output
    float tick(float xin, double f, double r, int mode)
    {
        const double ih = 0.5 * (xin + zi);
        zi = xin;
        const double t0 = tdx(ih - r * s[3]), t1 = tdx(s[0]), t2 = tdx(s[1]), t3 = tdx(s[2]), t4 = tdx(s[3]);
        const double g0 = 1.0 / (1.0 + f * t1), g1 = 1.0 / (1.0 + f * t2), g2 = 1.0 / (1.0 + f * t3), g3 = 1.0 / (1.0 + f * t4);
        const double f3 = f * t3 * g3, f2 = f * t2 * g2 * f3, f1 = f * t1 * g1 * f2, f0 = f * t0 * g0 * f1;
        const double y3 = (g3 * s[3] + f3 * g2 * s[2] + f2 * g1 * s[1] + f1 * g0 * s[0] + f0 * ih) / (1.0 + r * f0);
        const double xx = t0 * (ih - r * y3);
        const double y0 = t1 * g0 * (s[0] + f * xx);
        const double y1 = t2 * g1 * (s[1] + f * y0);
        const double y2 = t3 * g2 * (s[2] + f * y1);
        s[0] += 2.0 * f * (xx - t1 * y0);
        s[1] += 2.0 * f * (t1 * y0 - t2 * y1);
        s[2] += 2.0 * f * (t2 * y1 - t3 * y2);
        s[3] += 2.0 * f * (t3 * y2 - t4 * y3);
        for (double& v : s) if (std::fabs(v) < 1e-20) v = 0.0;
        switch (mode)
        {
            case FmLp2: return (float)y1;
            case FmBp: return (float)(3.0 * (y1 - 2.0 * y2 + y3));
            case FmHp: return (float)(xx - 2.0 * y0 + y1);
            default: return (float)y3;
        }
    }
    void reset() { s[0] = s[1] = s[2] = s[3] = 0.0; zi = 0.0; }
};

// ------------------------------------------------------------------------------------------------- the envelopes
// an analogue-style ADSR: the attack aims past the top (it reaches it in a curve that ends steep), decay and release
// fall exponentially. LOOP: at the end of the decay it releases, at the end of the release it attacks again (while
// the key is held). RESET: a new attack starts from zero (else from where it is).
struct Adsr
{
    enum { Idle, Attack, Decay, Release };
    int stage = Idle;
    float y = 0;
    bool gateOn = false;
    void gate(bool on, bool retrigger, bool reset)
    {
        if (on && (stage == Idle || stage == Release || retrigger))
        {
            stage = Attack;
            if (reset) y = 0.0f;
        }
        else if (!on && stage != Idle) stage = Release;
        gateOn = on;
    }
    float tick(float ca, float cd, float s, float cr, bool loop)
    {
        switch (stage)
        {
            case Attack:
                y += (1.3f - y) * ca;
                if (y >= 1.0f) { y = 1.0f; stage = Decay; }
                break;
            case Decay:
                y += (s - y) * cd;
                if (loop && gateOn && std::fabs(y - s) < 0.01f + 0.004f * s) stage = Release;
                break;
            case Release:
                y -= y * cr;
                if (y < 1e-3f && loop && gateOn) stage = Attack;
                else if (y < 1e-5f) { y = 0.0f; stage = Idle; }
                break;
            default: break;
        }
        return y;
    }
};

// ------------------------------------------------------------------------------------------------- the half-bands
// a half-band low-pass (a Kaiser-windowed sinc) for halving or doubling a rate: N taps, its stopband set by beta
template <int N>
struct HalfBandT
{
    static constexpr int kTaps = N;
    float h[N];
    float x[2 * N] = {};
    int pos = 0;
    explicit HalfBandT(double beta)
    {
        auto i0 = [](double v) {
            double s = 1, t = 1;
            for (int k = 1; k < 40; ++k) { t *= (v / (2.0 * k)) * (v / (2.0 * k)); s += t; }
            return s;
        };
        const int M = N - 1;
        double sum = 0;
        for (int n = 0; n < N; ++n)
        {
            const double m = n - M / 2.0;
            const double sinc = m == 0 ? 0.5 : std::sin(3.14159265358979323846 * 0.5 * m) / (3.14159265358979323846 * m);
            const double r = 2.0 * n / M - 1.0;
            const double wv = i0(beta * std::sqrt(std::max(0.0, 1.0 - r * r))) / i0(beta);
            h[n] = (float)(sinc * wv);
            sum += h[n];
        }
        for (float& v : h) v = (float)(v / sum);
    }
    void push(float v)
    {
        x[pos] = x[pos + N] = v;
        if (++pos == N) pos = 0;
    }
    float out() const
    {
        const float* wv = x + pos;
        float acc = h[N / 2] * wv[N / 2];
        for (int n = (N / 2) % 2 == 1 ? 0 : 1; n < N / 2; n += 2) acc += h[n] * (wv[n] + wv[N - 1 - n]);
        return acc;
    }
    void reset() { std::memset(x, 0, sizeof x); pos = 0; }
};
// twice the rate down to the base rate: -90 dB from 24 kHz (the oscillators' upper partials)
struct HalfBand : HalfBandT<127> { HalfBand() : HalfBandT<127>(9.0) {} };
// four times the rate to twice and back, round the ladder: flat to 34 kHz, -80 dB from 54 kHz
struct HalfBand4 : HalfBandT<47> { HalfBand4() : HalfBandT<47>(8.0) {} };

// ------------------------------------------------------------------------------------------------- the arpeggiator
// the held notes in the order of ARP PATTERN (the list one pass plays), then ARP OCT's octaves
inline void arpOrder(const std::vector<int>& played, int pattern, std::vector<int>& out, uint32_t& rng)
{
    out.clear();
    std::vector<int> up(played);
    std::sort(up.begin(), up.end());
    const int n = (int)up.size();
    if (n == 0) return;
    auto rnd = [&rng](int k) {
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        return (int)(rng % (uint32_t)std::max(1, k));
    };
    switch (pattern)
    {
        case 1: out.assign(up.rbegin(), up.rend()); break;                          // down
        case 2: out = played; break;                                                // as played
        case 3: for (int i = 0; i < n; ++i) out.push_back(up[(size_t)rnd(n)]); break;   // random, repeats allowed
        case 4: case 5:                                                             // leapfrog: two up, one down
        {
            std::vector<int> src = up;
            if (pattern == 5) std::reverse(src.begin(), src.end());
            if (n < 3) { out = src; break; }
            for (int j = 0;; ++j)
            {
                const int i = (j % 2 == 0) ? j / 2 : (j - 1) / 2 + 2;
                if (i >= n) break;
                out.push_back(src[(size_t)i]);
            }
            break;
        }
        case 6: case 7:                                                             // inner to outer
        {
            const int mid = (n - 1) / 2;
            out.push_back(up[(size_t)mid]);
            for (int k = 1; (int)out.size() < n; ++k)
            {
                const int a = pattern == 6 ? mid + k : mid - k, b = pattern == 6 ? mid - k : mid + k;
                if (a >= 0 && a < n) out.push_back(up[(size_t)a]);
                if (b >= 0 && b < n && (int)out.size() < n) out.push_back(up[(size_t)b]);
            }
            break;
        }
        case 8: case 9:                                                             // outer to inner
        {
            int lo = 0, hi = n - 1;
            bool low = pattern == 8;
            while (lo <= hi) { out.push_back(low ? up[(size_t)lo++] : up[(size_t)hi--]); low = !low; }
            break;
        }
        case 10: for (int i = 1; i < n; ++i) { out.push_back(up[0]); out.push_back(up[(size_t)i]); } if (n == 1) out.push_back(up[0]); break;
        case 11: for (int i = n - 1; i >= 1; --i) { out.push_back(up[0]); out.push_back(up[(size_t)i]); } if (n == 1) out.push_back(up[0]); break;
        case 12: for (int i = 1; i < std::max(2, n); ++i) { out.push_back(up[0]); out.push_back(n > 1 ? up[(size_t)(1 + rnd(n - 1))] : up[0]); } break;
        default: out = up; break;                                                   // up
    }
}

// ------------------------------------------------------------------------------------------------- the synthesizer
class Engine
{
public:
    explicit Engine(SeqStore& seq) : seq_(seq) {}

    void prepare(double sampleRate)
    {
        sr_ = (float)sampleRate;
        fs_ = 2.0f * sr_;
        (void)FoldTables::get();
        (void)BlepTable::get();
        for (auto& f : fx_) f.prepare(sr_);
        reset();
    }
    void reset()
    {
        osc_[0] = osc_[1] = sub_ = lfo1_ = ShapeOsc();
        osc_[1].p = 0.37;
        ladder_.reset();
        fenv_ = aenv_ = Adsr();
        dec_.reset();
        up4_.reset();
        dn4_.reset();
        for (auto& f : fx_) f.reset();
        held_.clear();
        arpNotes_.clear();
        gate_ = false;
        newTrig_ = false;
        pitchInit_ = false;
        smoothed_ = false;
        fbLp_ = fbHp_ = fbX_ = 0.0f;
        dcX_ = dcY_ = 0.0f;
        lfo2Ph_ = 0.0;
        running_ = false;
        stepAbs_ = -1;
        voiceNote_ = -1;
        lastOut_ = 0.0f;
    }

    // the settings of this block (before its MIDI events)
    void setup(const Settings& s, const Transport& t)
    {
        const bool wasHold = hold_;
        const bool modeWas = arpMode(), seqWas = seqMode();
        s_ = s;
        hold_ = s_.hold || sustain_;
        if (wasHold && !hold_) releaseLatched();
        if (modeWas != arpMode() || seqWas != seqMode())
        {
            stopClock();
            if (!arpMode() && !seqMode()) followKeys(false);
            if (arpMode()) { arpNotes_.clear(); for (const Held& h : held_) arpNotes_.push_back(h.note); if (!arpNotes_.empty()) startClock(); }
        }
        if (seqMode() && s_.seqMode == SeqAtPlay && !running_) startClock();
        if (seqMode() && s_.seqMode == SeqAtKey && running_ && held_.empty()) { stopClock(); voiceOff(); }
        transport_ = t;
    }
    void setupFx(int n)
    {
        for (int k = 0; k < kFx; ++k) fx_[k].setup(s_.fxType[k], s_.fxMix[k], s_.fxP1[k], s_.fxP2[k], transport_.bpm, n);
    }

    // ---- MIDI (between samples)
    void noteOn(int key, float vel)
    {
        const int note = std::max(0, std::min(127, key + 12 * s_.kbOct));
        vel = clamp01(vel);
        const bool none = !anyDown();
        for (size_t i = 0; i < held_.size(); ++i)
            if (held_[i].note == note) { held_.erase(held_.begin() + (long)i); break; }
        if (held_.size() >= 16) held_.erase(held_.begin());
        held_.push_back({note, true});
        lastVel_ = vel;
        if (s_.record && s_.dir == DirSeq) recordNote(note);
        if (arpMode())
        {
            if (none && hold_) arpNotes_.clear();                  // a new chord after a latched one
            arpNotes_.erase(std::remove(arpNotes_.begin(), arpNotes_.end(), note), arpNotes_.end());
            arpNotes_.push_back(note);
            if (!running_) startClock();
            return;
        }
        if (seqMode())
        {
            transpose_ = note - 60;
            if (s_.seqMode == SeqAtKey && (none || !running_)) startClock();
            if (s_.record && s_.play) return;
            return;
        }
        followKeys(true);
    }
    void noteOff(int key)
    {
        const int note = std::max(0, std::min(127, key + 12 * s_.kbOct));
        for (size_t i = 0; i < held_.size(); ++i)
            if (held_[i].note == note)
            {
                if (hold_) held_[i].down = false;
                else held_.erase(held_.begin() + (long)i);
                break;
            }
        if (arpMode())
        {
            if (!hold_) arpNotes_.erase(std::remove(arpNotes_.begin(), arpNotes_.end(), note), arpNotes_.end());
            if (arpNotes_.empty()) { stopClock(); voiceOff(); }
            return;
        }
        if (seqMode())
        {
            if (s_.seqMode == SeqAtKey && held_.empty()) { stopClock(); voiceOff(); }
            return;
        }
        followKeys(false);
    }
    void setSustain(bool on)
    {
        sustain_ = on;
        const bool was = hold_;
        hold_ = s_.hold || sustain_;
        if (was && !hold_) releaseLatched();
    }
    void allNotesOff()
    {
        held_.clear();
        arpNotes_.clear();
        sustain_ = false;
        stopClock();
        voiceOff();
    }
    void setBend(float v) { bend_ = std::max(-1.0f, std::min(1.0f, v)); }
    void setWheel(float v) { wheel_ = clamp01(v); }
    void setAftertouch(float v) { aft_ = clamp01(v); }
    void setExpression(float v) { expr_ = clamp01(v); }

    // ---- recording (the plugin starts it, and sends rests and ties)
    void recordStart() { recPtr_ = 0; }
    int recordCount() const { return recPtr_; }
    void recordRest() { recordValue(kSeqRest); }
    void recordTie() { recordValue(kSeqTie); }
    bool takeSeqChanged() { const bool c = seqChanged_; seqChanged_ = false; return c; }

    // what the panel's lights show
    bool lfo1Light() const { return lfo1Out_ > 0.0f; }
    bool lfo2Light() const { return lfo2Out_ > 0.0f; }
    bool beatLight() const { return beatLit_; }
    int playingStep() const { return running_ && seqMode() ? curStep_ : -1; }
    float fenvLevel() const { return fenv_.y; }
    float aenvLevel() const { return aenv_.y; }
    bool gateOn() const { return gate_; }

    // ---- the sound: n samples into outL and outR
    void render(float* outL, float* outR, int n, double ppq0)
    {
        prepareBlock();
        for (int i = 0; i < n; ++i)
        {
            const double ppq = ppq0 + transport_.ppqPerSample * i;
            clockTick(ppq);
            dec_.push(voice());
            dec_.push(voice());
            const float y = dec_.out();
            lastOut_ = y;
            dcY_ = y - dcX_ + dcR_ * dcY_;
            dcX_ = y;
            float L = dcY_ * kFxIn, R = L;
            effects(s_.fxRouting, L, R);
            const float vol = 1.6f / kFxIn * volNow_ * volNow_;
            outL[i] = knee07(L * vol);
            outR[i] = knee07(R * vol);
        }
        beatLit_ = beatPhase_ < 0.15;
    }

private:
    struct Held { int note; bool down; };
    static constexpr float kFxIn = 0.3f;

    static float knee07(float y)
    {
        const float a = std::fabs(y);
        if (a <= 0.7f) return y;
        return (y > 0 ? 1.0f : -1.0f) * (0.7f + 0.3f * sat((a - 0.7f) / 0.3f));
    }
    void effects(int routing, float& L, float& R)
    {
        auto chain = [this](int a, int b, float l, float r, float& ol, float& or_) {
            for (int k = a; k <= b; ++k) fx_[k].process(l, r);
            ol = l;
            or_ = r;
        };
        float l1, r1, l2, r2;
        switch (routing)
        {
            case Route12p34:
                chain(0, 0, L, R, l1, r1);
                chain(1, 1, L, R, l2, r2);
                L = l1 + l2 - L;
                R = r1 + r2 - R;
                chain(2, 3, L, R, L, R);
                break;
            case Route12x34:
                chain(0, 1, L, R, l1, r1);
                chain(2, 3, L, R, l2, r2);
                L = l1 + l2 - L;
                R = r1 + r2 - R;
                break;
            case RouteAll:
            {
                float sl = 0.0f, sr = 0.0f;
                for (int k = 0; k < kFx; ++k) { float a = L, b = R; fx_[k].process(a, b); sl += a - L; sr += b - R; }
                L += sl;
                R += sr;
                break;
            }
            default: chain(0, 3, L, R, L, R); break;
        }
    }

    float rnd()
    {
        rng_ ^= rng_ << 13; rng_ ^= rng_ >> 17; rng_ ^= rng_ << 5;
        return (float)(int32_t)rng_ * (1.0f / 2147483648.0f);
    }
    float rnd01() { return 0.5f * (rnd() + 1.0f); }

    bool arpMode() const { return s_.play && s_.dir != DirSeq; }
    bool seqMode() const { return s_.play && s_.dir == DirSeq; }
    bool anyDown() const
    {
        for (const Held& h : held_) if (h.down) return true;
        return false;
    }

    // ---- the voice's note: the keys (mono), or the arpeggiator's and the sequencer's steps
    void voiceOn(int note, float vel, bool legatoAllowed)
    {
        const bool was = gate_;
        // glide: always, or (LEGATO GLIDE) only from a held note
        glideFrom_ = was || !s_.legatoGlide;
        target_ = (float)note;
        if (!glideFrom_ || !pitchInit_) { pitch_ = target_; pitchInit_ = true; }
        glideStart_ = pitch_;
        voiceNote_ = note;
        vel_ = vel;
        gate_ = true;
        if (!was || !legatoAllowed || s_.multiTrig) newTrig_ = true;
        gateDirty_ = true;
    }
    void voiceOff()
    {
        if (!gate_) return;
        gate_ = false;
        gateDirty_ = true;
    }
    // the mono voice follows the held keys (NOTE PRIORITY); a key let go returns to the one before it
    void followKeys(bool pressed)
    {
        std::vector<int> order;
        for (const Held& h : held_) order.push_back(h.note);
        if (order.empty()) { voiceOff(); return; }
        int note;
        if (s_.priority == PrioLow) note = *std::min_element(order.begin(), order.end());
        else if (s_.priority == PrioHigh) note = *std::max_element(order.begin(), order.end());
        else note = order.back();
        if (note == voiceNote_ && gate_ && !pressed) return;
        voiceOn(note, lastVel_, true);
    }
    void releaseLatched()
    {
        held_.erase(std::remove_if(held_.begin(), held_.end(), [](const Held& h) { return !h.down; }), held_.end());
        if (arpMode())
        {
            arpNotes_.clear();
            for (const Held& h : held_) arpNotes_.push_back(h.note);
            if (arpNotes_.empty()) { stopClock(); voiceOff(); }
        }
        else if (seqMode()) { if (s_.seqMode == SeqAtKey && held_.empty()) { stopClock(); voiceOff(); } }
        else followKeys(false);
    }

    // ---- the clock of the arpeggiator and the sequencer
    void startClock()
    {
        running_ = true;
        freeQ_ = 0.0;
        stepAbs_ = -1;
        stepCount_ = 0;
        arpIdx_ = 0;
        gateOffAt_ = -1.0;
    }
    void stopClock()
    {
        running_ = false;
        gateOffAt_ = -1.0;
    }
    double stepLenQ() const { return kClockDivQ[std::max(0, std::min(kClockDivs - 1, s_.clockDiv))]; }
    bool synced() const { return s_.clockSrc == ClkMpc && transport_.playing && transport_.ppqValid; }

    void clockTick(double ppq)
    {
        const double bpm = s_.clockSrc == ClkMpc ? transport_.bpm : (double)std::max(30.0f, std::min(300.0f, s_.tempo));
        const double dq = bpm / 60.0 / sr_;
        // the tempo's light (the quarter notes)
        const double beatQ = synced() ? ppq : (running_ ? freeQ_ : beatFree_);
        beatPhase_ = beatQ - std::floor(beatQ);
        beatFree_ += dq;
        if (!running_) return;
        const double q = synced() ? ppq : freeQ_;
        freeQ_ += dq;
        // the step: pairs of steps, the second one later (SWING above 50 %) or earlier
        const double L = stepLenQ();
        const double sw = std::max(0.25f, std::min(0.75f, s_.swing));
        const double pair = std::floor(q / (2.0 * L));
        const double in = q - pair * 2.0 * L;
        const int second = in >= 2.0 * sw * L ? 1 : 0;
        const long long abs = (long long)pair * 2 + second;
        const double start = pair * 2.0 * L + (second ? 2.0 * sw * L : 0.0);
        const double len = second ? 2.0 * (1.0 - sw) * L : 2.0 * sw * L;
        if (abs != stepAbs_)
        {
            stepAbs_ = abs;
            gateOffAt_ = -1.0;
            step(start, len);
            ++stepCount_;
        }
        if (gateOffAt_ >= 0.0 && q >= gateOffAt_)
        {
            gateOffAt_ = -1.0;
            voiceOff();
        }
    }
    void step(double start, double len)
    {
        const double g = gateFrac(s_.gate);
        const double off = g >= 0.999 ? -1.0 : start + g * len;
        if (arpMode())
        {
            const int r = (int)(stepCount_ % 16);
            if (!s_.rhythm[r])
            {
                voiceOff();
                if (s_.arpSkip) ++arpIdx_;                 // SKIP: the step's note is left out; REST: it waits
                return;
            }
            arpList();
            if (arpSeq_.empty()) { voiceOff(); return; }
            const int note = arpSeq_[(size_t)(arpIdx_ % (long long)arpSeq_.size())];
            ++arpIdx_;
            voiceOn(std::max(0, std::min(127, note)), lastVel_, false);
            if (off < 0.0) gateOffAt_ = -1.0; else gateOffAt_ = off;
            return;
        }
        if (seqMode())
        {
            const int len = std::max(1, std::min(kSeqSteps, s_.seqLen));
            const int pos = (int)(stepCount_ % len);
            curStep_ = pos;
            int v = seq_[(size_t)pos].load(std::memory_order_relaxed);
            const int next = seq_[(size_t)((pos + 1) % len)].load(std::memory_order_relaxed);
            if (v >= 0 && s_.gateProb < 0.999f && rnd01() > s_.gateProb) v = kSeqRest;
            if (v == kSeqTie)
            {
                if (next != kSeqTie) gateOffAt_ = off;
                return;
            }
            if (v < 0) { voiceOff(); return; }
            if (s_.noteProb > 0.001f && rnd01() < s_.noteProb)
            {
                // a note from the pool: the sequence's other notes (or any of two octaves round it)
                int pool[kSeqSteps], np = 0;
                for (int k = 0; k < len; ++k) { const int w = seq_[(size_t)k].load(std::memory_order_relaxed); if (w >= 0) pool[np++] = w; }
                v = np > 1 ? pool[(int)(rnd01() * (float)np) % np] : v + (int)std::lround((rnd01() - 0.5f) * 24.0f);
            }
            voiceOn(std::max(0, std::min(127, v + transpose_)), lastVel_, false);
            gateOffAt_ = next == kSeqTie ? -1.0 : off;
        }
    }
    // the arpeggio of the held notes: ARP PATTERN, then ARP OCT, then FW/BK (RECORD: forwards and back)
    void arpList()
    {
        if (s_.dir == DirRnd)
        {
            // RND: the held notes in a new random order each pass
            if (arpIdx_ % (long long)std::max<size_t>(1, arpBase_.size() * octCount()) == 0 || arpSeq_.empty())
            {
                arpBase_ = arpNotes_;
                for (size_t i = arpBase_.size(); i > 1; --i) std::swap(arpBase_[i - 1], arpBase_[(size_t)(rnd01() * (float)i) % i]);
                withOctaves();
            }
            return;
        }
        arpOrder(arpNotes_, s_.arpPattern, arpBase_, rng_);
        withOctaves();
        if (s_.record && arpSeq_.size() > 2)
        {
            const size_t n = arpSeq_.size();
            for (size_t i = n - 1; i-- > 1;) arpSeq_.push_back(arpSeq_[i]);
        }
    }
    int octCount() const
    {
        const int o = s_.arpOct;
        return o == 0 ? 1 : (o <= 3 ? o + 1 : (o <= 6 ? o - 2 : o - 5));
    }
    void withOctaves()
    {
        arpSeq_.clear();
        const int o = s_.arpOct, k = octCount();
        if (o == 0) { arpSeq_ = arpBase_; return; }
        if (o <= 3)                                            // the pattern, then again an octave up ...
            for (int r = 0; r < k; ++r) for (int nt : arpBase_) arpSeq_.push_back(nt + 12 * r);
        else if (o <= 6)                                       // each note, then an octave up ...
            for (int nt : arpBase_) for (int r = 0; r < k; ++r) arpSeq_.push_back(nt + 12 * r);
        else                                                   // each note in a random one of the octaves
            for (int nt : arpBase_) arpSeq_.push_back(nt + 12 * (int)(rnd01() * (float)k * 0.999f));
    }
    void recordNote(int note)
    {
        if (s_.play && running_)
        {
            const int len = std::max(1, std::min(kSeqSteps, s_.seqLen));
            seq_[(size_t)(curStep_ % len)].store(note, std::memory_order_relaxed);
            seqChanged_ = true;
            return;
        }
        recordValue(note);
    }
    void recordValue(int v)
    {
        if (recPtr_ >= kSeqSteps) return;
        seq_[(size_t)recPtr_].store(v, std::memory_order_relaxed);
        ++recPtr_;
        seqChanged_ = true;
    }

    // ---- once a block
    void prepareBlock()
    {
        for (int k = 0; k < kNumK; ++k) tgt_[k] = s_.k[k];
        if (!smoothed_) { for (int k = 0; k < kNumK; ++k) sm_[k] = tgt_[k]; smoothed_ = true; }
        // the times are not smoothed (a time on its way would be a short one for a moment)
        for (int k : {(int)KFA, (int)KFD, (int)KFR, (int)KAA, (int)KAD, (int)KAR, (int)KGlide}) sm_[k] = tgt_[k];
        smCoef_ = 1.0f - std::exp(-1.0f / (0.004f * fs_));
        driftCoef_ = 1.0f - std::exp(-2.0f * kPi * 0.3f / fs_);
        dcR_ = std::exp(-2.0f * kPi * 6.0f / sr_);
        fbLpCoef_ = 1.0f - std::exp(-2.0f * kPi * 2500.0f / fs_);
        fbHpCoef_ = std::exp(-2.0f * kPi * 30.0f / fs_);
        // which knobs are modulated (their laws are then worked out every sample)
        for (int k = 0; k < kNumK; ++k) modded_[k] = false;
        for (int src = 0; src < kNumSrc; ++src)
            if (s_.asgDest[src] > 0 && s_.asgDest[src] <= kNumK && s_.asgAmt[src] != 0.0f) modded_[s_.asgDest[src] - 1] = true;
        envDirty_ = true;
        // LFO 1 in step with the MPC's bars while it plays
        lfoLocked_ = false;
        if (s_.lfoSync && transport_.playing && transport_.ppqValid)
        {
            const double bars = kLfoDivBars[zoneOf(s_.k[KLfo1Rate], kLfoDivs)];
            double ph = transport_.ppq / (4.0 * bars);
            ph -= std::floor(ph);
            double diff = ph - lfo1_.p;
            diff -= std::round(diff);
            if (std::fabs(diff) > 0.002) lfo1_.jump(ph, 0.0f, (float)(1.0 / (4.0 * bars) * transport_.bpm / 60.0 / fs_));
            lfoLocked_ = true;
        }
    }

    void envCoefs(const float* kv)
    {
        fca_ = 1.0f - std::exp(-1.4663f / std::max(1.0f, attackTime(kv[KFA]) * fs_));
        fcd_ = 1.0f - std::exp(-4.6f / std::max(1.0f, decayTime(kv[KFD]) * fs_));
        fcr_ = 1.0f - std::exp(-4.6f / std::max(1.0f, decayTime(kv[KFR]) * fs_));
        aca_ = 1.0f - std::exp(-1.4663f / std::max(1.0f, attackTime(kv[KAA]) * fs_));
        acd_ = 1.0f - std::exp(-4.6f / std::max(1.0f, decayTime(kv[KAD]) * fs_));
        acr_ = 1.0f - std::exp(-4.6f / std::max(1.0f, decayTime(kv[KAR]) * fs_));
        const float gt = glideTime(kv[KGlide]);
        glideCoef_ = gt <= 0.0f ? 1.0f : 1.0f - std::exp(-1.0f / (gt * 0.3f * fs_));
        glideRate_ = gt <= 0.0f ? 1e9f : 12.0f / (gt * fs_);          // LINEAR RATE: an octave in the glide time
        glideTimeS_ = gt;
    }

    // ---- one sample at twice the rate
    float voice()
    {
        for (int k = 0; k < kNumK; ++k) sm_[k] += (tgt_[k] - sm_[k]) * smCoef_;

        // ---- the triggers
        bool trig = false;
        if (gateDirty_)
        {
            gateDirty_ = false;
            trig = newTrig_ && gate_;
            newTrig_ = false;
            fenv_.gate(gate_, trig, s_.fReset);
            aenv_.gate(gate_, trig, s_.aReset);
            if (trig)
            {
                sh_ = rnd();
                if (s_.kbReset && !lfoLocked_) lfo1_.jump(0.0, 0.0f, lfo1Dt_);
                fadeT_ = 0.0f;
            }
        }

        // ---- the modulation: the knobs and what is assigned to them
        float kv[kNumK];
        for (int k = 0; k < kNumK; ++k) kv[k] = sm_[k];
        const float srcs[kNumSrc] = {lfo1Out_, (pitch_ - 60.0f) / 120.0f, fenv_.y, aenv_.y, sh_, vel_, aft_, expr_};
        bool envMod = false;
        for (int src = 0; src < kNumSrc; ++src)
        {
            const int d = s_.asgDest[src];
            if (d > 0 && d <= kNumK && s_.asgAmt[src] != 0.0f)
            {
                kv[d - 1] += s_.asgAmt[src] * srcs[src];
                if ((d - 1 >= KFA && d - 1 <= KAR) || d - 1 == KGlide) envMod = true;
            }
        }
        for (int k = 0; k < kNumK; ++k) kv[k] = clamp01(kv[k]);
        // the envelopes' and the glide's coefficients: every sample while modulated, else every 32 (the knobs glide)
        if (envDirty_ || envMod || (++envCount_ & 31) == 0) { envCoefs(kv); envDirty_ = false; }
        volNow_ = kv[KVolume];

        // ---- the envelopes
        const float fe = fenv_.tick(fca_, fcd_, kv[KFS], fcr_, s_.fLoop) * (s_.fVel ? 0.15f + 0.85f * vel_ : 1.0f);
        const float ae = aenv_.tick(aca_, acd_, kv[KAS], acr_, s_.aLoop) * (s_.aVel ? 0.15f + 0.85f * vel_ : 1.0f);
        fenvOut_ = fe;

        // ---- LFO 1 (four waves, the fade) and LFO 2 (a triangle)
        {
            float hz;
            if (s_.lfoSync) hz = (float)(transport_.bpm / 60.0 / (4.0 * kLfoDivBars[zoneOf(kv[KLfo1Rate], kLfoDivs)]));
            else hz = lfoHz(kv[KLfo1Rate], s_.lfoRange);
            lfo1Dt_ = std::min(0.45f, hz / fs_);
            float wt = 0, ws = 0, wp = 0;
            switch (s_.lfoWave)
            {
                case LwSaw: ws = -1.0f; break;
                case LwRamp: ws = 1.0f; break;
                case LwSquare: wp = 1.0f; break;
                default: wt = 1.0f; break;
            }
            lfo1_.setWave(wt, ws, wp, 0.0f, 0.5f, lfo1Dt_);
            bool w;
            float ago;
            float v = lfo1_.tick(lfo1Dt_, w, ago);
            const float fd = s_.lfoFade;
            if (std::fabs(fd) > 0.01f)
            {
                fadeT_ += 1.0f / fs_;
                const float T = std::fabs(fd) * 10.0f;
                v *= fd < 0.0f ? std::min(1.0f, fadeT_ / T) : std::max(0.0f, 1.0f - fadeT_ / T);
            }
            lfo1Out_ = v;
            lfo2Ph_ += lfo2Hz(kv[KLfo2Rate]) / fs_;
            lfo2Ph_ -= std::floor(lfo2Ph_);
            const float t = (float)lfo2Ph_;
            lfo2Out_ = t < 0.5f ? 4.0f * t - 1.0f : 3.0f - 4.0f * t;
        }
        const float lfo1 = lfo1Out_, lfo2 = lfo2Out_ * wheel_;

        // ---- the pitch: glide (exponential, linear rate, linear time), bend
        if (!pitchInit_) { pitch_ = target_; pitchInit_ = true; }
        if (!glideFrom_ || glideTimeS_ <= 0.0f) pitch_ = target_;
        else if (s_.glideType == GlRate)
        {
            const float d = target_ - pitch_;
            pitch_ += std::max(-glideRate_, std::min(glideRate_, d));
        }
        else if (s_.glideType == GlTime)
        {
            const float span = std::fabs(target_ - glideStart_);
            const float stepSt = span / std::max(1.0f, glideTimeS_ * fs_);
            const float d = target_ - pitch_;
            pitch_ += std::max(-stepSt, std::min(stepSt, d));
            if (span < 1e-4f) pitch_ = target_;
        }
        else pitch_ += (target_ - pitch_) * glideCoef_;
        const float bendSt = bend_ >= 0.0f ? bend_ * (float)s_.bendUp : bend_ * (float)s_.bendDown;

        // drift: each oscillator wanders slowly, about a cent
        for (int d = 0; d < 2; ++d)
        {
            driftV_[d] += (0.6f * rnd() - driftV_[d]) * driftCoef_;
            drift_[d] += (driftV_[d] - drift_[d]) * driftCoef_;
        }

        // ---- the oscillators
        static const float kOct[4] = {-2.0f, -1.0f, 0.0f, 1.0f};
        const float md = bip(kv[KModAmt]);
        const float ld = bip(kv[KLfo1Depth]), ldq = ld * std::fabs(ld);
        float base = pitch_ + bendSt + 7.0f * bip(kv[KTune]) + (s_.lfo2Pitch ? 2.0f * lfo2 : 0.0f);
        float st1 = base + 12.0f * kOct[s_.oct[0]] + drift_[0] * 0.6f;
        float st2 = base + 12.0f * kOct[s_.oct[1]] + 7.0f * bip(kv[KOsc2Freq]) + drift_[1] * 0.6f;
        if (s_.lfoDest == LdOsc2Freq) st2 += 24.0f * ldq * lfo1;
        if (s_.modDest == MdEnvFreq) st2 += 48.0f * md * std::fabs(md) * fe;
        float w1 = kv[KWave1], w2 = kv[KWave2], ws = kv[KSubWave];
        if (s_.lfoDest == LdOsc1Wave) w1 += 0.5f * ld * lfo1;
        if (s_.lfoDest == LdSubWave) ws += 0.5f * ld * lfo1;
        if (s_.modDest == MdEnvWave) w2 += md * fe;
        if (s_.modDest == MdEnvSub) ws += md * fe;
        const float dt1 = std::min(0.45f, 440.0f * std::exp2(std::max(-14.0f, std::min(7.0f, (st1 - 69.0f) / 12.0f))) / fs_);
        float dt2 = std::min(0.45f, 440.0f * std::exp2(std::max(-14.0f, std::min(7.0f, (st2 - 69.0f) / 12.0f))) / fs_);
        // OSC 1 and the sub
        const Shape a = oscShape(w1);
        osc_[0].setFold(a.fold, dt1);
        osc_[0].setWave(a.wt, a.ws, a.wp, a.wf, a.pw, dt1);
        const Shape sb = subShape(ws);
        sub_.setWave(sb.wt, sb.ws, sb.wp, sb.wf, sb.pw, 0.5f * dt1);
        bool wrapped = false;
        float ago = 0.0f;
        const float o1 = osc_[0].tick(dt1, wrapped, ago);
        bool sw;
        float sAgo;
        const float so = sub_.tick(0.5f * dt1, sw, sAgo);
        // OSC 2: FM from OSC 1 (it does not go through zero), sync
        if (s_.modDest == MdFm) dt2 = std::min(0.45f, dt2 * std::max(0.0f, 1.0f + 2.5f * md * std::fabs(md) * o1));
        const Shape b = oscShape(w2);
        osc_[1].setFold(b.fold, std::max(1e-6f, dt2));
        osc_[1].setWave(b.wt, b.ws, b.wp, b.wf, b.pw, std::max(1e-6f, dt2));
        const float o2 = osc_[1].tickSynced(dt2, s_.sync && wrapped, ago);

        // ---- the mixer, its feedback (a soft clip that the loop drives)
        const float nz = rnd();
        const float sum = level(kv[KLvl1]) * o1 + level(kv[KLvlSub]) * so + level(kv[KLvl2]) * o2 + level(kv[KNoise]) * 0.9f * nz;
        const float fb = kv[KFb];
        float mix;
        {
            const float beta = 0.85f * fb;
            const float u = sum + beta * fbHp_;
            mix = knee(u * (1.0f + 1.5f * fb * fb), 2.2f, 3.2f);
            // the loop: a low-pass (the circuit's own) and a DC block
            fbLp_ += (mix - fbLp_) * fbLpCoef_;
            fbHp_ = fbHpCoef_ * (fbHp_ + fbLp_ - fbX_);
            fbX_ = fbLp_;
            mix *= 1.0f - 0.45f * fb;
        }

        // ---- the filter
        float fOct = std::log2(cutoffHz(kv[KCutoff]));
        if (s_.kbTrack) fOct += (pitch_ + bendSt - 60.0f) / 12.0f;
        const float eg = bip(kv[KEgAmt]);
        fOct += 8.0f * eg * std::fabs(eg) * fe;
        if (s_.lfoDest == LdCutoff) fOct += 4.0f * ldq * lfo1;
        if (s_.lfo2Cut) fOct += 2.0f * lfo2;
        const float oc = kv[KOsc2Cut];
        fOct += 4.0f * oc * oc * o2;
        // (the stages' saturation lowers a self-oscillating sine a little: the cutoff is raised to keep it in tune)
        const float res = kv[KRes];
        const float r4 = res * res * res * res;
        const float fc = std::min(0.45f * fs_, std::exp2(std::max(3.0f, std::min(15.3f, fOct))) * (1.0f + 0.025f * r4));
        const double f = std::tan((double)kPi * fc / (2.0f * fs_));
        const double r = 4.25 * std::pow((double)res, 1.3);
        float in = 0.55f * mix + 1e-7f * nz;
        if (s_.resBass) in *= (float)(1.0 + 0.92 * r);
        static const float kModeGain[4] = {1.75f, 1.6f, 1.6f, 1.6f};
        // the ladder at four times the rate (its saturation's partials stay clear of the audible band)
        up4_.push(2.0f * in);
        const float i0 = up4_.out();
        up4_.push(0.0f);
        const float i1 = up4_.out();
        dn4_.push(ladder_.tick(i0, f, r, s_.fMode));
        dn4_.push(ladder_.tick(i1, f, r, s_.fMode));
        float y = dn4_.out() * kModeGain[s_.fMode];

        // ---- the VCA: the amplitude envelope, LFO 2
        float g = ae;
        if (s_.lfo2Amp) g *= 1.0f - wheel_ * 0.5f * (1.0f - lfo2Out_);
        return y * g;
    }

    SeqStore& seq_;
    Settings s_;
    Transport transport_;
    float sr_ = 44100.0f, fs_ = 88200.0f;
    ShapeOsc osc_[2], sub_, lfo1_;
    Ladder ladder_;
    Adsr fenv_, aenv_;
    HalfBand dec_;
    HalfBand4 up4_, dn4_;
    envfx::FxSlot fx_[kFx];
    std::vector<Held> held_;
    std::vector<int> arpNotes_, arpBase_, arpSeq_;
    bool gate_ = false, newTrig_ = false, gateDirty_ = false, sustain_ = false, hold_ = false;
    int voiceNote_ = -1;
    float vel_ = 0.8f, lastVel_ = 0.8f, bend_ = 0, wheel_ = 0, aft_ = 0, expr_ = 0, sh_ = 0;
    float pitch_ = 60, target_ = 60, glideStart_ = 60;
    bool pitchInit_ = false, glideFrom_ = false;
    float tgt_[kNumK] = {}, sm_[kNumK] = {}, smCoef_ = 0.01f;
    bool modded_[kNumK] = {};
    bool smoothed_ = false, envDirty_ = true;
    unsigned envCount_ = 0;
    float fca_ = 0.01f, fcd_ = 0.01f, fcr_ = 0.01f, aca_ = 0.01f, acd_ = 0.01f, acr_ = 0.01f;
    float glideCoef_ = 1, glideRate_ = 1e9f, glideTimeS_ = 0;
    float lfo1Out_ = 0, lfo2Out_ = 0, lfo1Dt_ = 1e-5f, fadeT_ = 0, fenvOut_ = 0;
    double lfo2Ph_ = 0;
    bool lfoLocked_ = false;
    float drift_[2] = {0, 0}, driftV_[2] = {0, 0}, driftCoef_ = 2e-5f;
    float fbLp_ = 0, fbHp_ = 0, fbX_ = 0, fbLpCoef_ = 0.1f, fbHpCoef_ = 0.999f;
    float dcX_ = 0, dcY_ = 0, dcR_ = 0.999f, lastOut_ = 0, volNow_ = 0.7f;
    // the arpeggiator and the sequencer
    bool running_ = false, beatLit_ = false;
    double freeQ_ = 0, beatFree_ = 0, beatPhase_ = 0, gateOffAt_ = -1;
    long long stepAbs_ = -1, stepCount_ = 0, arpIdx_ = 0;
    int curStep_ = 0, transpose_ = 0, recPtr_ = 0;
    bool seqChanged_ = false;
    uint32_t rng_ = 0x2468ace1u;
};

}  // namespace envoy
