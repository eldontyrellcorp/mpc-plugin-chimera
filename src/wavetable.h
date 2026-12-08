// wavetable.h - Chimera's band-limited wavetable bank and the oscillator read helpers.
//
// The bank is Content/wavetables.bin, made by tools/make_wavetables.py:
//   "CHWT", uint32 version, numWaves, tableSize (2048), numMips (11), then int16 data
//   [wave][mip][2048]. Mip m holds harmonics 1 .. min(1023, 1024 >> m), so mip m is alias free
//   while 2^m >= 2048 * (frequency / sampleRate).
//
// The bank is loaded once per process and shared by every Chimera instance (it is read-only).
// If the file is missing or damaged, a small sine / triangle / saw / square bank is built instead,
// and every built-in wave index maps onto one of those four.
//
// User waves: wave indices kNumBuiltinWaves .. +7 ("User 1".."User 8") are read at start-up from
// Content/user/User1.wav .. User8.wav (mono or stereo, any bit depth). A file of up to 4096 frames is
// taken as one cycle and resampled to 2048; a longer file (a multi-frame wavetable) gives its first
// 2048 frames. The cycle is band-limited into the same 11 mip levels with an FFT. A missing file
// leaves that slot as a sine.
//
// Phase is a 32-bit unsigned accumulator: the top 11 bits index the table, the low 21 bits are
// the interpolation fraction. Wrapping is free (unsigned overflow).

#pragma once

#include "mpc_plugin.h"
#include "dsp/wav.h"
#include "wavetable_names.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace chimera {

constexpr int      kTableBits = 11;
constexpr int      kTableSize = 1 << kTableBits;   // 2048
constexpr int      kTableMask = kTableSize - 1;
constexpr int      kNumMips   = 11;
constexpr int      kFracBits  = 32 - kTableBits;   // 21
constexpr uint32_t kFracMask  = (1u << kFracBits) - 1u;
constexpr float    kFracScale = 1.0f / (float)(1u << kFracBits);
constexpr float    kInt16ToFloat = 1.0f / 32767.0f;
constexpr double   kPhaseOne  = 4294967296.0;      // 2^32 = one cycle

class WaveBank
{
public:
    // The shared bank. First call loads it (constructor / UI thread only, never from process()).
    static std::shared_ptr<const WaveBank> shared()
    {
        static std::mutex m;
        static std::weak_ptr<const WaveBank> cache;
        std::lock_guard<std::mutex> lock(m);
        std::shared_ptr<const WaveBank> bank = cache.lock();
        if (!bank)
        {
            auto fresh = std::make_shared<WaveBank>();
            if (!fresh->load(mpc::contentPath("wavetables.bin")))
                fresh->buildFallback();
            fresh->loadUserWaves();
            bank = fresh;
            cache = bank;
        }
        return bank;
    }

    int  numWaves() const { return numWaves_; }
    bool fromFile() const { return fromFile_; }

    // Table for a wave (index is wrapped into range) at a mip level.
    const int16_t* table(int wave, int mip) const
    {
        if (wave >= kNumBuiltinWaves && wave < kNumBuiltinWaves + kNumUserWaves && userBase_ >= 0)
            wave = userBase_ + (wave - kNumBuiltinWaves);
        else if (fallback_) wave &= 3;
        else if (wave >= builtin_) wave = builtin_ > 0 ? wave % builtin_ : 0;
        wave = wave < 0 ? 0 : (wave >= numWaves_ ? wave % numWaves_ : wave);
        mip = mpc::clamp(mip, 0, kNumMips - 1);
        return &data_[((size_t)wave * kNumMips + (size_t)mip) * kTableSize];
    }

    bool load(const std::string& path)
    {
        std::vector<uint8_t> bytes;
        if (!mpc::readFile(path, bytes) || bytes.size() < 20) return false;
        if (std::memcmp(bytes.data(), "CHWT", 4) != 0) return false;
        uint32_t hdr[4];
        std::memcpy(hdr, bytes.data() + 4, sizeof(hdr));
        const uint32_t version = hdr[0], waves = hdr[1], size = hdr[2], mips = hdr[3];
        if (version != 1 || waves == 0 || waves > 4096 || size != (uint32_t)kTableSize || mips != (uint32_t)kNumMips)
            return false;
        const size_t count = (size_t)waves * mips * size;
        if (bytes.size() < 20 + count * 2) return false;
        data_.resize(count);
        std::memcpy(data_.data(), bytes.data() + 20, count * 2);   // little-endian int16 on every MPC
        numWaves_ = (int)waves;
        builtin_ = numWaves_;
        fromFile_ = true;
        fallback_ = false;
        return true;
    }

    // Four basic waves by additive synthesis (sine read from a table, so it is quick on ARM).
    void buildFallback()
    {
        numWaves_ = 4;
        builtin_ = 4;
        fallback_ = true;
        fromFile_ = false;
        data_.assign((size_t)4 * kNumMips * kTableSize, 0);
        std::vector<float> sine(kTableSize), acc(kTableSize);
        for (int i = 0; i < kTableSize; ++i) sine[i] = (float)std::sin(2.0 * 3.14159265358979 * i / kTableSize);

        for (int w = 0; w < 4; ++w)
        {
            for (int m = 0; m < kNumMips; ++m)
            {
                const int hmax = std::min(kTableSize / 2 - 1, (kTableSize / 2) >> m);
                std::fill(acc.begin(), acc.end(), 0.0f);
                for (int h = 1; h <= hmax; ++h)
                {
                    float a = 0.0f;
                    switch (w)
                    {
                        case 0: a = h == 1 ? 1.0f : 0.0f; break;                                         // sine
                        case 1: a = (h & 1) ? ((((h - 1) / 2) & 1) ? -1.0f : 1.0f) / (float)(h * h) : 0.0f; break; // triangle
                        case 2: a = 1.0f / (float)h; break;                                              // saw
                        case 3: a = (h & 1) ? 1.0f / (float)h : 0.0f; break;                            // square
                    }
                    if (a == 0.0f) continue;
                    for (int i = 0; i < kTableSize; ++i) acc[i] += a * sine[(size_t)(i * h) & kTableMask];
                }
                float peak = 1e-9f;
                for (float v : acc) peak = std::max(peak, std::fabs(v));
                const float scale = (w == 0 ? 0.95f : 0.8f) / peak * 32767.0f;
                int16_t* dst = &data_[((size_t)w * kNumMips + (size_t)m) * kTableSize];
                for (int i = 0; i < kTableSize; ++i) dst[i] = (int16_t)std::lround(acc[i] * scale);
            }
        }
    }

    // Appends kNumUserWaves slots (sine where no file is found). Constructor / UI thread only.
    void loadUserWaves()
    {
        userBase_ = numWaves_;
        data_.resize((size_t)(numWaves_ + kNumUserWaves) * kNumMips * kTableSize);
        std::vector<double> cyc(kTableSize);
        for (int u = 0; u < kNumUserWaves; ++u)
        {
            ::dsp::WavData wav;
            const std::string path = mpc::contentPath("user/User" + std::to_string(u + 1) + ".wav");
            bool ok = ::dsp::loadWav(path, wav) && wav.numFrames() >= 16;   // false when the file is missing
            if (ok)
            {
                const std::vector<float>& ch = wav.channels[0];
                const size_t n = wav.numFrames();
                if (n <= 4096)
                    for (int i = 0; i < kTableSize; ++i)
                    {   // the whole file is one cycle: resample it to 2048 points
                        const double pos = (double)i * (double)n / kTableSize;
                        const size_t a = (size_t)pos;
                        const double f = pos - (double)a;
                        cyc[i] = ch[a % n] + (ch[(a + 1) % n] - ch[a % n]) * f;
                    }
                else
                    for (int i = 0; i < kTableSize; ++i) cyc[i] = ch[(size_t)i];
                userLoaded_[u] = true;
            }
            else
                for (int i = 0; i < kTableSize; ++i) cyc[i] = std::sin(2.0 * 3.14159265358979 * i / kTableSize);
            bandLimit(cyc, &data_[(size_t)(userBase_ + u) * kNumMips * kTableSize]);
        }
        numWaves_ += kNumUserWaves;
    }

    bool userLoaded(int u) const { return u >= 0 && u < kNumUserWaves && userLoaded_[u]; }

private:
    // In-place radix-2 complex FFT (n = 2048). inverse: conjugate transform, no scaling.
    static void fft(std::vector<double>& re, std::vector<double>& im, bool inverse)
    {
        const size_t n = re.size();
        for (size_t i = 1, j = 0; i < n; ++i)
        {
            size_t bit = n >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) { std::swap(re[i], re[j]); std::swap(im[i], im[j]); }
        }
        for (size_t len = 2; len <= n; len <<= 1)
        {
            const double ang = 2.0 * 3.14159265358979323846 / (double)len * (inverse ? 1.0 : -1.0);
            const double wr = std::cos(ang), wi = std::sin(ang);
            for (size_t i = 0; i < n; i += len)
            {
                double cr = 1.0, ci = 0.0;
                for (size_t k = 0; k < len / 2; ++k)
                {
                    const size_t a = i + k, b = a + len / 2;
                    const double tr = re[b] * cr - im[b] * ci, ti = re[b] * ci + im[b] * cr;
                    re[b] = re[a] - tr; im[b] = im[a] - ti;
                    re[a] += tr;        im[a] += ti;
                    const double nr = cr * wr - ci * wi;
                    ci = cr * wi + ci * wr;
                    cr = nr;
                }
            }
        }
    }

    // One cycle -> kNumMips band-limited int16 tables (same harmonic limits as the generator).
    static void bandLimit(const std::vector<double>& cyc, int16_t* dst)
    {
        const size_t n = kTableSize;
        std::vector<double> re(cyc), im(n, 0.0);
        fft(re, im, false);
        std::vector<std::vector<double>> out(kNumMips, std::vector<double>(n));
        double peak = 1e-9;
        for (int m = 0; m < kNumMips; ++m)
        {
            const size_t hmax = std::min<size_t>(n / 2 - 1, (n / 2) >> m);
            std::vector<double> r(n, 0.0), i(n, 0.0);
            for (size_t k = 1; k <= hmax; ++k)
            {
                r[k] = re[k]; i[k] = im[k];
                r[n - k] = re[n - k]; i[n - k] = im[n - k];
            }
            fft(r, i, true);
            for (size_t s = 0; s < n; ++s) { out[m][s] = r[s] / (double)n; peak = std::max(peak, std::fabs(out[m][s])); }
        }
        const double scale = 0.95 / peak * 32767.0;
        for (int m = 0; m < kNumMips; ++m)
            for (size_t s = 0; s < n; ++s) dst[(size_t)m * n + s] = (int16_t)std::lround(out[m][s] * scale);
    }

    std::vector<int16_t> data_;
    int  builtin_ = 0, userBase_ = -1;
    bool userLoaded_[kNumUserWaves] = {};
    int  numWaves_ = 0;
    bool fromFile_ = false;
    bool fallback_ = false;
};

// Linear-interpolated table read. Returns int16 scale (multiply by kInt16ToFloat once per sample).
inline float readTable(const int16_t* t, uint32_t phase)
{
    const uint32_t i = phase >> kFracBits;
    const float frac = (float)(phase & kFracMask) * kFracScale;
    const float a = (float)t[i];
    const float b = (float)t[(i + 1) & kTableMask];
    return a + (b - a) * frac;
}

// Smallest mip that is alias free for a phase increment (cycles per sample).
inline int mipForIncrement(float inc)
{
    const float x = inc * (float)kTableSize;   // 2^m must be >= x
    if (x <= 1.0f) return 0;
    int m = 0;
    float p = 1.0f;
    while (p < x && m < kNumMips - 1) { p *= 2.0f; ++m; }
    return m;
}

} // namespace chimera
