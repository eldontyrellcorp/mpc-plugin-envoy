# Envoy

A monophonic analogue-style synthesizer for Akai MPC standalone hardware (an instrument, VST2, built with the MPC
Plugin SDK). Its panel follows the layout of a recent compact monosynth (the Moog Messenger):
- LFO 1, the two oscillators with their sub, the mixer, the ladder filter, the two envelopes and the output along the
  top;
- the arpeggiator and sequencer's keys, the programmer's sixteen keys, the left-hand controller (keyboard octave,
  hold, glide, LFO 2 and its destinations, the wheels) and the keyboard.

The DSP, the drawings, the lettering and the name are original; no maker's name or logo is on the panel.

![The panel](preview/01_panel.png)
![The oscillators, the mixer and the filter](preview/02_osc_mix.png)
![The sequencer](preview/05_seq.png)

## The sound

- **OSC 1 and 2**: WAVESHAPE goes from a folded triangle (fully left: the deepest fold) to a clean triangle (about
  11 o'clock), a saw (noon), a square (about 1 o'clock), then narrows the pulse to 2 % (fully right).
  - The fold is a triangle raised, offset a little (the even harmonics of a diode-transistor folder), reflected at
    its rails, its corners rounder as it folds deeper.
  - OCTAVE: 32', 16', 8' or 4'. TUNE moves both oscillators by up to a fifth; OSC 2 FREQ detunes OSC 2 by up to a fifth.
- **SUB OSC**: OSC 1 an octave down. SUB WAVE goes from a triangle to a square (about 11 o'clock), then narrows the
  pulse to 2 %.
- **MOD AMOUNT and MOD DESTINATION** (bipolar): OSC 1 frequency-modulates OSC 2 (1 > 2 FM), or the filter envelope moves
  OSC 2's frequency, OSC 2's WAVESHAPE or SUB WAVE. **SYNC 1 > 2** restarts OSC 2 with OSC 1.
- **Band-limited**:
  - every jump and every corner of the triangle, saw and pulse is smoothed at its exact time, including sync restarts
    and a pulse edge moving across the wave;
  - the folds come from tables with a table every half octave, each holding only the harmonics that stay under half
    the voice's rate.

  The voice runs at twice the sample rate and the filter at four times. At 3.7 kHz, every wave aliases at -84 to
  -107 dB.
- **MIXER**: OSC 1, SUB OSC, OSC 2 and NOISE. It is clean at unity.
  - **FB/EXT IN** feeds the mixer's output back into it, so it drives itself into a soft clip and grows thick and gritty.
  - There is no external input on the MPC.
- **FILTER**: a transistor ladder, four saturating stages.
  - **MODE**: 4P LOW PASS (24 dB), 2P LOW PASS (12 dB), BAND PASS (4-pole) or HIGH PASS (2-pole), mixed from its
    poles.
  - **RESONANCE** sings, then self-oscillates in a sine at the top. With KB TRACKING it is in tune with the keys
    (within 0.2 %).
  - As in the classic ladder, the lows fall as RESONANCE rises (-10 dB at 85 %). **RES BASS** keeps them (0.3 dB).
  - **EG AMOUNT** (the filter envelope) is bipolar, as is **OSC 2 > CUTOFF** (audio-rate filter FM).
  - KB TRACKING follows the keys at one octave per octave.
- **ENVELOPES**: two ADSRs (attack 1 ms to 10 s, decay and release 3 ms to 15 s). **MULTI-TRIG**: a new attack for every
  key, else legato keys don't restart them. **F ENV VEL / A ENV VEL**: their height follows velocity. **F ENV LOOP /
  A ENV LOOP**: they cycle like LFOs while a key is held.
- **LFO 1**: RATE 0.05 to 12 Hz (or up to 120 Hz, or 1.2 kHz: SETTINGS), triangle, saw, ramp or square.
  - DEPTH (bipolar) goes to the CUTOFF, OSC 2 FREQ, OSC 1 WAVE or SUB WAVE.
  - **SYNC** turns RATE into a division of the MPC's bar (4/1 to 1/64), in step with its song while it plays.
  - **KB RESET** restarts it with each key.
  - **LFO 1 FADE**: fades it in, or out, over up to 10 s.
- **LFO 2**: a triangle (0.05 to 12 Hz) whose depth is the mod wheel, into PITCH, CUTOFF and/or AMP.
- **GLIDE**: exponential, linear constant rate or linear constant time; LEGATO GLIDE glides only between held keys.
- **The modulation assignments** (MOD, F4), eight sources, each to any knob with a bipolar amount:
  - LFO 1, the keyboard (+100 % follows at one octave per octave), the filter envelope, the amplitude envelope;
  - KB S+H (a new random value for each key), velocity, aftertouch, expression (CC 11).
- **The effects** (EFFECTS, F5): after the voice, four slots with the 38 effect types of Noema (same author), in
  stereo.
  - Each slot has a TYPE, a MIX and two parameters.
  - ROUTING joins them as 1>2>3>4, 1+2>3>4, 1>2 + 3>4 or all four side by side.
  - The types: reverbs, delays on the MPC's tempo, a tape echo, chorus, ensemble, dimension, flanger, phaser, rotary,
    pitch shifters, EQ, compressor, distortions, amp, width, auto pan and gate.

## The arpeggiator and the sequencer

- **PLAY** with DIRECTION **RND** or **PAT** arpeggiates the held keys; **HOLD** (or the sustain pedal) latches them.
  - **ARP PATTERN** (13): up, down, as played, random, leapfrog up/down, inner > outer, outer > inner, pedal tone.
  - **ARP OCT** (10): 2-4 octaves by pattern, by note or at random.
  - **FW/BK** (RECORD, in an arpeggio) plays it forwards and back.
  - **The rhythm**: sixteen steps, on or off (the panel's sixteen keys or the ARP page). A step that's off rests (the
    pattern waits) or skips (its note is left out).
- **PLAY** with DIRECTION **SEQ** plays the 64-step sequence. The key held transposes it (C4 plays it as written).
  - SEQ MODE (SETTINGS): **AT KEY**, it plays while a key is held; **AT PLAY**, as long as PLAY is on.
  - **The SEQ page** (F3 again) shows the sixteen steps of a PAGE (1-16 to 49-64). Each one is a note, a rest or a tie,
    and a Q-Link or a touch changes it. The playing step lights white.
  - **RECORD** (with PLAY off): play keys to fill the steps; REST and TIE take a step. Turning RECORD off sets LENGTH to
    what was played.
  - With PLAY on, a key replaces the playing step.
- **NOTE PROB**: the chance a step plays another of the sequence's notes. **GATE PROB**: the chance a step plays at all.
- **CLOCK DIV** (1/32 to a whole note, with triplets and dots), **GATE LENGTH**, **SWING**.
- The steps follow the MPC's tempo, and its sixteenths while it plays. On SETTINGS, SEQ/ARP CLOCK can switch to the
  TEMPO knob.
- A project keeps its sequence, and each program has its own.

## Pages

| Key | Page | Q-Links (four at a time) |
|---|---|---|
| F1 | PANEL: the whole instrument, every control where it is, the program | the oscillators' shapes, the filter, the filter envelope, the mixer |
| F2 | OSC · MIX: OSC 1 (and the sub), OSC 2 (sync, mod destination), the mixer, the filter (modes, KB TRACKING, RES BASS) | each row |
| F2 again | ENV · LFO: the envelopes (velocity, loop, multi-trig), LFO 1 (waves, sync, KB reset, fade), LFO 2, glide, volume, hold | each row |
| F3 | ARP: pattern, octaves, gate, swing, clock, play and direction, the rhythm | each row |
| F3 again | SEQ: the sixteen steps of a page, length, record, rest, tie, the probabilities | each row of steps |
| F4 | MOD: the eight assignments | two sources a row |
| F4 again | SETTINGS: glide type, legato glide, note priority, LFO 1 range, the envelopes' reset, seq mode, the clock, KB octave, bend, the program | blocks of four |
| F5 | EFFECTS: the four slots, the routing | each slot's type, mix, parameters |

On PANEL:
- touch a light by a stepper (waveshape, destination, octave, mod destination, mode, direction, page) to choose it;
- touch a stepper's key to give it the Q-Link;
- touch the program's window (or BANK or PATCH) to choose a program.

## Programs

102 programs set the whole synth, its sequence and the effects (not the bend, keyboard octave, hold or tempo). The
first 64 were made by hand. The other 38 were matched to a recording of the hardware's factory sounds; see "Matched to
the hardware" below.
- **Classic basses**: ENVOY BASS, CHICAGO BASS (from the manual's walk-through), FAT SAW BASS, ROUND SUB, PICK BASS.
- **Modern basses**: FOLD GROWL, REESE, FM BASS, FEEDBACK BASS.
- **Sub basses**: PURE SUB, SUB PULSE, DROP SUB.
- **Hard leads**: SYNC SCREAMER, FOLD LEAD, FEEDBACK LEAD, SQUARE LEAD.
- **Soft leads**: FLUTE, WHISTLE (the filter alone, self-oscillating), SOFT SAW, HOLLOW LEAD.
- **Arpeggios and sequences**: PLUCK ARP, ACID SEQ, BERLIN SEQ, RANDOM PLUCKS, PEDAL ARP, TRIPLET ARP, SWING SEQ, PROB SEQ.
- **Orchestral**: BRASS, OBOE, CELLO, CLARINET.
- **Keys**: ORGAN, MONO PIANO, CLAV, HARPSICHORD.
- **Pads**: FOLD PAD, SWEEP PAD, DETUNE PAD.
- **Mallets and metal**: FM BELL, MARIMBA, METAL HIT, VIBES.
- **Sweeps**: LOOP SWEEP (the filter envelope looping), RES SWEEP, WAVE SWEEP.
- **Drones**: FOLD DRONE, FEEDBACK DRONE, SUB DRONE.
- **Percussion**: ANALOG KICK, SNARE, HI-HAT, ANALOG TOM, ZAP.
- **Effects**: LASER, SIREN, WIND, S&H BLIPS, RISER.
- **The filter's modes**: RES BASS GROWL, 2-POLE FUNK, BAND PASS TALK, HIGH PASS BUZZ, AUDIO FM FILTER.

- **Matched to the hardware**:
  - basses: PULSE PUNCH, BP BASS, SUB SLIDE, PLUCK SUB, ROUND TRI BASS, GRIT BASS, DIRT BASS, SAW CHORUS BASS,
    FOLD PUNCH, WIDE PULSE BASS, SAW FOLD BASS;
  - leads: CHORUS GLIDE, PULSE GLIDE, HOLLOW VERB, HP LEAD, HALL SAW LEAD, ROOM PULSE LEAD, HIGH FOLD LEAD, PWM LEAD,
    SLOW SAW LEAD, SQUARE ENSEMBLE;
  - arpeggios and plucks: FOLD ARP, DARK PLUCK, FAST FOLD ARP, HIGH PLUCK ARP, HP ARP;
  - brass and keys: FOLD BRASS, PULSE BRASS, HP SAW KEYS, CHORUS KEYS, FOLD KEYS;
  - mallets, pads and drones: SUB MALLET, PULSE SWEEP, HALL SWELL, DEEP DRONE;
  - percussion and effects: FOLD BLIP, DELAY BLIPS, SLOW FX SWELL.

INIT comes last. The programs are levelled to the same loudness: their loudest 100 ms are within 4 dB.

### Matched to the hardware

Each of these 38 started from a few seconds of a recording of the hardware's factory programs. The steps:
1. The recording's notes were transcribed: pitch, timing, legato and velocity.
2. Envoy played those notes while an evolution-strategy search (CMA-ES) changed the settings, until the two
   spectrograms agreed. The settings covered were the waves, octaves, mixer, filter, both envelopes, glide, drive,
   LFO 1, the oscillators' modulation and one effect.

The source has a comment after each, with the recording's segment and how far apart the two still are: a mean of 2 to
11 dB over an 80 dB range. They are as close as Envoy and the search got, not copies:
- the hardware is analogue, and its programs use modulation routings the recording doesn't show;
- the arpeggios and sequences in the recording were played as notes, so these programs don't turn the arpeggiator on;
- of 47 sounds tried, the 9 furthest from the recording were left out (most of them percussion and effects).


## MIDI controllers

Envoy answers MIDI CC messages: the control moves on screen and in the sound, and the MPC's parameter display follows. A
switch takes its position from an equal part of 0 to 127. Where the MIDI specification has a standard number for the
job, Envoy uses it (5 glide, 7 volume, 71 resonance, 74 cutoff, 73/75/72 amp envelope attack/decay/release, 76 and 77 LFO 1 rate and depth, 91, 92, 93 and 95 the four effect mixes); the other controls sit on numbers it leaves undefined or general purpose.

| CC | Control | | CC | Control |
|---|---|---|---|---|
| 2 | FX2 Param 2 | | 77 | LFO1 Depth |
| 3 | Tune | | 80 | F Env Attack |
| 4 | FX3 Param 1 | | 81 | F Env Decay |
| 5 | Glide | | 82 | F Env Sustain |
| 7 | Volume | | 83 | F Env Release |
| 8 | FX3 Param 2 | | 85 | A Env Sustain |
| 9 | OSC1 Wave | | 86 | LFO1 Wave (switch) |
| 10 | FX4 Param 1 | | 87 | LFO1 Dest (switch) |
| 12 | FX4 Param 2 | | 89 | LFO1 Sync (switch) |
| 14 | Sub Wave | | 90 | LFO1 Fade |
| 15 | OSC1 Octave (switch) | | 91 | FX1 Mix |
| 16 | OSC2 Octave (switch) | | 92 | FX2 Mix |
| 17 | OSC2 Freq | | 93 | FX3 Mix |
| 18 | OSC2 Wave | | 95 | FX4 Mix |
| 19 | Mod Amount | | 102 | LFO2 Rate |
| 20 | Mod Dest (switch) | | 103 | LFO2 Pitch (switch) |
| 21 | Sync 1>2 (switch) | | 104 | LFO2 Cutoff (switch) |
| 22 | OSC1 Level | | 105 | LFO2 Amp (switch) |
| 23 | Sub Level | | 106 | Bend Up |
| 24 | OSC2 Level | | 107 | Bend Down |
| 25 | Noise Level | | 108 | Glide Type (switch) |
| 26 | FB/Ext In | | 109 | Legato Glide (switch) |
| 27 | OSC2>Cutoff | | 110 | KB Octave |
| 28 | EG Amount | | 111 | Hold (switch) |
| 29 | KB Tracking (switch) | | 112 | Tempo |
| 30 | Filter Mode (switch) | | 113 | Gate Length |
| 31 | Res Bass (switch) | | 114 | Note Prob |
| 71 | Resonance | | 115 | Gate Prob |
| 72 | A Env Release | | 116 | Swing (switch) |
| 73 | A Env Attack | | 117 | FX1 Param 1 |
| 74 | Cutoff | | 118 | FX1 Param 2 |
| 75 | A Env Decay | | 119 | FX2 Param 1 |
| 76 | LFO1 Rate | | | |

Also, as before: the mod wheel (CC 1), expression (CC 11), sustain (CC 64), pitch bend, aftertouch, program change and all notes off. Controls not in the table (the program, the patch bay's sources and destinations, the effects' types, the
sequencer's buttons) are for the MPC's own automation.

## Differences from the hardware

- The MPC is the clock: TEMPO is used only when SEQ/ARP CLOCK is TEMPO.
- There is no external input (FB/EXT IN is always the mixer's feedback), and no MIDI channel or MIDI routing settings.
- Each modulation source has its destination and amount on the MOD page, rather than being assigned by holding a key
  and turning a knob.
- NOTE PROB and GATE PROB apply to every step, not to chosen ones.
- NOTE PROB draws from the sequence's own notes (the hardware has a NOTE POOL you fill).
- A step holds a note, a rest or a tie; parameters recorded on steps are not there.
- The sequence's transposition is from C4 (the hardware's C5). The pitch wheel's default is 2 semitones (the
  hardware's 7).
- The panel's PANEL, SETTINGS, SAVE, SEQ and ARP keys do nothing (the pages have their functions); BANK and PATCH choose
  the program.

## Building and testing

```
python3 tools/build.py      # the native build, the parameter check, the skin, the MPC builds, the validator
sh tests/run.sh             # every program, tuning, aliasing, the ladder, the envelopes, the LFOs, the arpeggiator, the sequencer
```

- `tools/make_skin.py` draws the pages.
- `tests/params.lock` keeps the parameters' numbers: new parameters go at the end.
- `build/tests/plugin_test build/native/envoy.so --levels > src/program_levels.h` levels the programs again.

## Changes

**1.1.0**
- MIDI CC control: 65 controllers move the panel's knobs and switches, with the standard numbers where the MIDI specification has one. The screen and the MPC's parameter display follow. See "MIDI controllers".
- A CC that arrives in the middle of an audio buffer takes effect at once, not at the next buffer.
- The parameters are unchanged (same numbers): projects saved with earlier versions load as they were.

Earlier versions: see the GitHub releases.

## Licence

GPL-3.0-only. Copyright (C) 2026 Stephane Schmitz. `src/fx.h` comes from Noema and `src/fx_blocks.h` from Rack-95
(same author, same licence).
