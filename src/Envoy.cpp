// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Stephane Schmitz
//
// Envoy - a monophonic analogue-style synthesizer for the MPC: two oscillators that fold, morph and narrow, a sub
// oscillator, noise, mixer feedback, a transistor ladder filter (4-pole and 2-pole low-pass, band-pass, high-pass,
// RES BASS), two loopable envelopes, two LFOs, glide, eight modulation assignments, an arpeggiator and a 64-step
// sequencer (engine.h has the sound). Every control of its front panel is a parameter here, and the settings behind
// its programmer's buttons are on the SETTINGS and MOD pages. After the voice, four effect slots (38 types, fx.h, as
// Noema's).
//
// Host patterns (as Felis, Terrarium, Anvil, Noema and Isotope): a choice is an equal part of a Q-Link's turn
// (zone()); the plugin's answers to the host (a program's values, the lights, the sequence's steps) are told from
// process(); never a display update.

#include "mpc_plugin.h"

#include "engine.h"
#include "program_levels.h"
#include "trace.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

using namespace envoy;

// ------------------------------------------------------------------------------------- parameters
// The order is permanent (projects keep parameter numbers): new parameters go at the end.
enum P
{
    kLfoRate = 0, kLfoWave, kLfoDepth, kLfoDest, kLfoSync, kKbReset,
    kOct1, kTune, kSubWave, kWave1,
    kOct2, kOsc2Freq, kModAmt, kWave2, kSync, kModDest,
    kLvl1, kLvlSub, kLvl2, kNoise,
    kFb, kOsc2Cut, kCutoff, kEgAmt, kRes, kKbTrack, kMode, kResBass,
    kFEnv = 28, kAEnv = kFEnv + 4,
    kMultiTrig = kAEnv + 4, kFVel, kFLoop, kAVel, kALoop,
    kVolume, kGlide, kLfo2Rate, kLfo2Pitch, kLfo2Cut, kLfo2Amp, kKbOct, kHold,
    kTempo, kPlay, kDirection, kRecord, kPage,
    kArpPattern, kArpOct, kGateLen, kNoteProb, kGateProb, kSeqLen, kSwing, kClockDiv, kLfoFade,
    kAsg,                                        // eight modulation assignments: a destination, an amount
    kBendUp = kAsg + 2 * kNumSrc, kBendDown, kGlideType, kLegatoGlide, kLfoRange, kFReset, kAReset, kArpSkip, kSeqMode,
    kPriority, kClockSrc,
    kRhythm,                                     // the arpeggiator's rhythm: sixteen steps on or off
    kStep = kRhythm + 16,                        // the sixteen steps of the sequence's PAGE
    kRestBtn = kStep + 16, kTieBtn,
    kLfo1Light, kLfo2Light, kBeatLight, kStepNow,
    kProgram, kProgramView,
    kFxBase,                                     // four effect slots: type, mix, two parameters
    kFxRouting = kFxBase + 4 * kFx,
    kNumParams
};
static_assert(kFEnv == 28 && kAsg == 63 && kBendUp == 79 && kRhythm == 90 && kStep == 106 && kProgram == 128 && kFxBase == 130 &&
                  kNumParams == 147,
              "the parameters' numbers are permanent");

const char* const kSrcNames[kNumSrc] = {"LFO1", "KB", "F Env", "A Env", "KB S+H", "Velocity", "Aftertouch", "Expression"};
const char* const kDestNames[kNumK + 1] = {"None", "LFO1 Rate", "LFO1 Depth", "Tune", "Sub Wave", "OSC1 Wave", "OSC2 Freq",
                                           "Mod Amount", "OSC2 Wave", "OSC1 Level", "Sub Level", "OSC2 Level", "Noise",
                                           "FB/Ext", "OSC2>Cutoff", "Cutoff", "EG Amount", "Resonance", "F Attack",
                                           "F Decay", "F Sustain", "F Release", "A Attack", "A Decay", "A Sustain",
                                           "A Release", "Volume", "Glide", "LFO2 Rate"};
const char* const kClockDivNames[kClockDivs] = {"1/32", "1/16T", "1/32D", "1/16", "1/8T", "1/16D", "1/8", "1/4T",
                                                "1/8D", "1/4", "1/2T", "1/4D", "1/2", "1/1T", "1/2D", "1/1"};
const char* const kLfoDivNames[kLfoDivs] = {"4/1", "3/1", "2/1", "3/2", "1/1", "1/2", "3/8", "1/3", "1/4", "1/5", "3/16",
                                            "1/6", "1/7", "1/8", "3/32", "1/12", "1/16", "1/24", "1/32", "1/48", "1/64"};
const char* const kNoteNames[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
constexpr int kStepChoices = 130;                // Rest, Tie, C-1 .. G9

std::string noteName(int n) { return std::string(kNoteNames[n % 12]) + std::to_string(n / 12 - 1); }

// a step's value (rest, tie, a note) to its choice and back
int stepChoice(int v) { return v == kSeqRest ? 0 : (v == kSeqTie ? 1 : 2 + std::max(0, std::min(127, v))); }
int stepValue(int c) { return c <= 0 ? kSeqRest : (c == 1 ? kSeqTie : c - 2); }

// for the programs: a knob's position for a time, a frequency or a rate
inline float kn(float v, float lo, float hi) { return 100.0f * std::log(v / lo) / std::log(hi / lo); }
inline float CUT(float hz) { return kn(hz, 20.0f, 20000.0f); }
inline float AT(float s) { return kn(s, 0.001f, 10.0f); }
inline float DT(float s) { return kn(s, 0.003f, 15.0f); }
inline float LR(float hz) { return kn(hz, 0.05f, 12.0f); }
inline float GL(float s) { return kn(s, 0.003f, 4.5f); }
// the waves: a fold depth (0..1), triangle, saw, square, a pulse narrowed (0..1); the sub's
inline float FOLD(float d) { return 40.0f * (1.0f - d); }
constexpr float TRI = 40, SAW = 50, SQR = 60;
inline float PULSE(float w) { return 60.0f + 40.0f * w; }
constexpr float STRI = 0, SSQR = 40;
inline float SPULSE(float w) { return 40.0f + 60.0f * w; }
inline float SEMI(float st) { return st * 100.0f / 7.0f; }             // OSC 2 FREQ, TUNE (+-7 semitones)

// ------------------------------------------------------------------------------------- factory programs
struct Set { int p; float v; };
struct ProgramDef { const char* name; std::vector<Set> sets; const char* seq; };

#define O1(oct, wave) {kOct1, oct}, {kWave1, wave}
#define O2(oct, wave, st) {kOct2, oct}, {kWave2, wave}, {kOsc2Freq, SEMI(st)}
#define MIX(a, s, b, n) {kLvl1, a}, {kLvlSub, s}, {kLvl2, b}, {kNoise, n}
#define FLT(mode, hz, res, eg) {kMode, mode}, {kCutoff, CUT(hz)}, {kRes, res}, {kEgAmt, eg}
#define FE(a, d, s, r) {kFEnv, AT(a)}, {kFEnv + 1, DT(d)}, {kFEnv + 2, s}, {kFEnv + 3, DT(r)}
#define AE(a, d, s, r) {kAEnv, AT(a)}, {kAEnv + 1, DT(d)}, {kAEnv + 2, s}, {kAEnv + 3, DT(r)}
#define LFO(hz, wave, depth, dest) {kLfoRate, LR(hz)}, {kLfoWave, wave}, {kLfoDepth, depth}, {kLfoDest, dest}
#define LFOSYNC(k, wave, depth, dest) {kLfoSync, 1}, {kLfoRate, ((k) + 0.5f) * 100.0f / kLfoDivs}, {kLfoWave, wave}, {kLfoDepth, depth}, {kLfoDest, dest}
#define MOD(dest, amt) {kModDest, dest}, {kModAmt, amt}
#define ASG(src, dest, amt) {kAsg + 2 * (src), (float)(dest)}, {kAsg + 2 * (src) + 1, amt}
#define ARP(dir, pat, oct, div, gate) {kPlay, 1}, {kDirection, dir}, {kArpPattern, pat}, {kArpOct, oct}, {kClockDiv, div}, {kGateLen, gate}
#define SEQ(len, div, gate) {kPlay, 1}, {kDirection, DirSeq}, {kSeqLen, len}, {kClockDiv, div}, {kGateLen, gate}
#define FX(k, type, mix, p1, p2) {kFxBase + 4 * (k), (float)(envfx::type)}, {kFxBase + 4 * (k) + 1, mix}, {kFxBase + 4 * (k) + 2, p1}, {kFxBase + 4 * (k) + 3, p2}
// a destination's number (1 + the knob)
constexpr int D(Knob k) { return 1 + (int)k; }
// clock divisions
constexpr int C16 = 3, C8T = 4;

const char* const kDefaultSeq = "C4 C4 C5 C4 G4 C4 A#4 C4 C4 C5 C4 D#5 C4 G4 F4 G4";

const std::vector<ProgramDef>& factoryPrograms()
{
    static const std::vector<ProgramDef> progs = {
        // ---- classic basses
        {"ENVOY BASS", {O1(Oct16, SQR), O2(Oct16, SAW, 0.06f), MIX(85, 55, 45, 0), FLT(FmLp4, 110, 45, 55), {kResBass, 1},
                        FE(0.001f, 0.35f, 15, 0.2f), AE(0.001f, 0.25f, 100, 0.2f), {kFVel, 1}}, nullptr},
        {"CHICAGO BASS", {O1(Oct32, SQR), {kSubWave, SSQR}, MIX(87, 50, 0, 0), FLT(FmLp4, 112, 50, 50), {kResBass, 1},
                          FE(0.001f, 0.3f, 25, 0.3f), AE(0.001f, 0.12f, 100, 0.3f)}, nullptr},
        {"FAT SAW BASS", {FX(0, FxChorus, 18, 35, 40), O1(Oct16, SAW), O2(Oct16, SAW, -0.12f), MIX(80, 60, 80, 0),
                          FLT(FmLp4, 160, 30, 48), FE(0.001f, 0.5f, 20, 0.15f), AE(0.001f, 0.6f, 85, 0.12f), {kGlide, GL(0.04f)}}, nullptr},
        {"ROUND SUB", {O1(Oct16, TRI), {kSubWave, STRI}, MIX(70, 80, 0, 0), FLT(FmLp2, 300, 10, 20),
                       FE(0.001f, 0.4f, 30, 0.2f), AE(0.002f, 0.4f, 100, 0.15f)}, nullptr},
        {"PICK BASS", {O1(Oct16, PULSE(0.3f)), O2(Oct16, SAW, 0.0f), MIX(80, 40, 40, 0), FLT(FmLp4, 200, 25, 58),
                       FE(0.001f, 0.18f, 0, 0.15f), AE(0.001f, 0.6f, 0, 0.25f), {kFVel, 1}, {kAVel, 1}}, nullptr},
        // ---- modern basses
        {"FOLD GROWL", {FX(0, FxMultiDist, 25, 40, 50), O1(Oct16, FOLD(0.5f)), O2(Oct16, SAW, 0.08f), MIX(85, 45, 55, 0),
                        FLT(FmLp4, 300, 55, 35), {kFb, 30}, LFOSYNC(13, LwTri, 70, LdOsc1Wave), FE(0.001f, 0.4f, 40, 0.15f),
                        AE(0.001f, 0.3f, 100, 0.12f)}, nullptr},
        {"REESE", {FX(0, FxEnsemble, 30, 40, 60), O1(Oct16, SAW), O2(Oct16, SAW, -0.18f), MIX(85, 50, 85, 0),
                   FLT(FmLp4, 420, 25, 15), LFO(0.25f, LwTri, 25, LdOsc2Freq), AE(0.004f, 1.0f, 100, 0.2f), {kFb, 18}}, nullptr},
        {"FM BASS", {O1(Oct16, TRI), O2(Oct16, TRI, 0), MOD(MdFm, 55), MIX(30, 40, 90, 0), FLT(FmLp4, 900, 20, 40),
                     FE(0.001f, 0.25f, 10, 0.15f), AE(0.001f, 0.4f, 80, 0.12f), ASG(SrcFEnv, D(KModAmt), 30)}, nullptr},
        {"FEEDBACK BASS", {O1(Oct16, SAW), O2(Oct32, SQR, 0), MIX(80, 40, 60, 0), {kFb, 65}, FLT(FmLp4, 180, 40, 45),
                           FE(0.001f, 0.3f, 20, 0.15f), AE(0.001f, 0.4f, 90, 0.12f)}, nullptr},
        // ---- sub basses
        {"PURE SUB", {O1(Oct32, TRI), MIX(85, 0, 0, 0), FLT(FmLp4, 260, 0, 0), AE(0.003f, 0.5f, 100, 0.18f), {kGlide, GL(0.03f)}}, nullptr},
        {"SUB PULSE", {{kSubWave, SPULSE(0.55f)}, MIX(0, 90, 0, 0), O1(Oct16, SQR), FLT(FmLp2, 500, 15, 25),
                       FE(0.001f, 0.3f, 20, 0.2f), AE(0.002f, 0.4f, 100, 0.15f)}, nullptr},
        {"DROP SUB", {O1(Oct32, TRI), O2(Oct16, TRI, 0), MIX(0, 0, 90, 0), MOD(MdEnvFreq, 45), FLT(FmLp4, 1500, 0, 0),
                      FE(0.001f, 0.12f, 0, 0.1f), AE(0.001f, 1.2f, 0, 0.6f)}, nullptr},
        // ---- hard leads
        {"SYNC SCREAMER", {FX(0, FxPlate, 20, 45, 50), FX(1, FxDelay, 18, 50, 35), O1(Oct8, SAW), O2(Oct8, SAW, 0), {kSync, 1},
                           MOD(MdEnvFreq, 62), MIX(40, 0, 90, 0), FLT(FmLp4, 2500, 35, 25), FE(0.001f, 0.8f, 20, 0.3f),
                           AE(0.002f, 0.5f, 90, 0.3f), {kGlide, GL(0.05f)}}, nullptr},
        {"FOLD LEAD", {FX(0, FxChorus, 20, 35, 50), FX(1, FxHall, 18, 50, 50), O1(Oct8, FOLD(0.4f)), O2(Oct8, SAW, 0.07f),
                       MIX(85, 0, 55, 0), FLT(FmLp4, 3000, 25, 20), LFO(4.5f, LwTri, 55, LdOsc1Wave), {kLfoFade, -40},
                       FE(0.002f, 0.6f, 50, 0.3f), AE(0.003f, 0.5f, 90, 0.3f), {kGlide, GL(0.04f)}}, nullptr},
        {"FEEDBACK LEAD", {FX(0, FxAmp, 30, 55, 50), FX(1, FxDelay, 20, 50, 40), O1(Oct8, SAW), O2(Oct8, SQR, 0.1f),
                           MIX(85, 30, 70, 0), {kFb, 75}, FLT(FmLp4, 1600, 55, 30), FE(0.002f, 0.5f, 40, 0.3f),
                           AE(0.002f, 0.4f, 95, 0.25f), {kGlide, GL(0.06f)}}, nullptr},
        {"SQUARE LEAD", {FX(0, FxPlate, 18, 40, 50), O1(Oct8, SQR), O2(Oct8, SQR, 0.08f), MIX(80, 25, 75, 0),
                         FLT(FmLp4, 1800, 30, 30), FE(0.002f, 0.4f, 50, 0.3f), AE(0.002f, 0.4f, 95, 0.25f),
                         ASG(SrcLfo1, D(KTune), 2), LFO(5.5f, LwTri, 0, LdCutoff), {kLfoFade, -35}}, nullptr},
        // ---- soft leads
        {"FLUTE", {FX(0, FxHall, 25, 55, 50), O1(Oct8, TRI), O2(Oct8, TRI, 0), MIX(85, 0, 0, 18), FLT(FmLp2, 1400, 15, 20),
                   FE(0.06f, 0.5f, 60, 0.3f), AE(0.07f, 0.5f, 90, 0.25f), LFO(5.0f, LwTri, 0, LdCutoff), {kLfoFade, -45},
                   ASG(SrcLfo1, D(KTune), 2), {kGlide, GL(0.03f)}}, nullptr},
        {"WHISTLE", {FX(0, FxHall, 30, 60, 50), MIX(0, 0, 0, 6), FLT(FmLp4, 261.6f, 100, 0), {kKbTrack, 1},
                     AE(0.06f, 0.5f, 90, 0.35f), {kGlide, GL(0.03f)}}, nullptr},
        {"SOFT SAW", {FX(0, FxChorus, 22, 30, 45), FX(1, FxPlate, 20, 50, 50), O1(Oct8, SAW), O2(Oct8, SAW, -0.06f),
                      MIX(75, 0, 70, 0), FLT(FmLp4, 900, 15, 25), FE(0.03f, 0.8f, 50, 0.4f), AE(0.03f, 0.6f, 90, 0.4f),
                      {kGlide, GL(0.08f)}, {kLegatoGlide, 1}}, nullptr},
        {"HOLLOW LEAD", {FX(0, FxTapeEcho, 22, 40, 40), O1(Oct8, PULSE(0.45f)), O2(Oct8, TRI, 12 * 7.0f / 12.0f), MIX(80, 0, 40, 0),
                         FLT(FmBp, 1300, 40, 15), FE(0.01f, 0.5f, 60, 0.3f), AE(0.02f, 0.5f, 90, 0.3f),
                         LFO(0.4f, LwTri, 35, LdOsc1Wave)}, nullptr},
        // ---- arpeggios and sequences
        {"PLUCK ARP", {FX(0, FxDelay, 25, 50, 40), FX(1, FxPlate, 15, 40, 50), O1(Oct8, SAW), O2(Oct8, SQR, 0.05f),
                       MIX(80, 30, 50, 0), FLT(FmLp4, 400, 35, 55), FE(0.001f, 0.2f, 0, 0.15f), AE(0.001f, 0.3f, 0, 0.2f),
                       ARP(DirPat, 0, 1, C16, 50)}, nullptr},
        {"ACID SEQ", {FX(0, FxDelay, 20, 45, 35), O1(Oct16, SAW), MIX(85, 0, 0, 0), FLT(FmLp4, 220, 78, 55), {kFb, 25},
                      FE(0.001f, 0.22f, 0, 0.1f), AE(0.001f, 0.3f, 100, 0.05f), {kGlide, GL(0.05f)}, {kLegatoGlide, 1},
                      SEQ(16, C16, 55), ASG(SrcVel, D(KEgAmt), 15)},
         "C3 C3 C4 C3 . D#3 C3 - G3 C3 C4 A#3 . C3 F3 G3"},
        {"BERLIN SEQ", {FX(0, FxDelay, 28, 55, 45), FX(1, FxHall, 18, 50, 50), O1(Oct16, SAW), O2(Oct16, SQR, 0.07f),
                        MIX(80, 40, 50, 0), FLT(FmLp4, 300, 45, 45), FE(0.001f, 0.25f, 10, 0.15f), AE(0.001f, 0.3f, 60, 0.15f),
                        LFO(0.08f, LwTri, 45, LdCutoff), SEQ(16, C16, 50)},
         "C3 G3 C4 G3 D#4 G3 C4 G3 C3 G3 C4 G3 F4 G3 D#4 D4"},
        {"RANDOM PLUCKS", {FX(0, FxPingPong, 30, 50, 45), FX(1, FxHall, 22, 55, 50), O1(Oct8, TRI), O2(Oct8, FOLD(0.3f), 0),
                           MIX(70, 0, 60, 0), FLT(FmLp4, 900, 30, 45), FE(0.001f, 0.25f, 0, 0.2f), AE(0.001f, 0.4f, 0, 0.3f),
                           ARP(DirRnd, 0, 2, C16, 40), ASG(SrcSh, D(KCutoff), 25)}, nullptr},
        {"PEDAL ARP", {FX(0, FxDelay, 22, 50, 40), O1(Oct8, PULSE(0.25f)), O2(Oct16, SAW, 0), MIX(80, 0, 50, 0),
                       FLT(FmLp4, 700, 30, 40), FE(0.001f, 0.2f, 10, 0.15f), AE(0.001f, 0.25f, 50, 0.15f),
                       ARP(DirPat, 10, 0, C16, 45)}, nullptr},
        {"TRIPLET ARP", {FX(0, FxChorus, 20, 30, 50), FX(1, FxDelay, 25, 45, 40), O1(Oct8, SQR), O2(Oct8, SAW, 0.07f),
                         MIX(75, 20, 60, 0), FLT(FmLp4, 600, 40, 45), FE(0.001f, 0.22f, 0, 0.15f), AE(0.001f, 0.3f, 30, 0.2f),
                         ARP(DirPat, 8, 4, C8T, 50)}, nullptr},
        {"SWING SEQ", {FX(0, FxRoom, 18, 40, 50), O1(Oct16, PULSE(0.2f)), O2(Oct16, SAW, 0), MIX(80, 40, 40, 0),
                       FLT(FmLp4, 350, 40, 45), FE(0.001f, 0.2f, 0, 0.1f), AE(0.001f, 0.25f, 40, 0.1f), SEQ(16, C16, 45),
                       {kSwing, 62}},
         "C3 . C3 C4 . A#3 C3 G3 C3 . C3 D#4 . C4 A#3 G3"},
        {"PROB SEQ", {FX(0, FxPingPong, 25, 50, 50), FX(1, FxPlate, 18, 50, 50), O1(Oct8, TRI), O2(Oct8, SQR, 0.05f),
                      MIX(70, 0, 50, 0), FLT(FmLp4, 1200, 30, 30), FE(0.001f, 0.2f, 0, 0.2f), AE(0.001f, 0.3f, 0, 0.25f),
                      SEQ(16, C16, 50), {kNoteProb, 30}, {kGateProb, 80}},
         "C4 D#4 G4 A#4 C5 G4 D#4 F4 G4 A#4 D5 C5 A#4 G4 F4 D#4"},
        // ---- orchestral
        {"BRASS", {FX(0, FxChorus, 18, 30, 45), FX(1, FxHall, 22, 55, 50), O1(Oct8, SAW), O2(Oct8, SAW, 0.09f),
                   MIX(80, 20, 75, 0), FLT(FmLp4, 350, 15, 50), FE(0.06f, 0.6f, 55, 0.3f), AE(0.03f, 0.5f, 90, 0.3f),
                   {kFVel, 1}}, nullptr},
        {"OBOE", {FX(0, FxRoom, 22, 45, 50), O1(Oct8, PULSE(0.6f)), MIX(85, 0, 0, 0), FLT(FmBp, 1200, 35, 15),
                  FE(0.03f, 0.4f, 70, 0.2f), AE(0.04f, 0.4f, 90, 0.2f), LFO(5.2f, LwTri, 0, LdCutoff), {kLfoFade, -45},
                  ASG(SrcLfo1, D(KTune), 2)}, nullptr},
        {"CELLO", {FX(0, FxHall, 28, 60, 50), O1(Oct16, SAW), O2(Oct16, PULSE(0.3f), 0.04f), MIX(80, 0, 50, 0),
                   FLT(FmLp4, 800, 15, 20), FE(0.15f, 0.8f, 70, 0.4f), AE(0.12f, 0.6f, 90, 0.4f), LFO(5.5f, LwTri, 0, LdCutoff),
                   {kLfoFade, -55}, ASG(SrcLfo1, D(KTune), 3)}, nullptr},
        {"CLARINET", {FX(0, FxRoom, 22, 45, 50), O1(Oct8, SQR), MIX(85, 0, 0, 4), FLT(FmLp2, 1100, 20, 20),
                      FE(0.03f, 0.4f, 60, 0.2f), AE(0.03f, 0.4f, 90, 0.2f)}, nullptr},
        // ---- keys
        {"ORGAN", {FX(0, FxRotary, 55, 0, 40), FX(1, FxRoom, 18, 40, 50), O1(Oct8, SQR), O2(Oct4, TRI, 0), {kSubWave, SSQR},
                   MIX(70, 55, 45, 0), FLT(FmLp4, 4000, 5, 0), AE(0.003f, 0.1f, 100, 0.04f)}, nullptr},
        {"MONO PIANO", {FX(0, FxRoom, 20, 40, 50), O1(Oct8, FOLD(0.15f)), O2(Oct8, TRI, 0.04f), MIX(75, 0, 55, 0),
                        FLT(FmLp4, 700, 10, 55), FE(0.001f, 1.2f, 0, 0.4f), AE(0.001f, 2.0f, 0, 0.4f), {kFVel, 1}, {kAVel, 1}}, nullptr},
        {"CLAV", {FX(0, FxPhaser, 35, 30, 40), O1(Oct8, PULSE(0.7f)), O2(Oct8, PULSE(0.5f), 0.04f), MIX(90, 0, 60, 0), {kFb, 20},
                  FLT(FmLp2, 700, 45, 55), FE(0.001f, 0.15f, 10, 0.1f), AE(0.001f, 0.6f, 0, 0.12f), {kFVel, 1}, {kAVel, 1}}, nullptr},
        {"HARPSICHORD", {FX(0, FxRoom, 22, 45, 50), O1(Oct8, FOLD(0.35f)), O2(Oct4, PULSE(0.5f), 0), MIX(75, 0, 45, 0),
                         FLT(FmHp, 300, 15, 0), AE(0.001f, 1.0f, 0, 0.3f)}, nullptr},
        // ---- pads (with the effects' space)
        {"FOLD PAD", {FX(0, FxEnsemble, 45, 40, 60), FX(1, FxHall, 35, 70, 50), O1(Oct8, FOLD(0.3f)), O2(Oct8, SAW, 0.1f),
                      MIX(75, 0, 65, 0), FLT(FmLp4, 1100, 20, 15), LFO(0.2f, LwTri, 60, LdOsc1Wave), FE(0.8f, 2.0f, 70, 1.5f),
                      AE(0.6f, 2.0f, 90, 1.5f)}, nullptr},
        {"SWEEP PAD", {FX(0, FxChorus, 35, 30, 55), FX(1, FxDeepVerb, 35, 65, 50), O1(Oct8, SAW), O2(Oct8, SAW, -0.1f),
                       MIX(75, 30, 75, 0), FLT(FmLp4, 300, 45, 45), {kFLoop, 1}, FE(1.5f, 1.8f, 30, 2.0f), AE(0.5f, 2.0f, 95, 1.5f)}, nullptr},
        {"DETUNE PAD", {FX(0, FxEnsemble, 50, 40, 70), FX(1, FxHall, 35, 70, 50), O1(Oct8, SAW), O2(Oct8, PULSE(0.3f), 0.15f),
                        MIX(75, 0, 70, 0), FLT(FmLp2, 1300, 10, 15), FE(0.7f, 1.5f, 70, 1.5f), AE(0.7f, 2.0f, 90, 1.8f),
                        LFO(0.3f, LwTri, 30, LdOsc2Freq)}, nullptr},
        // ---- mallets and metal
        {"FM BELL", {FX(0, FxHall, 30, 60, 55), O1(Oct8, TRI), O2(Oct4, TRI, 0), MOD(MdFm, 70), MIX(0, 0, 85, 0),
                     FLT(FmLp4, 6000, 0, 0), AE(0.001f, 2.5f, 0, 1.2f), ASG(SrcAEnv, D(KModAmt), 25), {kAVel, 1}}, nullptr},
        {"MARIMBA", {FX(0, FxRoom, 25, 40, 50), O1(Oct8, TRI), O2(Oct4, TRI, 0), {kSubWave, STRI}, MIX(90, 50, 45, 0),
                     FLT(FmLp4, 900, 20, 45), FE(0.001f, 0.08f, 0, 0.08f), AE(0.001f, 0.5f, 0, 0.35f), {kAVel, 1}}, nullptr},
        {"METAL HIT", {FX(0, FxPlate, 30, 55, 50), O1(Oct8, SQR), O2(Oct4, FOLD(0.6f), 6.0f), MOD(MdFm, 85), MIX(30, 0, 80, 15),
                       FLT(FmHp, 500, 30, 0), AE(0.001f, 1.2f, 0, 0.8f), {kAVel, 1}}, nullptr},
        {"VIBES", {FX(0, FxHall, 28, 55, 50), O1(Oct8, TRI), O2(Oct4, TRI, 0), MIX(80, 0, 35, 0), FLT(FmLp4, 3000, 0, 0),
                   AE(0.001f, 1.8f, 0, 1.0f), LFO(5.0f, LwTri, 0, LdCutoff), ASG(SrcLfo1, D(KVolume), 12), {kAVel, 1}}, nullptr},
        // ---- sweeps
        {"LOOP SWEEP", {FX(0, FxPhaser, 30, 30, 50), FX(1, FxDelay, 20, 50, 45), O1(Oct16, SAW), O2(Oct16, SQR, 0.08f),
                        MIX(80, 40, 60, 0), FLT(FmLp4, 150, 65, 65), {kFLoop, 1}, FE(0.15f, 0.3f, 0, 0.25f),
                        AE(0.005f, 0.5f, 100, 0.4f)}, nullptr},
        {"RES SWEEP", {FX(0, FxHall, 25, 55, 50), O1(Oct16, SAW), O2(Oct16, SAW, 0.1f), MIX(80, 30, 70, 0),
                       FLT(FmLp4, 700, 80, 0), LFO(0.12f, LwTri, 75, LdCutoff), AE(0.01f, 0.5f, 100, 0.5f)}, nullptr},
        {"WAVE SWEEP", {FX(0, FxChorus, 25, 30, 50), FX(1, FxPlate, 20, 50, 50), O1(Oct8, TRI), O2(Oct8, TRI, 0.05f),
                        MIX(80, 0, 50, 0), FLT(FmLp4, 4000, 15, 0), LFO(0.15f, LwTri, 100, LdOsc1Wave),
                        ASG(SrcLfo1, D(KWave2), 45), AE(0.01f, 0.5f, 100, 0.5f)}, nullptr},
        // ---- drones
        {"FOLD DRONE", {FX(0, FxDualPitch, 25, 100, 55), FX(1, FxDeepVerb, 45, 75, 50), O1(Oct32, FOLD(0.5f)), O2(Oct16, FOLD(0.2f), 0.05f),
                        MIX(75, 50, 60, 0), FLT(FmLp4, 600, 40, 0), LFO(0.07f, LwTri, 80, LdOsc1Wave), ASG(SrcLfo1, D(KWave2), -35),
                        AE(1.5f, 2.0f, 100, 3.0f)}, nullptr},
        {"FEEDBACK DRONE", {FX(0, FxHall, 40, 75, 45), O1(Oct16, SAW), O2(Oct16, SAW, 7.0f * 0.0f + 0.08f), MIX(85, 60, 80, 10), {kFb, 85},
                            FLT(FmLp4, 400, 55, 0), LFO(0.05f, LwTri, 55, LdCutoff), AE(2.0f, 2.0f, 100, 3.0f)}, nullptr},
        {"SUB DRONE", {FX(0, FxChorus, 30, 20, 60), FX(1, FxHall, 35, 70, 50), O1(Oct32, SAW), {kSubWave, SPULSE(0.2f)},
                       O2(Oct16, SQR, 7.0f), MIX(70, 85, 40, 0), FLT(FmLp4, 250, 60, 0), {kResBass, 1},
                       LFO(0.1f, LwTri, 60, LdSubWave), AE(1.5f, 2.0f, 100, 3.0f)}, nullptr},
        // ---- percussion
        {"ANALOG KICK", {O1(Oct16, TRI), O2(Oct16, TRI, 0), MIX(0, 0, 90, 0), MOD(MdEnvFreq, 55), FLT(FmLp4, 5000, 0, 0),
                         FE(0.001f, 0.06f, 0, 0.06f), AE(0.001f, 0.45f, 0, 0.35f), {kAVel, 1}, {kMultiTrig, 1}}, nullptr},
        {"SNARE", {FX(0, FxRoom, 25, 30, 50), O1(Oct8, TRI), O2(Oct8, TRI, 0), MIX(60, 0, 80, 100), MOD(MdEnvFreq, 35), {kFb, 35},
                   FLT(FmHp, 250, 20, 0), FE(0.001f, 0.08f, 0, 0.06f), AE(0.001f, 0.25f, 0, 0.2f), {kAVel, 1}, {kMultiTrig, 1}}, nullptr},
        {"HI-HAT", {MIX(0, 0, 0, 100), {kFb, 40}, FLT(FmHp, 4500, 25, 0), AE(0.001f, 0.12f, 0, 0.1f), {kAVel, 1}, {kMultiTrig, 1}}, nullptr},
        {"ANALOG TOM", {FX(0, FxRoom, 25, 35, 50), O2(Oct16, TRI, 0), MIX(0, 0, 90, 8), MOD(MdEnvFreq, 35), FLT(FmLp4, 3000, 10, 10),
                        FE(0.001f, 0.15f, 0, 0.12f), AE(0.001f, 0.5f, 0, 0.4f), {kAVel, 1}, {kMultiTrig, 1}}, nullptr},
        {"ZAP", {O1(Oct8, SQR), O2(Oct8, SAW, 0), {kSync, 1}, MIX(40, 0, 80, 0), MOD(MdEnvFreq, 80), FLT(FmLp4, 5000, 30, 0),
                 FE(0.001f, 0.12f, 0, 0.1f), AE(0.001f, 0.25f, 0, 0.2f), {kMultiTrig, 1}}, nullptr},
        // ---- effects
        {"LASER", {FX(0, FxDelay, 30, 50, 50), O1(Oct8, SQR), O2(Oct4, SAW, 0), {kSync, 1}, MIX(40, 0, 85, 0), MOD(MdEnvFreq, -75),
                   FLT(FmLp4, 4000, 40, 0), FE(0.001f, 0.4f, 0, 0.3f), AE(0.001f, 0.5f, 60, 0.4f)}, nullptr},
        {"SIREN", {FX(0, FxRotary, 45, 100, 30), O1(Oct8, SQR), O2(Oct8, SQR, 0), MIX(0, 0, 85, 0), FLT(FmLp4, 3000, 20, 0),
                   LFO(0.5f, LwTri, 70, LdOsc2Freq), AE(0.01f, 0.5f, 100, 0.4f)}, nullptr},
        {"WIND", {FX(0, FxHall, 40, 70, 40), MIX(0, 0, 0, 100), FLT(FmBp, 800, 85, 0), LFO(0.15f, LwTri, 55, LdCutoff),
                  AE(0.5f, 1.0f, 100, 1.5f)}, nullptr},
        {"S&H BLIPS", {FX(0, FxPingPong, 30, 50, 45), O1(Oct8, SQR), O2(Oct4, TRI, 0), MIX(70, 0, 40, 0), FLT(FmLp4, 1500, 70, 0),
                       ASG(SrcSh, D(KCutoff), 45), ASG(SrcKb, D(KCutoff), 100), AE(0.001f, 0.15f, 0, 0.1f),
                       ARP(DirRnd, 0, 2, C16, 30)}, nullptr},
        {"RISER", {FX(0, FxHall, 35, 65, 50), O1(Oct8, SAW), O2(Oct8, SAW, 0.2f), MIX(70, 0, 70, 35), FLT(FmLp4, 200, 60, 70),
                   FE(4.0f, 2.0f, 100, 1.0f), AE(3.0f, 2.0f, 100, 1.0f), LFO(1.0f, LwSquare, 0, LdCutoff),
                   ASG(SrcFEnv, D(KLfo1Rate), 60), ASG(SrcFEnv, D(KLfo1Depth), 0)}, nullptr},
        // ---- the filter's modes
        {"RES BASS GROWL", {O1(Oct16, SAW), O2(Oct16, SQR, -0.1f), MIX(80, 60, 60, 0), FLT(FmLp4, 160, 82, 45), {kResBass, 1},
                            FE(0.001f, 0.3f, 15, 0.2f), AE(0.001f, 0.4f, 90, 0.15f), {kFVel, 1}}, nullptr},
        {"2-POLE FUNK", {FX(0, FxPhaser, 25, 40, 40), O1(Oct16, PULSE(0.35f)), O2(Oct8, SAW, 0), MIX(80, 30, 40, 0),
                         FLT(FmLp2, 400, 60, 50), FE(0.001f, 0.18f, 10, 0.1f), AE(0.001f, 0.3f, 70, 0.1f), {kFVel, 1}}, nullptr},
        {"BAND PASS TALK", {FX(0, FxAutoPan, 40, 40, 60), O1(Oct8, SAW), O2(Oct8, PULSE(0.4f), 0.05f), MIX(80, 0, 60, 0),
                            FLT(FmBp, 600, 70, 0), LFO(3.0f, LwTri, 55, LdCutoff), AE(0.01f, 0.5f, 100, 0.3f)}, nullptr},
        {"HIGH PASS BUZZ", {FX(0, FxPlate, 20, 45, 50), O1(Oct8, PULSE(0.6f)), O2(Oct8, SAW, 0.1f), MIX(80, 0, 70, 0),
                            FLT(FmHp, 900, 45, -30), FE(0.001f, 0.4f, 40, 0.3f), AE(0.002f, 0.4f, 90, 0.3f)}, nullptr},
        {"AUDIO FM FILTER", {FX(0, FxRoom, 22, 45, 50), O1(Oct8, SAW), O2(Oct8, TRI, 7.0f), MIX(85, 0, 0, 0), {kOsc2Cut, 65},
                             FLT(FmLp4, 800, 50, 30), FE(0.001f, 0.6f, 30, 0.3f), AE(0.002f, 0.5f, 90, 0.3f)}, nullptr},
        // ---- matched to a recording of the hardware's factory sounds: each found by playing the recording's notes
        //      through Envoy and searching the settings until the spectrograms agree (the comment: the recording's
        //      segment and how far apart they still are, the mean of a log spectrogram's difference)
        {"PULSE PUNCH", {{kFxBase, 0}, {kLfoDepth, -23.0f}, {kModAmt, 98.4f}, {kWave1, 63.2f}, {kWave2, 60.9f},
                {kSubWave, 36.0f}, {kLvl1, 85.0f}, {kLvlSub, 27.3f}, {kLvl2, 38.3f}, {kNoise, 48.5f},
                {kOsc2Freq, 26.0f}, {kCutoff, 74.9f}, {kRes, 21.6f}, {kEgAmt, 8.5f}, {kFb, 50.9f}, {kFEnv, 29.3f},
                {kFEnv + 1, 75.1f}, {kFEnv + 2, 45.3f}, {kFEnv + 3, 49.6f}, {kAEnv, 30.0f}, {kAEnv + 1, 97.2f},
                {kAEnv + 2, 68.4f}, {kAEnv + 3, 76.2f}, {kGlide, 30.7f}, {kOct1, 2}, {kOct2, 3}, {kMode, 0},
                {kKbTrack, 1}, {kModDest, 0}, {kSync, 1}, {kLfoRate, 46.0f}, {kLfoDest, 1}, {kLfoWave, 0},
                {kOsc2Cut, 7.5f}, {kFxBase + 1, 15.9f}, {kFxBase + 2, 7.8f}, {kFxBase + 3, 41.4f}}, nullptr},   // segment 2, fit 3.0 dB
        {"BP BASS", {{kFxBase, 9}, {kLfoDepth, 33.0f}, {kModAmt, -62.7f}, {kWave1, 50.6f}, {kWave2, 61.7f},
                {kSubWave, 68.5f}, {kLvl1, 83.0f}, {kLvlSub, 34.3f}, {kLvl2, 4.3f}, {kNoise, 9.3f},
                {kOsc2Freq, -7.7f}, {kCutoff, 40.0f}, {kRes, 18.8f}, {kEgAmt, -12.2f}, {kFb, 0.0f}, {kFEnv, 17.7f},
                {kFEnv + 1, 39.4f}, {kFEnv + 2, 41.1f}, {kFEnv + 3, 51.4f}, {kAEnv, 34.2f}, {kAEnv + 1, 4.9f},
                {kAEnv + 2, 65.6f}, {kAEnv + 3, 51.0f}, {kGlide, 18.1f}, {kOct1, 3}, {kOct2, 1}, {kMode, 2},
                {kKbTrack, 1}, {kModDest, 0}, {kSync, 0}, {kLfoRate, 24.3f}, {kLfoDest, 0}, {kLfoWave, 1},
                {kOsc2Cut, 0.0f}, {kFxBase + 1, 7.5f}, {kFxBase + 2, 60.4f}, {kFxBase + 3, 44.5f}}, nullptr},   // segment 20, fit 4.9 dB
        {"SUB SLIDE", {{kFxBase, 0}, {kLfoDepth, 16.0f}, {kModAmt, 11.4f}, {kWave1, 86.2f}, {kWave2, 70.9f},
                {kSubWave, 59.3f}, {kLvl1, 96.1f}, {kLvlSub, 99.0f}, {kLvl2, 23.6f}, {kNoise, 13.3f},
                {kOsc2Freq, -4.4f}, {kCutoff, 13.8f}, {kRes, 31.2f}, {kEgAmt, 56.7f}, {kFb, 50.5f}, {kFEnv, 5.0f},
                {kFEnv + 1, 13.1f}, {kFEnv + 2, 76.4f}, {kFEnv + 3, 58.5f}, {kAEnv, 31.6f}, {kAEnv + 1, 73.5f},
                {kAEnv + 2, 67.7f}, {kAEnv + 3, 66.6f}, {kGlide, 92.2f}, {kOct1, 3}, {kOct2, 0}, {kMode, 1},
                {kKbTrack, 1}, {kModDest, 2}, {kSync, 1}, {kLfoRate, 19.8f}, {kLfoDest, 0}, {kLfoWave, 2},
                {kOsc2Cut, 13.4f}, {kFxBase + 1, 12.6f}, {kFxBase + 2, 74.5f}, {kFxBase + 3, 2.3f}}, nullptr},   // segment 26, fit 4.1 dB
        {"PLUCK SUB", {{kFxBase, 2}, {kLfoDepth, -69.4f}, {kModAmt, 100.0f}, {kWave1, 83.7f}, {kWave2, 12.5f},
                {kSubWave, 51.3f}, {kLvl1, 55.3f}, {kLvlSub, 37.8f}, {kLvl2, 32.4f}, {kNoise, 28.4f},
                {kOsc2Freq, -85.7f}, {kCutoff, 12.0f}, {kRes, 27.5f}, {kEgAmt, 100.0f}, {kFb, 55.2f}, {kFEnv, 48.8f},
                {kFEnv + 1, 66.6f}, {kFEnv + 2, 0.0f}, {kFEnv + 3, 29.1f}, {kAEnv, 13.7f}, {kAEnv + 1, 78.6f},
                {kAEnv + 2, 44.9f}, {kAEnv + 3, 80.1f}, {kGlide, 57.3f}, {kOct1, 2}, {kOct2, 2}, {kMode, 0},
                {kKbTrack, 0}, {kModDest, 1}, {kSync, 1}, {kLfoRate, 42.7f}, {kLfoDest, 1}, {kLfoWave, 1},
                {kOsc2Cut, 33.3f}, {kFxBase + 1, 10.9f}, {kFxBase + 2, 42.1f}, {kFxBase + 3, 7.1f}}, nullptr},   // segment 29, fit 4.1 dB
        {"ROUND TRI BASS", {{kFxBase, 0}, {kLfoDepth, -20.9f}, {kModAmt, -37.0f}, {kWave1, 40.5f}, {kWave2, 91.3f},
                {kSubWave, 33.9f}, {kLvl1, 93.9f}, {kLvlSub, 73.9f}, {kLvl2, 28.8f}, {kNoise, 5.6f},
                {kOsc2Freq, 9.0f}, {kCutoff, 57.0f}, {kRes, 12.6f}, {kEgAmt, 75.3f}, {kFb, 13.5f}, {kFEnv, 61.6f},
                {kFEnv + 1, 73.9f}, {kFEnv + 2, 23.3f}, {kFEnv + 3, 61.7f}, {kAEnv, 51.2f}, {kAEnv + 1, 81.6f},
                {kAEnv + 2, 62.3f}, {kAEnv + 3, 0.0f}, {kGlide, 62.3f}, {kOct1, 3}, {kOct2, 2}, {kMode, 0},
                {kKbTrack, 0}, {kModDest, 0}, {kSync, 1}, {kLfoRate, 65.9f}, {kLfoDest, 0}, {kLfoWave, 1},
                {kOsc2Cut, 4.6f}, {kFxBase + 1, 5.4f}, {kFxBase + 2, 36.1f}, {kFxBase + 3, 39.6f}}, nullptr},   // segment 40, fit 7.3 dB
        {"GRIT BASS", {{kFxBase, 0}, {kLfoDepth, -42.9f}, {kModAmt, 30.3f}, {kWave1, 67.5f}, {kWave2, 11.7f},
                {kSubWave, 59.6f}, {kLvl1, 51.1f}, {kLvlSub, 63.1f}, {kLvl2, 72.8f}, {kNoise, 48.2f},
                {kOsc2Freq, -39.0f}, {kCutoff, 51.1f}, {kRes, 6.4f}, {kEgAmt, -32.3f}, {kFb, 51.5f}, {kFEnv, 37.7f},
                {kFEnv + 1, 13.7f}, {kFEnv + 2, 70.9f}, {kFEnv + 3, 19.5f}, {kAEnv, 30.6f}, {kAEnv + 1, 61.7f},
                {kAEnv + 2, 79.7f}, {kAEnv + 3, 46.4f}, {kGlide, 29.8f}, {kOct1, 3}, {kOct2, 3}, {kMode, 1},
                {kKbTrack, 0}, {kModDest, 0}, {kSync, 0}, {kLfoRate, 25.4f}, {kLfoDest, 0}, {kLfoWave, 0},
                {kOsc2Cut, 23.4f}, {kFxBase + 1, 26.9f}, {kFxBase + 2, 14.1f}, {kFxBase + 3, 53.4f}}, nullptr},   // segment 43, fit 4.5 dB
        {"DIRT BASS", {{kFxBase, 0}, {kLfoDepth, -27.1f}, {kModAmt, -82.1f}, {kWave1, 14.1f}, {kWave2, 33.2f},
                {kSubWave, 40.7f}, {kLvl1, 88.9f}, {kLvlSub, 37.8f}, {kLvl2, 7.1f}, {kNoise, 91.8f},
                {kOsc2Freq, -18.6f}, {kCutoff, 39.9f}, {kRes, 24.9f}, {kEgAmt, 21.0f}, {kFb, 74.8f}, {kFEnv, 22.4f},
                {kFEnv + 1, 37.9f}, {kFEnv + 2, 33.7f}, {kFEnv + 3, 48.0f}, {kAEnv, 36.5f}, {kAEnv + 1, 60.4f},
                {kAEnv + 2, 100.0f}, {kAEnv + 3, 45.3f}, {kGlide, 52.3f}, {kOct1, 1}, {kOct2, 2}, {kMode, 1},
                {kKbTrack, 0}, {kModDest, 2}, {kSync, 0}, {kLfoRate, 12.3f}, {kLfoDest, 0}, {kLfoWave, 3},
                {kOsc2Cut, 0.0f}, {kFxBase + 1, 85.4f}, {kFxBase + 2, 38.8f}, {kFxBase + 3, 38.9f}}, nullptr},   // segment 47, fit 5.6 dB
        {"SAW CHORUS BASS", {{kFxBase, 1}, {kLfoDepth, -29.0f}, {kModAmt, 72.7f}, {kWave1, 45.1f}, {kWave2, 52.2f},
                {kSubWave, 59.4f}, {kLvl1, 77.5f}, {kLvlSub, 64.0f}, {kLvl2, 34.7f}, {kNoise, 5.4f},
                {kOsc2Freq, -72.2f}, {kCutoff, 30.5f}, {kRes, 37.0f}, {kEgAmt, 96.6f}, {kFb, 59.3f}, {kFEnv, 44.4f},
                {kFEnv + 1, 24.6f}, {kFEnv + 2, 24.5f}, {kFEnv + 3, 32.2f}, {kAEnv, 34.9f}, {kAEnv + 1, 97.7f},
                {kAEnv + 2, 61.3f}, {kAEnv + 3, 28.5f}, {kGlide, 31.6f}, {kOct1, 3}, {kOct2, 1}, {kMode, 1},
                {kKbTrack, 1}, {kModDest, 1}, {kSync, 0}, {kLfoRate, 13.4f}, {kLfoDest, 0}, {kLfoWave, 0},
                {kOsc2Cut, 17.7f}, {kFxBase + 1, 33.4f}, {kFxBase + 2, 29.5f}, {kFxBase + 3, 90.8f}}, nullptr},   // segment 51, fit 4.9 dB
        {"FOLD PUNCH", {{kFxBase, 0}, {kLfoDepth, 2.7f}, {kModAmt, -56.3f}, {kWave1, 68.8f}, {kWave2, 13.6f},
                {kSubWave, 59.5f}, {kLvl1, 75.7f}, {kLvlSub, 5.8f}, {kLvl2, 49.5f}, {kNoise, 22.4f},
                {kOsc2Freq, 2.9f}, {kCutoff, 41.6f}, {kRes, 27.3f}, {kEgAmt, 16.9f}, {kFb, 20.2f}, {kFEnv, 49.2f},
                {kFEnv + 1, 80.1f}, {kFEnv + 2, 77.9f}, {kFEnv + 3, 100.0f}, {kAEnv, 3.2f}, {kAEnv + 1, 88.0f},
                {kAEnv + 2, 46.2f}, {kAEnv + 3, 47.8f}, {kGlide, 29.9f}, {kOct1, 3}, {kOct2, 2}, {kMode, 1},
                {kKbTrack, 1}, {kModDest, 2}, {kSync, 0}, {kLfoRate, 44.4f}, {kLfoDest, 0}, {kLfoWave, 0},
                {kOsc2Cut, 28.2f}, {kFxBase + 1, 36.8f}, {kFxBase + 2, 49.3f}, {kFxBase + 3, 11.9f}}, nullptr},   // segment 54, fit 2.1 dB
        {"WIDE PULSE BASS", {{kFxBase, 0}, {kLfoDepth, 51.2f}, {kModAmt, 9.9f}, {kWave1, 86.2f}, {kWave2, 96.1f},
                {kSubWave, 23.5f}, {kLvl1, 95.6f}, {kLvlSub, 17.0f}, {kLvl2, 68.3f}, {kNoise, 21.1f},
                {kOsc2Freq, -28.1f}, {kCutoff, 61.0f}, {kRes, 18.0f}, {kEgAmt, 36.7f}, {kFb, 42.6f}, {kFEnv, 74.0f},
                {kFEnv + 1, 73.5f}, {kFEnv + 2, 29.2f}, {kFEnv + 3, 66.5f}, {kAEnv, 23.4f}, {kAEnv + 1, 60.3f},
                {kAEnv + 2, 96.1f}, {kAEnv + 3, 62.9f}, {kGlide, 16.7f}, {kOct1, 2}, {kOct2, 0}, {kMode, 0},
                {kKbTrack, 1}, {kModDest, 0}, {kSync, 0}, {kLfoRate, 18.1f}, {kLfoDest, 0}, {kLfoWave, 0},
                {kOsc2Cut, 0.0f}, {kFxBase + 1, 0.4f}, {kFxBase + 2, 51.7f}, {kFxBase + 3, 25.0f}}, nullptr},   // segment 57, fit 2.8 dB
        {"SAW FOLD BASS", {{kFxBase, 1}, {kLfoDepth, -42.2f}, {kModAmt, -43.7f}, {kWave1, 50.7f}, {kWave2, 5.2f},
                {kSubWave, 39.0f}, {kLvl1, 77.4f}, {kLvlSub, 52.3f}, {kLvl2, 10.1f}, {kNoise, 40.5f},
                {kOsc2Freq, 35.3f}, {kCutoff, 64.0f}, {kRes, 18.2f}, {kEgAmt, 21.8f}, {kFb, 95.3f}, {kFEnv, 39.7f},
                {kFEnv + 1, 48.2f}, {kFEnv + 2, 34.7f}, {kFEnv + 3, 44.4f}, {kAEnv, 54.9f}, {kAEnv + 1, 53.1f},
                {kAEnv + 2, 78.6f}, {kAEnv + 3, 71.1f}, {kGlide, 78.5f}, {kOct1, 3}, {kOct2, 1}, {kMode, 1},
                {kKbTrack, 1}, {kModDest, 0}, {kSync, 0}, {kLfoRate, 27.1f}, {kLfoDest, 0}, {kLfoWave, 0},
                {kOsc2Cut, 12.9f}, {kFxBase + 1, 27.0f}, {kFxBase + 2, 18.0f}, {kFxBase + 3, 23.8f}}, nullptr},   // segment 62, fit 3.2 dB
        {"CHORUS GLIDE", {{kFxBase, 1}, {kLfoDepth, 31.9f}, {kModAmt, -32.2f}, {kWave1, 63.8f}, {kWave2, 65.4f},
                {kSubWave, 98.3f}, {kLvl1, 86.6f}, {kLvlSub, 0.8f}, {kLvl2, 14.7f}, {kNoise, 0.0f},
                {kOsc2Freq, 4.9f}, {kCutoff, 56.1f}, {kRes, 31.8f}, {kEgAmt, -0.3f}, {kFb, 11.4f}, {kFEnv, 60.7f},
                {kFEnv + 1, 22.0f}, {kFEnv + 2, 59.6f}, {kFEnv + 3, 74.0f}, {kAEnv, 43.2f}, {kAEnv + 1, 75.8f},
                {kAEnv + 2, 86.4f}, {kAEnv + 3, 81.7f}, {kGlide, 28.6f}, {kOct1, 2}, {kOct2, 3}, {kMode, 0},
                {kKbTrack, 1}, {kModDest, 0}, {kSync, 0}, {kLfoRate, 15.4f}, {kLfoDest, 0}, {kLfoWave, 0},
                {kOsc2Cut, 14.6f}, {kFxBase + 1, 17.2f}, {kFxBase + 2, 16.4f}, {kFxBase + 3, 72.6f}}, nullptr},   // segment 5, fit 7.3 dB
        {"PULSE GLIDE", {{kFxBase, 1}, {kLfoDepth, 46.6f}, {kModAmt, 70.4f}, {kWave1, 82.2f}, {kWave2, 71.0f},
                {kSubWave, 10.6f}, {kLvl1, 82.7f}, {kLvlSub, 4.5f}, {kLvl2, 11.5f}, {kNoise, 16.4f},
                {kOsc2Freq, 100.0f}, {kCutoff, 61.1f}, {kRes, 15.6f}, {kEgAmt, 21.9f}, {kFb, 20.3f}, {kFEnv, 55.4f},
                {kFEnv + 1, 82.1f}, {kFEnv + 2, 86.1f}, {kFEnv + 3, 84.4f}, {kAEnv, 9.1f}, {kAEnv + 1, 28.4f},
                {kAEnv + 2, 73.2f}, {kAEnv + 3, 44.4f}, {kGlide, 58.0f}, {kOct1, 3}, {kOct2, 3}, {kMode, 1},
                {kKbTrack, 1}, {kModDest, 0}, {kSync, 0}, {kLfoRate, 0.0f}, {kLfoDest, 0}, {kLfoWave, 0},
                {kOsc2Cut, 37.3f}, {kFxBase + 1, 1.1f}, {kFxBase + 2, 7.7f}, {kFxBase + 3, 73.0f}}, nullptr},   // segment 9, fit 5.3 dB
        {"HOLLOW VERB", {{kFxBase, 11}, {kLfoDepth, 5.3f}, {kModAmt, 43.0f}, {kWave1, 42.9f}, {kWave2, 20.4f},
                {kSubWave, 28.5f}, {kLvl1, 63.4f}, {kLvlSub, 13.8f}, {kLvl2, 15.8f}, {kNoise, 53.6f},
                {kOsc2Freq, -21.7f}, {kCutoff, 40.1f}, {kRes, 29.9f}, {kEgAmt, -27.2f}, {kFb, 66.5f}, {kFEnv, 8.0f},
                {kFEnv + 1, 28.0f}, {kFEnv + 2, 38.7f}, {kFEnv + 3, 2.1f}, {kAEnv, 9.2f}, {kAEnv + 1, 53.7f},
                {kAEnv + 2, 50.6f}, {kAEnv + 3, 75.6f}, {kGlide, 60.7f}, {kOct1, 1}, {kOct2, 1}, {kMode, 1},
                {kKbTrack, 1}, {kModDest, 3}, {kSync, 1}, {kLfoRate, 9.1f}, {kLfoDest, 1}, {kLfoWave, 0},
                {kOsc2Cut, 2.2f}, {kFxBase + 1, 73.6f}, {kFxBase + 2, 8.0f}, {kFxBase + 3, 56.0f}}, nullptr},   // segment 13, fit 5.9 dB
        {"HP LEAD", {{kFxBase, 0}, {kLfoDepth, 52.4f}, {kModAmt, 33.3f}, {kWave1, 72.8f}, {kWave2, 75.9f},
                {kSubWave, 68.7f}, {kLvl1, 7.5f}, {kLvlSub, 92.4f}, {kLvl2, 10.4f}, {kNoise, 4.5f},
                {kOsc2Freq, -6.8f}, {kCutoff, 29.7f}, {kRes, 50.5f}, {kEgAmt, -11.8f}, {kFb, 55.2f}, {kFEnv, 20.9f},
                {kFEnv + 1, 88.9f}, {kFEnv + 2, 49.7f}, {kFEnv + 3, 14.4f}, {kAEnv, 4.7f}, {kAEnv + 1, 8.3f},
                {kAEnv + 2, 100.0f}, {kAEnv + 3, 77.2f}, {kGlide, 28.4f}, {kOct1, 3}, {kOct2, 1}, {kMode, 3},
                {kKbTrack, 0}, {kModDest, 0}, {kSync, 0}, {kLfoRate, 9.5f}, {kLfoDest, 0}, {kLfoWave, 0},
                {kOsc2Cut, 0.0f}, {kFxBase + 1, 19.0f}, {kFxBase + 2, 51.5f}, {kFxBase + 3, 0.8f}}, nullptr},   // segment 66, fit 5.4 dB
        {"HALL SAW LEAD", {{kFxBase, 7}, {kLfoDepth, 38.0f}, {kModAmt, 59.5f}, {kWave1, 51.3f}, {kWave2, 100.0f},
                {kSubWave, 33.4f}, {kLvl1, 72.6f}, {kLvlSub, 15.1f}, {kLvl2, 50.4f}, {kNoise, 25.8f},
                {kOsc2Freq, -60.5f}, {kCutoff, 98.4f}, {kRes, 0.0f}, {kEgAmt, 13.2f}, {kFb, 5.5f}, {kFEnv, 31.6f},
                {kFEnv + 1, 57.8f}, {kFEnv + 2, 62.7f}, {kFEnv + 3, 42.5f}, {kAEnv, 10.4f}, {kAEnv + 1, 0.0f},
                {kAEnv + 2, 70.7f}, {kAEnv + 3, 79.9f}, {kGlide, 21.4f}, {kOct1, 2}, {kOct2, 3}, {kMode, 0},
                {kKbTrack, 1}, {kModDest, 0}, {kSync, 0}, {kLfoRate, 18.5f}, {kLfoDest, 0}, {kLfoWave, 1},
                {kOsc2Cut, 18.3f}, {kFxBase + 1, 8.5f}, {kFxBase + 2, 28.7f}, {kFxBase + 3, 97.4f}}, nullptr},   // segment 74, fit 3.8 dB
        {"ROOM PULSE LEAD", {{kFxBase, 9}, {kLfoDepth, 2.9f}, {kModAmt, 49.8f}, {kWave1, 83.0f}, {kWave2, 39.6f},
                {kSubWave, 32.5f}, {kLvl1, 89.8f}, {kLvlSub, 31.9f}, {kLvl2, 15.2f}, {kNoise, 38.9f},
                {kOsc2Freq, 66.8f}, {kCutoff, 26.6f}, {kRes, 39.8f}, {kEgAmt, -21.1f}, {kFb, 100.0f}, {kFEnv, 87.7f},
                {kFEnv + 1, 46.9f}, {kFEnv + 2, 2.4f}, {kFEnv + 3, 74.0f}, {kAEnv, 0.0f}, {kAEnv + 1, 14.6f},
                {kAEnv + 2, 63.5f}, {kAEnv + 3, 94.9f}, {kGlide, 15.7f}, {kOct1, 3}, {kOct2, 2}, {kMode, 3},
                {kKbTrack, 0}, {kModDest, 0}, {kSync, 0}, {kLfoRate, 79.1f}, {kLfoDest, 0}, {kLfoWave, 0},
                {kOsc2Cut, 8.3f}, {kFxBase + 1, 20.0f}, {kFxBase + 2, 14.9f}, {kFxBase + 3, 86.9f}}, nullptr},   // segment 77, fit 4.4 dB
        {"HIGH FOLD LEAD", {{kFxBase, 0}, {kLfoDepth, 82.7f}, {kModAmt, -92.9f}, {kWave1, 71.7f}, {kWave2, 22.8f},
                {kSubWave, 21.9f}, {kLvl1, 100.0f}, {kLvlSub, 52.0f}, {kLvl2, 23.0f}, {kNoise, 27.3f},
                {kOsc2Freq, 5.5f}, {kCutoff, 31.8f}, {kRes, 49.0f}, {kEgAmt, -90.8f}, {kFb, 62.0f}, {kFEnv, 40.4f},
                {kFEnv + 1, 40.1f}, {kFEnv + 2, 9.1f}, {kFEnv + 3, 37.9f}, {kAEnv, 54.4f}, {kAEnv + 1, 54.5f},
                {kAEnv + 2, 63.9f}, {kAEnv + 3, 12.5f}, {kGlide, 4.7f}, {kOct1, 2}, {kOct2, 1}, {kMode, 3},
                {kKbTrack, 0}, {kModDest, 2}, {kSync, 1}, {kLfoRate, 0.0f}, {kLfoDest, 1}, {kLfoWave, 1},
                {kOsc2Cut, 40.3f}, {kFxBase + 1, 9.8f}, {kFxBase + 2, 49.5f}, {kFxBase + 3, 23.1f}}, nullptr},   // segment 81, fit 7.5 dB
        {"PWM LEAD", {{kFxBase, 0}, {kLfoDepth, 55.7f}, {kModAmt, -17.8f}, {kWave1, 84.3f}, {kWave2, 98.2f},
                {kSubWave, 79.8f}, {kLvl1, 90.2f}, {kLvlSub, 10.0f}, {kLvl2, 72.1f}, {kNoise, 23.8f},
                {kOsc2Freq, 12.0f}, {kCutoff, 57.0f}, {kRes, 21.5f}, {kEgAmt, -48.2f}, {kFb, 26.1f}, {kFEnv, 20.3f},
                {kFEnv + 1, 17.6f}, {kFEnv + 2, 0.0f}, {kFEnv + 3, 98.9f}, {kAEnv, 17.6f}, {kAEnv + 1, 88.9f},
                {kAEnv + 2, 49.6f}, {kAEnv + 3, 56.8f}, {kGlide, 70.3f}, {kOct1, 2}, {kOct2, 3}, {kMode, 1},
                {kKbTrack, 1}, {kModDest, 0}, {kSync, 0}, {kLfoRate, 19.8f}, {kLfoDest, 0}, {kLfoWave, 0},
                {kOsc2Cut, 5.1f}, {kFxBase + 1, 0.0f}, {kFxBase + 2, 45.2f}, {kFxBase + 3, 76.2f}}, nullptr},   // segment 84, fit 6.2 dB
        {"SLOW SAW LEAD", {{kFxBase, 0}, {kLfoDepth, -15.1f}, {kModAmt, -9.2f}, {kWave1, 51.5f}, {kWave2, 93.9f},
                {kSubWave, 38.0f}, {kLvl1, 91.0f}, {kLvlSub, 0.0f}, {kLvl2, 9.6f}, {kNoise, 6.4f},
                {kOsc2Freq, -99.6f}, {kCutoff, 70.1f}, {kRes, 31.5f}, {kEgAmt, -38.4f}, {kFb, 47.3f}, {kFEnv, 57.6f},
                {kFEnv + 1, 90.3f}, {kFEnv + 2, 70.5f}, {kFEnv + 3, 92.3f}, {kAEnv, 66.9f}, {kAEnv + 1, 89.8f},
                {kAEnv + 2, 89.6f}, {kAEnv + 3, 82.1f}, {kGlide, 6.1f}, {kOct1, 2}, {kOct2, 2}, {kMode, 0},
                {kKbTrack, 1}, {kModDest, 0}, {kSync, 1}, {kLfoRate, 25.6f}, {kLfoDest, 0}, {kLfoWave, 1},
                {kOsc2Cut, 12.0f}, {kFxBase + 1, 21.9f}, {kFxBase + 2, 93.4f}, {kFxBase + 3, 18.7f}}, nullptr},   // segment 89, fit 5.3 dB
        {"SQUARE ENSEMBLE", {{kFxBase, 2}, {kLfoDepth, 30.9f}, {kModAmt, -47.1f}, {kWave1, 60.7f}, {kWave2, 64.9f},
                {kSubWave, 9.1f}, {kLvl1, 100.0f}, {kLvlSub, 9.0f}, {kLvl2, 40.6f}, {kNoise, 15.7f},
                {kOsc2Freq, 16.6f}, {kCutoff, 57.7f}, {kRes, 20.4f}, {kEgAmt, 1.2f}, {kFb, 49.2f}, {kFEnv, 56.8f},
                {kFEnv + 1, 11.1f}, {kFEnv + 2, 96.4f}, {kFEnv + 3, 96.5f}, {kAEnv, 21.3f}, {kAEnv + 1, 15.8f},
                {kAEnv + 2, 87.1f}, {kAEnv + 3, 54.5f}, {kGlide, 10.0f}, {kOct1, 2}, {kOct2, 2}, {kMode, 0},
                {kKbTrack, 1}, {kModDest, 0}, {kSync, 0}, {kLfoRate, 11.1f}, {kLfoDest, 0}, {kLfoWave, 1},
                {kOsc2Cut, 9.9f}, {kFxBase + 1, 13.3f}, {kFxBase + 2, 10.6f}, {kFxBase + 3, 88.6f}}, nullptr},   // segment 93, fit 4.7 dB
        {"FOLD ARP", {{kFxBase, 0}, {kLfoDepth, 13.6f}, {kModAmt, -23.0f}, {kWave1, 34.7f}, {kWave2, 18.1f},
                {kSubWave, 64.8f}, {kLvl1, 46.6f}, {kLvlSub, 83.1f}, {kLvl2, 32.7f}, {kNoise, 23.0f},
                {kOsc2Freq, -40.0f}, {kCutoff, 79.5f}, {kRes, 63.5f}, {kEgAmt, 9.9f}, {kFb, 34.5f}, {kFEnv, 79.8f},
                {kFEnv + 1, 25.3f}, {kFEnv + 2, 32.8f}, {kFEnv + 3, 42.1f}, {kAEnv, 9.9f}, {kAEnv + 1, 18.1f},
                {kAEnv + 2, 65.2f}, {kAEnv + 3, 86.2f}, {kGlide, 24.7f}, {kOct1, 3}, {kOct2, 3}, {kMode, 0},
                {kKbTrack, 1}, {kModDest, 2}, {kSync, 0}, {kLfoRate, 55.5f}, {kLfoDest, 0}, {kLfoWave, 0},
                {kOsc2Cut, 30.9f}, {kFxBase + 1, 28.6f}, {kFxBase + 2, 71.6f}, {kFxBase + 3, 92.9f}}, nullptr},   // segment 3, fit 5.1 dB
        {"DARK PLUCK", {{kFxBase, 0}, {kLfoDepth, -26.0f}, {kModAmt, 7.0f}, {kWave1, 81.5f}, {kWave2, 33.4f},
                {kSubWave, 5.3f}, {kLvl1, 78.3f}, {kLvlSub, 4.9f}, {kLvl2, 8.6f}, {kNoise, 15.7f},
                {kOsc2Freq, -51.8f}, {kCutoff, 25.9f}, {kRes, 9.9f}, {kEgAmt, 89.7f}, {kFb, 5.8f}, {kFEnv, 47.9f},
                {kFEnv + 1, 69.3f}, {kFEnv + 2, 39.2f}, {kFEnv + 3, 34.8f}, {kAEnv, 11.4f}, {kAEnv + 1, 79.2f},
                {kAEnv + 2, 32.8f}, {kAEnv + 3, 61.1f}, {kGlide, 58.3f}, {kOct1, 2}, {kOct2, 2}, {kMode, 1},
                {kKbTrack, 1}, {kModDest, 0}, {kSync, 0}, {kLfoRate, 7.0f}, {kLfoDest, 0}, {kLfoWave, 1},
                {kOsc2Cut, 7.6f}, {kFxBase + 1, 33.4f}, {kFxBase + 2, 66.4f}, {kFxBase + 3, 78.7f}}, nullptr},   // segment 100, fit 6.2 dB
        {"FAST FOLD ARP", {{kFxBase, 0}, {kLfoDepth, -0.8f}, {kModAmt, -37.2f}, {kWave1, 36.8f}, {kWave2, 43.4f},
                {kSubWave, 81.7f}, {kLvl1, 83.8f}, {kLvlSub, 0.0f}, {kLvl2, 4.0f}, {kNoise, 29.6f},
                {kOsc2Freq, 7.6f}, {kCutoff, 63.1f}, {kRes, 6.3f}, {kEgAmt, -14.7f}, {kFb, 47.4f}, {kFEnv, 16.7f},
                {kFEnv + 1, 64.6f}, {kFEnv + 2, 45.4f}, {kFEnv + 3, 0.0f}, {kAEnv, 43.8f}, {kAEnv + 1, 54.8f},
                {kAEnv + 2, 83.7f}, {kAEnv + 3, 44.6f}, {kGlide, 16.3f}, {kOct1, 2}, {kOct2, 2}, {kMode, 1},
                {kKbTrack, 1}, {kModDest, 1}, {kSync, 1}, {kLfoRate, 62.5f}, {kLfoDest, 0}, {kLfoWave, 1},
                {kOsc2Cut, 4.8f}, {kFxBase + 1, 12.2f}, {kFxBase + 2, 79.7f}, {kFxBase + 3, 73.5f}}, nullptr},   // segment 104, fit 7.3 dB
        {"HIGH PLUCK ARP", {{kFxBase, 2}, {kLfoDepth, -9.0f}, {kModAmt, 9.0f}, {kWave1, 59.7f}, {kWave2, 43.9f},
                {kSubWave, 27.9f}, {kLvl1, 88.2f}, {kLvlSub, 32.1f}, {kLvl2, 68.3f}, {kNoise, 65.8f},
                {kOsc2Freq, -12.4f}, {kCutoff, 72.4f}, {kRes, 25.4f}, {kEgAmt, -48.0f}, {kFb, 17.5f}, {kFEnv, 66.8f},
                {kFEnv + 1, 65.5f}, {kFEnv + 2, 71.3f}, {kFEnv + 3, 48.0f}, {kAEnv, 50.4f}, {kAEnv + 1, 39.2f},
                {kAEnv + 2, 9.5f}, {kAEnv + 3, 96.1f}, {kGlide, 11.5f}, {kOct1, 2}, {kOct2, 2}, {kMode, 1},
                {kKbTrack, 1}, {kModDest, 1}, {kSync, 0}, {kLfoRate, 16.0f}, {kLfoDest, 1}, {kLfoWave, 3},
                {kOsc2Cut, 36.8f}, {kFxBase + 1, 9.5f}, {kFxBase + 2, 31.3f}, {kFxBase + 3, 74.6f}}, nullptr},   // segment 108, fit 8.4 dB
        {"HP ARP", {{kFxBase, 1}, {kLfoDepth, -10.9f}, {kModAmt, -4.0f}, {kWave1, 74.9f}, {kWave2, 21.8f},
                {kSubWave, 100.0f}, {kLvl1, 100.0f}, {kLvlSub, 6.1f}, {kLvl2, 20.5f}, {kNoise, 21.0f},
                {kOsc2Freq, 61.7f}, {kCutoff, 58.4f}, {kRes, 9.9f}, {kEgAmt, -93.3f}, {kFb, 72.0f}, {kFEnv, 36.0f},
                {kFEnv + 1, 64.3f}, {kFEnv + 2, 88.4f}, {kFEnv + 3, 45.5f}, {kAEnv, 19.8f}, {kAEnv + 1, 51.9f},
                {kAEnv + 2, 15.8f}, {kAEnv + 3, 93.2f}, {kGlide, 23.4f}, {kOct1, 2}, {kOct2, 2}, {kMode, 3},
                {kKbTrack, 0}, {kModDest, 0}, {kSync, 0}, {kLfoRate, 5.3f}, {kLfoDest, 0}, {kLfoWave, 0},
                {kOsc2Cut, 44.8f}, {kFxBase + 1, 13.1f}, {kFxBase + 2, 55.3f}, {kFxBase + 3, 85.8f}}, nullptr},   // segment 111, fit 8.1 dB
        {"FOLD BRASS", {{kFxBase, 0}, {kLfoDepth, -31.5f}, {kModAmt, -52.3f}, {kWave1, 31.6f}, {kWave2, 67.9f},
                {kSubWave, 0.0f}, {kLvl1, 39.4f}, {kLvlSub, 95.4f}, {kLvl2, 14.1f}, {kNoise, 5.4f},
                {kOsc2Freq, -17.8f}, {kCutoff, 69.9f}, {kRes, 49.6f}, {kEgAmt, 3.7f}, {kFb, 82.3f}, {kFEnv, 0.3f},
                {kFEnv + 1, 2.5f}, {kFEnv + 2, 12.3f}, {kFEnv + 3, 15.9f}, {kAEnv, 54.0f}, {kAEnv + 1, 60.7f},
                {kAEnv + 2, 81.2f}, {kAEnv + 3, 66.5f}, {kGlide, 30.4f}, {kOct1, 3}, {kOct2, 2}, {kMode, 1},
                {kKbTrack, 1}, {kModDest, 1}, {kSync, 0}, {kLfoRate, 91.1f}, {kLfoDest, 1}, {kLfoWave, 0},
                {kOsc2Cut, 17.6f}, {kFxBase + 1, 42.6f}, {kFxBase + 2, 27.1f}, {kFxBase + 3, 73.5f}}, nullptr},   // segment 125, fit 4.9 dB
        {"PULSE BRASS", {{kFxBase, 0}, {kLfoDepth, 20.2f}, {kModAmt, -38.8f}, {kWave1, 95.0f}, {kWave2, 15.2f},
                {kSubWave, 57.9f}, {kLvl1, 66.8f}, {kLvlSub, 61.6f}, {kLvl2, 38.3f}, {kNoise, 44.5f},
                {kOsc2Freq, 9.8f}, {kCutoff, 67.1f}, {kRes, 30.5f}, {kEgAmt, -1.9f}, {kFb, 42.3f}, {kFEnv, 28.1f},
                {kFEnv + 1, 64.8f}, {kFEnv + 2, 81.1f}, {kFEnv + 3, 53.7f}, {kAEnv, 35.7f}, {kAEnv + 1, 44.3f},
                {kAEnv + 2, 100.0f}, {kAEnv + 3, 31.8f}, {kGlide, 50.0f}, {kOct1, 3}, {kOct2, 1}, {kMode, 0},
                {kKbTrack, 0}, {kModDest, 0}, {kSync, 1}, {kLfoRate, 79.5f}, {kLfoDest, 3}, {kLfoWave, 0},
                {kOsc2Cut, 16.5f}, {kFxBase + 1, 38.3f}, {kFxBase + 2, 56.8f}, {kFxBase + 3, 26.2f}}, nullptr},   // segment 129, fit 5.1 dB
        {"HP SAW KEYS", {{kFxBase, 0}, {kLfoDepth, 100.0f}, {kModAmt, 50.2f}, {kWave1, 50.2f}, {kWave2, 54.8f},
                {kSubWave, 27.6f}, {kLvl1, 100.0f}, {kLvlSub, 16.8f}, {kLvl2, 34.3f}, {kNoise, 25.0f},
                {kOsc2Freq, 10.2f}, {kCutoff, 22.4f}, {kRes, 32.2f}, {kEgAmt, -49.7f}, {kFb, 28.6f}, {kFEnv, 81.4f},
                {kFEnv + 1, 88.7f}, {kFEnv + 2, 14.9f}, {kFEnv + 3, 4.8f}, {kAEnv, 15.0f}, {kAEnv + 1, 83.8f},
                {kAEnv + 2, 16.2f}, {kAEnv + 3, 41.1f}, {kGlide, 20.7f}, {kOct1, 2}, {kOct2, 2}, {kMode, 3},
                {kKbTrack, 1}, {kModDest, 1}, {kSync, 1}, {kLfoRate, 20.8f}, {kLfoDest, 0}, {kLfoWave, 0},
                {kOsc2Cut, 13.6f}, {kFxBase + 1, 18.0f}, {kFxBase + 2, 80.2f}, {kFxBase + 3, 26.1f}}, nullptr},   // segment 138, fit 9.0 dB
        {"CHORUS KEYS", {{kFxBase, 1}, {kLfoDepth, -36.0f}, {kModAmt, 17.7f}, {kWave1, 71.3f}, {kWave2, 90.2f},
                {kSubWave, 50.8f}, {kLvl1, 84.6f}, {kLvlSub, 28.9f}, {kLvl2, 0.9f}, {kNoise, 8.1f},
                {kOsc2Freq, 7.2f}, {kCutoff, 43.9f}, {kRes, 36.6f}, {kEgAmt, 39.9f}, {kFb, 64.8f}, {kFEnv, 48.6f},
                {kFEnv + 1, 56.8f}, {kFEnv + 2, 73.1f}, {kFEnv + 3, 79.3f}, {kAEnv, 55.6f}, {kAEnv + 1, 10.6f},
                {kAEnv + 2, 64.3f}, {kAEnv + 3, 24.5f}, {kGlide, 37.4f}, {kOct1, 2}, {kOct2, 2}, {kMode, 1},
                {kKbTrack, 0}, {kModDest, 3}, {kSync, 0}, {kLfoRate, 24.1f}, {kLfoDest, 0}, {kLfoWave, 2},
                {kOsc2Cut, 9.5f}, {kFxBase + 1, 10.4f}, {kFxBase + 2, 0.0f}, {kFxBase + 3, 61.1f}}, nullptr},   // segment 141, fit 6.8 dB
        {"FOLD KEYS", {{kFxBase, 0}, {kLfoDepth, -3.4f}, {kModAmt, 29.0f}, {kWave1, 62.0f}, {kWave2, 12.0f},
                {kSubWave, 2.9f}, {kLvl1, 89.7f}, {kLvlSub, 22.8f}, {kLvl2, 1.9f}, {kNoise, 23.6f},
                {kOsc2Freq, 36.1f}, {kCutoff, 53.8f}, {kRes, 3.3f}, {kEgAmt, 28.3f}, {kFb, 35.9f}, {kFEnv, 1.4f},
                {kFEnv + 1, 36.9f}, {kFEnv + 2, 71.8f}, {kFEnv + 3, 0.0f}, {kAEnv, 29.1f}, {kAEnv + 1, 63.4f},
                {kAEnv + 2, 54.1f}, {kAEnv + 3, 58.0f}, {kGlide, 31.0f}, {kOct1, 2}, {kOct2, 2}, {kMode, 1},
                {kKbTrack, 1}, {kModDest, 0}, {kSync, 0}, {kLfoRate, 52.1f}, {kLfoDest, 0}, {kLfoWave, 1},
                {kOsc2Cut, 0.6f}, {kFxBase + 1, 18.1f}, {kFxBase + 2, 60.6f}, {kFxBase + 3, 50.3f}}, nullptr},   // segment 144, fit 5.9 dB
        {"SUB MALLET", {{kFxBase, 1}, {kLfoDepth, -83.2f}, {kModAmt, 67.5f}, {kWave1, 68.2f}, {kWave2, 66.2f},
                {kSubWave, 34.4f}, {kLvl1, 44.3f}, {kLvlSub, 100.0f}, {kLvl2, 54.4f}, {kNoise, 70.7f},
                {kOsc2Freq, 34.5f}, {kCutoff, 66.6f}, {kRes, 42.7f}, {kEgAmt, 36.8f}, {kFb, 81.5f}, {kFEnv, 21.5f},
                {kFEnv + 1, 68.8f}, {kFEnv + 2, 63.3f}, {kFEnv + 3, 36.2f}, {kAEnv, 17.8f}, {kAEnv + 1, 86.5f},
                {kAEnv + 2, 17.2f}, {kAEnv + 3, 76.8f}, {kGlide, 26.1f}, {kOct1, 3}, {kOct2, 2}, {kMode, 0},
                {kKbTrack, 0}, {kModDest, 2}, {kSync, 0}, {kLfoRate, 15.7f}, {kLfoDest, 2}, {kLfoWave, 2},
                {kOsc2Cut, 1.9f}, {kFxBase + 1, 11.7f}, {kFxBase + 2, 31.3f}, {kFxBase + 3, 87.9f}}, nullptr},   // segment 156, fit 7.3 dB
        {"PULSE SWEEP", {{kFxBase, 0}, {kLfoDepth, -28.5f}, {kModAmt, -95.0f}, {kWave1, 86.7f}, {kWave2, 48.0f},
                {kSubWave, 98.1f}, {kLvl1, 95.8f}, {kLvlSub, 37.3f}, {kLvl2, 38.7f}, {kNoise, 25.3f},
                {kOsc2Freq, -69.9f}, {kCutoff, 94.5f}, {kRes, 1.9f}, {kEgAmt, -6.8f}, {kFb, 33.6f}, {kFEnv, 88.5f},
                {kFEnv + 1, 49.7f}, {kFEnv + 2, 55.3f}, {kFEnv + 3, 58.5f}, {kAEnv, 49.6f}, {kAEnv + 1, 52.2f},
                {kAEnv + 2, 67.9f}, {kAEnv + 3, 90.8f}, {kGlide, 32.5f}, {kOct1, 2}, {kOct2, 2}, {kMode, 0},
                {kKbTrack, 1}, {kModDest, 0}, {kSync, 0}, {kLfoRate, 4.7f}, {kLfoDest, 0}, {kLfoWave, 1},
                {kOsc2Cut, 22.0f}, {kFxBase + 1, 60.6f}, {kFxBase + 2, 74.1f}, {kFxBase + 3, 79.8f}}, nullptr},   // segment 161, fit 5.1 dB
        {"HALL SWELL", {{kFxBase, 7}, {kLfoDepth, 89.4f}, {kModAmt, 71.9f}, {kWave1, 59.1f}, {kWave2, 70.0f},
                {kSubWave, 20.8f}, {kLvl1, 76.2f}, {kLvlSub, 23.2f}, {kLvl2, 14.9f}, {kNoise, 52.9f},
                {kOsc2Freq, -23.4f}, {kCutoff, 75.9f}, {kRes, 10.7f}, {kEgAmt, 21.2f}, {kFb, 33.0f}, {kFEnv, 47.9f},
                {kFEnv + 1, 67.8f}, {kFEnv + 2, 44.2f}, {kFEnv + 3, 30.1f}, {kAEnv, 87.4f}, {kAEnv + 1, 63.3f},
                {kAEnv + 2, 88.8f}, {kAEnv + 3, 77.2f}, {kGlide, 61.6f}, {kOct1, 2}, {kOct2, 1}, {kMode, 0},
                {kKbTrack, 0}, {kModDest, 2}, {kSync, 1}, {kLfoRate, 3.1f}, {kLfoDest, 0}, {kLfoWave, 0},
                {kOsc2Cut, 11.2f}, {kFxBase + 1, 30.9f}, {kFxBase + 2, 22.8f}, {kFxBase + 3, 41.2f}}, nullptr},   // segment 167, fit 5.3 dB
        {"DEEP DRONE", {{kFxBase, 11}, {kLfoDepth, -49.0f}, {kModAmt, -16.5f}, {kWave1, 62.5f}, {kWave2, 84.5f},
                {kSubWave, 69.0f}, {kLvl1, 48.1f}, {kLvlSub, 20.5f}, {kLvl2, 33.2f}, {kNoise, 28.3f},
                {kOsc2Freq, 30.5f}, {kCutoff, 100.0f}, {kRes, 35.8f}, {kEgAmt, -44.4f}, {kFb, 100.0f},
                {kFEnv, 51.8f}, {kFEnv + 1, 36.2f}, {kFEnv + 2, 21.4f}, {kFEnv + 3, 25.6f}, {kAEnv, 45.0f},
                {kAEnv + 1, 59.9f}, {kAEnv + 2, 66.2f}, {kAEnv + 3, 44.3f}, {kGlide, 28.5f}, {kOct1, 1}, {kOct2, 2},
                {kMode, 0}, {kKbTrack, 1}, {kModDest, 1}, {kSync, 1}, {kLfoRate, 24.2f}, {kLfoDest, 0},
                {kLfoWave, 1}, {kOsc2Cut, 13.9f}, {kFxBase + 1, 17.5f}, {kFxBase + 2, 47.6f}, {kFxBase + 3, 53.0f}}, nullptr},   // segment 178, fit 4.9 dB
        {"FOLD BLIP", {{kFxBase, 2}, {kLfoDepth, 4.1f}, {kModAmt, 17.1f}, {kWave1, 23.7f}, {kWave2, 15.9f},
                {kSubWave, 35.4f}, {kLvl1, 43.7f}, {kLvlSub, 90.3f}, {kLvl2, 29.8f}, {kNoise, 44.1f},
                {kOsc2Freq, -50.3f}, {kCutoff, 95.1f}, {kRes, 50.9f}, {kEgAmt, -30.8f}, {kFb, 66.1f}, {kFEnv, 39.1f},
                {kFEnv + 1, 4.6f}, {kFEnv + 2, 89.9f}, {kFEnv + 3, 30.4f}, {kAEnv, 44.6f}, {kAEnv + 1, 45.2f},
                {kAEnv + 2, 10.2f}, {kAEnv + 3, 6.4f}, {kGlide, 47.6f}, {kOct1, 3}, {kOct2, 2}, {kMode, 0},
                {kKbTrack, 1}, {kModDest, 0}, {kSync, 0}, {kLfoRate, 41.2f}, {kLfoDest, 1}, {kLfoWave, 1},
                {kOsc2Cut, 45.0f}, {kFxBase + 1, 8.1f}, {kFxBase + 2, 73.4f}, {kFxBase + 3, 49.3f}}, nullptr},   // segment 209, fit 8.2 dB
        {"DELAY BLIPS", {{kFxBase, 5}, {kLfoDepth, 4.4f}, {kModAmt, 63.4f}, {kWave1, 79.8f}, {kWave2, 38.0f},
                {kSubWave, 26.9f}, {kLvl1, 65.8f}, {kLvlSub, 22.2f}, {kLvl2, 37.2f}, {kNoise, 18.1f},
                {kOsc2Freq, 91.4f}, {kCutoff, 0.0f}, {kRes, 37.0f}, {kEgAmt, -67.5f}, {kFb, 38.9f}, {kFEnv, 20.8f},
                {kFEnv + 1, 54.2f}, {kFEnv + 2, 36.9f}, {kFEnv + 3, 40.0f}, {kAEnv, 42.7f}, {kAEnv + 1, 60.4f},
                {kAEnv + 2, 51.7f}, {kAEnv + 3, 0.0f}, {kGlide, 62.2f}, {kOct1, 2}, {kOct2, 1}, {kMode, 3},
                {kKbTrack, 0}, {kModDest, 2}, {kSync, 1}, {kLfoRate, 32.8f}, {kLfoDest, 3}, {kLfoWave, 2},
                {kOsc2Cut, 28.2f}, {kFxBase + 1, 30.8f}, {kFxBase + 2, 70.0f}, {kFxBase + 3, 9.9f}}, nullptr},   // segment 229, fit 9.7 dB
        {"SLOW FX SWELL", {{kFxBase, 0}, {kLfoDepth, 10.1f}, {kModAmt, 10.1f}, {kWave1, 71.5f}, {kWave2, 17.0f},
                {kSubWave, 77.5f}, {kLvl1, 76.3f}, {kLvlSub, 1.5f}, {kLvl2, 24.6f}, {kNoise, 2.3f},
                {kOsc2Freq, -1.0f}, {kCutoff, 98.4f}, {kRes, 11.5f}, {kEgAmt, 68.5f}, {kFb, 29.8f}, {kFEnv, 34.7f},
                {kFEnv + 1, 29.0f}, {kFEnv + 2, 58.0f}, {kFEnv + 3, 64.1f}, {kAEnv, 100.0f}, {kAEnv + 1, 33.8f},
                {kAEnv + 2, 100.0f}, {kAEnv + 3, 46.9f}, {kGlide, 42.0f}, {kOct1, 2}, {kOct2, 3}, {kMode, 0},
                {kKbTrack, 0}, {kModDest, 0}, {kSync, 0}, {kLfoRate, 33.6f}, {kLfoDest, 1}, {kLfoWave, 1},
                {kOsc2Cut, 20.7f}, {kFxBase + 1, 11.6f}, {kFxBase + 2, 32.0f}, {kFxBase + 3, 76.4f}}, nullptr},   // segment 234, fit 7.8 dB

        {"INIT", {}, nullptr},
    };
    return progs;
}
#undef O1
#undef O2
#undef MIX
#undef FLT
#undef FE
#undef AE
#undef LFO
#undef LFOSYNC
#undef MOD
#undef ASG
#undef ARP
#undef SEQ
#undef FX

const int kNumPrograms = 103;

// a sequence written as notes ("C3", "D#4"), rests (".") and ties ("-")
std::vector<int> parseSeq(const char* t)
{
    std::vector<int> out;
    if (t == nullptr) return out;
    const std::string s(t);
    size_t i = 0;
    while (i < s.size())
    {
        while (i < s.size() && s[i] == ' ') ++i;
        if (i >= s.size()) break;
        size_t j = i;
        while (j < s.size() && s[j] != ' ') ++j;
        const std::string w = s.substr(i, j - i);
        i = j;
        if (w == ".") { out.push_back(kSeqRest); continue; }
        if (w == "-") { out.push_back(kSeqTie); continue; }
        static const int base[7] = {9, 11, 0, 2, 4, 5, 7};          // A B C D E F G
        int n = base[(w[0] - 'A') % 7];
        size_t k = 1;
        if (k < w.size() && w[k] == '#') { ++n; ++k; }
        else if (k < w.size() && w[k] == 'b') { --n; ++k; }
        n += 12 * (std::atoi(w.c_str() + k) + 1);
        out.push_back(std::max(0, std::min(127, n)));
    }
    return out;
}

class Envoy : public mpc::Plugin
{
public:
    Envoy() : mpc::Plugin(makeInfo()), engine_(seq_)
    {
        for (auto& s : seq_) s.store(kSeqRest);
        std::vector<std::string> programs;
        for (const ProgramDef& p : factoryPrograms()) programs.push_back(p.name);
        if ((int)programs.size() != kNumPrograms) std::fprintf(stderr, "Envoy: %d programs, not %d\n", (int)programs.size(), kNumPrograms);

        auto add = [this](mpc::Param p, int expect) {
            units_[(size_t)expect] = p.unit;
            p.unit.clear();
            const int i = addParam(p);
            if (i != expect) std::fprintf(stderr, "Envoy: parameter %s at %d, not %d\n", p.id.c_str(), i, expect);
        };
        auto pct = [&](const char* id, const char* name, float def, int expect) {
            add(mpc::floatParam(id, name, 0.0f, 100.0f, def, "%", 0), expect);
        };
        auto bipP = [&](const char* id, const char* name, float def, int expect) {
            add(mpc::floatParam(id, name, -100.0f, 100.0f, def, "%", 0), expect);
        };
        auto choice = [&](const char* id, const char* name, std::vector<std::string> c, int def, int expect) {
            add(mpc::choiceParam(id, name, std::move(c), def), expect);
        };
        auto plugOnly = [](mpc::Param p) { p.automatable = false; return p; };
        const std::vector<std::string> offOn = {"Off", "On"};
        const std::vector<std::string> octs = {"32'", "16'", "8'", "4'"};

        pct("lfo1_rate", "LFO1 Rate", 50, kLfoRate);
        choice("lfo1_wave", "LFO1 Wave", {"Triangle", "Saw", "Ramp", "Square"}, LwTri, kLfoWave);
        bipP("lfo1_depth", "LFO1 Depth", 0, kLfoDepth);
        choice("lfo1_dest", "LFO1 Dest", {"Cutoff", "OSC2 Freq", "OSC1 Wave", "Sub Wave"}, LdCutoff, kLfoDest);
        choice("lfo1_sync", "LFO1 Sync", offOn, 0, kLfoSync);
        choice("kb_reset", "KB Reset", offOn, 0, kKbReset);
        choice("osc1_octave", "OSC1 Octave", octs, Oct8, kOct1);
        bipP("tune", "Tune", 0, kTune);
        pct("sub_wave", "Sub Wave", SSQR, kSubWave);
        pct("osc1_wave", "OSC1 Wave", SAW, kWave1);
        choice("osc2_octave", "OSC2 Octave", octs, Oct8, kOct2);
        bipP("osc2_freq", "OSC2 Freq", 0, kOsc2Freq);
        bipP("mod_amount", "Mod Amount", 0, kModAmt);
        pct("osc2_wave", "OSC2 Wave", SAW, kWave2);
        choice("sync", "Sync 1>2", offOn, 0, kSync);
        choice("mod_dest", "Mod Dest", {"1>2 FM", "FEnv>OSC2 Freq", "FEnv>OSC2 Wave", "FEnv>Sub Wave"}, MdFm, kModDest);
        pct("osc1_level", "OSC1 Level", 85, kLvl1);
        pct("sub_level", "Sub Level", 0, kLvlSub);
        pct("osc2_level", "OSC2 Level", 0, kLvl2);
        pct("noise_level", "Noise Level", 0, kNoise);
        pct("fb_ext", "FB/Ext In", 0, kFb);
        pct("osc2_cutoff", "OSC2>Cutoff", 0, kOsc2Cut);
        pct("cutoff", "Cutoff", 80, kCutoff);
        bipP("eg_amount", "EG Amount", 0, kEgAmt);
        pct("resonance", "Resonance", 0, kRes);
        choice("kb_tracking", "KB Tracking", offOn, 0, kKbTrack);
        choice("filter_mode", "Filter Mode", {"4P LP", "2P LP", "BP", "HP"}, FmLp4, kMode);
        choice("res_bass", "Res Bass", offOn, 0, kResBass);
        const char* adsr[4] = {"Attack", "Decay", "Sustain", "Release"};
        const char* adsrId[4] = {"a", "d", "s", "r"};
        const float envDef[2][4] = {{0, 50, 50, 45}, {0, 50, 100, 30}};
        for (int e = 0; e < 2; ++e)
            for (int k = 0; k < 4; ++k)
            {
                const std::string id = std::string(e == 0 ? "fenv_" : "aenv_") + adsrId[k];
                const std::string nm = std::string(e == 0 ? "F Env " : "A Env ") + adsr[k];
                pct(id.c_str(), nm.c_str(), envDef[e][k], (e == 0 ? kFEnv : kAEnv) + k);
            }
        choice("multi_trig", "Multi-Trig", offOn, 0, kMultiTrig);
        choice("fenv_vel", "F Env Vel", offOn, 0, kFVel);
        choice("fenv_loop", "F Env Loop", offOn, 0, kFLoop);
        choice("aenv_vel", "A Env Vel", offOn, 0, kAVel);
        choice("aenv_loop", "A Env Loop", offOn, 0, kALoop);
        pct("volume", "Volume", 50, kVolume);
        pct("glide", "Glide", 0, kGlide);
        pct("lfo2_rate", "LFO2 Rate", 60, kLfo2Rate);
        choice("lfo2_pitch", "LFO2 Pitch", offOn, 1, kLfo2Pitch);
        choice("lfo2_cutoff", "LFO2 Cutoff", offOn, 0, kLfo2Cut);
        choice("lfo2_amp", "LFO2 Amp", offOn, 0, kLfo2Amp);
        choice("kb_octave", "KB Octave", {"-2", "-1", "0", "+1", "+2"}, 2, kKbOct);
        choice("hold", "Hold", offOn, 0, kHold);
        add(mpc::floatParam("tempo", "Tempo", 30.0f, 300.0f, 120.0f, "BPM", 0), kTempo);
        choice("play", "Play", offOn, 0, kPlay);
        choice("direction", "Direction", {"RND", "PAT", "SEQ"}, DirPat, kDirection);
        choice("record", "Record", offOn, 0, kRecord);
        add(plugOnly(mpc::choiceParam("page", "Page", {"1-16", "17-32", "33-48", "49-64"}, 0)), kPage);
        choice("arp_pattern", "Arp Pattern", {"Up", "Down", "Order", "Random", "Leap Up", "Leap Down", "In>Out Up", "In>Out Dn",
                                              "Out>In Up", "Out>In Dn", "Pedal Up", "Pedal Down", "Pedal Rnd"}, 0, kArpPattern);
        choice("arp_octave", "Arp Octave", {"None", "2 Pattern", "3 Pattern", "4 Pattern", "2 Note", "3 Note", "4 Note",
                                            "2 Random", "3 Random", "4 Random"}, 0, kArpOct);
        pct("gate_length", "Gate Length", 47, kGateLen);
        pct("note_prob", "Note Prob", 0, kNoteProb);
        pct("gate_prob", "Gate Prob", 100, kGateProb);
        add(mpc::intParam("seq_length", "Seq Length", 1, 64, 16), kSeqLen);
        add(mpc::floatParam("swing", "Swing", 25.0f, 75.0f, 50.0f, "%", 0), kSwing);
        std::vector<std::string> divs(kClockDivNames, kClockDivNames + kClockDivs);
        choice("clock_div", "Clock Div", divs, 3, kClockDiv);
        bipP("lfo1_fade", "LFO1 Fade", 0, kLfoFade);
        std::vector<std::string> dests(kDestNames, kDestNames + kNumK + 1);
        static const char* srcIds[kNumSrc] = {"lfo1", "kb", "fenv", "aenv", "kbsh", "vel", "aft", "expr"};
        for (int s = 0; s < kNumSrc; ++s)
        {
            choice((std::string("asg_") + srcIds[s] + "_dest").c_str(), (std::string("Asg ") + kSrcNames[s] + " Dest").c_str(), dests, 0,
                   kAsg + 2 * s);
            bipP((std::string("asg_") + srcIds[s] + "_amount").c_str(), (std::string("Asg ") + kSrcNames[s] + " Amt").c_str(), 0,
                 kAsg + 2 * s + 1);
        }
        std::vector<std::string> bends;
        for (int k = 0; k <= 24; ++k) bends.push_back(std::to_string(k));
        choice("bend_up", "Bend Up", bends, 2, kBendUp);
        choice("bend_down", "Bend Down", bends, 2, kBendDown);
        choice("glide_type", "Glide Type", {"Exponential", "Linear Rate", "Linear Time"}, GlExp, kGlideType);
        choice("legato_glide", "Legato Glide", offOn, 0, kLegatoGlide);
        choice("lfo1_range", "LFO1 Range", {"0.05-12 Hz", "0.5-120 Hz", "5-1200 Hz"}, LrLow, kLfoRange);
        choice("fenv_reset", "F Env Reset", offOn, 0, kFReset);
        choice("aenv_reset", "A Env Reset", offOn, 0, kAReset);
        choice("arp_rest_skip", "Arp Rest/Skip", {"Rest", "Skip"}, 0, kArpSkip);
        choice("seq_mode", "Seq Mode", {"At Key", "At Play"}, SeqAtKey, kSeqMode);
        choice("note_priority", "Note Priority", {"Last", "Low", "High"}, PrioLast, kPriority);
        choice("clock_source", "Clock Source", {"MPC", "Tempo"}, ClkMpc, kClockSrc);
        for (int k = 0; k < 16; ++k)
            choice(("arp_step" + std::to_string(k + 1)).c_str(), ("Arp Step " + std::to_string(k + 1)).c_str(), offOn, 1, kRhythm + k);
        std::vector<std::string> steps = {"Rest", "Tie"};
        for (int n = 0; n < 128; ++n) steps.push_back(noteName(n));
        for (int k = 0; k < 16; ++k)
            add(plugOnly(mpc::choiceParam(("step" + std::to_string(k + 1)).c_str(), ("Step " + std::to_string(k + 1)).c_str(), steps, 0)),
                kStep + k);
        add(plugOnly(mpc::boolParam("seq_rest", "Seq Rest", false)), kRestBtn);
        add(plugOnly(mpc::boolParam("seq_tie", "Seq Tie", false)), kTieBtn);
        add(plugOnly(mpc::boolParam("lfo1_light", "LFO1 Light", false)), kLfo1Light);
        add(plugOnly(mpc::boolParam("lfo2_light", "LFO2 Light", false)), kLfo2Light);
        add(plugOnly(mpc::boolParam("beat_light", "Beat Light", false)), kBeatLight);
        std::vector<std::string> nowNames = {"-"};
        for (int k = 1; k <= 16; ++k) nowNames.push_back(std::to_string(k));
        add(plugOnly(mpc::choiceParam("step_now", "Step Now", nowNames, 0)), kStepNow);
        add(mpc::choiceParam("program", "Program", programs, 0), kProgram);
        add(plugOnly(mpc::choiceParam("program_view", "Program View", programs, 0)), kProgramView);
        std::vector<std::string> fxNames;
        for (int t = 0; t < envfx::kNumFx; ++t) fxNames.push_back(envfx::fxNames()[t]);
        for (int k = 0; k < kFx; ++k)
        {
            const std::string n = std::to_string(k + 1);
            choice(("fx" + n + "_type").c_str(), ("FX" + n + " Type").c_str(), fxNames, 0, kFxBase + 4 * k);
            pct(("fx" + n + "_mix").c_str(), ("FX" + n + " Mix").c_str(), 30, kFxBase + 4 * k + 1);
            pct(("fx" + n + "_p1").c_str(), ("FX" + n + " Param 1").c_str(), 50, kFxBase + 4 * k + 2);
            pct(("fx" + n + "_p2").c_str(), ("FX" + n + " Param 2").c_str(), 50, kFxBase + 4 * k + 3);
        }
        choice("fx_routing", "FX Routing", {"1>2>3>4", "1+2>3>4", "1>2 + 3>4", "1+2+3+4"}, Route1234, kFxRouting);

        for (int i = 0; i < kNumParams; ++i) defaults_[(size_t)i] = param(i).def;
        int k = 0;
        const std::vector<int> defSeq = parseSeq(kDefaultSeq);
        for (const ProgramDef& d : factoryPrograms())
        {
            std::array<float, kNumParams> v = defaults_;
            for (const Set& s : d.sets) v[(size_t)s.p] = s.v;
            if (k < (int)(sizeof(kProgramVolume) / sizeof(kProgramVolume[0])) && kProgramVolume[k] >= 0.0f) v[kVolume] = kProgramVolume[k];
            v[kProgram] = (float)k;
            programValues_.push_back(v);
            std::array<int, kSeqSteps> sq;
            sq.fill(kSeqRest);
            const std::vector<int> parsed = d.seq ? parseSeq(d.seq) : defSeq;
            for (size_t i = 0; i < parsed.size() && i < (size_t)kSeqSteps; ++i) sq[i] = parsed[i];
            programSeqs_.push_back(sq);
            addProgram(d.name, {});
            ++k;
        }
        for (int i = 0; i < kNumParams; ++i)
            if (i != kProgramView) setNormalised(i, param(i).toNormalised(programValues_[0][(size_t)i]));
        for (int i = 0; i < kSeqSteps; ++i) seq_[(size_t)i].store(programSeqs_[0][(size_t)i]);
        viewDirty_.store(true);
        buildCcMap();
        built_ = true;
        trace_.start([this](int i) { return i >= 0 && i < numParams() ? param(i).name : std::string(); });
    }
    ~Envoy() override { trace_.stop(); }

    void prepare(double sampleRate, int maxBlockSize) override
    {
        sr_ = sampleRate;
        scratch_.assign((size_t)std::max(maxBlockSize, 4096), 0.0f);
        engine_.prepare(sampleRate);
    }

    void reset() override { engine_.reset(); }

    void process(mpc::ProcessContext& ctx) override
    {
        inAudio_ = true;
        tellHost();
        const int n = ctx.numFrames;
        if (ctx.numOutputs < 1 || ctx.outputs[0] == nullptr) { inAudio_ = false; return; }
        mirroring_.fetch_add(1, std::memory_order_relaxed);
        // what the pages asked for since the last block: recording, rests and ties, the steps' view
        if (recStart_.exchange(false)) engine_.recordStart();
        if (recStop_.exchange(false) && engine_.recordCount() > 0)
            mirror(kSeqLen, param(kSeqLen).toNormalised((float)engine_.recordCount()), true);
        if (getInt(kRestBtn) == 1) { engine_.recordRest(); mirror(kRestBtn, 0.0f, true); }
        if (getInt(kTieBtn) == 1) { engine_.recordTie(); mirror(kTieBtn, 0.0f, true); }

        Settings st = settings();
        Transport t = transport(ctx);
        engine_.setup(st, t);
        engine_.setupFx(n);

        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : nullptr;
        const double ppq0 = t.ppq;
        int pos = 0;
        for (int e = 0; e <= ctx.numMidiEvents; ++e)
        {
            const int at = e < ctx.numMidiEvents ? mpc::clamp(ctx.midi[e].sampleOffset, pos, n) : n;
            if (ccMoved_) { ccMoved_ = false; st = settings(); }   // (a CC moved a control)
            if (at > pos) engine_.render(outL + pos, (outR ? outR : scratch_.data()) + pos, at - pos, ppq0 + t.ppqPerSample * pos);
            pos = at;
            if (e < ctx.numMidiEvents) midi(ctx.midi[e]);
        }
        for (int i = 0; i < n; ++i)
            if (!std::isfinite(outL[i]) || (outR && !std::isfinite(outR[i])))
            {
                engine_.reset();
                std::memset(outL, 0, sizeof(float) * (size_t)n);
                if (outR) std::memset(outR, 0, sizeof(float) * (size_t)n);
                break;
            }
        if (engine_.takeSeqChanged()) viewDirty_.store(true);
        if (viewDirty_.exchange(false)) viewSteps();

        // the panel's lights (at most every 30 ms)
        sinceLight_ += n;
        if (sinceLight_ >= (int)(0.03 * sr_))
        {
            sinceLight_ = 0;
            mirror(kLfo1Light, engine_.lfo1Light() ? 1.0f : 0.0f, true);
            mirror(kLfo2Light, engine_.lfo2Light() ? 1.0f : 0.0f, true);
            mirror(kBeatLight, engine_.beatLight() ? 1.0f : 0.0f, true);
            const int stp = engine_.playingStep(), page = mpc::clamp(getInt(kPage), 0, 3);
            const int now = (stp >= 0 && stp / 16 == page) ? 1 + stp % 16 : 0;
            mirror(kStepNow, (float)now / 16.0f, true);
        }
        mirroring_.fetch_sub(1, std::memory_order_relaxed);
        tellHost();
        inAudio_ = false;
    }

    bool formatValue(int index, float plain, std::string& out) override
    {
        char b[48];
        auto hz = [&](float f) {
            if (f >= 1000.0f) std::snprintf(b, sizeof b, "%.2f kHz", f / 1000.0f);
            else if (f >= 100.0f) std::snprintf(b, sizeof b, "%.0f Hz", f);
            else if (f >= 10.0f) std::snprintf(b, sizeof b, "%.1f Hz", f);
            else if (f >= 1.0f) std::snprintf(b, sizeof b, "%.2f Hz", f);
            else std::snprintf(b, sizeof b, "%.3f Hz", f);
            out = b;
        };
        auto time = [&](float s) {
            if (s <= 0.0f) out = "Off";
            else if (s < 0.01f) { std::snprintf(b, sizeof b, "%.1f ms", s * 1000.0f); out = b; }
            else if (s < 1.0f) { std::snprintf(b, sizeof b, "%.0f ms", s * 1000.0f); out = b; }
            else { std::snprintf(b, sizeof b, "%.2f s", s); out = b; }
        };
        auto wave = [&](float v, bool sub) {
            const Shape s = sub ? subShape(v) : oscShape(v);
            if (s.wf > 0.5f && s.fold > 0.02f) std::snprintf(b, sizeof b, "Fold %.0f%%", 100.0f * s.fold);
            else if (s.wp > 0.99f && s.pw < 0.49f) std::snprintf(b, sizeof b, "Pulse %.0f%%", 100.0f * s.pw);
            else if (s.wp > 0.99f) std::snprintf(b, sizeof b, "Square");
            else if (s.wt > 0.97f || (s.wf > 0.0f && s.fold <= 0.02f)) std::snprintf(b, sizeof b, "Triangle");
            else if (s.ws > 0.97f) std::snprintf(b, sizeof b, "Saw");
            else if (s.wt > 0.0f && s.ws > 0.0f) std::snprintf(b, sizeof b, "Tri>Saw");
            else if (s.wt > 0.0f && s.wp > 0.0f) std::snprintf(b, sizeof b, "Tri>Square");
            else std::snprintf(b, sizeof b, "Saw>Square");
            out = b;
        };
        const float v = plain * 0.01f;
        if (index >= kFxBase && index < kFxBase + 4 * kFx && (index - kFxBase) % 4 >= 2)
        {
            const int slot = (index - kFxBase) / 4, which = (index - kFxBase) % 4 - 2;
            envfx::fxParamText(getInt(kFxBase + 4 * slot), which, v, b, sizeof b);
            out = b;
            return true;
        }
        if (index >= kFEnv && index < kAEnv + 4)
        {
            const int k = (index - kFEnv) % 4;
            if (k == 2) return false;
            time(k == 0 ? attackTime(v) : decayTime(v));
            return true;
        }
        switch (index)
        {
            case kTune: case kOsc2Freq:
                std::snprintf(b, sizeof b, "%+.2f st", v * 7.0f);
                out = b;
                return true;
            case kWave1: case kWave2: wave(v, false); return true;
            case kSubWave: wave(v, true); return true;
            case kCutoff: hz(cutoffHz(v)); return true;
            case kLfoRate:
                if (getInt(kLfoSync) == 1) { out = kLfoDivNames[zoneOf(v, kLfoDivs)]; return true; }
                hz(lfoHz(v, getInt(kLfoRange)));
                return true;
            case kLfo2Rate: hz(lfo2Hz(v)); return true;
            case kGlide: time(glideTime(v)); return true;
            case kGateLen: std::snprintf(b, sizeof b, "%.1f%%", 100.0f * gateFrac(v)); out = b; return true;
            case kLfoFade:
                if (std::fabs(v) < 0.01f) out = "Off";
                else { std::snprintf(b, sizeof b, "%s %.1f s", v < 0 ? "In" : "Out", std::fabs(v) * 10.0f); out = b; }
                return true;
            case kSeqLen: std::snprintf(b, sizeof b, "%d steps", (int)std::lround(plain)); out = b; return true;
            case kTempo: std::snprintf(b, sizeof b, "%.0f BPM", plain); out = b; return true;
            case kSwing: std::snprintf(b, sizeof b, "%.0f%%", plain); out = b; return true;
            default: break;
        }
        const mpc::Param& p = param(index);
        const std::string& u = units_[(size_t)index];
        if (u.empty() || p.kind == mpc::Param::Kind::Choice || p.kind == mpc::Param::Kind::Bool) return false;
        out = p.display(plain) + (u == "%" ? "%" : " " + u);
        return true;
    }

    // What the host changes, the plugin answers: a choice to its part of the knob's turn; a program loads.
    void parameterChanged(int index, float /*plain*/) override
    {
        if (!built_ || index < 0 || index >= kNumParams || index == kProgramView || (index >= kLfo1Light && index <= kStepNow)) return;
        const bool own = mirroring_.load(std::memory_order_relaxed) > 0 && !ccSet_;
        trace_.add(own ? mttrace::OwnSet : mttrace::HostSet, index, getNormalised(index), inAudio_);
        if (own) return;
        mirroring_.fetch_add(1, std::memory_order_relaxed);
        const int steps = stepsOf(index);
        int k = -1;
        if (steps >= 2)
        {
            k = zone(getNormalised(index), steps);
            mirror(index, (float)k / (float)(steps - 1), false);
        }
        if (index == kProgram) applyProgram(k);
        if (index >= kStep && index < kStep + 16)
        {
            const int page = mpc::clamp(getInt(kPage), 0, 3);
            seq_[(size_t)(page * 16 + index - kStep)].store(stepValue(k), std::memory_order_relaxed);
        }
        if (index == kPage) viewDirty_.store(true);
        if (index == kRecord) { if (k == 1) recStart_.store(true); else recStop_.store(true); }
        // the values that read differently after these
        if (index == kLfoSync || index == kLfoRange) notify(kLfoRate);
        if (index >= kFxBase && index < kFxBase + 4 * kFx && (index - kFxBase) % 4 == 0)
        {
            notify(index + 2);
            notify(index + 3);
        }
        mirroring_.fetch_sub(1, std::memory_order_relaxed);
    }

    // the sequence travels with a project: 64 steps after the parameters
    void saveExtraState(std::vector<uint8_t>& out) override
    {
        out.push_back('E'); out.push_back('N'); out.push_back('S'); out.push_back('1');
        for (const auto& s : seq_) out.push_back((uint8_t)(stepChoice(s.load(std::memory_order_relaxed)) & 0xFF));
    }
    void loadExtraState(const uint8_t* data, size_t size) override
    {
        if (size < 4 + kSeqSteps || std::memcmp(data, "ENS1", 4) != 0) return;
        for (int i = 0; i < kSeqSteps; ++i) seq_[(size_t)i].store(stepValue(data[4 + i]), std::memory_order_relaxed);
        viewDirty_.store(true);
    }

    // ------------------------------------------------------------------ used by the dispatcher below
    void selectProgram(int i)
    {
        if (i < 0 || i >= kNumPrograms) return;
        const bool skip = skipSameProgram_ && i == programIndex();
        skipSameProgram_ = false;
        if (skip) return;
        mirroring_.fetch_add(1, std::memory_order_relaxed);
        mirror(kProgram, (float)i / (float)(kNumPrograms - 1), true);
        applyProgram(i);
        mirroring_.fetch_sub(1, std::memory_order_relaxed);
        trace_.add(mttrace::Program, -1, (float)i, inAudio_);
    }
    int programIndex() const { return mpc::clamp(getInt(kProgram), 0, kNumPrograms - 1); }
    const char* programNameOf(int i) const
    {
        const auto& p = factoryPrograms();
        return (i >= 0 && i < (int)p.size()) ? p[(size_t)i].name : "";
    }
    void beginLoad() { mirroring_.fetch_add(1, std::memory_order_relaxed); }
    void endLoad()
    {
        mirroring_.fetch_sub(1, std::memory_order_relaxed);
        skipSameProgram_ = true;
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "Envoy";
        info.vendor = "Stephane Schmitz";                  // = plugin.json "manufacturer"
        info.uniqueId = MPC_FOURCC('S', 'k', 'E', 'N');    // = plugin.json "uid"
        info.version = 1100;
        info.isInstrument = true;
        info.numInputs = 0;
        info.numOutputs = 2;
        info.tailSamples = 44100 * 10;
        return info;
    }

    static int zone(float v, int n) { return mpc::clamp((int)(v * (float)n), 0, n - 1); }

    int stepsOf(int t) const
    {
        const mpc::Param& p = param(t);
        if (p.kind == mpc::Param::Kind::Choice) return (int)p.choices.size();
        if (p.kind == mpc::Param::Kind::Bool) return 2;
        return 0;
    }

    Settings settings() const
    {
        Settings s;
        auto pc = [this](int i) { return get(i) * 0.01f; };
        auto bp = [this](int i) { return (get(i) + 100.0f) * 0.005f; };     // a bipolar knob's position, 0..1
        s.k[KLfo1Rate] = pc(kLfoRate); s.k[KLfo1Depth] = bp(kLfoDepth); s.k[KTune] = bp(kTune);
        s.k[KSubWave] = pc(kSubWave); s.k[KWave1] = pc(kWave1); s.k[KOsc2Freq] = bp(kOsc2Freq); s.k[KModAmt] = bp(kModAmt);
        s.k[KWave2] = pc(kWave2); s.k[KLvl1] = pc(kLvl1); s.k[KLvlSub] = pc(kLvlSub); s.k[KLvl2] = pc(kLvl2);
        s.k[KNoise] = pc(kNoise); s.k[KFb] = pc(kFb); s.k[KOsc2Cut] = pc(kOsc2Cut); s.k[KCutoff] = pc(kCutoff);
        s.k[KEgAmt] = bp(kEgAmt); s.k[KRes] = pc(kRes);
        for (int k = 0; k < 4; ++k) { s.k[KFA + k] = pc(kFEnv + k); s.k[KAA + k] = pc(kAEnv + k); }
        s.k[KVolume] = pc(kVolume); s.k[KGlide] = pc(kGlide); s.k[KLfo2Rate] = pc(kLfo2Rate);
        s.lfoWave = mpc::clamp(getInt(kLfoWave), 0, 3);
        s.lfoDest = mpc::clamp(getInt(kLfoDest), 0, 3);
        s.lfoSync = getInt(kLfoSync) == 1;
        s.kbReset = getInt(kKbReset) == 1;
        s.lfoFade = get(kLfoFade) * 0.01f;
        s.lfoRange = mpc::clamp(getInt(kLfoRange), 0, 2);
        s.oct[0] = mpc::clamp(getInt(kOct1), 0, 3);
        s.oct[1] = mpc::clamp(getInt(kOct2), 0, 3);
        s.sync = getInt(kSync) == 1;
        s.modDest = mpc::clamp(getInt(kModDest), 0, 3);
        s.fMode = mpc::clamp(getInt(kMode), 0, 3);
        s.kbTrack = getInt(kKbTrack) == 1;
        s.resBass = getInt(kResBass) == 1;
        s.multiTrig = getInt(kMultiTrig) == 1;
        s.fVel = getInt(kFVel) == 1; s.fLoop = getInt(kFLoop) == 1;
        s.aVel = getInt(kAVel) == 1; s.aLoop = getInt(kALoop) == 1;
        s.fReset = getInt(kFReset) == 1; s.aReset = getInt(kAReset) == 1;
        s.lfo2Pitch = getInt(kLfo2Pitch) == 1; s.lfo2Cut = getInt(kLfo2Cut) == 1; s.lfo2Amp = getInt(kLfo2Amp) == 1;
        s.kbOct = mpc::clamp(getInt(kKbOct), 0, 4) - 2;
        s.hold = getInt(kHold) == 1;
        s.tempo = get(kTempo);
        s.play = getInt(kPlay) == 1;
        s.record = getInt(kRecord) == 1;
        s.dir = mpc::clamp(getInt(kDirection), 0, 2);
        s.arpPattern = mpc::clamp(getInt(kArpPattern), 0, kArpPatterns - 1);
        s.arpOct = mpc::clamp(getInt(kArpOct), 0, kArpOctaves - 1);
        s.gate = pc(kGateLen);
        s.noteProb = pc(kNoteProb);
        s.gateProb = pc(kGateProb);
        s.seqLen = mpc::clamp(getInt(kSeqLen), 1, kSeqSteps);
        s.swing = get(kSwing) * 0.01f;
        s.clockDiv = mpc::clamp(getInt(kClockDiv), 0, kClockDivs - 1);
        for (int k = 0; k < 16; ++k) s.rhythm[k] = getInt(kRhythm + k) == 1;
        s.arpSkip = getInt(kArpSkip) == 1;
        s.seqMode = mpc::clamp(getInt(kSeqMode), 0, 1);
        s.clockSrc = mpc::clamp(getInt(kClockSrc), 0, 1);
        for (int src = 0; src < kNumSrc; ++src)
        {
            s.asgDest[src] = mpc::clamp(getInt(kAsg + 2 * src), 0, (int)kNumK);
            s.asgAmt[src] = get(kAsg + 2 * src + 1) * 0.01f;
        }
        s.bendUp = mpc::clamp(getInt(kBendUp), 0, 24);
        s.bendDown = mpc::clamp(getInt(kBendDown), 0, 24);
        s.glideType = mpc::clamp(getInt(kGlideType), 0, 2);
        s.legatoGlide = getInt(kLegatoGlide) == 1;
        s.priority = mpc::clamp(getInt(kPriority), 0, 2);
        for (int k = 0; k < kFx; ++k)
        {
            s.fxType[k] = mpc::clamp(getInt(kFxBase + 4 * k), 0, envfx::kNumFx - 1);
            s.fxMix[k] = pc(kFxBase + 4 * k + 1);
            s.fxP1[k] = pc(kFxBase + 4 * k + 2);
            s.fxP2[k] = pc(kFxBase + 4 * k + 3);
        }
        s.fxRouting = mpc::clamp(getInt(kFxRouting), 0, kNumRoutings - 1);
        return s;
    }

    Transport transport(const mpc::ProcessContext& ctx) const
    {
        Transport q;
        const mpc::Transport& t = ctx.transport;
        q.playing = t.valid && t.playing;
        q.ppqValid = t.valid && t.ppqValid;
        q.ppq = t.ppqPos;
        q.bpm = t.tempoValid && t.bpm > 1.0 ? t.bpm : 120.0;
        q.ppqPerSample = q.bpm / 60.0 / sr_;
        return q;
    }

    // MIDI CC -> control, by the control's name (README: "MIDI controllers"). The standard "sound controller" numbers
    // where one fits, the rest on numbers the MIDI spec leaves undefined or general purpose. CCs the plugin handles
    // itself (mod wheel, sustain, expression ...) are not in the map. Keep README.md's table in step.
    struct CcMap { int cc; const char* name; };
    static const CcMap* ccMap(int& n)
    {
        static const CcMap map[] = {
            {2, "FX2 Param 2"},
            {3, "Tune"},
            {4, "FX3 Param 1"},
            {5, "Glide"},
            {7, "Volume"},
            {8, "FX3 Param 2"},
            {9, "OSC1 Wave"},
            {10, "FX4 Param 1"},
            {12, "FX4 Param 2"},
            {14, "Sub Wave"},
            {15, "OSC1 Octave"},
            {16, "OSC2 Octave"},
            {17, "OSC2 Freq"},
            {18, "OSC2 Wave"},
            {19, "Mod Amount"},
            {20, "Mod Dest"},
            {21, "Sync 1>2"},
            {22, "OSC1 Level"},
            {23, "Sub Level"},
            {24, "OSC2 Level"},
            {25, "Noise Level"},
            {26, "FB/Ext In"},
            {27, "OSC2>Cutoff"},
            {28, "EG Amount"},
            {29, "KB Tracking"},
            {30, "Filter Mode"},
            {31, "Res Bass"},
            {71, "Resonance"},
            {72, "A Env Release"},
            {73, "A Env Attack"},
            {74, "Cutoff"},
            {75, "A Env Decay"},
            {76, "LFO1 Rate"},
            {77, "LFO1 Depth"},
            {80, "F Env Attack"},
            {81, "F Env Decay"},
            {82, "F Env Sustain"},
            {83, "F Env Release"},
            {85, "A Env Sustain"},
            {86, "LFO1 Wave"},
            {87, "LFO1 Dest"},
            {89, "LFO1 Sync"},
            {90, "LFO1 Fade"},
            {91, "FX1 Mix"},
            {92, "FX2 Mix"},
            {93, "FX3 Mix"},
            {95, "FX4 Mix"},
            {102, "LFO2 Rate"},
            {103, "LFO2 Pitch"},
            {104, "LFO2 Cutoff"},
            {105, "LFO2 Amp"},
            {106, "Bend Up"},
            {107, "Bend Down"},
            {108, "Glide Type"},
            {109, "Legato Glide"},
            {110, "KB Octave"},
            {111, "Hold"},
            {112, "Tempo"},
            {113, "Gate Length"},
            {114, "Note Prob"},
            {115, "Gate Prob"},
            {116, "Swing"},
            {117, "FX1 Param 1"},
            {118, "FX1 Param 2"},
            {119, "FX2 Param 1"}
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
            for (int i = 0; i < numParams(); ++i)
                if (param(i).name == map[k].name) { ccParam_[(size_t)map[k].cc] = (short)i; break; }
            if (ccParam_[(size_t)map[k].cc] < 0) std::fprintf(stderr, "CC %d: no parameter \"%s\"\n", map[k].cc, map[k].name);
        }
    }

    // A controller moves its control (and the host's screen with it); a switch takes its position from an equal part
    // of 0..127. True if one moved.
    bool controlChange(int cc, int value)
    {
        if (cc < 0 || cc > 127 || ccParam_[(size_t)cc] < 0) return false;
        const int i = ccParam_[(size_t)cc], steps = stepsOf(i);
        const float x = (float)mpc::clamp(value, 0, 127) / 127.0f;
        ccSet_ = true;                       // parameterChanged() treats it as a change from the host: switches snap, readouts follow
        setNormalised(i, steps >= 2 ? (float)zone(x, steps) / (float)(steps - 1) : x);
        ccSet_ = false;
        notify(i);
        ccMoved_ = true;
        return true;
    }

    void midi(const mpc::MidiEvent& m)
    {
        if (m.isController() && controlChange(m.controller(), m.controllerValue())) return;
        if (m.isNoteOn()) engine_.noteOn(m.note(), (float)m.velocity() / 127.0f);
        else if (m.isNoteOff()) engine_.noteOff(m.note());
        else if (m.isPitchBend()) engine_.setBend((float)m.pitchBend() / 8192.0f);
        else if (m.isAllNotesOff()) engine_.allNotesOff();
        else if (m.isController() && m.controller() == 1) engine_.setWheel((float)m.controllerValue() / 127.0f);
        else if (m.isController() && m.controller() == 11) engine_.setExpression((float)m.controllerValue() / 127.0f);
        else if (m.isController() && m.controller() == 64) engine_.setSustain(m.controllerValue() >= 64);
        else if (m.isAftertouch()) engine_.setAftertouch((float)(m.data[1] & 0x7F) / 127.0f);
        else if (m.status() == 0xA0) engine_.setAftertouch((float)(m.data[2] & 0x7F) / 127.0f);
        else if (m.isProgramChange()) selectProgram(m.data[1]);
    }

    // the sixteen steps of the PAGE, from the sequence
    void viewSteps()
    {
        const int page = mpc::clamp(getInt(kPage), 0, 3);
        for (int k = 0; k < 16; ++k)
        {
            const int c = stepChoice(seq_[(size_t)(page * 16 + k)].load(std::memory_order_relaxed));
            mirror(kStep + k, (float)c / (float)(kStepChoices - 1), true);
        }
    }

    // program k's values to every parameter but the program itself, the lights and the player's own settings (bend,
    // keyboard octave, hold, tempo, page), told to the host; its sequence
    void applyProgram(int k)
    {
        if (k < 0 || k >= (int)programValues_.size()) return;
        const auto& v = programValues_[(size_t)k];
        for (int i = 0; i < kNumParams; ++i)
        {
            if (i == kProgram || i == kProgramView || (i >= kLfo1Light && i <= kStepNow) || (i >= kStep && i < kStep + 16) ||
                i == kBendUp || i == kBendDown || i == kKbOct || i == kHold || i == kTempo || i == kPage || i == kRecord ||
                i == kRestBtn || i == kTieBtn)
                continue;
            mirror(i, param(i).toNormalised(v[(size_t)i]), true);
        }
        for (int i = 0; i < kSeqSteps; ++i) seq_[(size_t)i].store(programSeqs_[(size_t)k][(size_t)i], std::memory_order_relaxed);
        viewDirty_.store(true);
        mirror(kProgramView, (float)k / (float)(kNumPrograms - 1), true);
    }

    void notify(int i) { notify_[(size_t)(i >> 5)].fetch_or(1u << (i & 31), std::memory_order_relaxed); }
    void mirror(int i, float n, bool tell)
    {
        if (std::fabs(getNormalised(i) - n) < 1e-6f) return;
        setNormalised(i, n);
        if (tell) notify(i);
    }
    void tellHost()
    {
        for (int w = 0; w < (int)notify_.size(); ++w)
            for (uint32_t bits = notify_[(size_t)w].exchange(0, std::memory_order_relaxed); bits != 0; bits &= bits - 1)
            {
                const int i = w * 32 + __builtin_ctz(bits);
                trace_.add(mttrace::Automate, i, getNormalised(i), true);
                notifyHostParameterChanged(i);
            }
    }

    SeqStore seq_;
    Engine engine_;
    double sr_ = 44100.0;
    std::array<float, kNumParams> defaults_{};
    std::array<std::string, kNumParams> units_{};
    std::vector<std::array<float, kNumParams>> programValues_;
    std::vector<std::array<int, kSeqSteps>> programSeqs_;
    std::vector<float> scratch_ = std::vector<float>(4096, 0.0f);
    bool built_ = false, skipSameProgram_ = false, inAudio_ = false;
    int sinceLight_ = 0;
    std::atomic<bool> viewDirty_{false}, recStart_{false}, recStop_{false};
    std::atomic<int> mirroring_{0};
    std::array<short, 128> ccParam_{};
    bool ccMoved_ = false, ccSet_ = false;                 // a CC moved a control: the block's settings are read again
    std::array<std::atomic<uint32_t>, (kNumParams + 31) / 32> notify_{};
    mttrace::Trace trace_;
};

}  // namespace

// ---------------------------------------------------------------------------------------------
// Entry point. The framework's dispatcher does everything but: a program is a factory program of the PROGRAM
// parameter (the values it sets are told to the host), and a project's state loads with nothing following until
// it is all in.
// ---------------------------------------------------------------------------------------------
static VstIntPtr envoyDispatcher(AEffect* e, VstInt32 opcode, VstInt32 index, VstIntPtr value, void* ptr, float opt)
{
    Envoy* p = static_cast<Envoy*>(static_cast<mpc::Plugin*>(e->object));
    if (p != nullptr)
    {
        switch (opcode)
        {
            case effSetProgram:
                p->selectProgram((int)value);
                return 0;
            case effGetProgram:
                return p->programIndex();
            case effGetProgramName:
                mpc::copyString(static_cast<char*>(ptr), kVstMaxProgNameLen + 1, p->programNameOf(p->programIndex()));
                return 0;
            case effSetChunk:
            {
                p->beginLoad();
                const VstIntPtr r = mpc::detail::dispatcher(e, opcode, index, value, ptr, opt);
                p->endLoad();
                return r;
            }
            default:
                break;
        }
    }
    return mpc::detail::dispatcher(e, opcode, index, value, ptr, opt);
}

extern "C" MPC_EXPORT AEffect* VSTPluginMain(audioMasterCallback host)
{
    if (host != nullptr && host(nullptr, audioMasterVersion, 0, 0, nullptr, 0.0f) == 0) return nullptr;
    AEffect* e = mpc::detail::createEffect(new Envoy(), host);
    if (e != nullptr) e->dispatcher = &envoyDispatcher;
    return e;
}
