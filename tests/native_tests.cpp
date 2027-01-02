// Nonzero synthetic joint-stereo frames. Expected
// values are taken before file trimming or float32 conversion in the reference decoder.
#include <ac4ims/decoder.h>
#include "../src/asf_tables.h"
#include "../src/aspx.h"
#include "../src/aspx_tables.h"
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace {
constexpr std::uint8_t simple[] = {0xac, 0x41, 0x00, 0x1a, 0x80, 0x07, 0x78, 0x1c, 0x00, 0x00, 0x09,
                                   0x7e, 0x0a, 0x80, 0x08, 0x0c, 0x00, 0x00, 0x00, 0x10, 0x30, 0x61,
                                   0x03, 0xed, 0xc2, 0x07, 0x59, 0x80, 0x00, 0x20, 0x71, 0x2d};
constexpr std::uint8_t aspx[] = {0xac, 0x41, 0x00, 0x28, 0x80, 0x07, 0x78, 0x1c, 0x00, 0x00, 0x09, 0x7e,
                                 0x0a, 0x80, 0x08, 0x1a, 0x00, 0x00, 0x00, 0x2c, 0x78, 0xfd, 0x78, 0x30,
                                 0x81, 0xf6, 0xe1, 0x03, 0xac, 0xc0, 0x01, 0x40, 0x0f, 0x80, 0x00, 0x07,
                                 0xc0, 0x00, 0x07, 0x7f, 0x3b, 0xf8, 0x00, 0x20, 0x3f, 0x92};

void check(bool ok) {
    if (!ok) throw std::runtime_error("native decoder regression");
}
template <typename Test> void rejects(Test test) {
    try {
        test();
    } catch (const std::runtime_error&) {
        return;
    }
    throw std::runtime_error("invalid input was accepted");
}
void verify_noise_fill() {
    using namespace ac4ims::detail;
    // SIMPLE, 32 bands per channel. The last band holds one unit at scale
    // 151. Every preceding band requests noise with a zero level delta.
    constexpr std::uint8_t audio[] = {
        0x38, 0x00, 0xf0, 0x81, 0xff, 0x97, 0xb3, 0x33, 0x33, 0x33, 0x33, 0x33, 0x33, 0x33,
        0x33, 0x33, 0x33, 0x33, 0x33, 0x33, 0x33, 0x30, 0x78, 0x40, 0xff, 0xcb, 0xd9, 0x99,
        0x99, 0x99, 0x99, 0x99, 0x99, 0x99, 0x99, 0x99, 0x99, 0x99, 0x99, 0x99, 0x99, 0x98};
    const double power = std::exp2((151 - 100) / 2.0) / 24;
    const double amplitude = std::exp2(0.5 * 1.44269504 * std::log(power));
    for (int seq = 0; seq <= 256; ++seq) {
        Bits bits(audio);
        bits.skip(2);
        Spectrum pair[2];
        decode_stereo(bits, seq, pair);
        // Address each draw directly from the seed formula, including the
        // two 255-draw boundaries and the transition between channels.
        int index = 255 * (seq % 256);
        for (const auto& ch : pair) {
            for (int k = 0; k < 284; ++k, ++index) {
                int a = index % 255, b = index / 255;
                int x = a * (a + 1) / 2 + 32386 * b;
                int y = (a + 1) * (a + 2 + 2 * b) / 2 + 255 * b * (255 + b) / 2;
                double expected = amplitude * (tables::snf[x % 256] + tables::snf[y % 256]);
                check(std::abs(ch.values[k] - expected) < 1e-10);
            }
        }
    }

    // Same pilot and sequence. The first channel now requests +4 sixteen
    // times, -16 nine times, +4 five times and finally a zero delta.
    constexpr std::uint8_t extreme[] = {
        0x38, 0x00, 0xf0, 0x81, 0xff, 0x97, 0x8e, 0x38, 0xe3, 0x8e, 0x38, 0xe3, 0x8e,
        0x38, 0xe3, 0x8e, 0x38, 0xe3, 0x81, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x81,
        0x1c, 0x71, 0xc7, 0x1d, 0x83, 0xc2, 0x07, 0xfe, 0x5c};
    Spectrum flat[2], varied[2];
    Bits ref(audio), test(extreme);
    ref.skip(2);
    test.skip(2);
    decode_stereo(ref, 5, flat);
    decode_stereo(test, 5, varied);
    // An excursion beyond either limit must not shift subsequent bands.
    for (auto [line, steps] : {std::pair{60, 56}, {68, 56}, {76, 56}, {84, 48},
                               {148, -64}, {160, -64}, {220, -64}, {240, -60}}) {
        double expected = std::ldexp(flat[0].values[line], steps / 2);
        check(std::abs(varied[0].values[line] / expected - 1) < 1e-12);
    }
}

void verify_short_window_noise_floor() {
    using namespace ac4ims::detail;
    // Sixteen 128-line windows. Window 0 sets the reference (scale 190),
    // windows 1..7 are silent and 8..15 mix the fill with a separate pilot
    // (scale 126, prediction index 60). Only the fill codes vary.
    constexpr std::array<std::uint8_t, 35> reference = {
        0x20, 0x57, 0xef, 0xf8, 0x0e, 0x00, 0x00, 0xe2, 0x01, 0x84, 0x08, 0x19,
        0xbe, 0x81, 0x02, 0x04, 0x09, 0x99, 0x99, 0xb3, 0x33, 0x30, 0x40, 0x82,
        0x01, 0x80, 0x10, 0x4a, 0x1c, 0x00, 0x61, 0xe7, 0x41, 0x47, 0xe0};
    static constexpr std::uint8_t silent[] = {
        0x20, 0x57, 0xef, 0xe0, 0x40, 0x81, 0x00, 0x01, 0x02, 0x04, 0x00, 0x00};
    auto packet = [](Bytes data, int seq) {
        auto header = unwrap(simple).first(16);
        std::vector<std::uint8_t> raw(header.begin(), header.end());
        raw[1] |= std::uint8_t(seq << 4);
        raw[11] = std::uint8_t(data.size() + 4);
        raw[15] = std::uint8_t(2 * data.size());
        raw.insert(raw.end(), data.begin(), data.end());
        raw.insert(raw.end(), {0x00, 0x20});
        return raw;
    };
    auto measure = [&](std::initializer_list<std::uint8_t> codes, int first, int second) {
        auto audio = reference;
        check(codes.size() <= audio.size() - 19);
        std::copy(codes.begin(), codes.end(), audio.begin() + 19);
        ac4ims::Decoder decoder({48, {}});
        decoder.decode_view(packet(audio, 5));
        auto pcm = decoder.decode_view(packet(silent, 6)).stereo;
        // Right-channel samples 672 and 771 in the second aligned window
        // straddle different 16-bit rounding thresholds.
        auto sample = [&](int i) { return pcm[decoder.delay_samples() + i][1] * 32768; };
        check(std::round(sample(672)) == first && std::round(sample(771)) == second);
        return std::pair{sample(672), sample(771)};
    };
    auto at_limit = measure({}, -1, -1);   // -64
    measure({0xbb}, -1, 0);               // -63
    measure({0x99, 0x99, 0x98}, -2, -1);  // no fill
    // Longer Huffman codes shift the remaining pilot bits.
    check(measure({0xf6, 0x66, 0x60, 0x81, 0x04, 0x03, 0x00, 0x20, 0x94, 0x38, 0x00, 0xc3, 0xce, 0x82,
                   0x8f, 0xc0}, -1, -1) == at_limit);  // -65
    check(measure({0x81, 0x66, 0x66, 0x08, 0x10, 0x40, 0x30, 0x02, 0x09, 0x43, 0x80, 0x0c, 0x3c, 0xe8,
                   0x28, 0xfc}, -1, -1) == at_limit);  // -80
}

void verify_stereo_prediction() {
    using namespace ac4ims::detail;
    // Only the mid spectrum has a nonzero line (44, scale 170).
    // The gain of either channel can cross +8 without changing sign.
    auto predict = [](int alpha, std::initializer_list<std::uint8_t> audio) {
        Bits bits(audio);
        bits.skip(2);
        Spectrum pair[2];
        decode_stereo(bits, 1, pair);
        const double mid = std::exp2((170 - 100) / 4.0);
        double l = pair[0].values[44] / mid, r = pair[1].values[44] / mid;
        check(std::abs(l + r - 2) < 1e-12);
        check(std::abs(l - r - alpha / 5.0) < 1e-12);
    };
    predict(70, {0x33, 0x38, 0x03, 0x60, 0x0d, 0xf8, 0x28, 0x40, 0xfd, 0x50, 0x16, 0x00});
    predict(71, {0x33, 0x38, 0x03, 0x60, 0x0e, 0x78, 0x28, 0x40, 0xfd, 0x50, 0x16, 0x00});
    predict(-70, {0x33, 0x38, 0x07, 0x00, 0x39, 0xe0, 0xa1, 0x03, 0xf5, 0x40, 0x58, 0x00});
    predict(-71, {0x33, 0x38, 0x07, 0x00, 0x14, 0xf0, 0x50, 0x81, 0xfa, 0xa0, 0x2c, 0x00});
}

ac4ims::detail::aspx::FrameControl envelopes(ac4ims::detail::aspx::Parser& parser,
                                            ac4ims::detail::Bytes data, bool iframe = false) {
    ac4ims::detail::Bits bits(data);
    ac4ims::detail::aspx::FrameControl frame;
    parser.header(bits, iframe, frame);
    parser.envelopes(bits, iframe, frame);
    check(bits.left() <= 7);
    return frame;
}

void verify_envelope_limits() {
    using namespace ac4ims::detail;
    using namespace ac4ims::detail::aspx;
    // Header and envelope bits only. One signal band and one noise band,
    // with both balances enabled. The initial four Huffman symbols are 1.
    using Packet = std::initializer_list<std::uint8_t>;
    auto test = [&](bool coarse, Packet initial, Packet low, Packet high) {
        Parser start;
        envelopes(start, initial, true);
        if (!coarse) {
            // At signal index -24 the two extreme pan codes (0 and 24)
            // must exchange the channels, including the very weak side.
            Parser a = start, b = start;
            auto first = envelopes(a, Packet{0x03, 0xf0, 0x3f, 0xf1, 0xeb, 0xfd, 0xbf, 0x68});
            auto second = envelopes(b, Packet{0x03, 0xf0, 0x3f, 0xf1, 0xef, 0xbf, 0xdf, 0xed, 0xfb, 0x40});
            double weak = first.channels[0].signal[0][0], strong = first.channels[1].signal[0][0];
            check(weak == second.channels[1].signal[0][0] && strong == second.channels[0].signal[0][0]);
            check(std::abs(weak * 4096 - strong) < 1e-15 && std::abs(weak + strong - 0.03125) < 1e-15);
        }
        for (bool upper : {false, true}) {
            Parser at_limit = start;
            auto f = envelopes(at_limit, upper ? high : low);
            const auto& l = f.channels[0];
            const auto& r = f.channels[1];
            check(!l.unavailable[0] && !r.unavailable[0]);
            auto split = [](double left, double right, int power, int balance) {
                check(std::abs(std::log2((left + right) / 2) - power) < 1e-12);
                check(std::abs(std::log2(left / right) - balance) < 1e-12);
            };
            split(l.signal[0][0], r.signal[0][0], upper ? 41 : -6, upper ? 12 : -24);
            split(l.noise[0][0], r.noise[0][0], upper ? -23 : 6, upper ? 12 : -12);

            // Move just one of signal, balance, noise or noise balance
            // one coded step beyond the limit. All other DT symbols are 0.
            constexpr int steps[2][4] = {{0x80, 0x40, 0x30, 0x18}, {0xc0, 0x60, 0x20, 0x10}};
            for (int code : steps[upper]) {
                const std::uint8_t fine_dt[]{0x03, 0xf0, std::uint8_t(code >> 2)};
                const std::uint8_t coarse_dt[]{0x08, 0x0f, 0xc0, std::uint8_t(code)};
                auto dt = coarse ? Bytes(coarse_dt) : Bytes(fine_dt);
                Parser control = start;
                auto good = envelopes(control, dt);
                check(!good.channels[0].unavailable[0] && !good.channels[1].unavailable[0]);
                Parser copy = at_limit;
                auto bad = envelopes(copy, dt);
                check(bad.channels[0].unavailable[0] && bad.channels[1].unavailable[0]);
            }
        }
    };
    // FIXFIX, 1.5 dB. DT reaches signal -24/70 and balance -24/48.
    test(false, {0x6d, 0x40, 0x04, 0xc0, 0x03, 0xf7, 0xff, 0x57, 0x7f, 0xff, 0xc0},
         {0x03, 0xf0, 0x3f, 0xf1, 0xef, 0xaf, 0xb6},
         {0x03, 0xf0, 0x3f, 0xff, 0xf7, 0xdf, 0xef, 0xff, 0xef, 0xf4});
    // FIXVAR, 3 dB. DT reaches signal -12/35 and balance -12/24.
    test(true, {0xed, 0x40, 0x06, 0x03, 0x00, 0x3f, 0xfd, 0xff, 0xbb, 0xff, 0xfe},
         {0x08, 0x0f, 0xc0, 0xfd, 0xb7, 0xff, 0xf6},
         {0x08, 0x0f, 0xc0, 0xff, 0x7f, 0xff, 0xfe, 0xff, 0xff, 0xdf, 0xe8});
}

constexpr std::uint8_t initial_envelope[] = {
    0x4f, 0x78, 0x00, 0x42, 0x13, 0x38, 0x0c, 0x00, 0x40, 0x00, 0x18, 0x00, 0x01, 0xfc};

void verify_envelope_recovery() {
    using namespace ac4ims::detail;
    // Synthetic A-SPX controls with eight signal bands and two noise bands.
    constexpr std::uint8_t signal_then_noise[] = {
        0x05, 0x29, 0xc0, 0x4c, 0xe0, 0x30, 0x01, 0x00, 0x01, 0xff, 0xff, 0x90, 0x00, 0x00,
        0x00, 0x06, 0x00, 0x00, 0xc0, 0x00, 0x18, 0x00, 0x03, 0x00, 0x00, 0x1f, 0x1f, 0xef,
        0xe7, 0xf0};
    constexpr std::uint8_t noise_return[] = {
        0x05, 0x2f, 0xc0, 0x4c, 0xe0, 0x30, 0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x60,
        0x00, 0x0c, 0x00, 0x01, 0x80, 0x00, 0x3f, 0xdd, 0x8f, 0xe7, 0xf0};
    constexpr std::uint8_t middle_overflow[] = {
        0x01, 0x08, 0x4c, 0xe0, 0x30, 0x01, 0x1f, 0xff, 0xfb, 0xff, 0xde, 0x00, 0x18, 0x00,
        0x01, 0xfc};
    constexpr std::uint8_t balance_overflow[] = {
        0x01, 0x84, 0xe0, 0x30, 0x01, 0x00, 0x00, 0x01, 0xf7, 0xb8, 0x80};
    constexpr std::uint8_t separate_dt[] = {
        0x01, 0x0d, 0x4c, 0xe0, 0x30, 0x00, 0x00, 0x01, 0xfc};
    constexpr std::uint8_t balanced_dt[] = {
        0x01, 0xd4, 0xe0, 0x30, 0x00, 0x00, 0x01, 0x00};
    constexpr std::uint8_t fresh_balance[] = {
        0x01, 0xc4, 0xe0, 0x30, 0x00, 0x00, 0x01, 0x00};
    auto expect = [](const aspx::FrameControl& frame, unsigned left, unsigned right) {
        for (int ch = 0; ch < 2; ++ch) {
            const auto& c = frame.channels[ch];
            for (int i = 0; i < c.time.count; ++i)
                check(c.unavailable[i] == bool((ch ? right : left) & (1u << i)));
        }
    };
    aspx::Parser parser;
    expect(envelopes(parser, initial_envelope, true), 0, 0);
    // Left signal 0 overflows, then recovers via DF. Noise row 1
    // overflows and covers signals 2 and 3. Its next DT cannot repair it.
    expect(envelopes(parser, signal_then_noise), 0b1101, 0);
    expect(envelopes(parser, noise_return), 0b0011, 0);
    // A DF row goes 22 -> 71 -> 22. Returning to range within that
    // same row cannot make it a trustworthy reference for the next DT.
    expect(envelopes(parser, middle_overflow), 1, 0);
    expect(envelopes(parser, separate_dt), 1, 0);

    // Only the balance reference was lost. The level is still usable
    // when the channels separate, and when a fresh balance arrives.
    expect(envelopes(parser, balance_overflow), 1, 1);
    expect(envelopes(parser, separate_dt), 0, 1);
    expect(envelopes(parser, balanced_dt), 1, 1);
    expect(envelopes(parser, fresh_balance), 0, 0);
    expect(envelopes(parser, balance_overflow), 1, 1);
    expect(envelopes(parser, initial_envelope, true), 0, 0);
    expect(envelopes(parser, separate_dt), 0, 0);

    // Truncation after the first bad row is still a hard failure.
    rejects([&] { envelopes(parser, Bytes(signal_then_noise).first(20)); });
    const std::uint8_t eight_envelopes[]{0x06};  // illegal FIXFIX count
    rejects([&] { envelopes(parser, eight_envelopes); });
}

void verify_extension_tail() {
    using namespace ac4ims::detail;
    // FIXVAR at slots 0, 30, 38 followed by VARFIX starting at 6.
    // Corrupt either right-channel row and compare with the healthy run.
    static constexpr std::uint8_t valid_tail[] = {
        0x0b, 0x53, 0x5a, 0x98, 0x04, 0xce, 0x03, 0x00, 0x10, 0x00, 0x02, 0x00, 0x00, 0xc0,
        0x00, 0x18, 0x00, 0x00, 0x7f, 0x3f, 0x80};
    constexpr std::uint8_t bad_start[] = {
        0x0b, 0x53, 0x5a, 0x98, 0x04, 0xce, 0x03, 0x00, 0x10, 0x00, 0x02, 0x00, 0x00, 0xc0,
        0x00, 0x7f, 0x79, 0xf6, 0x00, 0x00, 0x1f, 0xcf, 0xe0};
    constexpr std::uint8_t bad_tail[] = {
        0x0b, 0x53, 0x5a, 0x98, 0x24, 0xce, 0x03, 0x00, 0x10, 0x00, 0x02, 0x00, 0x00, 0xc0,
        0x00, 0x00, 0x7f, 0xfe, 0x80, 0xfe, 0x7f, 0x00};
    static constexpr std::uint8_t after_tail[] = {
        0x0c, 0x16, 0x08, 0x4c, 0xe0, 0x30, 0x01, 0x00, 0x00, 0x60, 0x00, 0x07, 0xf0};
    auto run = [](Bytes last) {
        aspx::Parser parser;
        aspx::Timeline timeline;
        std::vector<Stereo> frames(5);
        for (auto& frame : frames)
            for (auto& channel : frame)
                for (auto& slot : channel) slot.fill({0.01, -0.02});
        // Prime the tail buffer with a valid extension before reusing it.
        timeline.process(frames[0], envelopes(parser, initial_envelope, true));
        timeline.process(frames[1], envelopes(parser, valid_tail));
        timeline.process(frames[2], envelopes(parser, after_tail));
        timeline.process(frames[3], envelopes(parser, last));
        timeline.process(frames[4], envelopes(parser, after_tail));
        Stereo flush{};
        timeline.process(flush, {});
        frames.push_back(flush);
        return frames;
    };
    auto verify = [&](Bytes damaged, int first, int end) {
        auto expected = run(valid_tail);
        for (int t = first; t < end; ++t) {
            auto& slot = expected[4 + t / 32][1][t % 32];
            for (int k = 28; k < 44; ++k) slot[k] = {0.01, -0.02};
        }
        check(run(damaged) == expected);
    };
    verify(bad_start, 0, 30);  // both clocks must advance before the valid tail
    verify(bad_tail, 30, 38);  // no stale extension in the next six slots
}

void verify_synchronous_companding() {
    using namespace ac4ims::detail;
    // A-SPX, synchronous companding, silent core and a 28-band low end.
    constexpr std::uint8_t audio[] = {0x53, 0xd0, 0x79, 0x80, 0x2c, 0x00, 0x0b, 0x00,
                                      0x02, 0x20, 0x00, 0x40, 0x00, 0x08, 0x00, 0x00};
    Bits bits(audio);
    bits.skip(2);
    aspx::Parser parser;
    aspx::FrameControl frame;
    parser.header(bits, true, frame);
    Spectrum pair[2];
    decode_stereo(bits, 1, pair);
    parser.envelopes(bits, true, frame);
    check(frame.compand.sync && frame.compand.on[0] && frame.grid->sbx == 28);

    aspx::Timeline timeline;
    Stereo q{};
    timeline.process(q, std::move(frame));
    // One tiny input in the left channel. Synchronization halves its
    // single-channel gain. All other low-band slots must remain zero.
    constexpr double x = 1e-40;
    q[0][0][0] = x * tables::phase[0];
    timeline.process(q, {});
    double gain = std::pow(2.0 * 0.9105 * x / 28, 7.0 / 13);
    for (int ch = 0; ch < 2; ++ch)
        for (int t = 0; t < 32; ++t)
            for (int k = 0; k < 28; ++k)
                if (!ch && t == 6 && !k)
                    check(std::abs(q[ch][t][k] / (x * gain) - tables::phase[0]) < 1e-12);
                else
                    check(q[ch][t][k] == Complex{});
}

void verify_metadata() {
    using namespace ac4ims::detail;
    // Each synthetic metadata block contains the same unaligned EMDF
    // payload (id 18, one byte). Only the dialogue tool field changes.
    auto payload = [](std::initializer_list<std::uint8_t> data) {
        auto item = ims_payload(Bits(Bytes(data.begin(), data.size())));
        check(item && item->left() == 8 && item->read(8) == 0xa5);
    };
    payload({0x00, 0x26, 0x41, 0x01, 0x52, 0x80});        // absent (1 bit)
    payload({0x00, 0x4b, 0x20, 0x80, 0xa9, 0x40});        // reuse configuration (2 bits)
    payload({0x01, 0x09, 0x0c, 0x82, 0x02, 0xa5, 0x00});  // new configuration (8 bits)
    auto invalid = [](std::initializer_list<std::uint8_t> data) {
        rejects([&] { ims_payload(Bits(Bytes(data.begin(), data.size()))); });
    };
    invalid({0x00, 0x00});  // no presence bit
    invalid({0x00, 0x28});  // present, no data
    invalid({0x00, 0x80});  // no EMDF flag
    invalid({0x01, 0x00});  // length exceeds the substream
}

double energy(std::span<const ac4ims::Sample> pcm) {
    double result = 0;
    for (auto& v : pcm) result += v[0] * v[0] + v[1] * v[1];
    return result;
}

void verify_dialnorm() {
    using namespace ac4ims::detail;
    auto raw = unwrap(simple);
    std::vector<std::uint8_t> packet(raw.begin(), raw.end());
    ac4ims::Decoder off, on({64, {}, -31});
    packet[13] = 124;  // -31 dBFS, unity
    check(on.decode_frame(packet).pcm == off.decode_frame(raw).pcm);
    packet[13] = 81;  // -20.25 dBFS, takes effect on the next QMF block
    check(on.decode_frame(packet).pcm == off.decode_frame(raw).pcm);
    auto tail = on.drain(), reference = off.drain();
    double gain = std::exp2(-10.75 / 6);
    check(energy(std::span(reference).last(64)) > 0);
    for (auto i = tail.size() - 64; i < tail.size(); ++i)
        for (int ch = 0; ch < 2; ++ch) check(std::abs(tail[i][ch] - gain * reference[i][ch]) < 1e-14);

    on.reset();
    packet[13] = 0x80;  // additional data cannot spill into the audio substream
    rejects([&] { on.decode_frame(packet); });
    packet[10] = 3 << 3;  // three presentation bytes, including one byte of additional data
    packet.insert(packet.begin() + 14, {0xff, 81 << 1});
    check(parse_frame(packet).dialnorm_bits() == 81);
}

void verify(std::span<const std::uint8_t> bytes, int mode, std::size_t fill, double initial, double final,
            double right) {
    ac4ims::Decoder decoder;
    check(decoder.delay_samples() == 736);
    auto block = decoder.decode_frame(bytes);
    check(block.stereo_codec_mode == mode && block.fill_bits == fill);
    check(std::abs(energy(block.pcm) - initial) < 1e-13);
    auto tail = decoder.drain();
    check(tail.size() == 736 && std::abs(energy(tail) - final) < 1e-13);
    check(std::abs(tail[512][1] - right) < 1e-14);
    rejects([&] { decoder.drain(); });
    rejects([&] { decoder.decode_frame(bytes); });
    decoder.reset();
    auto view = decoder.decode_view(bytes);
    check(view.binaural.empty() && view.size() == block.pcm.size());
    check(std::equal(view.stereo.begin(), view.stereo.end(), block.pcm.begin()));
    view = decoder.drain_view();
    check(view.binaural.empty() && view.size() == tail.size());
    check(std::equal(view.stereo.begin(), view.stereo.end(), tail.begin()));
    rejects([&] { decoder.drain_view(); });

    auto raw = bytes.subspan(4, bytes.size() - 6);
    check(ac4ims::Decoder().decode_frame(raw).pcm == block.pcm);
    for (std::size_t n = 0; n < raw.size(); ++n)
        rejects([&] { ac4ims::Decoder().decode_frame(raw.first(n)); });
    std::vector<std::uint8_t> changed(bytes.begin(), bytes.end());
    changed.back() ^= 1;
    rejects([&] { ac4ims::Decoder().decode_frame(changed); });
    changed.assign(raw.begin(), raw.end());
    changed[15] = 2;  // bound the audio reader to one byte
    rejects([&] { ac4ims::Decoder().decode_frame(changed); });

    auto oversized_audio = [&](std::initializer_list<std::uint8_t> extra) {
        changed.assign(raw.begin(), raw.end());
        changed[11] += static_cast<std::uint8_t>(extra.size());
        changed[15] |= 1;
        changed.insert(changed.begin() + 16, extra);
        rejects([&] { ac4ims::Decoder().decode_frame(changed); });
    };
    oversized_audio({0xff, 0x00});        // +2^29 bytes overflows a 32-bit bit count
    oversized_audio({0x0d, 0xff, 0x00});  // +2^32 bytes overflows the byte count itself
}
}  // namespace

int main() try {
    verify_noise_fill();
    verify_short_window_noise_floor();
    verify_stereo_prediction();
    verify_envelope_limits();
    verify_envelope_recovery();
    verify_extension_tail();
    verify_synchronous_companding();
    verify_metadata();
    verify_dialnorm();
    verify(simple, 0, 6, 0.011536541321994056, 0.06175446122569751, -0.009500812032801795);
    verify(aspx, 1, 1, 0.011543325070735598, 0.009206119325863595, -0.002150724221607609);
    rejects([] { ac4ims::Decoder d({0, {}}); });
    rejects([] { ac4ims::Decoder d({65, {}}); });
    rejects([] { ac4ims::Decoder d({64, {}, -32}); });
    rejects([] { ac4ims::Decoder d({64, {}, 1}); });
    rejects([] { ac4ims::Decoder d({}, ac4ims::Output::paired); });
    check(energy(ac4ims::Decoder().drain()) == 0);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
