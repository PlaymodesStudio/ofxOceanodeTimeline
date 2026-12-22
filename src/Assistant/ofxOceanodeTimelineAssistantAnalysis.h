//
//  ofxOceanodeTimelineAssistantAnalysis.h
//  ofxOceanodeTimeline
//
//  How the composition assistant "hears" (phase 4, docs/assistant.md): a
//  rendered WAV file measured into numbers a language model can reason about,
//  never raw audio.
//
//  - Loudness: peak and RMS in dBFS, integrated loudness in LUFS (BS.1770
//    K-weighting and gating), crest factor.
//  - Spectral balance: energy in six bands (sub, bass, low-mid, mid,
//    high-mid, air) relative to the whole; the strongest low partial as a
//    note (which note the low end sits on).
//  - Stereo: left/right balance, correlation, side against mid.
//  - Level per bar: the shape of the passage.
//  - Onsets against the grid: how many land on a 16th, how many sit late in
//    the swung place, and the ones that are neither, in milliseconds; and
//    whether the hits on the beat are late as a whole (a latency).
//  - Several stems: who owns each band, and which stems share the low end.
//
//  Pure (standard library only): tests/assistant_analysis_test.py compiles it
//  alone against synthesized files. Header only.
//

#pragma once

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace ofxOceanodeTimelineAssistant {
namespace analysis {

struct Audio {
    int rate = 0, channels = 0;
    std::vector<float> samples;   // interleaved
    size_t frames() const { return channels > 0 ? samples.size() / static_cast<size_t>(channels) : 0; }
    double seconds() const { return rate > 0 ? static_cast<double>(frames()) / rate : 0.0; }
};

// A RIFF/WAVE file: PCM 16/24/32 or float 32/64, any channel count. False with `error`.
inline bool readWav(const std::string& path, Audio& out, std::string& error, double maxSeconds = 600.0) {
    std::ifstream file(path, std::ios::binary);
    if(!file) { error = "Cannot open " + path; return false; }
    char riff[12];
    file.read(riff, 12);
    if(file.gcount() != 12 || std::memcmp(riff, "RIFF", 4) != 0 || std::memcmp(riff + 8, "WAVE", 4) != 0) { error = "Not a WAV file: " + path; return false; }
    int format = 0, bits = 0;
    bool haveFormat = false;
    while(file) {
        char id[4];
        uint32_t size = 0;
        file.read(id, 4);
        file.read(reinterpret_cast<char*>(&size), 4);
        if(file.gcount() != 4) break;
        if(std::memcmp(id, "fmt ", 4) == 0) {
            std::vector<unsigned char> fmt(size);
            file.read(reinterpret_cast<char*>(fmt.data()), size);
            if(size < 16) { error = "Bad fmt chunk."; return false; }
            format = fmt[0] | (fmt[1] << 8);
            out.channels = fmt[2] | (fmt[3] << 8);
            out.rate = static_cast<int>(fmt[4] | (fmt[5] << 8) | (fmt[6] << 16) | (static_cast<uint32_t>(fmt[7]) << 24));
            bits = fmt[14] | (fmt[15] << 8);
            if(format == 0xFFFE && size >= 26) format = fmt[24] | (fmt[25] << 8);   // extensible: the sub-format
            haveFormat = true;
        } else if(std::memcmp(id, "data", 4) == 0) {
            if(!haveFormat || out.channels <= 0 || out.rate <= 0) { error = "No format before the data."; return false; }
            const int bytes = bits / 8;
            if(bytes <= 0 || (format != 1 && format != 3)) { error = "Unsupported WAV encoding."; return false; }
            size_t count = size / static_cast<size_t>(bytes);
            const size_t most = static_cast<size_t>(maxSeconds * out.rate) * static_cast<size_t>(out.channels);
            count = std::min(count, most);
            std::vector<unsigned char> raw(count * static_cast<size_t>(bytes));
            file.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
            count = static_cast<size_t>(file.gcount()) / static_cast<size_t>(bytes);
            out.samples.resize(count);
            for(size_t i = 0; i < count; ++i) {
                const unsigned char* p = raw.data() + i * static_cast<size_t>(bytes);
                float v = 0.0f;
                if(format == 3 && bytes == 4) { std::memcpy(&v, p, 4); }
                else if(format == 3 && bytes == 8) { double d; std::memcpy(&d, p, 8); v = static_cast<float>(d); }
                else if(bytes == 2) v = static_cast<int16_t>(p[0] | (p[1] << 8)) / 32768.0f;
                else if(bytes == 3) v = static_cast<float>(static_cast<int32_t>((p[0] << 8) | (p[1] << 16) | (static_cast<uint32_t>(p[2]) << 24)) / 2147483648.0);
                else if(bytes == 4) { int32_t n; std::memcpy(&n, p, 4); v = static_cast<float>(n / 2147483648.0); }
                out.samples[i] = std::isfinite(v) ? v : 0.0f;
            }
            out.samples.resize(out.frames() * static_cast<size_t>(out.channels));
            return out.frames() > 0 ? true : (error = "Empty file.", false);
        } else {
            file.seekg(size + (size & 1), std::ios::cur);
        }
    }
    error = "No audio data in " + path;
    return false;
}

inline double dB(double power) { return power <= 1e-20 ? -200.0 : 10.0 * std::log10(power); }
inline std::string fmt(double value, int decimals = 1) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.*f", decimals, std::abs(value) < 0.5 * std::pow(10.0, -decimals) ? 0.0 : value);
    return buffer;
}
inline std::string dBText(double db) { return db <= -150.0 ? std::string("silent") : fmt(db) + " dB"; }
inline std::string hzNote(double hz) {
    if(hz <= 0.0) return "?";
    static const char* names[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    const double midi = 69.0 + 12.0 * std::log2(hz / 440.0);
    const int nearest = static_cast<int>(std::lround(midi));
    const int cents = static_cast<int>(std::lround((midi - nearest) * 100.0));
    return std::string(names[((nearest % 12) + 12) % 12]) + std::to_string(nearest / 12 - 1) + (cents == 0 ? "" : (cents > 0 ? " +" : " ") + std::to_string(cents) + " cents");
}

// The channels summed to one.
inline std::vector<float> mono(const Audio& audio) {
    std::vector<float> out(audio.frames());
    for(size_t i = 0; i < out.size(); ++i) {
        double sum = 0.0;
        for(int c = 0; c < audio.channels; ++c) sum += audio.samples[i * static_cast<size_t>(audio.channels) + static_cast<size_t>(c)];
        out[i] = static_cast<float>(sum / audio.channels);
    }
    return out;
}

// ---- Loudness (ITU-R BS.1770) ----

struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    double run(double x) { const double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
};
inline void kWeighting(int rate, Biquad& shelf, Biquad& highpass) {
    const double pi = 3.14159265358979323846;
    {   // high shelf: +4 dB above about 1.7 kHz
        const double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
        const double K = std::tan(pi * f0 / rate), Vh = std::pow(10.0, G / 20.0), Vb = std::pow(Vh, 0.4996667741545416);
        const double a0 = 1.0 + K / Q + K * K;
        shelf.b0 = (Vh + Vb * K / Q + K * K) / a0; shelf.b1 = 2.0 * (K * K - Vh) / a0; shelf.b2 = (Vh - Vb * K / Q + K * K) / a0;
        shelf.a1 = 2.0 * (K * K - 1.0) / a0; shelf.a2 = (1.0 - K / Q + K * K) / a0;
    }
    {   // high-pass at about 38 Hz
        const double f0 = 38.13547087602444, Q = 0.5003270373238773;
        const double K = std::tan(pi * f0 / rate), a0 = 1.0 + K / Q + K * K;
        highpass.b0 = 1.0; highpass.b1 = -2.0; highpass.b2 = 1.0;
        highpass.a1 = 2.0 * (K * K - 1.0) / a0; highpass.a2 = (1.0 - K / Q + K * K) / a0;
    }
}
// Integrated loudness, LUFS (-200: silent or too short to gate).
inline double lufs(const Audio& audio) {
    const size_t frames = audio.frames();
    const size_t block = static_cast<size_t>(0.4 * audio.rate), hop = block / 4;
    if(frames < block || hop == 0) return -200.0;
    std::vector<std::vector<double>> weighted(static_cast<size_t>(audio.channels), std::vector<double>(frames));
    for(int c = 0; c < audio.channels; ++c) {
        Biquad shelf, highpass;
        kWeighting(audio.rate, shelf, highpass);
        for(size_t i = 0; i < frames; ++i)
            weighted[static_cast<size_t>(c)][i] = highpass.run(shelf.run(audio.samples[i * static_cast<size_t>(audio.channels) + static_cast<size_t>(c)]));
    }
    std::vector<double> blocks;
    for(size_t start = 0; start + block <= frames; start += hop) {
        double sum = 0.0;
        for(int c = 0; c < audio.channels && c < 2; ++c)
            for(size_t i = start; i < start + block; ++i) sum += weighted[static_cast<size_t>(c)][i] * weighted[static_cast<size_t>(c)][i];
        // (A mono file counts once: -3 dB against the same signal on both sides.)
        blocks.push_back(sum / block);
    }
    auto loudness = [](double power) { return -0.691 + dB(power); };
    double sum = 0.0; size_t count = 0;
    for(double p : blocks) if(loudness(p) > -70.0) { sum += p; ++count; }
    if(count == 0) return -200.0;
    const double relative = loudness(sum / count) - 10.0;
    sum = 0.0; count = 0;
    for(double p : blocks) if(loudness(p) > -70.0 && loudness(p) > relative) { sum += p; ++count; }
    return count == 0 ? -200.0 : loudness(sum / count);
}

// ---- Spectrum ----

inline void fft(std::vector<std::complex<double>>& a) {
    const size_t n = a.size();
    for(size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for(; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if(i < j) std::swap(a[i], a[j]);
    }
    for(size_t len = 2; len <= n; len <<= 1) {
        const double angle = -2.0 * 3.14159265358979323846 / static_cast<double>(len);
        const std::complex<double> wlen(std::cos(angle), std::sin(angle));
        for(size_t i = 0; i < n; i += len) {
            std::complex<double> w(1.0, 0.0);
            for(size_t j = 0; j < len / 2; ++j) {
                const auto u = a[i + j], v = a[i + j + len / 2] * w;
                a[i + j] = u + v; a[i + j + len / 2] = u - v;
                w *= wlen;
            }
        }
    }
}
// The average power spectrum of `signal` (Hann windows of `size`, half overlapped); bin k is k x rate / size Hz.
inline std::vector<double> powerSpectrum(const std::vector<float>& signal, size_t size, size_t from = 0, size_t to = static_cast<size_t>(-1)) {
    to = std::min(to, signal.size());
    std::vector<double> power(size / 2 + 1, 0.0);
    std::vector<std::complex<double>> buffer(size);
    size_t windows = 0;
    auto window = [&](size_t start, size_t available) {
        for(size_t i = 0; i < size; ++i) {
            const double w = 0.5 - 0.5 * std::cos(2.0 * 3.14159265358979323846 * static_cast<double>(i) / static_cast<double>(size));
            buffer[i] = i < available ? signal[start + i] * w : 0.0;
        }
        fft(buffer);
        for(size_t k = 0; k < power.size(); ++k) power[k] += std::norm(buffer[k]);
        ++windows;
    };
    if(to <= from) return power;
    if(to - from < size) window(from, to - from);
    else for(size_t start = from; start + size <= to; start += size / 2) window(start, size);
    for(auto& p : power) p /= static_cast<double>(std::max<size_t>(1, windows));
    return power;
}

struct Band { const char* name; double low, high; };
inline const std::vector<Band>& bands() {
    static const std::vector<Band> list = {{"sub <60", 20, 60}, {"bass 60-150", 60, 150}, {"low-mid 150-400", 150, 400},
                                           {"mid 400-2k", 400, 2000}, {"high-mid 2k-6k", 2000, 6000}, {"air >6k", 6000, 20000}};
    return list;
}

// ---- One file, measured ----

struct Onset { double seconds = 0.0, strength = 0.0; };

struct Report {
    std::string name;
    double seconds = 0.0;
    int channels = 0, rate = 0;
    double peak = -200.0, rms = -200.0, loudness = -200.0;
    std::vector<double> bandDb;         // each band against the whole, dB
    std::vector<double> bandPower;      // absolute, for comparing stems
    double lowHz = 0.0;                 // the strongest partial under 250 Hz
    double balance = 0.0, correlation = 1.0, side = -200.0;   // L-R in dB, -1..1, side against mid in dB
    std::vector<double> barRms;         // dBFS per bar
    std::vector<Onset> onsets;
};

struct Grid { double bpm = 120.0, beatsPerBar = 4.0, startBeat = 0.0; };

inline std::vector<Onset> findOnsets(const std::vector<float>& signal, int rate) {
    // Energy in 10 ms frames every 5 ms; an onset is a rise of 6 dB or more
    // over the frame 20 ms before, at a local peak of the rise, at least
    // 45 ms after the last one and above a floor 40 dB under the loudest frame.
    const size_t hop = std::max<size_t>(1, static_cast<size_t>(rate * 0.005)), size = hop * 2;
    std::vector<double> energy;
    for(size_t start = 0; start + size <= signal.size(); start += hop) {
        double sum = 0.0;
        for(size_t i = start; i < start + size; ++i) sum += signal[i] * signal[i];
        energy.push_back(dB(sum / size));
    }
    std::vector<Onset> onsets;
    if(energy.size() < 8) return onsets;
    const double loudest = *std::max_element(energy.begin(), energy.end());
    std::vector<double> rise(energy.size(), 0.0);
    // (Before the file starts there is silence: a hit on its first sample is a rise too.)
    for(size_t i = 0; i < energy.size(); ++i) rise[i] = energy[i] - std::max(i >= 4 ? energy[i - 4] : -200.0, loudest - 60.0);
    double last = -1.0;
    for(size_t i = 0; i + 1 < energy.size(); ++i) {
        if(rise[i] < 6.0 || energy[i] < loudest - 40.0 || (i > 0 && rise[i] < rise[i - 1]) || rise[i] < rise[i + 1]) continue;
        // Where it starts, to the sample: the first sample around the rise that
        // reaches a tenth of the peak there (the frames only say roughly when).
        const size_t from = (i >= 6 ? i - 6 : 0) * hop, to = std::min(signal.size(), (i + 3) * hop);
        float top = 0.0f;
        for(size_t k = from; k < to; ++k) top = std::max(top, std::abs(signal[k]));
        size_t first = from;
        while(first < to && std::abs(signal[first]) < 0.1f * top) ++first;
        const double seconds = static_cast<double>(first) / rate;
        if(last >= 0.0 && seconds - last < 0.045) continue;
        onsets.push_back({seconds, rise[i]});
        last = seconds;
    }
    return onsets;
}

inline Report measure(const Audio& audio, const std::string& name, const Grid& grid) {
    Report r;
    r.name = name; r.seconds = audio.seconds(); r.channels = audio.channels; r.rate = audio.rate;
    const size_t frames = audio.frames();
    double peak = 0.0, sum = 0.0;
    for(float v : audio.samples) { peak = std::max(peak, static_cast<double>(std::abs(v))); sum += static_cast<double>(v) * v; }
    r.peak = dB(peak * peak);
    r.rms = dB(sum / std::max<size_t>(1, audio.samples.size()));
    r.loudness = lufs(audio);
    const auto m = mono(audio);
    // Bands.
    const size_t size = 8192;
    const auto spectrum = powerSpectrum(m, size);
    double total = 0.0;
    for(size_t k = 1; k < spectrum.size(); ++k) total += spectrum[k];
    for(const auto& band : bands()) {
        double p = 0.0;
        for(size_t k = 1; k < spectrum.size(); ++k) {
            const double hz = static_cast<double>(k) * audio.rate / size;
            if(hz >= band.low && hz < band.high) p += spectrum[k];
        }
        r.bandPower.push_back(p);
        r.bandDb.push_back(total > 0.0 ? dB(p / total) : -200.0);
    }
    // The strongest low partial, on a finer spectrum.
    {
        const size_t fine = 65536;
        const auto low = powerSpectrum(m, fine);
        size_t best = 0;
        double bestPower = 0.0;
        for(size_t k = 2; k + 1 < low.size(); ++k) {
            const double hz = static_cast<double>(k) * audio.rate / fine;
            if(hz < 25.0 || hz > 250.0) continue;
            if(low[k] > bestPower && low[k] >= low[k - 1] && low[k] >= low[k + 1]) { bestPower = low[k]; best = k; }
        }
        double lowTotal = 0.0;
        for(size_t k = 1; k < low.size(); ++k) lowTotal += low[k];
        if(best > 0 && bestPower > lowTotal * 1e-4) {
            const double a = std::log(low[best - 1] + 1e-30), b = std::log(low[best] + 1e-30), c = std::log(low[best + 1] + 1e-30);
            const double shift = (a - 2 * b + c) != 0.0 ? 0.5 * (a - c) / (a - 2 * b + c) : 0.0;
            r.lowHz = (static_cast<double>(best) + shift) * audio.rate / fine;
        }
    }
    // Stereo.
    if(audio.channels >= 2) {
        double ll = 0.0, rr = 0.0, lr = 0.0, mid = 0.0, side = 0.0;
        for(size_t i = 0; i < frames; ++i) {
            const double l = audio.samples[i * static_cast<size_t>(audio.channels)], rgt = audio.samples[i * static_cast<size_t>(audio.channels) + 1];
            ll += l * l; rr += rgt * rgt; lr += l * rgt;
            mid += (l + rgt) * (l + rgt) / 4.0; side += (l - rgt) * (l - rgt) / 4.0;
        }
        r.balance = dB(ll) - dB(rr);
        r.correlation = ll > 0.0 && rr > 0.0 ? lr / std::sqrt(ll * rr) : (ll > 0.0 || rr > 0.0 ? 0.0 : 1.0);
        r.side = mid > 0.0 ? dB(side / mid) : -200.0;
    }
    // Per bar.
    const double barSeconds = grid.beatsPerBar * 60.0 / std::max(1.0, grid.bpm);
    for(double start = 0.0; start + barSeconds * 0.5 < r.seconds && r.barRms.size() < 256; start += barSeconds) {
        const size_t a = static_cast<size_t>(start * audio.rate), b = std::min(frames, static_cast<size_t>((start + barSeconds) * audio.rate));
        double s = 0.0;
        for(size_t i = a; i < b; ++i) s += static_cast<double>(m[i]) * m[i];
        r.barRms.push_back(dB(s / std::max<size_t>(1, b - a)));
    }
    r.onsets = findOnsets(m, audio.rate);
    return r;
}

// ---- As text ----

inline std::string summary(const Report& r) {
    std::ostringstream out;
    out << r.name << ": " << fmt(r.seconds, 2) << " s, " << (r.channels == 1 ? "mono" : r.channels == 2 ? "stereo" : std::to_string(r.channels) + " channels");
    if(r.rms <= -150.0) { out << ", SILENT\n"; return out.str(); }
    out << "; loudness " << (r.loudness <= -150.0 ? std::string("too short to measure") : fmt(r.loudness) + " LUFS") << ", peak " << dBText(r.peak)
        << "FS, RMS " << dBText(r.rms) << "FS, crest " << fmt(r.peak - r.rms) << " dB\n";
    out << "  spectrum (share of the energy):";
    for(size_t i = 0; i < bands().size(); ++i) out << " " << bands()[i].name << " " << (r.bandDb[i] <= -90.0 ? std::string("none") : fmt(r.bandDb[i]) + " dB") << ";";
    out << "\n";
    if(r.lowHz > 0.0) out << "  strongest low partial: " << fmt(r.lowHz) << " Hz (" << hzNote(r.lowHz) << ")\n";
    if(r.channels >= 2) {
        out << "  stereo: " << (std::abs(r.balance) < 0.5 ? std::string("centred") : std::abs(r.balance) > 60.0 ? std::string(r.balance > 0 ? "left only" : "right only")
                                              : (r.balance > 0 ? "left louder by " : "right louder by ") + fmt(std::abs(r.balance)) + " dB")
            << ", correlation " << fmt(r.correlation, 2) << ", side " << (r.side <= -90.0 ? std::string("none (mono content)") : fmt(r.side) + " dB against mid");
        if(std::abs(r.balance) > 12.0) out << "  <- one-sided";
        if(r.correlation < 0.0) out << "  <- out of phase: it thins or vanishes in mono";
        out << "\n";
    }
    return out.str();
}

inline std::string barsText(const Report& r, const Grid& grid) {
    std::ostringstream out;
    out << "  level per bar (RMS dBFS):";
    const int first = static_cast<int>(std::floor(grid.startBeat / grid.beatsPerBar + 1e-9)) + 1;
    for(size_t i = 0; i < r.barRms.size(); ++i) out << " bar " << first + static_cast<int>(i) << " " << (r.barRms[i] <= -150.0 ? std::string("silent") : fmt(r.barRms[i])) << ";";
    out << "\n";
    return out.str();
}

// Onsets against the 16th grid (0.25 beat). A hit within 12 ms of a grid line
// is on it; one on an odd 16th that sits late is swung (its lateness as a
// fraction of the 16th is the swing it shows); the rest are listed.
// `fullMix`: a whole mix, where parts cover each other's attacks: only the
// count is given (timing is read from a stem).
inline std::string onsetsText(const Report& r, const Grid& grid, size_t list = 12, bool fullMix = false) {
    std::ostringstream out;
    if(r.onsets.empty()) { out << "  onsets: none found\n"; return out.str(); }
    if(fullMix) {
        out << "  onsets: " << r.onsets.size() << " clear attacks found in the mix (parts cover each other here: read a part's timing from its stem)\n";
        return out.str();
    }
    const double beatSeconds = 60.0 / std::max(1.0, grid.bpm), step = 0.25;
    int onGrid = 0, swung = 0;
    double onBeatLate = 0.0, swingSum = 0.0;
    int onBeat = 0;
    std::vector<std::string> odd;
    for(const auto& onset : r.onsets) {
        const double beat = grid.startBeat + onset.seconds / beatSeconds;
        const double index = beat / step;
        const long nearest = std::lround(index);
        const double offMs = (index - nearest) * step * beatSeconds * 1000.0;
        // (An odd 16th played late is nearer the 16th before the next one: measured from its own line.)
        const long line = static_cast<long>(std::floor(index + 1e-9));
        const double lateFraction = index - line;
        if(std::abs(offMs) <= 12.0) {
            ++onGrid;
            if(nearest % 4 == 0) { onBeatLate += offMs; ++onBeat; }
        } else if((line & 1) == 1 && lateFraction > 0.08 && lateFraction < 0.75) {
            ++swung;
            swingSum += lateFraction;
        } else if(odd.size() < list) {
            char buffer[96];
            std::snprintf(buffer, sizeof(buffer), "beat %.2f (%+.0f ms from the 16th)", beat, offMs);
            odd.push_back(buffer);
        } else odd.push_back("");
    }
    out << "  onsets: " << r.onsets.size() << " found; " << onGrid << " on a 16th (within 12 ms)";
    if(swung) out << ", " << swung << " swung (late on the off 16ths by " << fmt(swingSum / swung, 2) << " of a 16th on average)";
    const auto others = odd.size();
    if(others) {
        out << ", " << others << " off the grid:";
        for(size_t i = 0; i < odd.size() && i < list; ++i) if(!odd[i].empty()) out << " " << odd[i] << ";";
        if(others > list) out << " ...";
    }
    out << "\n";
    if(onBeat >= 3) {
        const double mean = onBeatLate / onBeat;
        out << "  hits on the beat sit " << (std::abs(mean) < 2.0 ? std::string("on it") : fmt(std::abs(mean)) + (mean > 0 ? " ms late" : " ms early")) << " on average"
            << (mean > 6.0 ? "  <- a steady lateness: something in the path adds latency" : "") << "\n";
    }
    return out.str();
}

// Several stems side by side: who owns each band, and who shares the low end.
inline std::string compare(const std::vector<Report>& stems) {
    std::ostringstream out;
    if(stems.size() < 2) return "";
    out << "STEMS COMPARED\n";
    std::vector<size_t> order(stems.size());
    for(size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return stems[a].loudness > stems[b].loudness; });
    out << "  loudest first:";
    for(size_t i : order) out << " " << stems[i].name << " " << (stems[i].loudness <= -150.0 ? std::string("(silent)") : fmt(stems[i].loudness) + " LUFS") << ";";
    out << "\n";
    for(size_t b = 0; b < bands().size(); ++b) {
        std::vector<std::pair<double, size_t>> ranked;
        for(size_t i = 0; i < stems.size(); ++i) if(b < stems[i].bandPower.size() && stems[i].bandPower[b] > 0.0) ranked.push_back({dB(stems[i].bandPower[b]), i});
        std::sort(ranked.rbegin(), ranked.rend());
        if(ranked.empty() || ranked.front().first < -110.0) continue;
        out << "  " << bands()[b].name << ":";
        int shown = 0;
        for(const auto& [db, i] : ranked) {
            if(db < ranked.front().first - 12.0 || shown >= 4) break;
            out << " " << stems[i].name << (shown == 0 ? "" : " (" + fmt(db - ranked.front().first) + " dB)") << ";";
            ++shown;
        }
        int close = 0;
        for(const auto& [db, i] : ranked) if(db >= ranked.front().first - 6.0) ++close;
        if(close >= 2 && b <= 1) out << "  <- " << close << " parts within 6 dB of each other down here: they will mask each other";
        out << "\n";
    }
    return out.str();
}

}  // namespace analysis
}  // namespace ofxOceanodeTimelineAssistant
