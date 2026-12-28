#include "pcm_output.h"
#include <ac4ims/version.h>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
namespace fs = std::filesystem;
using namespace ac4ims::cli;

int positive(const fs::path& arg) {
    auto s = arg.string();
    int value;
    auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), value);
    if (ec != std::errc{} || end != s.data() + s.size() || value <= 0)
        throw std::runtime_error("expected a positive integer");
    return value;
}

double gain_db(const fs::path& arg) {
    auto s = arg.string();
    char* end;
    errno = 0;
    double value = std::strtod(s.c_str(), &end);
    if (s.empty() || s.find_first_not_of("+-0123456789.eE") != std::string::npos ||
        errno == ERANGE || *end || !std::isfinite(value) || std::abs(value) > 200)
        throw std::runtime_error("--gain-db expects a finite number from -200 to 200");
    return value;
}

Format format(const fs::path& arg) {
    if (arg == "float32") return Format::float32;
    if (arg == "int24") return Format::int24;
    throw std::runtime_error("expected WAV format float32 or int24");
}

ClipAction clip_action(const fs::path& arg) {
    if (arg == "ask") return ClipAction::ask;
    if (arg == "abort") return ClipAction::abort;
    if (arg == "float32") return ClipAction::float32;
    if (arg == "continue") return ClipAction::proceed;
    throw std::runtime_error("--clip-action expects ask, abort, float32 or continue");
}
}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) try {
#else
int main(int argc, char** argv) try {
#endif
    ac4ims::FileOptions opts;
    opts.seek_points = 0;
    bool stream = false;
    auto output = ac4ims::Output::single;
    WaveOptions wave;
    fs::path format_arg;
    bool clip_set = false;
    double db = 0;
    std::vector<fs::path> args;
    for (int i = 1; i < argc; ++i) {
        fs::path arg(argv[i]);
        auto value = [&]() -> fs::path {
            if (++i == argc || !*argv[i]) throw std::runtime_error("missing option value");
            return argv[i];
        };
        if (arg == "--version") {
            std::cout << "ac4ims " << ac4ims::version << '\n';
            return 0;
        }
        if (arg == "--help" || arg == "-h") {
            std::cout << "ac4ims INPUT OUTPUT.wav [options]\n"
                         "ac4ims INPUT --stream [--paired] [options]\n"
                         "ac4ims --version\n"
                         "  --headphones PROFILE  Render binaural audio instead of the stereo core\n"
                         "  --bands 1..64  --limit FRAMES  --max-frames FRAMES\n"
                         "  --gain-db DB          Manual gain from -200 to 200 dB (default 0)\n"
                         "  --format F            WAV format float32 (default) or int24\n"
                         "  --speaker-format F    WAV format for the stereo core\n"
                         "  --binaural-format F   WAV format with --headphones\n"
                         "  --clip-action A       On int24 overload, ask (default), abort, float32 or continue\n"
                         "                        Only continue permits clipping. No automatic attenuation.\n"
                         "  --stream              Write IMSF v1 float32 to stdout and levels to stderr\n"
                         "  --paired              Stereo L/R then binaural L/R (requires --headphones)\n";
            return 0;
        }
        if (arg == "--stream")
            stream = true;
        else if (arg == "--paired")
            output = ac4ims::Output::paired;
        else if (arg == "--bands")
            opts.bands = positive(value());
        else if (arg == "--limit")
            opts.limit = positive(value());
        else if (arg == "--max-frames")
            opts.max_frames = positive(value());
        else if (arg == "--headphones")
            opts.headphones = value();
        else if (arg == "--gain-db")
            db = gain_db(value());
        else if (arg == "--format" || arg == "--speaker-format" || arg == "--binaural-format") {
            if (!format_arg.empty()) throw std::runtime_error("specify only one WAV format option");
            format_arg = arg;
            wave.format = format(value());
        } else if (arg == "--clip-action") {
            clip_set = true;
            wave.clip = clip_action(value());
        } else if (arg.native().starts_with(fs::path("--").native()))
            throw std::runtime_error("unknown option, see --help");
        else
            args.push_back(arg);
    }
    bool headphones = !opts.headphones.empty();
    if (stream) {
        if (args.size() != 1) throw std::runtime_error("expected INPUT --stream, see --help");
        if (!format_arg.empty() || clip_set)
            throw std::runtime_error("WAV format and --clip-action are unavailable with --stream");
        ac4ims::FileDecoder decoder(args[0], opts, output);
        stream_pcm(decoder, output, db, headphones);
        return 0;
    }
    if (output == ac4ims::Output::paired) throw std::runtime_error("--paired requires --stream");
    if (args.size() != 2) throw std::runtime_error("expected INPUT OUTPUT.wav, see --help");
    if (format_arg == "--binaural-format" && !headphones)
        throw std::runtime_error("--binaural-format requires --headphones");
    if (format_arg == "--speaker-format" && headphones)
        throw std::runtime_error("--speaker-format requires stereo core output");
    ac4ims::FileDecoder decoder(args[0], opts);
    write_wave(decoder, args[1], wave, db, headphones);
    return 0;
} catch (const std::exception& e) {
    std::cerr << "ac4ims: " << e.what() << '\n';
    return 1;
}
