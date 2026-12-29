// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Stephane Schmitz
//
// Envoy through the VST2 interface the MPC uses:
//   plugin_test build/native/envoy.so [--wav-dir DIR]   the checks (DIR: every program's test phrase as WAVs)
//   plugin_test build/native/envoy.so --levels          prints src/program_levels.h (each program's VOLUME)
//   plugin_test build/native/envoy.so --report          each program's level and peak
// every program (finite, sounds, no clipping, about as loud as the others), tuning, octaves and bend, the
// oscillators' aliasing for every wave (the folds too), sync, the ladder filter (self-oscillation in tune, its modes,
// RES BASS), mixer feedback, the envelopes (loops, velocity), legato and multi-trig, glide, the LFOs (free, on the
// MPC's tempo, fade), the modulation assignments, the arpeggiator (patterns, octaves, rhythm, swing, the MPC's
// beat), the sequencer (playing, transposing, recording, its page of steps, a project keeps it), the 38 effects and
// their routings, a project's state, 48 kHz, the cost.
#include "mpc_vst2_abi.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <string>
#include <vector>

typedef AEffect* (*Entry)(audioMasterCallback);
static Entry entry;
static int fails = 0;
static double hostRate = 44100;
static std::vector<int> automated;
static int displayUpdates = 0;
// the host's transport
static bool tPlaying = false;
static double tPpq = 0, tBpm = 120;

static VstIntPtr host(AEffect*, VstInt32 op, VstInt32 index, VstIntPtr, void*, float)
{
    static VstTimeInfo ti;
    if (op == audioMasterVersion) return 2400;
    if (op == audioMasterUpdateDisplay) displayUpdates++;
    if (op == audioMasterAutomate) automated.push_back(index);
    if (op == audioMasterGetTime)
    {
        std::memset(&ti, 0, sizeof ti);
        ti.sampleRate = hostRate;
        ti.tempo = tBpm;
        ti.ppqPos = tPpq;
        ti.flags = kVstTempoValid | kVstPpqPosValid | (tPlaying ? kVstTransportPlaying : 0);
        return (VstIntPtr)&ti;
    }
    return 0;
}
static void check(bool ok, const std::string& what)
{
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok) fails++;
}
static std::string fmt(const char* f, double a, double b = 0, double c = 0)
{
    char s[256];
    std::snprintf(s, sizeof s, f, a, b, c);
    return s;
}

struct Note { double at; int status, d1, d2; };

struct Plug
{
    AEffect* e = nullptr;
    double rate;
    explicit Plug(double r = 44100) : rate(r)
    {
        hostRate = r;
        e = entry(host);
        e->dispatcher(e, effOpen, 0, 0, nullptr, 0);
        e->dispatcher(e, effSetSampleRate, 0, 0, nullptr, (float)r);
        e->dispatcher(e, effSetBlockSize, 0, 256, nullptr, 0);
        e->dispatcher(e, effMainsChanged, 0, 1, nullptr, 0);
    }
    ~Plug()
    {
        e->dispatcher(e, effMainsChanged, 0, 0, nullptr, 0);
        e->dispatcher(e, effClose, 0, 0, nullptr, 0);
    }
    std::string name(int i) const { char b[128] = {0}; e->dispatcher(e, effGetParamName, i, 0, b, 0); return b; }
    std::string disp(int i) const { char b[128] = {0}; e->dispatcher(e, effGetParamDisplay, i, 0, b, 0); return b; }
    int find(const char* n) const
    {
        for (int i = 0; i < e->numParams; i++) if (name(i) == n) return i;
        std::printf("FAIL  no parameter %s\n", n);
        fails++;
        return 0;
    }
    float get(int i) const { return e->getParameter(e, i); }
    float get(const char* n) const { return get(find(n)); }
    void set(int i, float v) { e->setParameter(e, i, v); }
    void set(const char* n, float v) { set(find(n), v); }
    void pick(const char* n, int k, int of) { set(n, ((float)k + 0.5f) / (float)of); }
    void pct(const char* n, float p) { set(n, p / 100.0f); }               // a 0..100 % knob
    void bip(const char* n, float p) { set(n, (p + 100.0f) / 200.0f); }    // a -100..100 % knob
    void logv(const char* n, float v, float lo, float hi) { set(n, std::log(v / lo) / std::log(hi / lo)); }
    void program(int i) { e->dispatcher(e, effSetProgram, 0, i, nullptr, 0); }
    int programNow() const { return (int)e->dispatcher(e, effGetProgram, 0, 0, nullptr, 0); }
    std::string programName(int i) const { char b[64] = {0}; e->dispatcher(e, effGetProgramNameIndexed, i, 0, b, 0); return b; }
    int prog(const char* n) const
    {
        for (int i = 0; i < e->numPrograms; i++) if (programName(i) == n) return i;
        std::printf("FAIL  no program %s\n", n);
        fails++;
        return 0;
    }

    // seconds of sound (the left output), with the MIDI events at their times; the transport moves while playing
    std::vector<float> right;                       // the last render's right output
    std::vector<float> render(std::vector<Note> ev, double seconds, double* cost = nullptr)
    {
        std::sort(ev.begin(), ev.end(), [](const Note& a, const Note& b) { return a.at < b.at; });
        const size_t n = (size_t)(seconds * rate);
        std::vector<float> out(n);
        right.assign(n, 0.0f);
        float L[256], R[256];
        float* io[2] = {L, R};
        size_t k = 0;
        const auto t0 = std::chrono::steady_clock::now();
        for (size_t pos = 0; pos < n; pos += 256)
        {
            const size_t len = std::min<size_t>(256, n - pos);
            std::vector<VstMidiEvent> mes;
            // (an event at the very end, or after it, comes in the last block: a note-off is never lost)
            while (k < ev.size() && ((size_t)(ev[k].at * rate) < pos + len || pos + len >= n))
            {
                VstMidiEvent m;
                std::memset(&m, 0, sizeof m);
                m.type = kVstMidiType;
                m.byteSize = sizeof m;
                m.deltaFrames = (VstInt32)std::min<long>((long)len - 1, std::max<long>(0, (long)(ev[k].at * rate) - (long)pos));
                m.midiData[0] = (char)ev[k].status;
                m.midiData[1] = (char)ev[k].d1;
                m.midiData[2] = (char)ev[k].d2;
                mes.push_back(m);
                ++k;
            }
            if (!mes.empty())
            {
                std::vector<char> store(sizeof(VstEvents) + sizeof(VstEvent*) * mes.size());
                VstEvents* evs = reinterpret_cast<VstEvents*>(store.data());
                evs->numEvents = (VstInt32)mes.size();
                for (size_t i = 0; i < mes.size(); ++i) evs->events[i] = reinterpret_cast<VstEvent*>(&mes[i]);
                e->dispatcher(e, effProcessEvents, 0, 0, evs, 0);
            }
            std::memset(L, 0, sizeof L);
            std::memset(R, 0, sizeof R);
            e->processReplacing(e, io, io, (VstInt32)len);
            if (tPlaying) tPpq += tBpm / 60.0 * (double)len / rate;
            std::memcpy(&out[pos], L, sizeof(float) * len);
            std::memcpy(&right[pos], R, sizeof(float) * len);
        }
        if (cost) *cost = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() / seconds;
        return out;
    }
    std::vector<float> quiet(double seconds) { return render({}, seconds); }
};

// ------------------------------------------------------------------------------------------------- measures
static double peak(const std::vector<float>& x, size_t a = 0, size_t b = 0)
{
    if (b == 0 || b > x.size()) b = x.size();
    double p = 0;
    for (size_t i = a; i < b; ++i) p = std::max(p, (double)std::fabs(x[i]));
    return p;
}
static double rms(const std::vector<float>& x, size_t a = 0, size_t b = 0)
{
    if (b == 0 || b > x.size()) b = x.size();
    double s = 0;
    for (size_t i = a; i < b; ++i) s += (double)x[i] * x[i];
    return b > a ? std::sqrt(s / (double)(b - a)) : 0.0;
}
static double db(double v) { return 20.0 * std::log10(std::max(v, 1e-12)); }
static bool finite(const std::vector<float>& x)
{
    for (float v : x) if (!std::isfinite(v)) return false;
    return true;
}
// onsets: where a 3 ms frame's level jumps over three times the loudest of the 30 ms before it (times in seconds)
static std::vector<double> onsets(const std::vector<float>& x, double rate, double thresh = 0.01)
{
    std::vector<double> t;
    const size_t w = (size_t)(0.003 * rate);
    std::vector<double> lv;
    for (size_t i = 0; i + w <= x.size(); i += w) lv.push_back(rms(x, i, i + w));
    size_t last = 0;
    bool first = true;
    for (size_t f = 0; f < lv.size(); ++f)
    {
        double before = 0;
        for (size_t g = f >= 10 ? f - 10 : 0; g < f; ++g) before = std::max(before, lv[g]);
        if (lv[f] > thresh && lv[f] > 3.0 * before && (first || f - last > 10))
        {
            const size_t i = f * w;
            const double p = peak(x, i, i + 2 * w);
            size_t j = f > 0 ? i - w : i;
            while (j < i + 2 * w && std::fabs(x[j]) < 0.1 * p) ++j;
            t.push_back((double)j / rate);
            last = f;
            first = false;
        }
    }
    return t;
}
// the main frequency between a and b seconds (an FFT's highest bin, refined by its neighbours)
static double mainFreq(const std::vector<float>& x, double rate, double a, double b, double lo = 20, double hi = 8000)
{
    size_t i0 = (size_t)(a * rate), n = 1;
    while (n * 2 <= (size_t)((b - a) * rate)) n *= 2;
    std::vector<std::complex<double>> f(n);
    for (size_t i = 0; i < n; ++i)
    {
        const double w = 0.5 - 0.5 * std::cos(2 * M_PI * i / (n - 1));
        f[i] = i0 + i < x.size() ? x[i0 + i] * w : 0.0;
    }
    for (size_t j = 1, k = 0; j < n; ++j)
    {
        size_t bit = n >> 1;
        for (; k & bit; bit >>= 1) k ^= bit;
        k ^= bit;
        if (j < k) std::swap(f[j], f[k]);
    }
    for (size_t len = 2; len <= n; len <<= 1)
    {
        const std::complex<double> wl = std::polar(1.0, -2 * M_PI / (double)len);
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
    size_t best = 1;
    double bm = 0;
    for (size_t k = 1; k < n / 2 - 1; ++k)
    {
        const double fr = (double)k * rate / (double)n;
        if (fr < lo || fr > hi) continue;
        const double m = std::abs(f[k]);
        if (m > bm) { bm = m; best = k; }
    }
    const double a1 = std::abs(f[best - 1]), a2 = std::abs(f[best]), a3 = std::abs(f[best + 1]);
    const double d = 0.5 * (a1 - a3) / (a1 - 2 * a2 + a3);
    return ((double)best + d) * rate / (double)n;
}
// the spectrum's power (in dB) of the strongest bin under upTo (16 kHz: the band where an alias is heard) that is
// not within 1 % of a harmonic of f0, against the strongest bin, over [a, b] seconds
static double inharmonic(const std::vector<float>& x, double rate, double a, double b, double f0, double upTo = 16000.0)
{
    size_t i0 = (size_t)(a * rate), n = 1;
    while (n * 2 <= (size_t)((b - a) * rate)) n *= 2;
    std::vector<std::complex<double>> f(n);
    for (size_t i = 0; i < n; ++i)
    {
        // a Blackman-Harris window: its sidelobes stay under -92 dB
        const double t = 2 * M_PI * i / (n - 1);
        const double w = 0.35875 - 0.48829 * std::cos(t) + 0.14128 * std::cos(2 * t) - 0.01168 * std::cos(3 * t);
        f[i] = i0 + i < x.size() ? x[i0 + i] * w : 0.0;
    }
    for (size_t j = 1, k = 0; j < n; ++j)
    {
        size_t bit = n >> 1;
        for (; k & bit; bit >>= 1) k ^= bit;
        k ^= bit;
        if (j < k) std::swap(f[j], f[k]);
    }
    for (size_t len = 2; len <= n; len <<= 1)
    {
        const std::complex<double> wl = std::polar(1.0, -2 * M_PI / (double)len);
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
    double top = 0, worst = 0;
    for (size_t k = 2; k < n / 2; ++k)
    {
        const double fr = (double)k * rate / (double)n, m = std::abs(f[k]);
        top = std::max(top, m);
        const double h = fr / f0, near = std::fabs(h - std::round(h)) * f0;
        if (near > std::max(0.01 * fr, 6.0 * rate / (double)n) && fr > 30 && fr < upTo) worst = std::max(worst, m);
    }
    return db(worst / top);
}
// how long until the sound stays under -40 dB of its peak (seconds after a)
static double decayTo(const std::vector<float>& x, double rate, double a, double b, double belowDb = 40)
{
    const size_t i0 = (size_t)(a * rate), i1 = std::min(x.size(), (size_t)(b * rate));
    const double p = peak(x, i0, i1), th = p * std::pow(10.0, -belowDb / 20.0);
    size_t last = i0;
    for (size_t i = i0; i < i1; ++i) if (std::fabs(x[i]) > th) last = i;
    return (double)(last - i0) / rate;
}

static void writeWav(const std::string& path, const std::vector<float>& x, double rate)
{
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return;
    const uint32_t n = (uint32_t)x.size(), bytes = n * 2, sr = (uint32_t)rate, br = sr * 2, sz = 36 + bytes;
    const uint16_t one = 1, bits = 16, align = 2;
    const uint32_t sixteen = 16;
    std::fwrite("RIFF", 1, 4, f); std::fwrite(&sz, 4, 1, f); std::fwrite("WAVEfmt ", 1, 8, f);
    std::fwrite(&sixteen, 4, 1, f); std::fwrite(&one, 2, 1, f); std::fwrite(&one, 2, 1, f);
    std::fwrite(&sr, 4, 1, f); std::fwrite(&br, 4, 1, f); std::fwrite(&align, 2, 1, f); std::fwrite(&bits, 2, 1, f);
    std::fwrite("data", 1, 4, f); std::fwrite(&bytes, 4, 1, f);
    for (float v : x) { const int16_t s = (int16_t)std::max(-32767.0f, std::min(32767.0f, v * 32767.0f)); std::fwrite(&s, 2, 1, f); }
    std::fclose(f);
}

static const int kChordNotes[4] = {48, 52, 55, 60};
// a program's test phrase: a chord for 2 s (a mono program plays its last note), then 2.5 s to ring out
static std::vector<float> phrase(Plug& p, int prog, float volume = -1.0f)
{
    p.program(prog);
    if (volume >= 0) p.set(p.find("Volume"), volume);
    p.e->dispatcher(p.e, effMainsChanged, 0, 0, nullptr, 0);
    p.e->dispatcher(p.e, effMainsChanged, 0, 1, nullptr, 0);
    std::vector<Note> ev;
    for (int k = 0; k < 4; ++k) { ev.push_back({0.002 * k, 0x90, kChordNotes[k], 100}); ev.push_back({2.0, 0x80, kChordNotes[k], 0}); }
    return p.render(ev, 4.5);
}
// a program's level: the loudest 100 ms (RMS) of its first 2 s
static double level(const std::vector<float>& x, double rate)
{
    double m = 0;
    const size_t w = (size_t)(0.1 * rate);
    for (size_t i = 0; i + w <= (size_t)(2.0 * rate) && i + w <= x.size(); i += w / 2) m = std::max(m, rms(x, i, i + w));
    return m;
}
static std::vector<Note> note(int n, double len, int vel = 100) { return {{0.0, 0x90, n, vel}, {len, 0x80, n, 0}}; }
// the plain INIT sound for a measurement: OSC 1 alone, the filter open, no envelope on it
static void plain(Plug& p, float wave)
{
    p.program(p.prog("INIT"));
    p.pct("OSC1 Wave", wave);
    p.pct("OSC1 Level", 85);
    p.pct("Cutoff", 100);
    p.pct("Resonance", 0);
    p.bip("EG Amount", 0);
    p.pct("Volume", 50);
}
// a knob's position for a value on a log law
static float lawPos(float v, float lo, float hi) { return 100.0f * std::log(v / lo) / std::log(hi / lo); }
// the pitch of each 125 ms step (a sixteenth at 120 BPM) from t0 on
static std::vector<double> stepPitches(const std::vector<float>& x, double rate, double t0, int n, double len = 0.125)
{
    std::vector<double> f;
    for (int k = 0; k < n; ++k) f.push_back(mainFreq(x, rate, t0 + k * len + 0.01, t0 + k * len + len * 0.8, 40, 4000));
    return f;
}
// a tone's amplitude at f between a and b seconds (a windowed single-bin transform)
static double tone(const std::vector<float>& x, double rate, double a, double b, double f)
{
    std::complex<double> acc = 0;
    const size_t i0 = (size_t)(a * rate), i1 = std::min(x.size(), (size_t)(b * rate));
    for (size_t i = i0; i < i1; ++i)
    {
        const double w = 0.5 - 0.5 * std::cos(2 * M_PI * (double)(i - i0) / (double)(i1 - i0));
        acc += (double)x[i] * w * std::polar(1.0, -2 * M_PI * f * (double)i / rate);
    }
    return std::abs(acc) / (double)(i1 - i0);
}
// the period of a sound's loudness (5 ms frames, the autocorrelation's highest peak from 0.1 to 0.6 s)
static double envPeriod(const std::vector<float>& x, double rate, double a, double b)
{
    std::vector<double> e;
    const size_t w = (size_t)(0.005 * rate);
    for (size_t i = (size_t)(a * rate); i + w <= (size_t)(b * rate) && i + w <= x.size(); i += w) e.push_back(rms(x, i, i + w));
    double mean = 0;
    for (double v : e) mean += v;
    mean /= (double)std::max<size_t>(1, e.size());
    for (double& v : e) v -= mean;
    std::vector<double> ac(121, 0.0);
    double best = 0;
    for (size_t l = 20; l <= 120 && l < e.size(); ++l)
    {
        for (size_t i = 0; i + l < e.size(); ++i) ac[l] += e[i] * e[i + l];
        ac[l] /= (double)(e.size() - l);
        best = std::max(best, ac[l]);
    }
    // the first peak nearly as high as the highest (the period, not a multiple of it)
    for (size_t l = 21; l < 120; ++l)
        if (ac[l] >= 0.8 * best && ac[l] >= ac[l - 1] && ac[l] >= ac[l + 1]) return (double)l * 0.005;
    return 0.0;
}
static double midiHz(double n) { return 440.0 * std::pow(2.0, (n - 69.0) / 12.0); }
static bool near(double f, double n, double cents = 30) { return std::fabs(1200.0 * std::log2(f / midiHz(n))) < cents; }

int main(int argc, char** argv)
{
    if (argc < 2) { std::fprintf(stderr, "usage: plugin_test envoy.so [--wav-dir DIR | --levels | --report]\n"); return 2; }
    void* h = dlopen(argv[1], RTLD_NOW);
    if (!h) { std::fprintf(stderr, "%s\n", dlerror()); return 2; }
    entry = (Entry)dlsym(h, "VSTPluginMain");
    if (!entry) entry = (Entry)dlsym(h, "main");
    const std::string mode = argc > 2 ? argv[2] : "";
    const std::string wavDir = (mode == "--wav-dir" && argc > 3) ? argv[3] : "";

    // ---------------------------------------------------------------- every program
    {
        Plug p;
        const int np = p.e->numPrograms;
        if (mode == "--levels" || mode == "--report")
        {
            std::vector<float> vols;
            for (int i = 0; i < np; ++i)
            {
                auto x = phrase(p, i, 0.6f);
                const double r = level(x, p.rate), pk = std::max(peak(x), peak(p.right));
                if (mode == "--report") { std::printf("%-16s rms %6.1f dB  peak %6.1f dB\n", p.programName(i).c_str(), db(r), db(pk)); continue; }
                // VOLUME (squared in the output) for a level of -16 dBFS, the peak under -3 dBFS
                double g = std::pow(10.0, (-16.0 - db(r)) / 20.0);
                g = std::min(g, std::pow(10.0, (-3.0 - db(pk)) / 20.0));
                vols.push_back((float)std::max(15.0, std::min(100.0, 60.0 * std::sqrt(g))));
            }
            if (mode == "--levels")
            {
                std::printf("// generated by: build/tests/plugin_test build/native/envoy.so --levels  (each program's VOLUME; -1: the program's own)\n");
                std::printf("#pragma once\nstatic const float kProgramVolume[] = {");
                for (size_t i = 0; i < vols.size(); ++i) std::printf("%s%.1ff", i ? ", " : "", vols[i]);
                std::printf("};\n");
            }
            return 0;
        }
        check(np >= 50, fmt("%.0f programs", np));
        double loudest = -200, softest = 200;
        std::string ln, sn;
        for (int i = 0; i < np; ++i)
        {
            const std::string nm = p.programName(i);
            auto x = phrase(p, i);
            if (!wavDir.empty()) writeWav(wavDir + "/" + nm + ".wav", x, p.rate);
            const double r = db(level(x, p.rate)), pk = db(std::max(peak(x), peak(p.right)));
            check(finite(x) && finite(p.right) && r > -30 && pk < -0.3, fmt("program %.0f ", i) + nm + fmt(": %.1f dB (loudest 100 ms), %.1f dB peak", r, pk));
            if (r > loudest) { loudest = r; ln = nm; }
            if (r < softest) { softest = r; sn = nm; }
        }
        check(loudest - softest < 10.0, fmt("the programs within 10 dB of each other (%.1f dB): ", loudest - softest) + ln + " / " + sn);
    }

    // ---------------------------------------------------------------- tuning, octaves, bend
    {
        Plug p;
        plain(p, 50);
        auto x = p.render(note(69, 1.0), 1.1);
        const double a4 = mainFreq(x, p.rate, 0.2, 0.9);
        check(std::fabs(a4 - 440.0) < 1.5, fmt("8': A4 at %.2f Hz", a4));
        const struct { int k; double hz; const char* n; } octs[] = {{0, 110.0, "32'"}, {1, 220.0, "16'"}, {3, 880.0, "4'"}};
        for (const auto& o : octs)
        {
            p.pick("OSC1 Octave", o.k, 4);
            x = p.render(note(69, 1.0), 1.1);
            const double f = mainFreq(x, p.rate, 0.2, 0.9);
            check(std::fabs(f / o.hz - 1.0) < 0.004, std::string(o.n) + fmt(": %.2f Hz", f));
        }
        p.pick("OSC1 Octave", 2, 4);
        p.bip("Tune", 100);
        x = p.render(note(69, 1.0), 1.1);
        const double f7 = mainFreq(x, p.rate, 0.2, 0.9);
        check(std::fabs(f7 - midiHz(76)) < 2.0, fmt("TUNE full: up a fifth (%.1f Hz)", f7));
        p.bip("Tune", 0);
        p.pct("OSC1 Level", 0);
        p.pct("OSC2 Level", 85);
        p.bip("OSC2 Freq", -100);
        x = p.render(note(69, 1.0), 1.1);
        const double f2 = mainFreq(x, p.rate, 0.2, 0.9);
        check(std::fabs(f2 - midiHz(62)) < 1.5, fmt("OSC2 FREQ down full: a fifth down (%.1f Hz)", f2));
        plain(p, 50);
        p.pick("Bend Up", 7, 25);
        p.pick("Bend Down", 12, 25);
        x = p.render({{0.0, 0xE0, 127, 127}, {0.0, 0x90, 69, 100}, {1.0, 0x80, 69, 0}, {1.0, 0xE0, 0, 64}}, 1.1);
        const double bu = mainFreq(x, p.rate, 0.2, 0.9);
        x = p.render({{0.0, 0xE0, 0, 0}, {0.0, 0x90, 69, 100}, {1.0, 0x80, 69, 0}, {1.0, 0xE0, 0, 64}}, 1.1);
        const double bd = mainFreq(x, p.rate, 0.2, 0.9);
        check(near(bu, 76, 15) && near(bd, 57, 15), fmt("bend: up 7 (%.1f Hz), down 12 (%.1f Hz)", bu, bd));
        p.pick("KB Octave", 3, 5);
        x = p.render(note(69, 1.0), 1.1);
        check(std::fabs(mainFreq(x, p.rate, 0.2, 0.9) - 880.0) < 3.0, "KB OCTAVE +1: an octave up");
    }

    // ---------------------------------------------------------------- the oscillators' aliasing, sync
    {
        Plug p;
        const double f0 = midiHz(106);                                            // 3729 Hz
        const struct { const char* name; float wave; } shapes[] = {
            {"the triangle", 40}, {"a saw", 50}, {"a square", 60}, {"a narrow pulse", 95}, {"tri/saw half-way", 45},
            {"saw/square half-way", 55}, {"a light fold", 32}, {"a half fold", 20}, {"the deepest fold", 0}};
        for (const auto& s : shapes)
        {
            plain(p, s.wave);
            auto x = p.render(note(106, 1.0), 1.0);
            const double al = inharmonic(x, p.rate, 0.2, 0.9, f0);
            check(al < -80, std::string(s.name) + fmt(" at 3.7 kHz: aliasing at %.1f dB", al));
        }
        // the folds at a low note too (the tables' octaves)
        plain(p, 5);
        auto x = p.render(note(40, 1.0), 1.0);
        const double lf = inharmonic(x, p.rate, 0.2, 0.9, midiHz(40));
        check(lf < -80, fmt("a deep fold at 82 Hz: aliasing at %.1f dB", lf));
        // the sub: an octave under OSC 1, its narrow pulse clean
        plain(p, 50);
        p.pct("OSC1 Level", 0);
        p.pct("Sub Level", 85);
        p.pct("Sub Wave", 40);
        x = p.render(note(69, 1.0), 1.0);
        const double sf = mainFreq(x, p.rate, 0.2, 0.9);
        p.pct("Sub Wave", 95);
        x = p.render(note(94, 1.0), 1.0);
        const double sa = inharmonic(x, p.rate, 0.2, 0.9, midiHz(82));
        check(sa < -80 && std::fabs(sf / 220.0 - 1.0) < 0.004, fmt("SUB OSC: an octave down (%.1f Hz), its narrow pulse clean (aliasing %.1f dB)", sf, sa));
        // OSC 2 synced to OSC 1: on OSC 1's harmonics
        plain(p, 50);
        p.pct("OSC1 Level", 0);
        p.pct("OSC2 Level", 85);
        p.pick("Sync 1>2", 1, 2);
        p.bip("OSC2 Freq", 60);
        x = p.render(note(81, 1.0), 1.0);
        const double sy = inharmonic(x, p.rate, 0.2, 0.9, 880.0);
        check(sy < -55, fmt("OSC 2 synced: on OSC 1's harmonics (others at %.1f dB)", sy));
        // WAVESHAPE turning through the folds while a note plays: smooth (no click)
        plain(p, 0);
        p.pct("LFO1 Rate", lawPos(0.5f, 0.05f, 12.0f));
        p.pick("LFO1 Dest", 2, 4);
        p.bip("LFO1 Depth", 100);
        x = p.render(note(57, 1.0), 1.0);
        const double sw = inharmonic(x, p.rate, 0.2, 0.9, 220.0, 12000.0);
        check(finite(x) && peak(x) > 0.05 && sw < -40, fmt("LFO 1 sweeping OSC 1's WAVESHAPE through the folds: on the harmonics (others %.1f dB)", sw));
    }

    // ---------------------------------------------------------------- the ladder filter
    {
        // its saturation (at four times the rate) adds no aliasing: OSC 1 at full, a saw, a pulse, a fold at 880 Hz
        {
            Plug q;
            double worst = -200;
            for (float w : {50.0f, 95.0f, 0.0f})
            {
                plain(q, w);
                q.pct("OSC1 Level", 100);
                auto y = q.render(note(81, 1.0), 1.0);
                worst = std::max(worst, inharmonic(y, q.rate, 0.2, 0.9, 880.0));
            }
            check(worst < -90, fmt("OSC 1 at full into the ladder (saw, pulse, fold at 880 Hz): aliasing at most %.1f dB", worst));
        }
        Plug p;
        p.program(p.prog("WHISTLE"));
        for (int k = 1; k <= 4; ++k) p.pick(("FX" + std::to_string(k) + " Type").c_str(), 0, 39);
        auto x = p.render(note(69, 1.5), 1.6);
        const double w1 = mainFreq(x, p.rate, 0.4, 1.4);
        x = p.render(note(57, 1.5), 1.6);
        const double w2 = mainFreq(x, p.rate, 0.4, 1.4);
        check(std::fabs(w1 / 440.0 - 1.0) < 0.03 && std::fabs(w2 / 220.0 - 1.0) < 0.03,
              fmt("RESONANCE full: the filter sings, in tune with KB TRACKING: %.1f Hz (440), %.1f Hz (220)", w1, w2));
        check(peak(x) < 0.99, "self-oscillation stays under the full scale");
        // the modes: a 65 Hz saw through 2 kHz, RESONANCE 50
        plain(p, 50);
        p.pct("Cutoff", lawPos(2000.0f, 20.0f, 20000.0f));
        p.pct("Resonance", 60);
        std::vector<float> outs[4];
        double strongest[4];
        for (int m = 0; m < 4; ++m)
        {
            p.pick("Filter Mode", m, 4);
            outs[m] = p.render(note(36, 1.0), 1.0);
            strongest[m] = mainFreq(outs[m], p.rate, 0.2, 0.9, 20, 20000);
        }
        check(strongest[0] < 200 && strongest[1] < 200 && strongest[2] > 1000 && strongest[2] < 4000 && strongest[3] > 1000,
              fmt("4P LP's strongest at %.0f Hz, BP's at %.0f Hz, HP's at %.0f Hz", strongest[0], strongest[2], strongest[3]));
        // 2-pole is brighter than 4-pole above the cutoff (the 8th harmonic of a 65 Hz saw through 200 Hz)
        p.pct("Resonance", 0);
        p.pct("Cutoff", lawPos(200.0f, 20.0f, 20000.0f));
        p.pick("Filter Mode", 0, 4);
        auto lp4 = p.render(note(36, 1.0), 1.0);
        p.pick("Filter Mode", 1, 4);
        auto lp2 = p.render(note(36, 1.0), 1.0);
        // (the 8th harmonic, 523 Hz, against the fundamental)
        const double b4 = tone(lp4, p.rate, 0.2, 0.9, 8 * midiHz(36)) / tone(lp4, p.rate, 0.2, 0.9, midiHz(36));
        const double b2 = tone(lp2, p.rate, 0.2, 0.9, 8 * midiHz(36)) / tone(lp2, p.rate, 0.2, 0.9, midiHz(36));
        check(db(b2 / b4) > 8.0, fmt("2P LP falls less steeply than 4P LP (the 8th harmonic %.1f dB louder)", db(b2 / b4)));
        // RES BASS: the classic ladder loses its lows as RESONANCE rises; RES BASS keeps them
        plain(p, 50);
        p.pct("Cutoff", lawPos(800.0f, 20.0f, 20000.0f));
        auto low = [&](float res, int rb) {
            p.pct("Resonance", res);
            p.pick("Res Bass", rb, 2);
            auto y = p.render(note(33, 1.0), 1.0);                                // 55 Hz
            return rms(y, (size_t)(0.3 * p.rate), (size_t)(0.9 * p.rate));
        };
        const double r0 = low(0, 0), r1 = low(85, 0), r2 = low(85, 1);
        check(db(r1 / r0) < -6.0 && db(r2 / r0) > -4.0,
              fmt("RESONANCE 85: the lows %.1f dB; with RES BASS %.1f dB", db(r1 / r0), db(r2 / r0)));
        // mixer feedback: finite, bounded, denser
        plain(p, 50);
        p.pct("FB/Ext In", 100);
        p.pct("Sub Level", 100);
        p.pct("OSC2 Level", 100);
        p.pct("Volume", 100);
        x = p.render(note(36, 1.0), 1.0);
        check(finite(x) && peak(x) <= 1.0f && peak(x) > 0.2, fmt("FB/EXT IN full with three oscillators: bounded (%.1f dB)", db(peak(x))));
        // OSC 2 into the cutoff at audio rate
        plain(p, 50);
        p.pct("Cutoff", 40);
        p.pct("OSC2>Cutoff", 100);
        x = p.render(note(48, 1.0), 1.0);
        check(finite(x) && peak(x) > 0.02, "OSC2 > CUTOFF (audio-rate filter FM): sounds");
    }

    // ---------------------------------------------------------------- envelopes, legato, glide
    {
        Plug p;
        plain(p, 50);
        p.pct("A Env Release", lawPos(0.5f, 0.003f, 15.0f));
        auto x = p.render(note(60, 0.5), 2.0);
        const double rel = decayTo(x, p.rate, 0.45, 2.0, 40);
        check(rel > 0.4 && rel < 0.75, fmt("A ENV RELEASE 0.5 s: 40 dB down after %.2f s", rel));
        p.pct("A Env Attack", lawPos(0.3f, 0.001f, 10.0f));
        x = p.render(note(60, 1.0), 1.0);
        const double a0 = rms(x, 0, (size_t)(0.05 * p.rate)), a1 = rms(x, (size_t)(0.4 * p.rate), (size_t)(0.5 * p.rate));
        check(a0 < 0.5 * a1, fmt("A ENV ATTACK 0.3 s: it rises (%.3f, then %.3f)", a0, a1));
        // A ENV LOOP: the amplitude pulses while the key is held
        plain(p, 50);
        p.pct("A Env Attack", lawPos(0.01f, 0.001f, 10.0f));
        p.pct("A Env Decay", lawPos(0.1f, 0.003f, 15.0f));
        p.pct("A Env Sustain", 0);
        p.pct("A Env Release", lawPos(0.1f, 0.003f, 15.0f));
        p.pick("A Env Loop", 1, 2);
        x = p.render(note(60, 2.0), 2.0);
        auto on = onsets(x, p.rate);
        check(on.size() >= 6, fmt("A ENV LOOP: %.0f attacks in 2 s while the key is held", (double)on.size()));
        // legato (no new attack) and MULTI-TRIG
        plain(p, 50);
        p.pct("A Env Decay", lawPos(0.1f, 0.003f, 15.0f));
        p.pct("A Env Sustain", 20);
        std::vector<Note> leg = {{0.0, 0x90, 60, 100}, {0.5, 0x90, 64, 100}, {1.0, 0x80, 60, 0}, {1.0, 0x80, 64, 0}};
        x = p.render(leg, 1.1);
        const double legRise = rms(x, (size_t)(0.505 * p.rate), (size_t)(0.525 * p.rate)) / rms(x, (size_t)(0.44 * p.rate), (size_t)(0.48 * p.rate));
        p.pick("Multi-Trig", 1, 2);
        x = p.render(leg, 1.1);
        const double mtRise = rms(x, (size_t)(0.505 * p.rate), (size_t)(0.525 * p.rate)) / rms(x, (size_t)(0.44 * p.rate), (size_t)(0.48 * p.rate));
        check(legRise < 1.3 && mtRise > 2.0, fmt("legato: no new attack (x%.2f); MULTI-TRIG: a new one (x%.2f)", legRise, mtRise));
        // NOTE PRIORITY low
        plain(p, 50);
        p.pick("Note Priority", 1, 3);
        x = p.render({{0.0, 0x90, 57, 100}, {0.01, 0x90, 64, 100}, {1.0, 0x80, 57, 0}, {1.0, 0x80, 64, 0}}, 1.0);
        check(std::fabs(mainFreq(x, p.rate, 0.2, 0.9) - 220.0) < 1.5, "NOTE PRIORITY Low: the lower key plays");
        // glide: exponential half-way soon; LINEAR TIME: the same time for any interval
        plain(p, 50);
        p.pct("Glide", lawPos(0.2f, 0.003f, 4.5f));
        x = p.render({{0.0, 0x90, 57, 100}, {0.5, 0x90, 69, 100}, {1.2, 0x80, 57, 0}, {1.2, 0x80, 69, 0}}, 1.3);
        const double mid = mainFreq(x, p.rate, 0.53, 0.58, 100, 1000), end = mainFreq(x, p.rate, 0.9, 1.15);
        check(mid > 240 && mid < 420 && std::fabs(end - 440.0) < 3.0, fmt("GLIDE: %.0f Hz on the way, %.1f Hz at the end", mid, end));
        p.pick("Glide Type", 2, 3);
        p.pick("Legato Glide", 1, 2);
        p.pct("Glide", lawPos(0.4f, 0.003f, 4.5f));
        x = p.render({{0.0, 0x90, 45, 100}, {0.3, 0x90, 81, 100}, {1.5, 0x80, 45, 0}, {1.5, 0x80, 81, 0}}, 1.6);
        const double lt1 = mainFreq(x, p.rate, 0.48, 0.52, 50, 2000), lt2 = mainFreq(x, p.rate, 0.75, 0.95, 50, 2000);
        check(near(lt1, 63, 120) && near(lt2, 81, 15), fmt("GLIDE LINEAR TIME 0.4 s: half-way (%.0f Hz) after 0.2 s, there after 0.4 s (%.0f Hz)", lt1, lt2));
        // LEGATO GLIDE: no glide from a released note
        p.pick("Glide Type", 0, 3);
        x = p.render({{0.0, 0x90, 57, 100}, {0.4, 0x80, 57, 0}, {0.5, 0x90, 69, 100}, {1.2, 0x80, 69, 0}}, 1.3);
        check(std::fabs(mainFreq(x, p.rate, 0.53, 0.6, 100, 1000) - 440.0) < 8.0, "LEGATO GLIDE: a detached note starts at its pitch");
    }

    // ---------------------------------------------------------------- the LFOs, the assignments
    {
        Plug p;
        // LFO 1 square into the cutoff at 4 Hz: the sound pulses
        plain(p, 50);
        p.pct("Cutoff", 5);
        p.pick("LFO1 Wave", 3, 4);
        p.pct("LFO1 Rate", lawPos(4.0f, 0.05f, 12.0f));
        p.bip("LFO1 Depth", 100);
        auto x = p.render(note(48, 2.0), 2.0);
        const double per = envPeriod(x, p.rate, 0.1, 1.9);
        check(std::fabs(per - 0.25) < 0.01, fmt("LFO 1 at 4 Hz into the cutoff: pulses every %.3f s", per));
        std::vector<double> on;
        double gap;
        // on the MPC's tempo: 1/4 at 120 BPM, on the beats
        p.pick("LFO1 Sync", 1, 2);
        p.pct("LFO1 Rate", (8 + 0.5f) * 100.0f / 21.0f);
        check(p.disp(p.find("LFO1 Rate")) == "1/4", "LFO1 SYNC: RATE shows a division (" + p.disp(p.find("LFO1 Rate")) + ")");
        tPlaying = true; tPpq = 0.0; tBpm = 120;
        x = p.render(note(48, 3.0), 3.0);
        tPlaying = false;
        on = onsets(x, p.rate);
        gap = on.size() >= 3 ? (on.back() - on[0]) / (double)(on.size() - 1) : 0;
        const double ph = on.size() >= 2 ? std::fmod(on[1], 0.5) : 1;
        check(on.size() >= 5 && std::fabs(gap - 0.5) < 0.01 && (ph < 0.02 || ph > 0.48),
              fmt("LFO 1 on the MPC's tempo, 1/4: every %.3f s, on the beat (%.3f s)", gap, ph));
        // LFO 1 FADE in: the vibrato grows
        plain(p, 50);
        p.pct("OSC1 Level", 0);
        p.pct("OSC2 Level", 85);
        p.pick("LFO1 Dest", 1, 4);
        p.pct("LFO1 Rate", lawPos(5.0f, 0.05f, 12.0f));
        p.bip("LFO1 Depth", 40);
        p.bip("LFO1 Fade", -30);                                                  // in over 3 s
        x = p.render(note(69, 3.5), 3.5);
        auto spread = [&](double a, double b) {
            double lo = 1e9, hi = 0;
            for (double t = a; t < b; t += 0.05) { const double f = mainFreq(x, p.rate, t, t + 0.05, 100, 2000); lo = std::min(lo, f); hi = std::max(hi, f); }
            return hi / lo;
        };
        const double s0 = spread(0.05, 0.4), s1 = spread(2.8, 3.4);
        check(s0 < 1.06 && s1 > 1.15, fmt("LFO 1 FADE in: the vibrato grows (%.3f, then %.3f)", s0, s1));
        // LFO 2 by the mod wheel into AMP: a tremolo only with the wheel up
        plain(p, 50);
        p.pick("LFO2 Pitch", 0, 2);
        p.pick("LFO2 Amp", 1, 2);
        p.pct("LFO2 Rate", lawPos(6.0f, 0.05f, 12.0f));
        x = p.render(note(60, 1.0), 1.0);
        double lo = 1, hi = 0;
        for (double t = 0.3; t < 0.9; t += 0.02) { const double r = rms(x, (size_t)(t * p.rate), (size_t)((t + 0.02) * p.rate)); lo = std::min(lo, r); hi = std::max(hi, r); }
        const bool still = hi / lo < 1.1;
        x = p.render({{0.0, 0xB0, 1, 127}, {0.0, 0x90, 60, 100}, {1.0, 0x80, 60, 0}}, 1.0);
        lo = 1; hi = 0;
        for (double t = 0.3; t < 0.9; t += 0.02) { const double r = rms(x, (size_t)(t * p.rate), (size_t)((t + 0.02) * p.rate)); lo = std::min(lo, r); hi = std::max(hi, r); }
        check(still && hi / lo > 3.0, fmt("LFO 2 (AMP) only with the mod wheel up: a tremolo of x%.1f", hi / lo));
        // an assignment: velocity into the cutoff (a harder key, a brighter note)
        plain(p, 50);
        p.pct("Cutoff", 30);
        p.pick("Asg Velocity Dest", 15, 29);
        p.bip("Asg Velocity Amt", 50);
        auto bright = [&](int vel) {
            auto y = p.render(note(48, 0.6, vel), 0.6);
            std::vector<float> d(y.size());
            for (size_t i = 1; i < y.size(); ++i) d[i] = y[i] - y[i - 1];
            return rms(d, (size_t)(0.2 * p.rate)) / rms(y, (size_t)(0.2 * p.rate));
        };
        const double soft = bright(30), hard = bright(127);
        check(hard > 1.5 * soft, fmt("VELOCITY assigned to CUTOFF: a harder key is brighter (%.3f against %.3f)", hard, soft));
        check(p.disp(p.find("Asg Velocity Dest")) == "Cutoff", "the assignment's destination reads " + p.disp(p.find("Asg Velocity Dest")));
    }

    // ---------------------------------------------------------------- the arpeggiator
    {
        Plug p;
        plain(p, 50);
        p.pct("A Env Sustain", 100);
        p.pick("Play", 1, 2);
        p.pick("Direction", 1, 3);
        p.pick("Clock Div", 3, 16);                                               // 1/16: 125 ms at 120 BPM
        p.pct("Gate Length", 50);
        std::vector<Note> chord = {{0.0, 0x90, 48, 100}, {0.0, 0x90, 52, 100}, {0.0, 0x90, 55, 100}, {1.9, 0x80, 48, 0},
                                   {1.9, 0x80, 52, 0}, {1.9, 0x80, 55, 0}};
        auto x = p.render(chord, 2.0);
        auto f = stepPitches(x, p.rate, 0.0, 6);
        check(near(f[0], 48) && near(f[1], 52) && near(f[2], 55) && near(f[3], 48) && near(f[4], 52),
              fmt("ARP up, 1/16: C, E, G, C, E (%.0f, %.0f, %.0f Hz ...)", f[0], f[1], f[2]));
        auto on = onsets(x, p.rate);
        double gap = on.size() >= 4 ? (on.back() - on[0]) / (double)(on.size() - 1) : 0;
        check(on.size() >= 12 && std::fabs(gap - 0.125) < 0.004, fmt("ARP 1/16 at 120 BPM: a note every %.3f s", gap));
        // down, two octaves (pattern)
        p.pick("Arp Pattern", 1, 13);
        p.pick("Arp Octave", 1, 10);
        x = p.render(chord, 2.0);
        f = stepPitches(x, p.rate, 0.0, 6);
        check(near(f[0], 55) && near(f[1], 52) && near(f[2], 48) && near(f[3], 67) && near(f[4], 64),
              fmt("ARP down, 2 PATTERN: G, E, C, then an octave up (%.0f, %.0f, %.0f Hz)", f[0], f[2], f[3]));
        // the rhythm: step 2 off rests
        p.pick("Arp Pattern", 0, 13);
        p.pick("Arp Octave", 0, 10);
        p.pick("Arp Step 2", 0, 2);
        x = p.render(chord, 1.0);
        const double r2 = rms(x, (size_t)(0.14 * p.rate), (size_t)(0.24 * p.rate)), r1 = rms(x, (size_t)(0.01 * p.rate), (size_t)(0.06 * p.rate));
        f = stepPitches(x, p.rate, 0.0, 4);
        check(r2 < 0.1 * r1 && near(f[2], 52), "ARP rhythm: step 2 off is a rest, the pattern waits (E on step 3)");
        p.pick("Arp Step 2", 1, 2);
        // swing 66 %: the second sixteenth late
        p.set("Swing", (66.0f - 25.0f) / 50.0f);
        x = p.render(chord, 1.0);
        on = onsets(x, p.rate);
        check(on.size() >= 3 && std::fabs(on[1] - on[0] - 0.165) < 0.006, fmt("SWING 66 %%: the second step after %.3f s", on.size() >= 2 ? on[1] - on[0] : 0.0));
        p.set("Swing", 0.5f);
        // on the MPC's beat while it plays: the steps on the sixteenths of the song
        tPlaying = true; tPpq = 0.1; tBpm = 120;
        x = p.render(chord, 1.5);
        tPlaying = false;
        on = onsets(x, p.rate);
        bool onGrid = on.size() >= 6;
        for (size_t k = 1; k < on.size(); ++k) { const double ppq = 0.1 + on[k] * 2.0; const double d = std::fabs(ppq * 4.0 - std::round(ppq * 4.0)); onGrid = onGrid && d < 0.03; }
        check(onGrid, fmt("ARP with the MPC playing: on its sixteenths (%.0f notes)", (double)on.size()));
        // HOLD latches the chord
        p.pick("Hold", 1, 2);
        x = p.render({{0.0, 0x90, 48, 100}, {0.0, 0x90, 55, 100}, {0.3, 0x80, 48, 0}, {0.3, 0x80, 55, 0}}, 1.2);
        check(rms(x, (size_t)(0.8 * p.rate), (size_t)(1.2 * p.rate)) > 0.02, "HOLD: the arpeggio goes on after the keys");
        p.pick("Hold", 0, 2);
        x = p.render({}, 0.3);
        check(rms(x, (size_t)(0.15 * p.rate)) < 0.003, "...and stops when HOLD is let go");
    }

    // ---------------------------------------------------------------- the sequencer
    {
        Plug p;
        p.program(p.prog("ACID SEQ"));
        for (int k = 1; k <= 4; ++k) p.pick(("FX" + std::to_string(k) + " Type").c_str(), 0, 39);
        p.pct("Resonance", 0);
        p.pct("Cutoff", 100);
        p.bip("EG Amount", 0);
        p.pct("A Env Sustain", 100);
        p.pct("Glide", 0);
        p.pick("OSC1 Octave", 2, 4);
        p.render({}, 0.02);
        // the steps' view: page 1 shows the program's first steps
        check(p.disp(p.find("Step 1")) == "C3" && p.disp(p.find("Step 5")) == "Rest" && p.disp(p.find("Step 8")) == "Tie",
              "the SEQ page shows the steps: " + p.disp(p.find("Step 1")) + ", " + p.disp(p.find("Step 5")) + ", " + p.disp(p.find("Step 8")));
        auto x = p.render({{0.0, 0x90, 60, 100}, {2.1, 0x80, 60, 0}}, 2.2);
        auto f = stepPitches(x, p.rate, 0.0, 4);
        check(near(f[0], 48) && near(f[1], 48) && near(f[2], 60), fmt("SEQ: C3, C3, C4 (%.0f, %.0f, %.0f Hz)", f[0], f[1], f[2]));
        check(rms(x, (size_t)(0.51 * p.rate), (size_t)(0.6 * p.rate)) < 0.01, "SEQ: a rest is silent");
        x = p.render({{0.0, 0x90, 67, 100}, {1.0, 0x80, 67, 0}}, 1.1);
        f = stepPitches(x, p.rate, 0.0, 3);
        check(near(f[0], 55) && near(f[2], 67), fmt("SEQ transposed by the key (G4: up a fifth, %.0f Hz)", f[0]));
        // a step changed on the page: heard
        p.pick("Step 2", 2 + 50, 130);
        x = p.render({{0.0, 0x90, 60, 100}, {0.6, 0x80, 60, 0}}, 0.6);
        f = stepPitches(x, p.rate, 0.0, 2);
        check(near(f[1], 50), fmt("STEP 2 set to D3 on the page: played (%.0f Hz)", f[1]));
        // step recording: RECORD (PLAY off), three keys, a rest, a tie; RECORD off sets the length
        p.pick("Play", 0, 2);
        p.pick("Record", 1, 2);
        p.render({}, 0.02);
        p.render({{0.0, 0x90, 50, 100}, {0.05, 0x80, 50, 0}, {0.1, 0x90, 53, 100}, {0.15, 0x80, 53, 0}}, 0.2);
        p.set("Seq Rest", 1.0f);
        p.render({}, 0.02);
        p.render({{0.0, 0x90, 57, 100}, {0.05, 0x80, 57, 0}}, 0.1);
        p.set("Seq Tie", 1.0f);
        p.render({}, 0.02);
        p.pick("Record", 0, 2);
        p.render({}, 0.02);
        check(p.disp(p.find("Step 1")) == "D3" && p.disp(p.find("Step 2")) == "F3" && p.disp(p.find("Step 3")) == "Rest" &&
                  p.disp(p.find("Step 4")) == "A3" && p.disp(p.find("Step 5")) == "Tie" && p.disp(p.find("Seq Length")) == "5 steps",
              "step recording: D3 F3 Rest A3 Tie, the length 5 (" + p.disp(p.find("Step 1")) + " " + p.disp(p.find("Step 2")) + " " +
                  p.disp(p.find("Step 3")) + " " + p.disp(p.find("Step 4")) + " " + p.disp(p.find("Step 5")) + ", " + p.disp(p.find("Seq Length")) + ")");
        // the page: steps 17-32
        p.pick("Page", 1, 4);
        p.render({}, 0.02);
        check(p.disp(p.find("Step 1")) == "Rest", "PAGE 17-32: its own steps (" + p.disp(p.find("Step 1")) + ")");
        p.pick("Page", 0, 4);
        p.render({}, 0.02);
        // a project keeps the sequence
        void* chunk = nullptr;
        const VstIntPtr len = p.e->dispatcher(p.e, effGetChunk, 0, 0, &chunk, 0);
        std::vector<char> saved((char*)chunk, (char*)chunk + len);
        p.program(p.prog("BERLIN SEQ"));
        p.render({}, 0.02);
        const std::string other = p.disp(p.find("Step 1"));
        p.e->dispatcher(p.e, effSetChunk, 0, (VstIntPtr)saved.size(), saved.data(), 0);
        p.render({}, 0.02);
        check(other == "C3" && p.disp(p.find("Step 1")) == "D3" && p.disp(p.find("Step 4")) == "A3",
              "a project's state brings its sequence back (" + p.disp(p.find("Step 1")) + ", " + p.disp(p.find("Step 4")) + ")");
        // the step light
        p.program(p.prog("BERLIN SEQ"));
        p.render({{0.0, 0x90, 60, 100}}, 0.3);
        check(p.get("Step Now") > 0.0f, "the step light follows the playing step");
        p.render({{0.0, 0x80, 60, 0}}, 0.1);
    }

    // ---------------------------------------------------------------- the effects
    {
        Plug p;
        const int ntypes = 39;
        for (int t = 1; t < ntypes; ++t)
        {
            p.program(p.prog("INIT"));
            for (int k = 1; k <= 4; ++k) p.pick(("FX" + std::to_string(k) + " Type").c_str(), k == 1 ? t : 0, ntypes);
            const std::string tname = p.disp(p.find("FX1 Type"));
            p.set("FX1 Mix", 0.6f);
            p.set("FX1 Param 1", 0.8f);
            p.set("FX1 Param 2", 0.9f);
            const std::string p1 = p.disp(p.find("FX1 Param 1")), p2 = p.disp(p.find("FX1 Param 2"));
            auto x = p.render({{0.0, 0x90, 48, 100}, {0.5, 0x80, 48, 0}}, 3.0);
            const bool ok = finite(x) && finite(p.right) && std::max(peak(x), peak(p.right)) < 0.99 && peak(x) > 0.02;
            static const std::vector<std::string> tails = {"Delay", "Ping-Pong", "Hall", "Plate", "Room", "Deep Verb", "Ambience", "Vintage Room",
                                                           "Chamber", "Rich Plate", "Chorus Verb", "Delay Verb", "Flange Verb",
                                                           "Mod Dly Verb", "3-Tap Delay", "4-Tap Delay", "Tape Echo", "Decimator Dly"};
            const bool needTail = std::find(tails.begin(), tails.end(), tname) != tails.end();
            const size_t t0 = (size_t)(1.0 * p.rate), t1 = (size_t)(1.6 * p.rate);
            const bool tail = !needTail || std::max(rms(x, t0, t1), rms(p.right, t0, t1)) > 1e-4;
            check(ok && tail, "FX " + tname + " (" + p1 + ", " + p2 + "): finite, under the full scale" + (needTail ? ", its tail" : ""));
        }
        p.program(p.prog("INIT"));
        p.pick("FX1 Type", 1, ntypes);
        p.set("FX1 Mix", 0.5f);
        auto x = p.render(note(48, 1.0), 1.0);
        double diff = 0;
        for (size_t i = 0; i < x.size(); ++i) diff = std::max(diff, (double)std::fabs(x[i] - p.right[i]));
        check(diff > 0.01, fmt("CHORUS: the left and right differ (by %.2f)", diff));
        for (int r = 0; r < 4; ++r)
        {
            p.program(p.prog("FOLD PAD"));
            p.pick("FX Routing", r, 4);
            x = p.render({{0.0, 0x90, 48, 100}, {1.0, 0x80, 48, 0}}, 3.0);
            check(finite(x) && peak(x) > 0.02 && peak(x) < 0.99, "FX ROUTING " + p.disp(p.find("FX Routing")) + ": finite, sounding");
        }
        p.program(p.prog("FEEDBACK LEAD"));
        const int set4[4] = {10, 34, 7, 24};
        for (int k = 1; k <= 4; ++k)
        {
            const std::string n = "FX" + std::to_string(k);
            p.pick((n + " Type").c_str(), set4[k - 1], 39);
            p.set((n + " Mix").c_str(), 1.0f);
            p.set((n + " Param 1").c_str(), 1.0f);
            p.set((n + " Param 2").c_str(), 1.0f);
        }
        p.pct("Volume", 100);
        x = p.render(note(40, 2.0), 6.0);
        check(finite(x) && std::max(peak(x), peak(p.right)) <= 1.0f, fmt("four effects at their tops: finite, held under the full scale (peak %.1f dB)", db(std::max(peak(x), peak(p.right)))));
    }

    // ---------------------------------------------------------------- programs, the host, a project
    {
        Plug p;
        automated.clear();
        const int prog = p.prog("REESE");
        p.program(prog);
        p.render({}, 0.02);
        check(p.programNow() == prog && std::count(automated.begin(), automated.end(), p.find("Cutoff")) > 0 &&
                  std::fabs(p.get(p.find("Program View")) * (p.e->numPrograms - 1) - prog) < 0.5,
              "a program: its values told to the host, PROGRAM VIEW shows it");
        check(displayUpdates == 0, "never a display update");
        p.set("Filter Mode", 0.4f);
        p.render({}, 0.02);
        check(std::fabs(p.get("Filter Mode") - 1.0f / 3.0f) < 1e-4, "a four-way choice: its second quarter is 2P LP");
        p.pct("Resonance", 33);
        void* chunk = nullptr;
        const VstIntPtr len = p.e->dispatcher(p.e, effGetChunk, 0, 0, &chunk, 0);
        std::vector<char> saved((char*)chunk, (char*)chunk + len);
        p.pct("Resonance", 80);
        p.program(p.prog("PURE SUB"));
        p.e->dispatcher(p.e, effSetChunk, 0, (VstIntPtr)saved.size(), saved.data(), 0);
        p.program(prog);
        p.render({}, 0.02);
        check(std::fabs(p.get("Resonance") - 0.33f) < 0.005f && p.programNow() == prog, "a project's state comes back, the program's echo changes nothing");
    }

    // ---------------------------------------------------------------- 48 kHz, the cost
    {
        Plug p(48000);
        double cost = 0;
        p.program(p.prog("FOLD PAD"));
        std::vector<Note> ev = {{0.0, 0x90, 48, 100}, {3.0, 0x80, 48, 0}};
        auto x = p.render(ev, 4.0, &cost);
        check(finite(x) && peak(x) > 0.05, "48 kHz: FOLD PAD plays");
        check(cost < 0.05, fmt("the cost, folds and two effects: %.2f %% of real time on this computer", cost * 100));
        p.program(p.prog("FEEDBACK LEAD"));
        x = p.render(ev, 4.0, &cost);
        check(cost < 0.05, fmt("the cost with feedback and an amp: %.2f %%", cost * 100));
    }

    // ---------------------------------------------------------------- MIDI CC
    {
        Plug p;
        p.render({{0.0, 0xB0, 2, 127}, {0.0, 0xB0, 3, 0}}, 0.05);
        check(std::fabs(p.get(p.find("FX2 Param 2")) - 1.0) < 0.01 && std::fabs(p.get(p.find("Tune"))) < 0.01,
              "CC 2 / CC 3 move FX2 Param 2 and Tune");
        p.render({{0.0, 0xB0, 2, 64}}, 0.05);
        check(std::fabs(p.get(p.find("FX2 Param 2")) - 64.0 / 127.0) < 0.01, "CC 2 at 64 is half");
        p.render({{0.0, 0xB0, 15, 127}}, 0.05);
        check(std::fabs(p.get(p.find("OSC1 Octave")) - 1.0) < 0.01, "CC 15 at 127 puts the switch OSC1 Octave on its last position");
    }

    std::printf(fails ? "%d FAILED\n" : "ALL PASSED (0 failures)\n", fails);
    return fails ? 1 : 0;
}
