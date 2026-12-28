#include <ac4ims/decoder.h>
#include <ac4ims/version.h>
#include <algorithm>
#include <bit>
#include <charconv>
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
#endif

namespace {
namespace fs = std::filesystem;
using ac4ims::Sample;
static_assert(std::endian::native == std::endian::little && sizeof(float) == 4);

float pcm_float(double sample) {
    if (!(std::abs(sample) <= std::numeric_limits<float>::max()))
        throw std::runtime_error("sample outside float32 range");
    return static_cast<float>(sample);
}

class Wave {
    fs::path path_;
    std::FILE* file_ = nullptr;
    std::uint32_t count_ = 0;
    double peak_ = 0;

    void write(const void* data, std::size_t bytes) {
        if (std::fwrite(data, 1, bytes, file_) != bytes) throw std::runtime_error("WAV write failed");
    }
    void header() {
        // RIFF / WAVE_FORMAT_IEEE_FLOAT / fact / data
        auto word = [&](std::uint32_t v) { write(&v, 4); };
        write("RIFF", 4);
        word(48 + 8 * count_);
        write("WAVEfmt ", 8);
        word(16);
        word(3 | (2u << 16));
        word(ac4ims::sample_rate);
        word(8 * ac4ims::sample_rate);
        word(8 | (32u << 16));
        write("fact", 4);
        word(4);
        word(count_);
        write("data", 4);
        word(8 * count_);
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
    void append(std::span<const Sample> block) {
        if (!count_) header();
        if (block.size() > (UINT32_MAX - 48) / 8 - count_)
            throw std::runtime_error("output exceeds the RIFF WAV size limit");
        std::array<float, 2 * ac4ims::frame_size> buffer;
        std::size_t i = 0;
        for (auto& sample : block)
            for (double v : sample) {
                peak_ = std::max(peak_, std::abs(v));
                buffer[i++] = pcm_float(v);
            }
        write(buffer.data(), i * sizeof(float));
        count_ += std::uint32_t(block.size());
    }
    void finish(bool phones) {
        if (std::fseek(file_, 0, SEEK_SET)) throw std::runtime_error("WAV seek failed");
        header();
        if (std::fflush(file_)) throw std::runtime_error("WAV flush failed");
        int status = std::fclose(file_);
        file_ = nullptr;
        if (status) {
            std::error_code ec;
            fs::remove(path_, ec);
            throw std::runtime_error("WAV close failed");
        }
        std::printf("IMS %s, %u samples per channel, peak %.8f, no limiter\n",
                    phones ? "headphones" : "stereo core", count_, peak_);
    }
};

// Fixed little-endian header, followed by interleaved float32. No seeking
// or final length patch is required when the destination is a pipe.
void stream_pcm(const fs::path& path, const ac4ims::FileOptions& options, ac4ims::Output output) {
#ifdef _WIN32
    if (_setmode(_fileno(stdout), _O_BINARY) == -1) throw std::runtime_error("cannot open binary stdout");
#endif
    ac4ims::FileDecoder decoder(path, options, output);
    auto write = [](const void* data, std::size_t size) {
        if (std::fwrite(data, 1, size, stdout) != size) throw std::runtime_error("PCM pipe closed");
    };
    const std::uint32_t fields[]{1, ac4ims::sample_rate, output == ac4ims::Output::paired ? 4u : 2u};
    const auto count = decoder.sample_count();
    write("IMSF", 4);
    write(fields, sizeof fields);
    write(&count, sizeof count);
    std::array<float, ac4ims::frame_size * 4> pcm;
    while (decoder.position() < count) {
        auto block = decoder.read();
        std::size_t n = 0;
        auto append = [&](const Sample& pair) {
            for (double x : pair) pcm[n++] = pcm_float(x);
        };
        for (std::size_t i = 0; i < block.size(); ++i) {
            if (!block.stereo.empty()) append(block.stereo[i]);
            if (!block.binaural.empty()) append(block.binaural[i]);
        }
        write(pcm.data(), n * sizeof(float));
    }
    if (std::fflush(stdout)) throw std::runtime_error("PCM flush failed");
}

int positive(const fs::path& arg) {
    auto s = arg.string();
    int value;
    auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), value);
    if (ec != std::errc{} || end != s.data() + s.size() || value <= 0)
        throw std::runtime_error("expected a positive integer");
    return value;
}
}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) try {
#else
int main(int argc, char** argv) try {
#endif
    ac4ims::FileOptions opts;
    opts.seek_points = 0;  // Both WAV and pipe output are strictly sequential.
    bool stream = false;
    auto output = ac4ims::Output::single;
    std::vector<fs::path> args;
    for (int i = 1; i < argc; ++i) {
        fs::path arg(argv[i]);
        if (arg == "--version") {
            std::cout << "ac4ims " << ac4ims::version << '\n';
            return 0;
        }
        if (arg == "--help" || arg == "-h") {
            std::cout << "ac4ims INPUT OUTPUT.wav [options]\n"
                         "ac4ims INPUT --stream [--paired] [options]\n"
                         "ac4ims --version\n"
                         "  --stream  Write IMSF v1 header and interleaved float32 PCM to stdout\n"
                         "  --paired  Stereo L/R then binaural L/R (requires --headphones)\n"
                         "  options: --bands 1..64 --limit FRAMES --max-frames FRAMES --headphones PROFILE\n";
            return 0;
        }
        if (arg == "--stream")
            stream = true;
        else if (arg == "--paired")
            output = ac4ims::Output::paired;
        else if (arg == "--bands" || arg == "--limit" || arg == "--max-frames" || arg == "--headphones") {
            if (++i == argc || !*argv[i]) throw std::runtime_error("missing option value");
            if (arg == "--bands") opts.bands = positive(argv[i]);
            if (arg == "--limit") opts.limit = positive(argv[i]);
            if (arg == "--max-frames") opts.max_frames = positive(argv[i]);
            if (arg == "--headphones") opts.headphones = argv[i];
        } else if (arg.native().starts_with(fs::path("--").native()))
            throw std::runtime_error("unknown option, see --help");
        else
            args.push_back(arg);
    }
    if (stream) {
        if (args.size() != 1) throw std::runtime_error("expected INPUT --stream, see --help");
        stream_pcm(args[0], opts, output);
        return 0;
    }
    if (output == ac4ims::Output::paired) throw std::runtime_error("--paired requires --stream");
    if (args.size() != 2) throw std::runtime_error("expected INPUT OUTPUT.wav, see --help");
    Wave out(args[1]);
    ac4ims::decode_file(
        args[0], opts,
        [](void* dest, std::span<const Sample> block) { static_cast<Wave*>(dest)->append(block); }, &out);
    out.finish(!opts.headphones.empty());
    return 0;
} catch (const std::exception& e) {
    std::cerr << "ac4ims: " << e.what() << '\n';
    return 1;
}
