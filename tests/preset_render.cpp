// preset_render: load the native build, play every built-in program and report level and CPU.
//
// For each program: an 8-note chord for 2.5 s (mod wheel and poly aftertouch ramp up during the
// note), then 1.5 s of release. Reports peak / RMS, NaN/Inf, the average and worst block time, and
// writes build/tests/<program>.wav so the presets can be auditioned.
//
//   tests/run.sh   (builds this and runs it)

#include "mpc_vst2_abi.h"

#include <dlfcn.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

static VstIntPtr host(AEffect*, VstInt32 opcode, VstInt32, VstIntPtr, void*, float)
{
    if (opcode == 1) return 2400;   // audioMasterVersion
    return 0;
}

static void writeWav(const std::string& path, const std::vector<float>& L, const std::vector<float>& R, int sr)
{
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return;
    const uint32_t n = (uint32_t)L.size(), dataBytes = n * 4, riff = 36 + dataBytes, fmtLen = 16, rate = (uint32_t)sr,
                   byteRate = rate * 4;
    const uint16_t pcm = 1, ch = 2, align = 4, bits = 16;
    std::fwrite("RIFF", 1, 4, f); std::fwrite(&riff, 4, 1, f); std::fwrite("WAVEfmt ", 1, 8, f);
    std::fwrite(&fmtLen, 4, 1, f); std::fwrite(&pcm, 2, 1, f); std::fwrite(&ch, 2, 1, f);
    std::fwrite(&rate, 4, 1, f); std::fwrite(&byteRate, 4, 1, f); std::fwrite(&align, 2, 1, f);
    std::fwrite(&bits, 2, 1, f); std::fwrite("data", 1, 4, f); std::fwrite(&dataBytes, 4, 1, f);
    for (uint32_t i = 0; i < n; ++i)
    {
        int16_t s[2] = { (int16_t)std::lround(std::fmax(-1.0f, std::fmin(1.0f, L[i])) * 32767.0f),
                         (int16_t)std::lround(std::fmax(-1.0f, std::fmin(1.0f, R[i])) * 32767.0f) };
        std::fwrite(s, 2, 2, f);
    }
    std::fclose(f);
}

int main(int argc, char** argv)
{
    if (argc < 2) { std::fprintf(stderr, "usage: preset_render <chimera.so> [outdir]\n"); return 1; }
    const std::string outDir = argc > 2 ? argv[2] : "build/tests";
    void* lib = dlopen(argv[1], RTLD_NOW);
    if (!lib) { std::fprintf(stderr, "%s\n", dlerror()); return 1; }
    auto entry = (AEffect* (*)(audioMasterCallback))dlsym(lib, "VSTPluginMain");
    AEffect* fx = entry(host);
    const int sr = 44100, block = 128;
    fx->dispatcher(fx, effOpen, 0, 0, nullptr, 0);
    fx->dispatcher(fx, effSetSampleRate, 0, 0, nullptr, (float)sr);
    fx->dispatcher(fx, effSetBlockSize, 0, block, nullptr, 0);
    fx->dispatcher(fx, effMainsChanged, 0, 1, nullptr, 0);

    const int notes[8] = { 36, 48, 55, 60, 64, 67, 71, 74 };
    int failures = 0;
    // build/levels.json: per program RMS / peak / Volume, read by tools/make_presets.py to level the programs
    std::string levels = "{\n";
    std::printf("%-16s %8s %8s %9s %9s\n", "program", "peak dB", "rms dB", "avg CPU%", "worst%");

    for (int prog = 0; prog < fx->numPrograms; ++prog)
    {
        char name[64] = {};
        fx->dispatcher(fx, effSetProgram, 0, prog, nullptr, 0);
        fx->dispatcher(fx, effGetProgramName, 0, 0, name, 0);
        fx->dispatcher(fx, effMainsChanged, 0, 0, nullptr, 0);
        fx->dispatcher(fx, effMainsChanged, 0, 1, nullptr, 0);   // reset voices between programs

        const int total = sr * 4, offAt = (int)(sr * 2.5);
        std::vector<float> L(total), R(total);
        std::vector<float> bl(block), br(block);
        double sumSq = 0.0, worst = 0.0, sumT = 0.0;
        float peak = 0.0f;
        bool bad = false;
        int blocks = 0;

        for (int pos = 0; pos < total; pos += block)
        {
            const int n = std::min(block, total - pos);
            VstMidiEvent ev[20] = {};
            int ne = 0;
            auto add = [&](int status, int d1, int d2) {
                VstMidiEvent& e = ev[ne++];
                e.type = kVstMidiType; e.byteSize = sizeof(VstMidiEvent);
                e.midiData[0] = (char)status; e.midiData[1] = (char)d1; e.midiData[2] = (char)d2;
            };
            if (pos == 0) for (int k : notes) add(0x90, k, 100);
            if (pos < offAt && pos % (block * 16) == 0)
            {
                const int ramp = std::min(127, pos * 127 / offAt);
                add(0xB0, 1, ramp);                       // mod wheel
                add(0xA0, notes[3], ramp);                // poly aftertouch on one key
                add(0xD0, ramp / 2, 0);                   // channel aftertouch
            }
            if (pos <= offAt && pos + block > offAt) for (int k : notes) add(0x80, k, 0);
            if (ne)
            {
                struct { VstInt32 numEvents; VstIntPtr reserved; VstEvent* events[20]; } evs;
                evs.numEvents = ne; evs.reserved = 0;
                for (int i = 0; i < ne; ++i) evs.events[i] = (VstEvent*)&ev[i];
                fx->dispatcher(fx, effProcessEvents, 0, 0, &evs, 0);
            }
            std::fill(bl.begin(), bl.end(), 0.0f);
            std::fill(br.begin(), br.end(), 0.0f);
            float* outs[2] = { bl.data(), br.data() };
            const auto t0 = std::chrono::steady_clock::now();
            fx->processReplacing(fx, nullptr, outs, n);
            const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
            const double pct = us / (1e6 * n / sr) * 100.0;
            sumT += pct; worst = std::max(worst, pct); ++blocks;
            for (int i = 0; i < n; ++i)
            {
                if (!std::isfinite(bl[i]) || !std::isfinite(br[i])) bad = true;
                L[pos + i] = bl[i]; R[pos + i] = br[i];
                peak = std::max(peak, std::max(std::fabs(bl[i]), std::fabs(br[i])));
                sumSq += 0.5 * (bl[i] * bl[i] + br[i] * br[i]);
            }
        }
        const double rms = std::sqrt(sumSq / total);
        const double peakDb = 20 * std::log10(std::max(1e-9f, peak)), rmsDb = 20 * std::log10(std::max(1e-9, rms));
        const bool fail = bad || peak >= 1.0f || peak < 1e-3f;
        failures += fail;
        double loud = 0.0;   // loudest 300 ms window (RMS), the levelling measure
        {
            const int win = sr * 3 / 10;
            for (int st = 0; st + win <= total; st += win / 4)
            {
                double e = 0.0;
                for (int i = st; i < st + win; ++i) e += 0.5 * (L[i] * L[i] + R[i] * R[i]);
                loud = std::max(loud, e / win);
            }
            loud = 10 * std::log10(std::max(1e-18, loud));
        }
        {
            char vol[64] = {}, mode[64] = {};
            fx->dispatcher(fx, 7 /* effGetParamDisplay */, 0, 0, vol, 0);
            fx->dispatcher(fx, 7, 2, 0, mode, 0);
            char line[256];
            std::snprintf(line, sizeof line, "%s  \"%s\": { \"rms\": %.2f, \"loud\": %.2f, \"peak\": %.2f, \"vol\": %.2f, \"mono\": %s }",
                          prog ? ",\n" : "", name, rmsDb, loud, peakDb, std::atof(vol), std::strncmp(mode, "Poly", 4) ? "true" : "false");
            levels += line;
        }
        std::printf("%-16s %8.1f %8.1f %9.2f %9.2f %s\n", name, peakDb, rmsDb, sumT / blocks, worst,
                    bad ? "FAIL nan/inf" : peak >= 1.0f ? "FAIL clip" : peak < 1e-3f ? "FAIL silent" : "ok");
        std::string file = outDir + "/" + std::to_string(prog) + "-" + name + ".wav";
        for (char& c : file) if (c == ' ') c = '_';
        writeWav(file, L, R, sr);
    }
    {
        std::FILE* f = std::fopen((outDir + "/../levels.json").c_str(), "w");
        if (f) { std::fputs((levels + "\n}\n").c_str(), f); std::fclose(f); }
    }
    // ---------------------------------------------------------------- feature sweep
    // Init program plus a few settings, a short chord: every mutant mode, effect type, delay and
    // reverb type, arp mode and HQ must stay finite, be audible, not clip, and change the sound.
    {
        auto pidx = [&](const char* name) -> int {
            for (int i = 0; i < fx->numParams; ++i)
            {
                char buf[64] = {};
                fx->dispatcher(fx, 8 /* effGetParamName */, i, 0, buf, 0);
                if (std::strcmp(buf, name) == 0) return i;
            }
            std::fprintf(stderr, "no parameter %s\n", name);
            std::exit(1);
        };
        auto renderChord = [&](std::vector<float>& out, std::initializer_list<int> keys, float seconds) {
            fx->dispatcher(fx, effMainsChanged, 0, 0, nullptr, 0);
            fx->dispatcher(fx, effMainsChanged, 0, 1, nullptr, 0);
            const int total = (int)(sr * seconds), offAt = total * 2 / 3;
            out.assign((size_t)total * 2, 0.0f);
            std::vector<float> bl(block), br(block);
            for (int pos = 0; pos < total; pos += block)
            {
                VstMidiEvent ev[8] = {};
                int ne = 0;
                const bool on = pos == 0, off = pos <= offAt && pos + block > offAt;
                if (on || off)
                    for (int k : keys)
                    {
                        VstMidiEvent& e = ev[ne++];
                        e.type = kVstMidiType; e.byteSize = sizeof(VstMidiEvent);
                        e.midiData[0] = (char)(on ? 0x90 : 0x80); e.midiData[1] = (char)k; e.midiData[2] = on ? 100 : 0;
                    }
                if (ne)
                {
                    struct { VstInt32 numEvents; VstIntPtr reserved; VstEvent* events[8]; } evs;
                    evs.numEvents = ne; evs.reserved = 0;
                    for (int i = 0; i < ne; ++i) evs.events[i] = (VstEvent*)&ev[i];
                    fx->dispatcher(fx, effProcessEvents, 0, 0, &evs, 0);
                }
                std::fill(bl.begin(), bl.end(), 0.0f);
                std::fill(br.begin(), br.end(), 0.0f);
                float* outs[2] = { bl.data(), br.data() };
                const int n = std::min(block, total - pos);
                fx->processReplacing(fx, nullptr, outs, n);
                for (int i = 0; i < n; ++i) { out[2 * (pos + i)] = bl[i]; out[2 * (pos + i) + 1] = br[i]; }
            }
        };
        struct Set { const char* name; float plain; };
        auto apply = [&](std::initializer_list<Set> sets) {
            fx->dispatcher(fx, effSetProgram, 0, 0, nullptr, 0);
            for (const Set& st : sets)
            {
                const int i = pidx(st.name);
                char disp[64];
                // plain -> normalised: walk the normalised range and pick the closest display (robust for any mapping)
                float best = 0.0f, bestErr = 1e30f;
                for (int k = 0; k <= 400; ++k)
                {
                    const float nrm = k / 400.0f;
                    fx->setParameter(fx, i, nrm);
                    fx->dispatcher(fx, 7 /* effGetParamDisplay */, i, 0, disp, 0);
                    const float v = (float)std::atof(disp);
                    const float err = std::fabs(v - st.plain);
                    if (err < bestErr) { bestErr = err; best = nrm; }
                }
                fx->setParameter(fx, i, best);
            }
        };
        auto applyNorm = [&](const char* name, float norm) { fx->setParameter(fx, pidx(name), norm); };

        std::vector<float> dry, wet;
        fx->dispatcher(fx, effSetProgram, 0, 0, nullptr, 0);
        renderChord(dry, { 48, 55, 60 }, 1.2f);

        auto check = [&](const std::string& label, std::initializer_list<int> keys = { 48, 55, 60 }) {
            renderChord(wet, keys, 1.2f);
            float peak = 0.0f;
            double diff = 0.0, ref = 0.0;
            bool bad = false;
            for (size_t i = 0; i < wet.size(); ++i)
            {
                if (!std::isfinite(wet[i])) bad = true;
                peak = std::max(peak, std::fabs(wet[i]));
                diff += (wet[i] - dry[i]) * (wet[i] - dry[i]);
                ref += dry[i] * dry[i];
            }
            const double rel = std::sqrt(diff / std::max(ref, 1e-12));
            const bool fail = bad || peak >= 1.0f || peak < 1e-3f || rel < 0.05;
            failures += fail;
            std::printf("%-22s %8.1f %10.2f %s\n", label.c_str(), 20 * std::log10(std::max(1e-9f, peak)), rel,
                        bad ? "FAIL nan/inf" : peak >= 1.0f ? "FAIL clip" : peak < 1e-3f ? "FAIL silent"
                        : rel < 0.05 ? "FAIL no effect" : "ok");
        };
        std::printf("\n%-22s %8s %10s\n", "feature", "peak dB", "diff");

        const char* mutModes[] = { "FM Linear", "Osc Sync", "PW Orig", "PW Squeeze", "PW Warp", "Harmonic", "Phase Diff", "Wav Stack" };
        for (int m = 1; m <= 8; ++m)
        {
            apply({ { "M1 Depth", 60 }, { "M1 Ratio", 3 } });
            applyNorm("M1 Mode", m / 8.0f);
            check(std::string("mutant ") + mutModes[m - 1]);
        }
        const char* fxNames[] = { "Chorus", "Ensemble", "Flanger", "Phaser", "Tremolo", "Distortion", "Lo-Fi" };
        for (int t = 1; t <= 7; ++t)
        {
            apply({ { "PreFX Mix", 70 }, { "PreFX Depth", 70 }, { "PreFX Amount", 50 } });
            applyNorm("PreFX Type", t / 7.0f);
            check(std::string("pre-fx ") + fxNames[t - 1]);
        }
        apply({ { "PostFX Mix", 70 }, { "PostFX Depth", 80 } });
        applyNorm("PostFX Type", 6 / 7.0f);
        check("post-fx Distortion");
        const char* dly[] = { "Stereo", "Ping-Pong", "Tape" };
        for (int t = 0; t < 3; ++t)
        {
            apply({ { "Dly Mix", 45 }, { "Dly Fdbk", 60 } });
            applyNorm("Dly Sync", 0.0f);
            applyNorm("Dly Type", t / 2.0f);
            check(std::string("delay ") + dly[t]);
        }
        const char* rev[] = { "Room", "Hall", "Plate", "Cloud" };
        for (int t = 0; t < 4; ++t)
        {
            apply({ { "Rev Mix", 45 }, { "Rev Time", 4 } });
            applyNorm("Rev Type", t / 3.0f);
            check(std::string("reverb ") + rev[t]);
        }
        const char* arp[] = { "Up", "Down", "Up-Down", "Down-Up", "Played", "Random", "Chord" };
        for (int t = 0; t < 7; ++t)
        {
            apply({ { "Arp Octaves", 2 } });
            applyNorm("Arp On", 1.0f);
            applyNorm("Arp Mode", t / 6.0f);
            check(std::string("arp ") + arp[t]);
        }
        apply({ { "M1 Depth", 80 }, { "M1 Ratio", 7 } });
        applyNorm("M1 Mode", 1 / 8.0f);
        applyNorm("HQ Osc", 1.0f);
        check("HQ + FM");
        apply({ { "Amp Delay", 300 }, { "Amp Hold", 200 }, { "Amp Curve", 80 } });
        check("amp delay/hold/curve");
        apply({ { "F1 Cutoff", 300 }, { "F1 Reso", 60 } });
        applyNorm("F1 Type", 1.0f);
        check("vowel filter");
        fx->dispatcher(fx, effSetProgram, 0, 0, nullptr, 0);
    }

    // MIDI CC: 74 is F1 Cutoff, 71 F1 Reso, 21 a switch (mapped by name), 7 Volume
    {
        auto pidx = [&](const char* name) -> int {
            for (int i = 0; i < fx->numParams; ++i)
            {
                char buf[64] = {};
                fx->dispatcher(fx, 8 /* effGetParamName */, i, 0, buf, 0);
                if (std::strcmp(buf, name) == 0) return i;
            }
            std::fprintf(stderr, "no parameter %s\n", name);
            std::exit(1);
        };
        auto sendCc = [&](int cc, int v) {
            VstMidiEvent e = {};
            e.type = kVstMidiType; e.byteSize = sizeof(VstMidiEvent);
            e.midiData[0] = (char)0xB0; e.midiData[1] = (char)cc; e.midiData[2] = (char)v;
            struct { VstInt32 numEvents; VstIntPtr reserved; VstEvent* events[1]; } evs;
            evs.numEvents = 1; evs.reserved = 0; evs.events[0] = (VstEvent*)&e;
            fx->dispatcher(fx, effProcessEvents, 0, 0, &evs, 0);
            std::vector<float> bl(block), br(block);
            float* outs[2] = { bl.data(), br.data() };
            fx->processReplacing(fx, nullptr, outs, block);
        };
        sendCc(74, 127); sendCc(71, 0); sendCc(7, 64);
        const bool ok = std::fabs(fx->getParameter(fx, pidx("F1 Cutoff")) - 1.0f) < 0.01f &&
                        std::fabs(fx->getParameter(fx, pidx("F1 Reso"))) < 0.01f &&
                        std::fabs(fx->getParameter(fx, pidx("Volume")) - 64.0f / 127.0f) < 0.01f;
        std::printf("%s  CC 74 / 71 / 7 move F1 Cutoff, F1 Reso, Volume\n", ok ? "PASS" : "FAIL");
        if (!ok) ++failures;
        sendCc(91 + 0, 127);                                  // Rev Mix
        const bool ok2 = std::fabs(fx->getParameter(fx, pidx("Rev Mix")) - 1.0f) < 0.01f;
        std::printf("%s  CC 91 moves Rev Mix\n", ok2 ? "PASS" : "FAIL");
        if (!ok2) ++failures;
        sendCc(2 + 0, 127);                                   // (not mapped: nothing moves, nothing breaks)
    }

    fx->dispatcher(fx, effClose, 0, 0, nullptr, 0);
    std::printf("%s\n", failures ? "FAILED" : "all programs ok (CPU is desktop; x15-25 for a Cortex-A17)");
    return failures ? 1 : 0;
}
