#pragma once
#include <ac4ims/decoder.h>

namespace ac4ims::cli {

enum class Format { float32, int24 };
enum class ClipAction { ask, abort, float32, proceed };

// Output settings belong to the CLI. The decoder always returns the
// original, delay-compensated double-precision samples.
struct WaveOptions {
    Format format = Format::float32;
    ClipAction clip = ClipAction::ask;
};

void write_wave(FileDecoder& decoder, const std::filesystem::path& path, WaveOptions options,
                double gain_db, bool headphones);
void stream_pcm(FileDecoder& decoder, Output output, double gain_db, bool headphones);

}  // namespace ac4ims::cli
