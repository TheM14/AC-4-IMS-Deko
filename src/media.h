#pragma once
#include "bits.h"
#include <ac4ims/decoder.h>
#include <fstream>

namespace ac4ims::detail {
using Offset = std::uint64_t;
using Time = std::int64_t;
using Buffer = std::vector<std::uint8_t>;

struct Packet {
    Offset pos;
    std::uint32_t size;
};
struct Track {
    std::vector<Packet> packets;
    Time begin = 0, end = 0;
};

// Cache the MP4 index and current packet even when they are far apart in the file.
class Source {
    struct Page {
        Offset start = UINT64_MAX;
        Buffer data;
    };
    std::array<Page, 12> pages_{};
    std::size_t next_ = 0;
    std::ifstream file_;

public:
    Offset length = 0, elements = 0;
    std::size_t max_frames = SIZE_MAX;
    explicit Source(const std::filesystem::path& path);
    void read(Offset pos, std::span<std::uint8_t> dst);
};

Track mp4(Source& src);
}  // namespace ac4ims::detail
