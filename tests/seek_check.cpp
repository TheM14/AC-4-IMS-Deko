// Compare each random read with the same subrange of a separate linear
// decode. Retain only short reference windows, even on album-length files.
#include <ac4ims/decoder.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using namespace ac4ims;
using Clock = std::chrono::steady_clock;
using Index = std::uint64_t;

struct Window {
    Index start, stop;
    std::vector<Sample> dry, wet;
};

void append(std::vector<Sample>& dest, std::span<const Sample> src, Index offset, Index count) {
    if (src.empty()) return;
    auto range = src.subspan(offset, count);
    dest.insert(dest.end(), range.begin(), range.end());
}

void compare(const std::vector<Sample>& ref, std::span<const Sample> actual, Index offset, Index count) {
    if (ref.empty() && actual.empty()) return;
    if (actual.size() < count || ref.size() < offset + count ||
        std::memcmp(ref.data() + offset, actual.data(), count * sizeof(Sample)) != 0)
        throw std::runtime_error("PCM differs after seek");
}

double check(FileDecoder& player, const Window& w) {
    auto start = Clock::now();
    player.seek(w.start);
    if (player.position() != w.start) throw std::runtime_error("wrong position after seek");
    auto block = player.read();
    auto elapsed = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    for (Index pos = w.start; pos < w.stop;) {
        if (block.empty() || pos + block.size() != player.position())
            throw std::runtime_error("gap in presentation");
        auto count = std::min<Index>(w.stop - pos, block.size());
        compare(w.dry, block.stereo, pos - w.start, count);
        compare(w.wet, block.binaural, pos - w.start, count);
        pos += count;
        if (pos < w.stop) block = player.read();
    }
    return elapsed;
}

void run(const std::filesystem::path& path, const FileOptions& options, Output output) {
    FileDecoder player(path, options, output);
    const auto n = player.sample_count();
    std::vector<Window> windows;
    auto add = [&](Index pos) {
        windows.push_back({pos, std::min<Index>(n, pos + 3 * frame_size + 17), {}, {}});
    };
    add(n - 1);
    for (Index i = 0; i < 24; ++i) add(((17 * i + 11) % 24 * n / 24 + 313 * i) % n);
    {
        FileDecoder linear(path, options, output);
        while (linear.position() < n) {
            auto pos = linear.position();
            auto block = linear.read();
            if (block.empty()) throw std::runtime_error("unexpected EOF");
            for (auto& w : windows) {
                auto first = std::max(pos, w.start), last = std::min(linear.position(), w.stop);
                if (first >= last) continue;
                append(w.dry, block.stereo, first - pos, last - first);
                append(w.wet, block.binaural, first - pos, last - first);
            }
        }
    }
    double cold = check(player, windows.front());
    std::vector<double> times;
    for (std::size_t i = 1; i < windows.size(); ++i) times.push_back(check(player, windows[i]));
    std::sort(times.begin(), times.end());
    std::cout << n << " samples, " << windows.size() << " bit-exact seeks. First seek to final sample: "
              << cold << " ms. Repeat median: " << (times[11] + times[12]) / 2
              << " ms, max: " << times.back() << " ms.\n";
}
}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) try {
#else
int main(int argc, char** argv) try {
#endif
    if (argc < 2 || argc > 4 || (argc == 4 && std::filesystem::path(argv[3]) != "--paired"))
        throw std::runtime_error("seek_check INPUT [PROFILE [--paired]]");
    ac4ims::FileOptions opts;
    if (argc > 2) opts.headphones = argv[2];
    run(argv[1], opts, argc == 4 ? ac4ims::Output::paired : ac4ims::Output::single);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
