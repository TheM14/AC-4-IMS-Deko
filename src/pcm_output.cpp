#include "pcm_output.h"
#include <algorithm>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <unistd.h>
#endif

namespace ac4ims::cli {
namespace {
namespace fs = std::filesystem;
static_assert(std::endian::native == std::endian::little && sizeof(float) == 4);

float pcm_float(double sample) {
    if (!(std::abs(sample) <= std::numeric_limits<float>::max()))
        throw std::runtime_error("sample outside float32 range");
    return static_cast<float>(sample);
}

// Meter the float32 pair after user gain but before any integer clipping.
// Two overloaded channels at the same instant count as one sample frame.
struct Levels {
    double peak = 0;
    std::uint64_t over = 0;

    void convert(const Sample& pair, double gain, float* dest) {
        dest[0] = pcm_float(pair[0] * gain);
        dest[1] = pcm_float(pair[1] * gain);
        double level = std::max(std::abs(dest[0]), std::abs(dest[1]));
        peak = std::max(peak, level);
        if (level > 1) ++over;
    }
    double dbfs() const {
        return peak ? 20 * std::log10(peak) : -std::numeric_limits<double>::infinity();
    }
    void report(std::FILE* dest, double gain_db) const {
        std::fprintf(dest, "  gain          : %+.9g dB\n"
                           "  peak          : %.9g (%llu sample frame(s) above full scale)\n"
                           "  peak level    : %+.3f dBFS\n",
                     gain_db, peak, static_cast<unsigned long long>(over), dbfs());
        if (!over) return;
        // Suggest a replacement for --gain-db, not an additional attenuation.
        double suggested = std::floor((gain_db - dbfs() - 0.1) * 100) / 100;
        if (suggested >= -200)
            std::fprintf(dest, "  For 0.1 dB of headroom, rerun with --gain-db %.2f\n", suggested);
    }
};

ClipAction ask_clip_action() {
#ifdef _WIN32
    bool interactive = _isatty(_fileno(stdin)) != 0;
#else
    bool interactive = isatty(fileno(stdin)) != 0;
#endif
    if (!interactive)
        throw std::runtime_error("int24 would clip. Set --gain-db or choose --clip-action "
                                 "abort, float32 or continue");
    for (;;) {
        std::cerr << "Clip to int24 [i], write float32 [f, default] or abort [a]? ";
        std::string answer;
        if (!std::getline(std::cin, answer)) return ClipAction::abort;
        while (!answer.empty() && (answer.back() == ' ' || answer.back() == '\r')) answer.pop_back();
        for (auto& c : answer) c = char(std::tolower(static_cast<unsigned char>(c)));
        if (answer.empty() || answer == "f" || answer == "float" || answer == "float32")
            return ClipAction::float32;
        if (answer == "i" || answer == "int" || answer == "int24" || answer == "c" || answer == "continue")
            return ClipAction::proceed;
        if (answer == "a" || answer == "abort" || answer == "q" || answer == "quit" ||
            answer == "n" || answer == "no")
            return ClipAction::abort;
    }
}

class Wave {
    fs::path path_;
    std::FILE* file_ = nullptr;

    void write(const void* data, std::size_t bytes) {
        if (std::fwrite(data, 1, bytes, file_) != bytes) throw std::runtime_error("WAV write failed");
    }
    void header(Format format, std::uint64_t samples) {
        bool integer = format == Format::int24;
        unsigned align = integer ? 6 : 8;
        unsigned overhead = integer ? 36 : 48;
        if (samples > (UINT32_MAX - overhead) / align)
            throw std::runtime_error("output exceeds the RIFF WAV size limit");
        auto count = static_cast<std::uint32_t>(samples);
        auto word = [&](std::uint32_t v) { write(&v, 4); };
        write("RIFF", 4);
        word(overhead + align * count);
        write("WAVEfmt ", 8);
        word(16);
        word((integer ? 1u : 3u) | (2u << 16));
        word(sample_rate);
        word(align * sample_rate);
        word(align | ((integer ? 24u : 32u) << 16));
        if (!integer) {
            write("fact", 4);
            word(4);
            word(count);
        }
        write("data", 4);
        word(align * count);
    }
    void write_int24(std::span<const float> pcm) {
        // Multiply in float32, truncate towards zero, then emit the low
        // three bytes in little-endian order.
        std::array<std::uint8_t, 6 * frame_size> packed;
        auto* p = packed.data();
        for (float x : pcm) {
            float scaled = std::clamp(x, -1.0f, 1.0f) * 8388607.0f;
            auto bits = static_cast<std::uint32_t>(static_cast<std::int32_t>(scaled));
            *p++ = static_cast<std::uint8_t>(bits);
            *p++ = static_cast<std::uint8_t>(bits >> 8);
            *p++ = static_cast<std::uint8_t>(bits >> 16);
        }
        write(packed.data(), 3 * pcm.size());
    }

public:
    explicit Wave(fs::path path) : path_(std::move(path)) {
        auto ext = path_.extension().string();
        for (auto& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
        if (ext != ".wav") throw std::runtime_error("output must be a new .wav file");
#ifdef _WIN32
        _wfopen_s(&file_, path_.c_str(), L"wbx");
#else
        file_ = std::fopen(path_.c_str(), "wbx");
#endif
        if (!file_) throw std::runtime_error("cannot create output, specify a new .wav file");
    }
    Wave(const Wave&) = delete;
    ~Wave() {
        if (!file_) return;
        std::fclose(file_);
        std::error_code ec;
        fs::remove(path_, ec);
    }
    Levels render(FileDecoder& decoder, Format format, double gain, bool allow_clip) {
        if (std::fseek(file_, 0, SEEK_SET)) throw std::runtime_error("WAV seek failed");
        header(format, decoder.sample_count());
        Levels levels;
        std::array<float, 2 * frame_size> pcm;
        while (decoder.position() < decoder.sample_count()) {
            auto view = decoder.read();
            auto block = view.stereo.empty() ? view.binaural : view.stereo;
            for (std::size_t i = 0; i < block.size(); ++i)
                levels.convert(block[i], gain, pcm.data() + 2 * i);
            if (format == Format::float32)
                write(pcm.data(), 2 * block.size() * sizeof(float));
            else if (!levels.over || allow_clip)
                write_int24(std::span(pcm).first(2 * block.size()));
        }
        return levels;
    }
    void finish() {
        if (std::fflush(file_)) throw std::runtime_error("WAV flush failed");
        int status = std::fclose(file_);
        file_ = nullptr;
        if (status) {
            std::error_code ec;
            fs::remove(path_, ec);
            throw std::runtime_error("WAV close failed");
        }
    }
};
}  // namespace

void write_wave(FileDecoder& decoder, const fs::path& path, WaveOptions options,
                double gain_db, bool headphones) {
    Wave out(path);
    double gain = std::pow(10.0, gain_db / 20);
    auto format = options.format;
    bool allow_clip = options.clip == ClipAction::proceed;
    auto levels = out.render(decoder, format, gain, allow_clip);
    if (format == Format::int24 && levels.over) {
        if (!allow_clip) {
            if (options.clip != ClipAction::float32) {
                std::fputs("[clip] int24 would clip.\n", stderr);
                levels.report(stderr, gain_db);
            }
            auto action = options.clip == ClipAction::ask ? ask_clip_action() : options.clip;
            if (action == ClipAction::abort) throw std::runtime_error("int24 output cancelled");
            if (action == ClipAction::float32) format = Format::float32;
            // Only an overload requiring a decision needs a second pass.
            // The replacement WAV is at least as long as the partial int24 file.
            decoder.seek(0);
            levels = out.render(decoder, format, gain, true);
        }
        std::fputs(format == Format::int24 ? "[clip] Clipped int24 samples to [-1,1].\n"
                                           : "[clip] Switched to float32 without clipping.\n", stderr);
    }
    out.finish();
    std::printf("IMS %s\n  output samples: %llu\n  format        : %s\n",
                headphones ? "headphones" : "stereo core",
                static_cast<unsigned long long>(decoder.sample_count()),
                format == Format::int24 ? "int24" : "float32");
    levels.report(stdout, gain_db);
}

// IMSF v1 always carries interleaved float32. Keep stdout binary-only.
void stream_pcm(FileDecoder& decoder, Output output, double gain_db, bool headphones) {
#ifdef _WIN32
    if (_setmode(_fileno(stdout), _O_BINARY) == -1) throw std::runtime_error("cannot open binary stdout");
#endif
    auto write = [](const void* data, std::size_t size) {
        if (std::fwrite(data, 1, size, stdout) != size) throw std::runtime_error("PCM pipe closed");
    };
    const std::uint32_t fields[]{1, sample_rate, output == Output::paired ? 4u : 2u};
    const auto count = decoder.sample_count();
    write("IMSF", 4);
    write(fields, sizeof fields);
    write(&count, sizeof count);
    std::array<float, frame_size * 4> pcm;
    double gain = std::pow(10.0, gain_db / 20);
    Levels dry, wet;
    while (decoder.position() < count) {
        auto block = decoder.read();
        std::size_t n = 0;
        for (std::size_t i = 0; i < block.size(); ++i) {
            if (!block.stereo.empty()) {
                dry.convert(block.stereo[i], gain, pcm.data() + n);
                n += 2;
            }
            if (!block.binaural.empty()) {
                wet.convert(block.binaural[i], gain, pcm.data() + n);
                n += 2;
            }
        }
        write(pcm.data(), n * sizeof(float));
    }
    if (std::fflush(stdout)) throw std::runtime_error("PCM flush failed");
    if (!headphones || output == Output::paired) {
        std::fputs("IMS stereo core\n", stderr);
        dry.report(stderr, gain_db);
    }
    if (headphones) {
        std::fputs("IMS headphones\n", stderr);
        wet.report(stderr, gain_db);
    }
}
}  // namespace ac4ims::cli
