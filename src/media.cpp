#include "media.h"
#include <algorithm>
#include <cctype>
#include <cmath>

namespace ac4ims::detail {
Source::Source(const std::filesystem::path& path) : file_(path, std::ios::binary | std::ios::ate) {
    require(bool(file_), "cannot open input");
    auto n = file_.tellg();
    require(n > 0, "empty or unreadable input");
    length = static_cast<Offset>(n);
}

void Source::read(Offset pos, std::span<std::uint8_t> dst) {
    require(pos <= length && dst.size() <= length - pos, "read outside input");
    constexpr Offset page_size = 16384;
    while (!dst.empty()) {
        auto start = pos - pos % page_size;
        auto page =
            std::find_if(pages_.begin(), pages_.end(), [&](const Page& p) { return p.start == start; });
        if (page == pages_.end()) {
            page = pages_.begin() + (next_++ % pages_.size());
            // Neither the evicted page nor a partial read is a cache hit.
            page->start = UINT64_MAX;
            page->data.resize(static_cast<std::size_t>(std::min(page_size, length - start)));
            file_.clear();
            file_.seekg(static_cast<std::streamoff>(start));
            require(bool(file_.read(reinterpret_cast<char*>(page->data.data()), page->data.size())),
                    "short read from input");
            page->start = start;
        }
        auto local = static_cast<std::size_t>(pos - start);
        auto n = std::min(dst.size(), page->data.size() - local);
        std::copy_n(page->data.data() + local, n, dst.data());
        dst = dst.subspan(n);
        pos += n;
    }
}

Track sync_stream(Source& source) {
    Track track;
    Buffer packet;
    for (Offset pos = 0; pos < source.length;) {
        require(track.packets.size() < source.max_frames, "input exceeds frame limit");
        std::array<std::uint8_t, 7> header;
        auto count = static_cast<std::size_t>(std::min<Offset>(header.size(), source.length - pos));
        source.read(pos, std::span(header).first(count));
        auto n = sync_size(Bytes(header).first(count));
        require(n <= source.length - pos, "truncated AC-4 sync frame");
        if (header[1] == 0x41) {
            packet.resize(n);
            source.read(pos, packet);
            unwrap(packet);  // validate protected frames even beyond --limit
        }
        track.packets.push_back({pos, static_cast<std::uint32_t>(n)});
        pos += n;
    }
    track.end = Time(track.packets.size()) * frame_size;
    return track;
}
}  // namespace ac4ims::detail

namespace ac4ims {
using namespace detail;

struct FileDecoder::Impl {
    Source source;
    Track track;
    Decoder decoder;
    Buffer packet;
    std::size_t next = 0;
    PcmView current{};
    bool needs_restore = false;
    // Entry i is the state before frame (i+1)*stride. New entries are
    // appended in order, including when a forward seek crosses new ground.
    std::size_t stride = 0;
    std::vector<std::shared_ptr<const Decoder::Checkpoint>> points;
    Time begin, end, cursor;

    Impl(const std::filesystem::path& input, const FileOptions& opts, Output mode)
        : source(input), decoder(opts, mode) {
        require(!opts.limit || *opts.limit > 0, "limit must be positive");
        if (opts.max_frames) source.max_frames = *opts.max_frames;
        auto ext = input.extension().string();
        for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
        track = ext == ".mp4" || ext == ".m4a" || ext == ".mov" ? mp4(source) : sync_stream(source);
        if (opts.limit && *opts.limit < track.packets.size()) track.packets.resize(*opts.limit);
        auto delay = decoder.delay_samples();
        cursor = begin = track.begin + delay;
        end = std::min(track.end, Time(track.packets.size()) * frame_size) + delay;
        require(begin < end, "prefix ends before the presentation");
        if (opts.seek_points) {
            auto last = static_cast<std::size_t>((end - 1) / frame_size);
            stride = std::max<std::size_t>(64, last / (1 + std::min(last, opts.seek_points)) + 1);
            points.reserve(last / stride);
        }
    }

    PcmView step(bool synthesize) {
        if (next == track.packets.size()) return decoder.drain_view();
        auto [pos, size] = track.packets.at(next);
        packet.resize(size);
        source.read(pos, packet);
        try {
            if (synthesize) return decoder.decode_view(packet);
            decoder.advance(packet);
            return {};
        } catch (const std::exception& e) {
            throw std::runtime_error("coded frame " + std::to_string(next) + ": " + e.what());
        }
    }

    void move_to(std::size_t target) {
        if (next == target + 1 && !current.empty()) return;
        auto index = stride ? std::min(target / stride, points.size()) : 0;
        auto start = index * stride;
        if (needs_restore || next > target || next < start) {
            if (index)
                decoder.restore(*points[index - 1]);
            else
                decoder.reset();
            next = start;
            needs_restore = false;
        }
        while (next <= target) {
            bool save = next + 1 == (points.size() + 1) * stride && Time(next + 1) * frame_size < end;
            // The last complete frame replaces all 10 QMF synthesis slots.
            // Its final six stereo slots also cover the paired delay. Earlier
            // pre-roll still updates every predictive and room feedback state.
            current = step(save || next + 1 >= target);
            ++next;
            if (save) points.push_back(decoder.checkpoint());
        }
    }

    PcmView read() try {
        if (cursor == end) return {};
        auto target = static_cast<std::size_t>(cursor / frame_size);
        move_to(target);
        Time pos = Time(target) * frame_size;
        Time stop = std::min(end, pos + Time(current.size()));
        auto crop = [&](std::span<const Sample> pcm) {
            if (pcm.empty()) return pcm;
            auto view = pcm.subspan(static_cast<std::size_t>(cursor - pos),
                                    static_cast<std::size_t>(stop - cursor));
            for (const auto& pair : view)
                require(std::isfinite(pair[0]) && std::isfinite(pair[1]), "non-finite output");
            return view;
        };
        PcmView result{crop(current.stereo), crop(current.binaural)};
        cursor = stop;
        return result;
    } catch (...) {
        // A failed IMS update can leave the stereo buffer and prediction
        // state one frame ahead. Retry from a known boundary on the next read.
        current = {};
        needs_restore = true;
        throw;
    }
};

FileDecoder::FileDecoder(const std::filesystem::path& input, const FileOptions& opts, Output output)
    : impl_(std::make_unique<Impl>(input, opts, output)) {}
FileDecoder::~FileDecoder() = default;
FileDecoder::FileDecoder(FileDecoder&&) noexcept = default;
FileDecoder& FileDecoder::operator=(FileDecoder&&) noexcept = default;
std::uint64_t FileDecoder::sample_count() const { return impl_->end - impl_->begin; }
std::uint64_t FileDecoder::position() const { return impl_->cursor - impl_->begin; }
PcmView FileDecoder::read() { return impl_->read(); }
void FileDecoder::seek(std::uint64_t sample) {
    require(sample <= sample_count(), "seek outside presentation");
    impl_->cursor = impl_->begin + Time(sample);
}

void decode_file(const std::filesystem::path& input, const FileOptions& options, Sink sink, void* context) {
    require(sink != nullptr, "missing output sink");
    auto sequential = options;
    sequential.seek_points = 0;
    FileDecoder decoder(input, sequential);
    while (decoder.position() < decoder.sample_count()) {
        auto view = decoder.read();
        sink(context, sequential.headphones.empty() ? view.stereo : view.binaural);
    }
}

std::vector<Sample> decode_input(const std::filesystem::path& input, const FileOptions& options) {
    std::vector<Sample> result;
    decode_file(
        input, options,
        [](void* arg, std::span<const Sample> samples) {
            auto& v = *static_cast<std::vector<Sample>*>(arg);
            v.insert(v.end(), samples.begin(), samples.end());
        },
        &result);
    return result;
}
}  // namespace ac4ims
