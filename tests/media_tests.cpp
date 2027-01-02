#include <ac4ims/decoder.h>
#include "fixtures.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
using namespace ac4ims;
using Bytes = std::vector<std::uint8_t>;
using Pcm = std::span<const Sample>;
namespace fs = std::filesystem;

void check(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}
template <typename F> void rejects(F fn) {
    try {
        fn();
    } catch (const std::runtime_error&) {
        return;
    }
    throw std::runtime_error("invalid input accepted");
}
void identical(Pcm actual, Pcm expected) {
    check(actual.size() == expected.size() &&
              !std::memcmp(actual.data(), expected.data(), actual.size_bytes()),
          "PCM differs from continuous decoding");
}

void write(const fs::path& path, const Bytes& bytes) {
    std::ofstream file(path, std::ios::binary);
    file.exceptions(std::ios::failbit | std::ios::badbit);
    file.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

void profile(const fs::path& path) {
    std::array<int, 15691> a{0x7072, 0, 1, 1, 0, 64, 3, 0, 1, 25, 20, 11, 36, 3, 1, 2, 3,
                             24576, 24576, 24576, 0, 16384, 0, 0, -8192};
    int delays[]{25, 23, 17, 8, 7};
    std::copy_n(delays, 5, &a[1045]);
    a[1050] = 8192;
    for (unsigned i = 0; i < 16; ++i)
        a[1562 + i] = std::popcount((i / 4) & (i % 4)) % 2 ? -16384 : 16384;
    a[1578] = 16384;
    a[1834] = 24000;
    a[1] = 0xa569;
    for (std::size_t i = 2; i < a.size(); ++i) a[1] ^= a[i] & 0xffff;
    std::ofstream file(path);
    file.exceptions(std::ios::failbit | std::ios::badbit);
    file << R"({"personalized_hrtf":{"virtualizer_parameters":{"rosella_coefficients":[)" << a[0];
    for (std::size_t i = 1; i < a.size(); ++i) file << ',' << a[i];
    file << "]}}}";
}

Bytes words(std::initializer_list<unsigned> values) {
    Bytes out;
    for (auto n : values)
        for (int shift : {24, 16, 8, 0}) out.push_back(std::uint8_t(n >> shift));
    return out;
}
Bytes operator+(Bytes left, const Bytes& right) {
    left.insert(left.end(), right.begin(), right.end());
    return left;
}
Bytes box(std::string_view type, const Bytes& payload) {
    return words({unsigned(payload.size() + 8)}) + Bytes(type.begin(), type.end()) + payload;
}

// Pack the same access units as one MP4 chunk or fragment. The optional
// edit can begin or end on any sample, including a single drain sample.
Bytes movie(const Bytes& raw, bool fragment, unsigned start = 0, unsigned length = 0) {
    Bytes payload, sizes;
    for (std::size_t pos = 0; pos < raw.size();) {
        auto n = unsigned(raw.at(pos + 2) * 256 + raw.at(pos + 3));
        payload.insert(payload.end(), raw.begin() + pos + 4, raw.begin() + pos + 4 + n);
        sizes = std::move(sizes) + words({n});
        pos += n + 4 + 2 * (raw[pos + 1] & 1);
    }
    unsigned count = unsigned(sizes.size() / 4);
    Bytes entry(28);
    entry[7] = 1;
    auto tables = box("stsd", words({0, 1}) + box("ac-4", entry));
    if (!fragment)
        tables = tables + box("stsz", words({0, 0, count}) + sizes) +
                 box("stsc", words({0, 1, 1, count, 1})) + box("stts", words({0, 1, count, frame_size})) +
                 box("stco", words({0, 1, 8}));
    auto dinf = box("dinf", box("dref", words({0, 1}) + box("url ", words({1}))));
    auto clock = words({0, 0, 0, sample_rate, count * frame_size});
    auto media = box("mdhd", clock) + box("hdlr", words({0, 0, 0x736f756e})) +
                 box("minf", dinf + box("stbl", tables));
    auto track = box("tkhd", words({1, 0, 0, 1})) + box("mdia", media);
    if (length) track = track + box("edts", box("elst", words({0, 1, length, start, 0x10000})));
    auto moov = box("mvhd", clock) + box("trak", track);
    auto data = box("mdat", payload);
    if (!fragment) return data + box("moov", moov);
    moov = moov + box("mvex", box("trex", words({0, 1, 1, frame_size, 0, 0})));
    auto traf = box("tfhd", words({1, 1, 0, 8})) + box("tfdt", words({0, 0})) +
                box("trun", words({0x200, count}) + sizes);
    return data + box("moov", moov) + box("moof", box("mfhd", words({0, 1})) + box("traf", traf));
}

void check_energy(Pcm samples, std::span<const double> expected) {
    check(samples.size() == expected.size() * frame_size, "wrong presentation length");
    for (double value : expected) {
        double sum = 0;
        for (auto s : samples.first(frame_size)) sum += s[0] * s[0] + s[1] * s[1];
        check(std::abs(sum - value) < 1e-11 * std::max(1., value), "frame energy mismatch");
        samples = samples.subspan(frame_size);
    }
}

void playback(const fs::path& path, FileOptions opts, Output output, Pcm dry, Pcm wet, unsigned trim = 0) {
    FileDecoder player(path, opts, output);
    const auto n = player.sample_count();
    check(n == std::max(dry.size(), wet.size()) && player.position() == 0, "wrong sample count");
    auto read = [&] {
        auto pos = player.position();
        auto block = player.read();
        check(block.size() > 0 && block.size() <= frame_size && player.position() == pos + block.size()
                  && player.position() <= n, "incorrect position");
        check(block.stereo.empty() == dry.empty() && block.binaural.empty() == wet.empty(), "wrong mode");
        if (!dry.empty()) identical(block.stereo, dry.subspan(pos, block.size()));
        if (!wet.empty()) identical(block.binaural, wet.subspan(pos, block.size()));
    };
    // Populate checkpoints by seeking on a fresh decoder. Re-enter the
    // drain block, jump both ways and cover the entire suffix of each seek.
    auto suffix = [&](std::uint64_t pos) {
        player.seek(pos);
        check(player.position() == pos, "seek position mismatch");
        while (player.position() < n) read();
        check(player.read().empty() && player.read().empty(), "EOF was not stable");
    };
    suffix(n - 1);
    rejects([&] { player.seek(n + 1); });
    check(player.position() == n, "failed seek changed position");
    auto delay = opts.headphones.empty() ? 736 : 1120;
    auto boundary = 64 * frame_size - delay - trim;
    if (n > boundary + 1) {
        for (auto pos : {boundary - 1, boundary, boundary + 1}) {
            player.seek(pos);
            read();
        }
        player.seek(n / 4);
        player.seek(n / 3);
        read();
        player.seek(3 * n / 4);
        read();
    }
    suffix(n / 2);
    suffix(0);
}

void sync_frames(const fs::path& path, const Bytes& frame) {
    auto extended = frame;
    extended.insert(extended.begin() + 2, {0xff, 0xff, 0});
    write(path, extended);
    auto pcm = decode_input(path);
    write(path, frame);
    identical(pcm, decode_input(path));

    // Invalid frames must not add 2048 samples to the file index.
    for (auto empty : {Bytes{0xac, 0x40, 0, 0}, Bytes{0xac, 0x40, 0xff, 0xff, 0, 0, 0},
                       Bytes{0xac, 0x41, 0, 0, 0, 0}}) {
        write(path, frame + empty);
        rejects([&] { FileDecoder player(path); });
    }
}

void missing_updates(const fs::path& path, Bytes frame, const FileOptions& opts) {
    // Preserve the SIMPLE audio and replace the metadata with a valid
    // tools field and no EMDF. Start in stereo, then hold a nontrivial mix.
    auto empty = frame;
    empty.resize(30);
    empty[3] = 26;
    empty[15] = 12;
    empty[29] = 0x20;
    // The next fixture packet uses temporal differences from the first.
    Bytes rest(std::begin(fixture::stream) + frame.size(), std::end(fixture::stream));
    write(path, empty + rest);
    rejects([&] { decode_input(path, opts); });

    auto error = [](Pcm a, Pcm b) {
        check(a.size() == b.size(), "metadata gap changed the output length");
        double peak = 0;
        for (std::size_t i = 0; i < a.size(); ++i)
            for (int ch = 0; ch < 2; ++ch) {
                check(std::isfinite(a[i][ch] - b[i][ch]), "non-finite output");
                peak = std::max(peak, std::abs(a[i][ch] - b[i][ch]));
            }
        return peak;
    };
    for (int span : {1, 2}) {
        if (span == 2) frame[39] |= 0x80;  // frames left in payload 18
        Bytes held = empty + empty + frame, repeated = held;
        for (int i = 1; i <= 66; ++i) {
            held.insert(held.end(), empty.begin(), empty.end());
            const auto& packet = i % span ? empty : frame;
            repeated.insert(repeated.end(), packet.begin(), packet.end());
        }
        write(path, repeated + rest);
        const auto reference = decode_input(path, opts);
        write(path, held + rest);
        const auto dry = decode_input(path), wet = decode_input(path, opts);
        check(error(Pcm(dry).first(frame_size), Pcm(wet).first(frame_size)) < 1e-13, "startup mix");
        auto at_gap = [](Pcm pcm) { return pcm.subspan(64 * frame_size, frame_size); };
        check(error(at_gap(dry), at_gap(wet)) > 1e-6, "lost IMS mix");
        check(error(reference, wet) < 1e-13, "IMS hold differs from repeated updates");
        playback(path, opts, Output::paired, dry, wet);
    }
}

void seek_after_envelope_loss(const fs::path& path, const Bytes& first, const FileOptions& opts) {
    // The left signal index in the last FIXVAR envelope reaches 71.
    // Its tail crosses the packet boundary. The following VARFIX and
    // FIXFIX packets depend on it until a fresh configuration arrives.
    constexpr std::uint8_t refresh[] = {
        0x53, 0xde, 0x06, 0x60, 0x0a, 0x10, 0x3f, 0x58, 0x05, 0x08, 0x1f, 0xac, 0x01, 0x08,
        0x4c, 0xe0, 0x30, 0x01, 0x00, 0x00, 0x60, 0x00, 0x07, 0xf0};
    constexpr std::uint8_t healthy[] = {
        0x43, 0x30, 0x05, 0x08, 0x1f, 0xac, 0x02, 0x84, 0x0f, 0xd6, 0x2d, 0x4d, 0x6a, 0x68,
        0x13, 0x38, 0x0c, 0x00, 0x40, 0x00, 0x00, 0x18, 0x00, 0x03, 0x00, 0x00, 0x0f, 0xe7,
        0xf0};
    constexpr std::uint8_t damaged[] = {
        0x43, 0x30, 0x05, 0x08, 0x1f, 0xac, 0x02, 0x84, 0x0f, 0xd6, 0x2d, 0x4d, 0x6a, 0x68,
        0x13, 0x38, 0x0c, 0x00, 0x40, 0x00, 0x00, 0x7f, 0xfe, 0xa6, 0x00, 0x00, 0xc0, 0x00,
        0x03, 0xf9, 0xfc};
    constexpr std::uint8_t after_tail[] = {
        0x43, 0x30, 0x05, 0x08, 0x1f, 0xac, 0x02, 0x84, 0x0f, 0xd6, 0x30, 0x58, 0x31, 0x33,
        0x80, 0xc0, 0x00, 0x0c, 0x00, 0x00, 0xfe, 0x00};
    constexpr std::uint8_t dependent[] = {
        0x43, 0x30, 0x05, 0x08, 0x1f, 0xac, 0x02, 0x84, 0x0f, 0xd6, 0x04, 0x31, 0x33, 0x80,
        0xc0, 0x00, 0x0c, 0x00, 0x00, 0xfe, 0x00};
    auto make = [&](std::span<const std::uint8_t> tail) {
        Bytes packets;
        for (int i = 0; i < 76; ++i) {
            bool start = i == 0 || i == 69;
            std::span<const std::uint8_t> audio = dependent;
            if (start) audio = refresh;
            if (i == 62) audio = tail;
            if (i == 63) audio = after_tail;
            // Reuse the fixture's AC40 header. The first spatial update
            // arrives during the loss, immediately before checkpoint 64.
            Bytes packet(first.begin(), first.begin() + 20);
            packet[4] = std::uint8_t(0x80 | (i >> 4));
            packet[5] = std::uint8_t((i << 4) | 7);
            if (!start) packet[12] &= ~0x08;
            packet[19] = std::uint8_t(audio.size() * 2);
            packet.insert(packet.end(), audio.begin(), audio.end());
            if (i == 63)
                packet.insert(packet.end(), first.begin() + 28, first.end());
            else
                packet.insert(packet.end(), {0x00, 0x20});
            packet[3] = std::uint8_t(packet.size() - 4);
            packet[15] = std::uint8_t(packet.size() - 18);
            packets.insert(packets.end(), packet.begin(), packet.end());
        }
        return packets;
    };
    write(path, make(healthy));
    const auto reference = decode_input(path);
    const auto packets = make(damaged);
    write(path, packets);
    const auto dry = decode_input(path), wet = decode_input(path, opts);
    check(dry.size() == 76 * frame_size && reference.size() == dry.size() && wet.size() == dry.size(),
          "A-SPX recovery changed output length");
    double change = 0, spatial = 0;
    for (std::size_t i = 0; i < dry.size(); ++i) {
        check(dry[i][1] == reference[i][1], "A-SPX loss affected the healthy channel");
        if (i >= 65 * frame_size && i < 68 * frame_size) {
            change = std::max(change, std::abs(dry[i][0] - reference[i][0]));
            spatial = std::max(spatial, std::abs(wet[i][1] - dry[i][1]));
        }
    }
    check(change > 1e-6 && spatial > 1e-6, "lost A-SPX dependency or IMS update");
    identical(Pcm(dry).subspan(71 * frame_size), Pcm(reference).subspan(71 * frame_size));
    playback(path, opts, Output::paired, dry, wet);

    // Start an MP4 edit during the loss. Pre-roll must reconstruct the
    // pending tail and the new spatial matrix even when no PCM is returned.
    const auto edit = path.parent_path() / "recovery.m4a";
    constexpr unsigned start = 63 * frame_size + 751, length = 9 * frame_size + 127;
    write(edit, movie(packets, false, start, length));
    playback(edit, opts, Output::paired, Pcm(dry).subspan(start, length), Pcm(wet).subspan(start, length), start);
}

void failed_update(const fs::path& path, const Bytes& frame, const FileOptions& opts, Pcm dry, Pcm wet) {
    // Keep the audio intact but clear the tools field of the second
    // SIMPLE packet. IMS parsing fails after the paired core advances.
    auto broken = frame;
    broken.at(29) = 0;
    write(path, frame + broken);
    FileDecoder player(path, opts, Output::paired);
    const auto n = player.read().size();
    rejects([&] { player.read(); });
    check(player.position() == n, "failed decode advanced the cursor");
    player.seek(0);
    auto first = player.read();
    identical(first.stereo, dry.first(n));
    identical(first.binaural, wet.first(n));
    rejects([&] { player.read(); });
}

void short_read(const fs::path& path, Pcm dry) {
    // Index enough packets to evict the first page. A short read must
    // never enter the cache, even if the caller immediately retries.
    Bytes large;
    while (large.size() < 256 * 1024)
        large.insert(large.end(), std::begin(fixture::stream), std::end(fixture::stream));
    write(path, large);
    FileDecoder player(path);
    write(path, {0});
    rejects([&] { player.read(); });
    rejects([&] { player.read(); });
    write(path, large);
    identical(player.read().stereo, dry.first(frame_size - Decoder().delay_samples()));
}

void callback_options(const fs::path& path, FileOptions opts) {
    // The caller can reuse its options while this decode is running.
    opts.limit = 1;
    decode_file(
        path, opts,
        [](void* context, Pcm block) {
            check(!block.empty(), "callback lost the selected output");
            static_cast<FileOptions*>(context)->headphones.clear();
        },
        &opts);
}

void test(const fs::path& dir) {
    fs::create_directories(dir);
    const auto raw = dir / "synthetic.ac4", phones = dir / "synthetic.personalized_headphone";
    const auto m4a = dir / "edit.m4a", mov = dir / "fragment.mov";
    profile(phones);
    FileOptions opts;
    opts.headphones = phones;
    Bytes packets(std::begin(fixture::stream), std::end(fixture::stream));
    write(raw, packets);
    check_energy(decode_input(raw), fixture::stereo_energy);
    check_energy(decode_input(raw, opts), fixture::binaural_energy);

    // 270 frames cross multiple checkpoints, including the boundaries of
    // predicted one/two-frame IMS updates and changes in the A-SPX grid.
    for (int i = 1; i < 9; ++i)
        packets.insert(packets.end(), std::begin(fixture::stream), std::end(fixture::stream));
    write(raw, packets);
    const auto dry = decode_input(raw), wet = decode_input(raw, opts);
    Bytes first(packets.begin(), packets.begin() + 4 + packets[2] * 256 + packets[3]);
    sync_frames(dir / "sync.ac4", first);
    missing_updates(dir / "hold.ac4", first, opts);
    seek_after_envelope_loss(dir / "recovery.ac4", first, opts);
    failed_update(dir / "update.ac4", first, opts, dry, wet);
    short_read(dir / "retry.ac4", dry);
    callback_options(raw, opts);
    playback(raw, {}, Output::single, dry, {});
    playback(raw, opts, Output::single, {}, wet);
    playback(raw, opts, Output::paired, dry, wet);
    write(mov, movie(packets, true));
    opts.seek_points = 1;
    playback(mov, opts, Output::paired, dry, wet);
    constexpr unsigned start = 2128, length = 448001;
    write(m4a, movie(packets, false, start, length));
    opts.seek_points = 96;
    playback(m4a, opts, Output::paired, Pcm(dry).subspan(start, length), Pcm(wet).subspan(start, length), start);
    opts.seek_points = 0;
    playback(raw, opts, Output::paired, dry, wet);
    write(m4a, movie(packets, false, unsigned(dry.size() - 1), 1));
    playback(m4a, opts, Output::paired, Pcm(dry).last(1), Pcm(wet).last(1));
    opts.limit = 1;
    rejects([&] { FileDecoder d(m4a, opts); });
    opts.max_frames = 269;
    for (const auto& path : {raw, mov, m4a}) rejects([&] { FileDecoder d(path, opts); });
    opts = {};
    opts.bands = 17;
    opts.limit = 129;
    auto low = decode_input(raw, opts);
    opts.headphones = phones;
    auto room = decode_input(raw, opts);
    playback(raw, opts, Output::paired, low, room);

    // Vary presentation levels across seek points. MP4 uses only the raw
    // access units, so the original sync CRCs are discarded by movie().
    for (std::size_t pos = 0, i = 0; pos < packets.size(); ++i) {
        packets.at(pos + 4 + 13) = std::uint8_t((i * 17) % 128);
        pos += 4 + packets[pos + 2] * 256 + packets[pos + 3] + 2 * (packets[pos + 1] & 1);
    }
    write(mov, movie(packets, true));
    opts = {};
    opts.target_level = -31;
    auto scaled = decode_input(mov, opts);
    opts.headphones = phones;
    playback(mov, opts, Output::paired, scaled, decode_input(mov, opts));
}
}  // namespace

int main(int argc, char** argv) try {
    check(argc == 2, "expected a directory for synthetic test files");
    test(fs::path(argv[1]));
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
