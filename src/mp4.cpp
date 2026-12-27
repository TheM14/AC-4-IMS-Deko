// AC-4 samples contain raw access units. Preserve even the units hidden
// by an edit so the decoder can reconstruct the pre-roll state.
#include "media.h"
#include <algorithm>
#include <bit>
#include <iterator>
#include <map>
#include <set>

namespace ac4ims::detail {
namespace {
constexpr Offset max_entries = 1u << 26;
constexpr Offset max_tracks = 1024;

inline Time as_time(Offset v) {
    require(v <= INT64_MAX, "timestamp out of range");
    return static_cast<Time>(v);
}
inline Time add(Time a, Time b) {
    require(b >= 0 ? a <= INT64_MAX - b : a >= INT64_MIN - b, "timestamp overflow");
    return a + b;
}
struct Cursor {
    Source* src = nullptr;
    Offset pos = 0, end = 0;
    Cursor() = default;
    explicit Cursor(Source& s) : src(&s), end(s.length) {}
    explicit operator bool() const { return src != nullptr; }
    Offset left() const { return end - pos; }
    void skip(Offset count) {
        if (count > left())
            throw std::runtime_error("truncated MP4 structure at byte " + std::to_string(pos));
        pos += count;
    }
    Cursor take(Offset count) {
        auto part = *this;
        skip(count);
        part.end = pos;
        return part;
    }
    Offset number(unsigned width) {
        std::uint8_t b[8];
        require(width && width <= 8, "invalid integer width");
        auto start = take(width).pos;
        src->read(start, {b, width});
        Offset result = 0;
        for (unsigned i = 0; i < width; ++i) result = (result << 8) | b[i];
        return result;
    }
    std::uint8_t u8() { return static_cast<std::uint8_t>(number(1)); }
    std::uint16_t u16() { return static_cast<std::uint16_t>(number(2)); }
    std::uint32_t u32() { return static_cast<std::uint32_t>(number(4)); }
    std::int32_t i32() { return std::bit_cast<std::int32_t>(u32()); }
    Offset u64() { return number(8); }
};

constexpr std::uint32_t tag(const char (&s)[5]) {
    return (static_cast<unsigned>(s[0]) << 24) | (s[1] << 16) | (s[2] << 8) | s[3];
}

struct Box {
    Offset start;
    std::uint32_t type;
    Cursor body;
};

Box next(Cursor& c) {
    require(++c.src->elements <= max_entries, "MP4 box limit exceeded");
    const auto start = c.pos;
    Offset size = c.u32();
    const auto type = c.u32();
    if (size == 1)
        size = c.u64();
    else if (!size)
        size = c.end - start;
    if (type == tag("uuid")) c.skip(16);
    require(size >= c.pos - start && size <= c.end - start, "invalid MP4 box size");
    return {start, type, c.take(size - (c.pos - start))};
}

Cursor child(Cursor c, std::uint32_t type, bool required = true) {
    while (c.left()) {
        auto b = next(c);
        if (b.type == type) return b.body;
    }
    if (required) throw std::runtime_error("missing required MP4 box");
    return {};
}

bool version(Cursor& c) {
    const auto v = c.u8();
    require(v <= 1, "unsupported MP4 box version");
    c.skip(3);
    return v == 1;
}

std::uint32_t timescale(Cursor& c) {
    c.skip(version(c) ? 16 : 8);
    auto rate = c.u32();
    require(rate != 0, "zero MP4 timescale");
    return rate;
}

struct Description {
    unsigned reference = 0;
    bool ac4 = false, encrypted = false;
};
struct Tables {
    Cursor stbl, edits, refs;
    std::vector<Description> descriptions;
};
struct Defaults {
    std::uint32_t desc = 1, duration = 0, size = 0;
};

Time samples(Time ticks, unsigned scale) {
    require(ticks >= 0 && ticks / scale <= (INT64_MAX / sample_rate) - 1, "invalid MP4 time");
    auto rest = ticks % scale * sample_rate;
    require(rest % scale == 0, "non-integral AC-4 presentation time");
    return ticks / scale * sample_rate + rest / scale;
}

struct Movie {
    Source& src;
    Track out;
    Tables tables;
    std::map<Offset, Offset> media;
    std::map<Offset, Defaults> defaults;
    std::set<unsigned> ids;
    unsigned track_id = 0, rate = 0, active = 0;
    Time clock = 0, first_pts = 0, last_pts = 0;
    Offset consumed = 0;
    std::optional<Time> edit, length;

    explicit Movie(Source& s) : src(s) {}

    void track(Cursor trak) {
        auto tkhd = child(trak, tag("tkhd"));
        tkhd.skip(version(tkhd) ? 16 : 8);
        auto id = tkhd.u32();
        require(id && ids.insert(id).second && ids.size() <= max_tracks, "invalid MP4 track IDs");
        auto mdia = child(trak, tag("mdia"));
        auto hdlr = child(mdia, tag("hdlr"));
        hdlr.skip(8);
        if (hdlr.u32() != tag("soun")) return;
        auto minf = child(mdia, tag("minf"));
        auto stbl = child(minf, tag("stbl"));
        auto stsd = child(stbl, tag("stsd"));
        stsd.skip(4);
        auto n = stsd.u32();
        require(n <= 256, "too many MP4 descriptions");
        std::vector<Description> entries(n);
        bool found = false;
        for (auto& d : entries) {
            auto box = next(stsd);
            if (box.type != tag("ac-4") && box.type != tag("enca")) continue;
            auto entry = box.body;
            entry.skip(6);
            d.reference = entry.u16();
            auto v = entry.u16();
            require(v <= 2, "unsupported MP4 audio sample entry version");
            entry.skip(v == 0 ? 18 : v == 1 ? 34 : 54);
            auto protection = child(entry, tag("sinf"), false);
            d.encrypted = box.type == tag("enca") || protection;
            d.ac4 = box.type == tag("ac-4") ||
                    (protection && child(protection, tag("frma")).u32() == tag("ac-4"));
            found |= d.ac4;
        }
        require(!stsd.left(), "inconsistent stsd entry count");
        if (!found) return;
        require(!track_id, "expected one AC-4 track, found multiple");
        track_id = id;
        auto mdhd = child(mdia, tag("mdhd"));
        rate = timescale(mdhd);
        tables.descriptions = std::move(entries);
        tables.stbl = stbl;
        tables.refs = child(child(minf, tag("dinf"), false), tag("dref"), false);
        tables.edits = child(child(trak, tag("edts"), false), tag("elst"), false);
    }

    void metadata(Cursor moov) {
        auto mvhd = child(moov, tag("mvhd"));
        auto scale = timescale(mvhd);
        while (moov.left()) {
            auto box = next(moov);
            if (box.type == tag("trak")) {
                track(box.body);
            } else if (box.type == tag("mvex")) {
                while (box.body.left()) {
                    auto b = next(box.body);
                    if (b.type != tag("trex")) continue;
                    auto t = b.body;
                    t.skip(4);
                    auto id = t.u32();
                    require(defaults.size() < max_tracks, "too many trex records");
                    require(defaults.emplace(id, Defaults{t.u32(), t.u32(), t.u32()}).second,
                            "duplicate trex");
                    t.skip(4);
                }
            }
        }
        require(track_id != 0, "no AC-4 audio track");
        auto e = tables.edits;
        if (!e) return;
        bool wide = version(e);
        auto count = e.u32();
        if (!count) return;
        require(count == 1, "expected a single continuous MP4 edit");
        Offset duration = wide ? e.u64() : e.u32();
        edit = wide ? std::bit_cast<Time>(e.u64()) : Time(e.i32());
        require(*edit >= 0 && e.u32() == 0x10000 && !e.left(), "non-unit or empty MP4 edit");
        // Convert movie ticks to media ticks with nearest rounding, then
        // require an exact integer on the 48 kHz sample clock.
        if (duration) {
            require(duration / scale < Offset(INT64_MAX) / rate, "MP4 edit overflow");
            auto ticks = duration / scale * rate + ((duration % scale) * rate + scale / 2) / scale;
            length = samples(as_time(ticks), rate);
        }
    }

    void select_description(unsigned index) {
        require(index && index <= tables.descriptions.size(), "invalid sample description index");
        if (index == active) return;
        auto d = tables.descriptions[index - 1];
        require(d.ac4 && !d.encrypted, "expected an unprotected AC-4 sample");
        auto refs = tables.refs;
        require(bool(refs), "missing MP4 data references");
        refs.skip(4);
        require(d.reference && d.reference <= refs.u32(), "invalid data reference index");
        for (unsigned i = 1; i < d.reference; ++i) next(refs);
        auto ref = next(refs);
        require(ref.type == tag("url ") && (ref.body.u32() & 1), "external MP4 media reference");
        active = index;
    }

    void sample(Offset pos, unsigned size, unsigned duration, unsigned desc, Time cto) {
        require(out.packets.size() < src.max_frames, "input exceeds frame limit");
        auto it = media.upper_bound(pos);
        require(it != media.begin(), "MP4 sample before first mdat");
        auto end = std::prev(it)->second;
        require(pos < end && size && size <= end - pos && size <= 0x1000010, "MP4 sample outside mdat");
        require(consumed <= src.length - size && out.packets.size() < max_entries, "MP4 index too large");
        consumed += size;
        select_description(desc);
        Time pts = add(clock, cto);
        if (out.packets.empty()) first_pts = pts;
        require(pts >= 0 && samples(pts - first_pts, rate) == Time(out.packets.size()) * frame_size,
                "non-continuous AC-4 packet clock");
        require(duration, "zero MP4 sample duration");
        clock = add(clock, duration);
        last_pts = add(pts, duration);
        out.packets.push_back({pos, size});
    }

    Track finish() {
        require(!out.packets.empty(), "empty MP4 AC-4 track");
        require(edit || first_pts == 0, "AC-4 presentation must start at zero");
        out.begin = edit ? samples(*edit - first_pts, rate) : 0;
        Time coded = Time(out.packets.size()) * frame_size;
        Time stop = samples(last_pts - first_pts, rate);
        out.end = length ? std::min(stop, add(out.begin, *length)) : stop;
        require(out.begin < out.end && out.end <= coded, "AC-4 presentation outside packet range");
        return std::move(out);
    }
};

// Walk run-length tables alongside chunk and size tables. No per-sample index.
struct Runs {
    Cursor c;
    unsigned remaining = 0;
    Time value = 0;
    bool signed_values = false;
    bool composition;
    explicit Runs(Cursor table, bool is_composition = false) : c(table), composition(is_composition) {
        if (!c) return;
        signed_values = version(c);
        auto count = c.u32();
        require(count <= max_entries, "MP4 timing table limit exceeded");
        require((composition || !signed_values) && 8ull * count == c.left(),
                composition ? "invalid MP4 ctts table" : "invalid MP4 stts table");
    }
    Time pop() {
        while (!remaining) {
            // Remuxed M4A files can have a partial ctts. Missing offsets
            // default to zero (PTS = DTS), even after a nonzero run.
            if (!c.left()) {
                require(composition, "MP4 stts covers too few samples");
                return 0;
            }
            remaining = c.u32();
            require(remaining || composition, "zero length MP4 stts run");
            value = signed_values ? Time(c.i32()) : Time(c.u32());
        }
        --remaining;
        return value;
    }
    bool done() const { return !remaining && !c.left(); }
};

void ordinary(Movie& m) {
    auto stbl = m.tables.stbl;
    auto sizes = child(stbl, tag("stsz"), false);
    unsigned fixed = 0, bits = 32;
    if (sizes) {
        sizes.skip(4);
        fixed = sizes.u32();
    } else {
        sizes = child(stbl, tag("stz2"), false);
        if (!sizes && !m.defaults.empty()) return;
        sizes.skip(7);
        bits = sizes.u8();
        require(bits == 4 || bits == 8 || bits == 16, "invalid stz2 field_size");
    }
    const auto count = sizes.u32();
    require(count <= max_entries, "MP4 sample count limit exceeded");
    require(sizes.left() == (fixed ? 0 : (Offset(count) * bits + 7) / 8), "invalid MP4 sample size table");
    auto offsets = child(stbl, tag("stco"), false);
    const bool wide = !offsets;
    if (wide) offsets = child(stbl, tag("co64"));
    offsets.skip(4);
    auto chunks = offsets.u32();
    require(chunks <= count && offsets.left() == Offset(chunks) * (wide ? 8 : 4),
            "invalid MP4 chunk offsets");
    Runs times(child(stbl, tag("stts"))), cto(child(stbl, tag("ctts"), false), true);
    auto sc = child(stbl, tag("stsc"));
    sc.skip(4);
    auto entries = sc.u32();
    require(entries <= chunks && sc.left() == 12ull * entries, "invalid stsc count");
    unsigned change = entries ? sc.u32() : 0;
    require(!chunks || change == 1, "stsc does not start at chunk 1");
    unsigned per_chunk = 0, desc = 0, index = 0, nibble = 0;
    for (unsigned i = 1; i <= chunks; ++i) {
        if (i == change) {
            per_chunk = sc.u32();
            desc = sc.u32();
            change = --entries ? sc.u32() : 0;
            require(per_chunk && (!entries || (change > i && change <= chunks)), "invalid stsc run");
        }
        Offset pos = wide ? offsets.u64() : offsets.u32();
        require(per_chunk <= count - index, "too many MP4 samples");
        for (unsigned j = 0; j < per_chunk; ++j, ++index) {
            auto n = fixed;
            if (!fixed && bits == 4) {
                if (!(index & 1)) nibble = sizes.u8();
                n = (index & 1) ? (nibble & 15) : (nibble >> 4);
            } else if (!fixed)
                n = static_cast<unsigned>(sizes.number(bits / 8));
            m.sample(pos, n, static_cast<unsigned>(times.pop()), desc, cto.pop());
            pos += n;
        }
    }
    // Extra ctts offsets have no corresponding sample. Only stts must
    // cover exactly the number of samples in the size and chunk tables.
    require(index == count && times.done(), "inconsistent MP4 sample count");
}

Offset traf(Movie& m, Cursor body, Offset moof, Offset previous) {
    auto tfhd = child(body, tag("tfhd"));
    auto flags = tfhd.u32();
    auto id = tfhd.u32();
    bool selected = id == m.track_id;
    auto it = m.defaults.find(id);
    require(it != m.defaults.end(), "missing trex defaults for fragment");
    auto d = it->second;
    Offset base = (flags & 1) ? tfhd.u64() : (flags & 0x020000) ? moof : previous;
    if (flags & 2) d.desc = tfhd.u32();
    if (flags & 8) d.duration = tfhd.u32();
    if (flags & 16) d.size = tfhd.u32();
    if (flags & 32) tfhd.skip(4);
    require(!tfhd.left(), "invalid tfhd length");
    if (selected) {
        auto tfdt = child(body, tag("tfdt"), false);
        if (tfdt) {
            Time t = version(tfdt) ? as_time(tfdt.u64()) : tfdt.u32();
            require(m.out.packets.empty() || t == m.clock, "discontinuous MP4 decode timeline");
            m.clock = t;
        } else
            require(!m.out.packets.empty(), "missing first tfdt timestamp");
    }
    Offset pos = base;
    while (body.left()) {
        auto b = next(body);
        if (b.type != tag("trun")) continue;
        auto c = b.body;
        auto f = c.u32();
        auto count = c.u32();
        require(count <= max_entries && (f >> 24) <= 1, "unsupported trun version or count");
        require(!count || !(flags & 0x10000), "nonempty duration-is-empty fragment");
        if (f & 1) {
            auto delta = c.i32();
            Time start = add(as_time(base), delta);
            require(start >= 0, "negative fragment offset");
            pos = static_cast<Offset>(start);
        }
        if (f & 4) c.skip(4);
        require(c.left() == 4ull * count * std::popcount(f & 0xf00u), "invalid trun length");
        // Later traf boxes can inherit the end of an unselected track.
        if (!selected && !(f & 0x200)) {
            auto length = Offset(count) * d.size;
            require(pos <= m.src.length && length <= m.src.length - pos, "fragment extends outside file");
            pos += length;
            continue;
        }
        for (unsigned i = 0; i < count; ++i) {
            auto duration = (f & 0x100) ? c.u32() : d.duration;
            auto size = (f & 0x200) ? c.u32() : d.size;
            if (f & 0x400) c.skip(4);
            Time cto = 0;
            if (f & 0x800) cto = (f >> 24) ? Time(c.i32()) : Time(c.u32());
            require(pos <= m.src.length && size <= m.src.length - pos, "fragment sample outside file");
            if (selected) m.sample(pos, size, duration, d.desc, cto);
            pos += size;
        }
    }
    return pos;
}

}  // namespace

Track mp4(Source& src) {
    Movie m(src);
    Cursor moov;
    Cursor c(src);
    bool fragments = false;
    while (c.left()) {
        auto box = next(c);
        if (box.type == tag("moov")) {
            require(!moov, "duplicate MP4 initialization");
            moov = box.body;
        } else if (box.type == tag("mdat")) {
            require(m.media.size() < (1u << 20), "MP4 media range limit exceeded");
            m.media.emplace(box.body.pos, box.body.end);
        } else if (box.type == tag("moof"))
            fragments = true;
    }
    require(bool(moov), "missing MP4 moov");
    m.metadata(moov);
    ordinary(m);
    if (!fragments) return m.finish();
    std::optional<std::uint32_t> sequence;
    c = Cursor(src);
    while (c.left()) {
        auto box = next(c);
        if (box.type != tag("moof")) continue;
        auto mfhd = child(box.body, tag("mfhd"));
        mfhd.skip(4);
        auto n = mfhd.u32();
        require(!sequence || n == *sequence + 1, "discontinuous MP4 fragment sequence");
        sequence = n;
        auto end = box.start;
        while (box.body.left()) {
            auto b = next(box.body);
            if (b.type == tag("traf")) end = traf(m, b.body, box.start, end);
        }
    }
    return m.finish();
}
}  // namespace ac4ims::detail
