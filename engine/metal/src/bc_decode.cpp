#include "bc_decode.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace gta6rt::metal {
namespace {

inline std::uint8_t clamp_u8(int v) {
    return static_cast<std::uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
}

inline std::int8_t clamp_s8(int v) {
    return static_cast<std::int8_t>(v < -127 ? -127 : (v > 127 ? 127 : v));
}

inline void rgb565_to_rgb8(std::uint16_t c, std::uint8_t out[3]) {
    const int r = (c >> 11) & 31;
    const int g = (c >> 5) & 63;
    const int b = c & 31;
    out[0] = static_cast<std::uint8_t>((r << 3) | (r >> 2));
    out[1] = static_cast<std::uint8_t>((g << 2) | (g >> 4));
    out[2] = static_cast<std::uint8_t>((b << 3) | (b >> 2));
}

inline void decode_bc1_block(const std::uint8_t* blk, std::uint8_t out[16 * 4], bool allow_punchthrough) {
    const std::uint16_t c0 = static_cast<std::uint16_t>(blk[0] | (blk[1] << 8));
    const std::uint16_t c1 = static_cast<std::uint16_t>(blk[2] | (blk[3] << 8));
    const std::uint32_t bits = static_cast<std::uint32_t>(blk[4]) |
                               (static_cast<std::uint32_t>(blk[5]) << 8) |
                               (static_cast<std::uint32_t>(blk[6]) << 16) |
                               (static_cast<std::uint32_t>(blk[7]) << 24);
    std::uint8_t pal[4][4]{};
    rgb565_to_rgb8(c0, pal[0]);
    pal[0][3] = 255;
    rgb565_to_rgb8(c1, pal[1]);
    pal[1][3] = 255;
    if (!allow_punchthrough || c0 > c1) {
        for (int i = 0; i < 3; ++i) {
            pal[2][i] = static_cast<std::uint8_t>((2 * pal[0][i] + pal[1][i] + 1) / 3);
            pal[3][i] = static_cast<std::uint8_t>((pal[0][i] + 2 * pal[1][i] + 1) / 3);
        }
        pal[2][3] = 255;
        pal[3][3] = 255;
    } else {
        for (int i = 0; i < 3; ++i) {
            pal[2][i] = static_cast<std::uint8_t>((pal[0][i] + pal[1][i]) / 2);
            pal[3][i] = 0;
        }
        pal[2][3] = 255;
        pal[3][3] = 0;
    }
    for (int i = 0; i < 16; ++i) {
        const unsigned idx = (bits >> (2 * i)) & 3u;
        std::memcpy(&out[i * 4], pal[idx], 4);
    }
}

inline void decode_bc4_unorm_block(const std::uint8_t* blk, std::uint8_t out[16]) {
    const int a0 = blk[0];
    const int a1 = blk[1];
    std::uint8_t pal[8];
    pal[0] = static_cast<std::uint8_t>(a0);
    pal[1] = static_cast<std::uint8_t>(a1);
    if (a0 > a1) {
        for (int i = 1; i <= 6; ++i)
            pal[i + 1] = static_cast<std::uint8_t>(((7 - i) * a0 + i * a1 + 3) / 7);
    } else {
        for (int i = 1; i <= 4; ++i)
            pal[i + 1] = static_cast<std::uint8_t>(((5 - i) * a0 + i * a1 + 2) / 5);
        pal[6] = 0;
        pal[7] = 255;
    }
    std::uint64_t bits = 0;
    for (int i = 0; i < 6; ++i) bits |= static_cast<std::uint64_t>(blk[2 + i]) << (8 * i);
    for (int i = 0; i < 16; ++i) out[i] = pal[(bits >> (3 * i)) & 7u];
}

inline void decode_bc4_snorm_block(const std::uint8_t* blk, std::int8_t out[16]) {
    int a0 = static_cast<std::int8_t>(blk[0]);
    int a1 = static_cast<std::int8_t>(blk[1]);
    if (a0 == -128) a0 = -127;
    if (a1 == -128) a1 = -127;
    std::int8_t pal[8];
    pal[0] = static_cast<std::int8_t>(a0);
    pal[1] = static_cast<std::int8_t>(a1);
    if (a0 > a1) {
        for (int i = 1; i <= 6; ++i)
            pal[i + 1] = clamp_s8(((7 - i) * a0 + i * a1) / 7);
    } else {
        for (int i = 1; i <= 4; ++i)
            pal[i + 1] = clamp_s8(((5 - i) * a0 + i * a1) / 5);
        pal[6] = -127;
        pal[7] = 127;
    }
    std::uint64_t bits = 0;
    for (int i = 0; i < 6; ++i) bits |= static_cast<std::uint64_t>(blk[2 + i]) << (8 * i);
    for (int i = 0; i < 16; ++i) out[i] = pal[(bits >> (3 * i)) & 7u];
}

inline void decode_bc2_block(const std::uint8_t* blk, std::uint8_t out[16 * 4]) {
    decode_bc1_block(blk + 8, out, false);
    for (int i = 0; i < 16; ++i) {
        const std::uint8_t b = blk[i / 2];
        const unsigned a4 = (i & 1) ? (b >> 4) : (b & 0xf);
        out[i * 4 + 3] = static_cast<std::uint8_t>((a4 << 4) | a4);
    }
}

inline void decode_bc3_block(const std::uint8_t* blk, std::uint8_t out[16 * 4]) {
    std::uint8_t a[16];
    decode_bc4_unorm_block(blk, a);
    decode_bc1_block(blk + 8, out, false);
    for (int i = 0; i < 16; ++i) out[i * 4 + 3] = a[i];
}

// Bit reader helper for BC6H and BC7.
struct BitReader {
    const std::uint8_t* data;
    unsigned pos = 0;
    std::uint32_t read(unsigned n) {
        std::uint32_t v = 0;
        for (unsigned i = 0; i < n; ++i) {
            const unsigned p = pos + i;
            if (p < 128 && ((data[p >> 3] >> (p & 7)) & 1u)) v |= (1u << i);
        }
        pos += n;
        return v;
    }
};

inline std::uint32_t get_bits(const std::uint8_t* data, unsigned start, unsigned len) {
    std::uint32_t v = 0;
    for (unsigned i = 0; i < len; ++i) {
        const unsigned p = start + i;
        if (p < 128 && ((data[p >> 3] >> (p & 7)) & 1u)) v |= (1u << i);
    }
    return v;
}

inline int sign_extend(int v, unsigned bits) {
    const int m = 1 << (bits - 1);
    return (v ^ m) - m;
}

inline std::uint8_t interpolate_u8(int e0, int e1, int w, int bits) {
    static const std::uint8_t w2[4] = {0, 21, 43, 64};
    static const std::uint8_t w3[8] = {0, 9, 18, 27, 37, 46, 55, 64};
    static const std::uint8_t w4[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
    const int wt = bits == 2 ? w2[w] : (bits == 3 ? w3[w] : w4[w]);
    return static_cast<std::uint8_t>(((64 - wt) * e0 + wt * e1 + 32) >> 6);
}

inline std::uint8_t unquant_bc7(int val, int bits) {
    if (bits >= 8) return static_cast<std::uint8_t>(val & 0xff);
    return static_cast<std::uint8_t>((val << (8 - bits)) | (val >> (2 * bits - 8)));
}

// BC7 partition tables (2-subset and 3-subset, 64 entries each, 2 bits/texel packed).
static const std::uint8_t kBc7Part2[64][16] = {
    {0,0,1,1,0,0,1,1,0,0,1,1,0,0,1,1}, {0,0,0,1,0,0,0,1,0,0,0,1,0,0,0,1},
    {0,1,1,1,0,1,1,1,0,1,1,1,0,1,1,1}, {0,0,0,1,0,0,1,1,0,0,1,1,0,1,1,1},
    {0,0,0,0,0,0,0,1,0,0,0,1,0,0,1,1}, {0,0,1,1,0,1,1,1,0,1,1,1,1,1,1,1},
    {0,0,0,1,0,0,1,1,0,1,1,1,1,1,1,1}, {0,0,0,0,0,0,0,1,0,0,1,1,0,1,1,1},
    {0,0,0,0,0,0,0,0,0,0,0,1,0,0,1,1}, {0,0,1,1,0,1,1,1,1,1,1,1,1,1,1,1},
    {0,0,0,0,0,0,0,1,0,1,1,1,1,1,1,1}, {0,0,0,0,0,0,0,0,0,0,0,1,0,1,1,1},
    {0,0,0,1,0,1,1,1,1,1,1,1,1,1,1,1}, {0,0,0,0,0,0,0,0,1,1,1,1,1,1,1,1},
    {0,0,0,0,1,1,1,1,1,1,1,1,1,1,1,1}, {0,0,0,0,0,0,0,0,0,0,0,0,1,1,1,1},
    {0,0,0,0,1,0,0,0,1,1,1,0,1,1,1,1}, {0,1,1,1,0,0,0,1,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,1,0,0,0,1,1,1,0}, {0,1,1,1,0,0,1,1,0,0,0,1,0,0,0,0},
    {0,0,1,1,0,0,0,1,0,0,0,0,0,0,0,0}, {0,0,0,0,1,0,0,0,1,1,0,0,1,1,1,0},
    {0,0,0,0,0,0,0,0,1,0,0,0,1,1,0,0}, {0,1,1,1,0,0,1,1,0,0,1,1,0,0,0,1},
    {0,0,1,1,0,0,0,1,0,0,0,1,0,0,0,0}, {0,0,0,0,1,0,0,0,1,0,0,0,1,1,0,0},
    {0,1,1,0,0,1,1,0,0,1,1,0,0,1,1,0}, {0,0,1,1,0,1,1,0,0,1,1,0,1,1,0,0},
    {0,0,0,1,0,1,1,1,1,1,1,0,1,0,0,0}, {0,0,0,0,1,1,1,1,1,1,1,1,0,0,0,0},
    {0,1,1,1,0,0,0,1,1,0,0,0,1,1,1,0}, {0,0,1,1,1,0,0,1,1,0,0,1,1,1,0,0},
    {0,1,0,1,0,1,0,1,0,1,0,1,0,1,0,1}, {0,0,0,0,1,1,1,1,0,0,0,0,1,1,1,1},
    {0,1,0,1,1,0,1,0,0,1,0,1,1,0,1,0}, {0,0,1,1,0,0,1,1,1,1,0,0,1,1,0,0},
    {0,0,1,1,1,1,0,0,0,0,1,1,1,1,0,0}, {0,1,0,1,0,1,0,1,1,0,1,0,1,0,1,0},
    {0,1,1,0,1,0,0,1,0,1,1,0,1,0,0,1}, {0,1,0,1,1,0,1,0,1,0,1,0,0,1,0,1},
    {0,1,1,1,0,0,1,1,1,1,0,0,1,1,1,0}, {0,0,0,1,0,0,1,1,1,1,0,0,1,0,0,0},
    {0,0,1,1,0,0,1,0,0,1,0,0,1,1,0,0}, {0,0,1,1,1,0,1,1,1,1,0,1,1,1,0,0},
    {0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0}, {0,0,1,1,1,1,0,0,1,1,0,0,0,0,1,1},
    {0,1,1,0,0,1,1,0,1,0,0,1,1,0,0,1}, {0,0,0,0,0,1,1,0,0,1,1,0,0,0,0,0},
    {0,1,0,0,1,1,1,0,0,1,0,0,0,0,0,0}, {0,0,1,0,0,1,1,1,0,0,1,0,0,0,0,0},
    {0,0,0,0,0,0,1,0,0,1,1,1,0,0,1,0}, {0,0,0,0,0,1,0,0,1,1,1,0,0,1,0,0},
    {0,1,1,0,1,1,0,0,1,0,0,1,0,0,1,1}, {0,0,1,1,0,1,1,0,1,1,0,0,1,0,0,1},
    {0,1,1,0,0,0,1,1,1,0,0,1,1,1,0,0}, {0,0,1,1,1,0,0,1,1,1,0,0,0,1,1,0},
    {0,1,1,0,1,1,0,0,1,1,0,0,1,0,0,1}, {0,1,1,0,0,0,1,1,0,0,1,1,1,0,0,1},
    {0,1,1,1,1,1,1,0,1,0,0,0,0,0,0,1}, {0,0,0,1,1,0,0,0,1,1,1,0,0,1,1,1},
    {0,0,0,0,1,1,1,1,0,0,1,1,0,0,1,1}, {0,0,1,1,0,0,1,1,1,1,1,1,0,0,0,0},
    {0,0,1,0,0,0,1,0,1,1,1,0,1,1,1,0}, {0,1,0,0,0,1,0,0,0,1,1,1,0,1,1,1},
};

static const std::uint8_t kBc7Part3[64][16] = {
    {0,0,1,1,0,0,1,1,0,2,2,1,2,2,2,2}, {0,0,0,1,0,0,1,1,2,2,1,1,2,2,2,1},
    {0,0,0,0,2,0,0,1,2,2,1,1,2,2,1,1}, {0,2,2,2,0,0,2,2,0,0,1,1,0,1,1,1},
    {0,0,0,0,0,0,0,0,1,1,2,2,1,1,2,2}, {0,0,1,1,0,0,1,1,0,0,2,2,0,0,2,2},
    {0,0,2,2,0,0,2,2,1,1,1,1,1,1,1,1}, {0,0,1,1,0,0,1,1,2,2,1,1,2,2,1,1},
    {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2}, {0,0,0,0,1,1,1,1,1,1,1,1,2,2,2,2},
    {0,0,0,0,1,1,1,1,2,2,2,2,2,2,2,2}, {0,0,1,2,0,0,1,2,0,0,1,2,0,0,1,2},
    {0,1,1,2,0,1,1,2,0,1,1,2,0,1,1,2}, {0,1,2,2,0,1,2,2,0,1,2,2,0,1,2,2},
    {0,0,1,1,0,1,1,2,1,1,2,2,1,2,2,2}, {0,0,1,1,2,0,0,1,2,2,0,0,2,2,2,0},
    {0,0,0,1,0,0,1,1,0,1,1,2,1,1,2,2}, {0,1,1,1,0,0,1,1,2,0,0,1,2,2,0,0},
    {0,0,0,0,1,1,2,2,1,1,2,2,1,1,2,2}, {0,0,2,2,0,0,2,2,0,0,2,2,1,1,1,1},
    {0,1,1,1,0,1,1,1,0,2,2,2,0,2,2,2}, {0,0,0,1,0,0,0,1,2,2,2,1,2,2,2,1},
    {0,0,0,0,0,0,1,1,0,1,2,2,0,1,2,2}, {0,0,0,0,1,1,0,0,2,2,1,0,2,2,1,0},
    {0,1,2,2,0,1,2,2,0,0,1,1,0,0,0,0}, {0,0,1,2,0,0,1,2,1,1,2,2,2,2,2,2},
    {0,1,1,0,1,2,2,1,1,2,2,1,0,1,1,0}, {0,0,0,0,0,1,1,0,1,2,2,1,1,2,2,1},
    {0,0,2,2,1,1,0,2,1,1,0,2,0,0,2,2}, {0,1,1,0,0,1,1,0,2,0,0,2,2,2,2,2},
    {0,0,1,1,0,1,2,2,0,1,2,2,0,0,1,1}, {0,0,0,0,2,0,0,0,2,2,1,1,2,2,2,1},
    {0,0,0,0,0,0,0,2,1,1,2,2,1,2,2,2}, {0,2,2,2,0,0,2,2,0,0,1,2,0,0,1,1},
    {0,0,1,1,0,0,1,2,0,0,2,2,0,2,2,2}, {0,1,2,0,0,1,2,0,0,1,2,0,0,1,2,0},
    {0,0,0,0,1,1,1,1,2,2,2,2,0,0,0,0}, {0,1,2,0,1,2,0,1,2,0,1,2,0,1,2,0},
    {0,1,2,0,2,0,1,2,1,2,0,1,0,1,2,0}, {0,0,1,1,2,2,0,0,1,1,2,2,0,0,1,1},
    {0,0,1,1,1,1,2,2,2,2,0,0,0,0,1,1}, {0,1,0,1,0,1,0,1,2,2,2,2,2,2,2,2},
    {0,0,0,0,0,0,0,0,2,1,2,1,2,1,2,1}, {0,0,2,2,1,1,2,2,0,0,2,2,1,1,2,2},
    {0,0,2,2,0,0,1,1,0,0,2,2,0,0,1,1}, {0,2,2,0,1,2,2,1,0,2,2,0,1,2,2,1},
    {0,1,0,1,2,2,2,2,2,2,2,2,0,1,0,1}, {0,0,0,0,2,1,2,1,2,1,2,1,2,1,2,1},
    {0,1,0,1,0,1,0,1,0,1,0,1,2,2,2,2}, {0,2,2,2,0,1,1,1,0,2,2,2,0,1,1,1},
    {0,0,0,2,1,1,1,2,0,0,0,2,1,1,1,2}, {0,0,0,0,2,1,1,2,2,1,1,2,2,1,1,2},
    {0,2,2,2,0,1,1,1,0,1,1,1,0,2,2,2}, {0,0,0,2,1,1,1,2,1,1,1,2,0,0,0,2},
    {0,1,1,0,0,1,1,0,0,1,1,0,2,2,2,2}, {0,0,0,0,0,0,0,0,2,1,1,2,2,1,1,2},
    {0,1,1,0,0,1,1,0,2,2,2,2,2,2,2,2}, {0,0,2,2,0,0,1,1,0,0,1,1,0,0,2,2},
    {0,0,2,2,1,1,2,2,1,1,2,2,0,0,2,2}, {0,0,0,0,0,0,0,0,0,0,0,0,2,1,1,2},
    {0,0,0,2,0,0,0,1,0,0,0,2,0,0,0,1}, {0,2,2,2,1,2,2,2,0,2,2,2,1,2,2,2},
    {0,1,0,1,2,2,2,2,2,2,2,2,2,2,2,2}, {0,1,1,1,2,0,1,1,2,2,0,1,2,2,2,0},
};

static const std::uint8_t kBc7Anchor2[64] = {
    15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,
    15,2,8,2,2,8,8,15,2,8,2,2,8,8,2,2,
    15,15,6,8,2,8,15,15,2,8,2,2,2,15,15,6,
    6,2,6,8,15,15,2,2,15,15,15,15,15,2,2,15,
};
static const std::uint8_t kBc7Anchor3A[64] = {
    3,3,15,15,8,3,15,15,8,8,6,6,6,5,3,3,
    3,3,8,15,3,3,6,10,5,8,8,6,8,5,15,15,
    8,15,3,5,6,10,8,15,15,3,15,5,15,15,15,15,
    3,15,5,5,5,8,5,10,5,10,8,13,15,12,3,3,
};
static const std::uint8_t kBc7Anchor3B[64] = {
    15,8,8,3,15,15,3,8,15,15,15,15,15,15,15,8,
    15,8,15,3,15,8,15,8,3,15,6,10,15,15,10,8,
    15,3,15,10,10,8,9,10,6,15,8,15,3,6,6,8,
    15,3,15,15,15,15,15,15,15,15,15,15,3,15,15,8,
};

struct Bc7Mode {
    std::uint8_t subsets, part_bits, rot_bits, idx_sel_bits;
    std::uint8_t color_bits, alpha_bits, ep_pbits, sh_pbits;
    std::uint8_t idx_bits, idx2_bits;
};
static const Bc7Mode kBc7Modes[8] = {
    {3, 4, 0, 0, 4, 0, 1, 0, 3, 0},
    {2, 6, 0, 0, 6, 0, 0, 1, 3, 0},
    {3, 6, 0, 0, 5, 0, 0, 0, 2, 0},
    {2, 6, 0, 0, 7, 0, 1, 0, 2, 0},
    {1, 0, 2, 1, 5, 6, 0, 0, 2, 3},
    {1, 0, 2, 0, 7, 8, 0, 0, 2, 2},
    {1, 0, 0, 0, 7, 7, 1, 0, 4, 0},
    {2, 6, 0, 0, 5, 5, 1, 0, 2, 0},
};

inline void decode_bc7_block(const std::uint8_t* blk, std::uint8_t out[16 * 4]) {
    int mode = 0;
    while (mode < 8 && ((blk[0] >> mode) & 1u) == 0) ++mode;
    if (mode >= 8) {
        std::memset(out, 0, 16 * 4);
        return;
    }
    const Bc7Mode& m = kBc7Modes[mode];
    BitReader br{blk, static_cast<unsigned>(mode + 1)};
    const unsigned part = m.part_bits ? br.read(m.part_bits) : 0u;
    const unsigned rot = m.rot_bits ? br.read(m.rot_bits) : 0u;
    const unsigned idx_sel = m.idx_sel_bits ? br.read(m.idx_sel_bits) : 0u;
    const unsigned n_ep = static_cast<unsigned>(m.subsets) * 2u;
    int ep[6][4]{};
    for (int ch = 0; ch < 3; ++ch)
        for (unsigned e = 0; e < n_ep; ++e) ep[e][ch] = static_cast<int>(br.read(m.color_bits));
    if (m.alpha_bits) {
        for (unsigned e = 0; e < n_ep; ++e) ep[e][3] = static_cast<int>(br.read(m.alpha_bits));
    } else {
        for (unsigned e = 0; e < n_ep; ++e) ep[e][3] = 255;
    }
    int cbits = m.color_bits;
    int abits = m.alpha_bits;
    if (m.ep_pbits) {
        for (unsigned e = 0; e < n_ep; ++e) {
            const int p = static_cast<int>(br.read(1));
            for (int ch = 0; ch < 3; ++ch) ep[e][ch] = (ep[e][ch] << 1) | p;
            if (m.alpha_bits) ep[e][3] = (ep[e][3] << 1) | p;
        }
        ++cbits;
        if (abits) ++abits;
    } else if (m.sh_pbits) {
        for (int s = 0; s < m.subsets; ++s) {
            const int p = static_cast<int>(br.read(1));
            for (int k = 0; k < 2; ++k)
                for (int ch = 0; ch < 3; ++ch) ep[s * 2 + k][ch] = (ep[s * 2 + k][ch] << 1) | p;
        }
        ++cbits;
    }
    for (unsigned e = 0; e < n_ep; ++e) {
        for (int ch = 0; ch < 3; ++ch) ep[e][ch] = unquant_bc7(ep[e][ch], cbits);
        if (m.alpha_bits) ep[e][3] = unquant_bc7(ep[e][3], abits);
    }

    auto is_anchor = [&](int i) -> bool {
        if (i == 0) return true;
        if (m.subsets == 2 && i == kBc7Anchor2[part]) return true;
        if (m.subsets == 3 && (i == kBc7Anchor3A[part] || i == kBc7Anchor3B[part])) return true;
        return false;
    };
    std::uint8_t idx1[16]{}, idx2[16]{};
    for (int i = 0; i < 16; ++i)
        idx1[i] = static_cast<std::uint8_t>(br.read(m.idx_bits - (is_anchor(i) ? 1u : 0u)));
    if (m.idx2_bits) {
        for (int i = 0; i < 16; ++i)
            idx2[i] = static_cast<std::uint8_t>(br.read(m.idx2_bits - (i == 0 ? 1u : 0u)));
    }
    for (int i = 0; i < 16; ++i) {
        const unsigned s = m.subsets == 1 ? 0u : (m.subsets == 2 ? kBc7Part2[part][i] : kBc7Part3[part][i]);
        const int* e0 = ep[s * 2];
        const int* e1 = ep[s * 2 + 1];
        const int ci = (m.idx2_bits && idx_sel) ? idx2[i] : idx1[i];
        const int cbi = (m.idx2_bits && idx_sel) ? m.idx2_bits : m.idx_bits;
        const int ai = m.idx2_bits ? (idx_sel ? idx1[i] : idx2[i]) : idx1[i];
        const int abi = m.idx2_bits ? (idx_sel ? m.idx_bits : m.idx2_bits) : m.idx_bits;
        std::uint8_t px[4];
        px[0] = interpolate_u8(e0[0], e1[0], ci, cbi);
        px[1] = interpolate_u8(e0[1], e1[1], ci, cbi);
        px[2] = interpolate_u8(e0[2], e1[2], ci, cbi);
        px[3] = m.alpha_bits ? interpolate_u8(e0[3], e1[3], ai, abi) : 255;
        if (rot == 1) std::swap(px[0], px[3]);
        else if (rot == 2) std::swap(px[1], px[3]);
        else if (rot == 3) std::swap(px[2], px[3]);
        std::memcpy(&out[i * 4], px, 4);
    }
}

// IEEE-754 float -> half (for BC6H output into RGBA16Float).
inline std::uint16_t f16_from_bc6h_unquant(int val, bool is_signed) {
    // BC6H unquantized values lie in [0..65535] (unsigned) or [-32767..32767] (signed),
    // mapped through the standard DXBC finish_unquantize step into IEEE-754 binary16.
    int s = 0;
    if (is_signed) {
        if (val < 0) {
            s = 0x8000;
            val = -val;
        }
        if (val >= 0x7bff) return static_cast<std::uint16_t>(s | 0x7bff);
        return static_cast<std::uint16_t>(s | ((val * 31) >> 5));
    }
    if (val >= 0xffff) return 0x7bff;
    return static_cast<std::uint16_t>((val * 31) >> 6);
}

inline int unquant_bc6h_comp(int val, int bits, bool is_signed) {
    if (!is_signed) {
        if (bits >= 15) return val;
        if (val == 0) return 0;
        if (val == ((1 << bits) - 1)) return 0xffff;
        return ((val << 16) + 0x8000) >> bits;
    }
    bool neg = false;
    if (val < 0) {
        neg = true;
        val = -val;
    }
    int out = 0;
    if (bits >= 16) out = val;
    else if (val == 0) out = 0;
    else if (val >= ((1 << (bits - 1)) - 1)) out = 0x7fff;
    else out = ((val << 15) + 0x4000) >> (bits - 1);
    return neg ? -out : out;
}

inline void decode_bc6h_block(const std::uint8_t* blk, std::uint16_t out[16 * 4], bool is_signed) {
    // Minimal full-spec BC6H decoder covering 1-subset (modes 10..13) and 2-subset (modes 0..9) blocks.
    const std::uint32_t m2 = get_bits(blk, 0, 2);
    const std::uint32_t m5 = get_bits(blk, 0, 5);
    int mode = -1;
    bool two_sub = true;
    int ep_bits = 10, dr = 0, dg = 0, db = 0, transformed = 1;
    if (m2 == 0) { mode = 0; ep_bits = 10; dr = dg = db = 5; }
    else if (m2 == 1) { mode = 1; ep_bits = 7; dr = dg = db = 6; }
    else if (m5 == 2) { mode = 2; ep_bits = 11; dr = 5; dg = db = 4; }
    else if (m5 == 6) { mode = 3; ep_bits = 11; dr = 4; dg = 5; db = 4; }
    else if (m5 == 10) { mode = 4; ep_bits = 11; dr = dg = 4; db = 5; }
    else if (m5 == 14) { mode = 5; ep_bits = 9; dr = dg = db = 5; }
    else if (m5 == 18) { mode = 6; ep_bits = 8; dr = 6; dg = db = 5; }
    else if (m5 == 22) { mode = 7; ep_bits = 8; dr = 5; dg = 6; db = 5; }
    else if (m5 == 26) { mode = 8; ep_bits = 8; dr = dg = 5; db = 6; }
    else if (m5 == 30) { mode = 9; ep_bits = 6; dr = dg = db = 6; transformed = 0; }
    else if (m5 == 3) { mode = 10; two_sub = false; ep_bits = 10; dr = dg = db = 10; transformed = 0; }
    else if (m5 == 7) { mode = 11; two_sub = false; ep_bits = 11; dr = dg = db = 9; }
    else if (m5 == 11) { mode = 12; two_sub = false; ep_bits = 12; dr = dg = db = 8; }
    else if (m5 == 15) { mode = 13; two_sub = false; ep_bits = 16; dr = dg = db = 4; }
    if (mode < 0) {
        std::memset(out, 0, 16 * 4 * sizeof(std::uint16_t));
        for (int i = 0; i < 16; ++i) out[i * 4 + 3] = 0x3c00;
        return;
    }
    int r[4]{}, g[4]{}, b[4]{};
    // Simplified safe extraction using direct DXGI BC6H bit packing.
    // Reserved mode values already zeroed above; extract base + deltas per mode.
    // Spec-exact DXGI BC6H bit extraction (Microsoft D3D11 Functional Spec §19.5.3).
    auto rev = [](std::uint32_t v, int bits) -> std::uint32_t {
        std::uint32_t r = 0;
        for (int i = 0; i < bits; ++i) r = (r << 1) | ((v >> i) & 1u);
        return r;
    };
    unsigned part = 0;
    unsigned idx_pos = 0;
    if (!two_sub) {
        r[0] = static_cast<int>(get_bits(blk, 5, 10));
        g[0] = static_cast<int>(get_bits(blk, 15, 10));
        b[0] = static_cast<int>(get_bits(blk, 25, 10));
        r[1] = static_cast<int>(get_bits(blk, 35, dr));
        g[1] = static_cast<int>(get_bits(blk, 45, dg));
        b[1] = static_cast<int>(get_bits(blk, 55, db));
        if (mode == 11) {
            r[0] |= static_cast<int>(get_bits(blk, 44, 1)) << 10;
            g[0] |= static_cast<int>(get_bits(blk, 54, 1)) << 10;
            b[0] |= static_cast<int>(get_bits(blk, 64, 1)) << 10;
        } else if (mode == 12) {
            r[0] |= static_cast<int>(rev(get_bits(blk, 43, 2), 2)) << 10;
            g[0] |= static_cast<int>(rev(get_bits(blk, 53, 2), 2)) << 10;
            b[0] |= static_cast<int>(rev(get_bits(blk, 63, 2), 2)) << 10;
        } else if (mode == 13) {
            r[0] |= static_cast<int>(rev(get_bits(blk, 39, 6), 6)) << 10;
            g[0] |= static_cast<int>(rev(get_bits(blk, 49, 6), 6)) << 10;
            b[0] |= static_cast<int>(rev(get_bits(blk, 59, 6), 6)) << 10;
        }
        idx_pos = 65;
    } else {
        part = get_bits(blk, 77, 5);
        r[0] = static_cast<int>(get_bits(blk, 5, std::min(ep_bits, 10)));
        g[0] = static_cast<int>(get_bits(blk, 15, std::min(ep_bits, 10)));
        b[0] = static_cast<int>(get_bits(blk, 25, std::min(ep_bits, 10)));
        r[1] = static_cast<int>(get_bits(blk, 35, dr));
        g[1] = static_cast<int>(get_bits(blk, 45, dg));
        b[1] = static_cast<int>(get_bits(blk, 55, db));
        switch (mode) {
        case 0:
            g[2] = static_cast<int>(get_bits(blk, 41, 4) | (get_bits(blk, 2, 1) << 4));
            b[2] = static_cast<int>(get_bits(blk, 51, 4) | (get_bits(blk, 3, 1) << 4));
            b[3] = static_cast<int>(get_bits(blk, 61, 4) | (get_bits(blk, 4, 1) << 4));
            r[2] = static_cast<int>(get_bits(blk, 65, 5));
            r[3] = static_cast<int>(get_bits(blk, 71, 5));
            g[3] = static_cast<int>(get_bits(blk, 40, 1) | (get_bits(blk, 50, 1) << 1) |
                                    (get_bits(blk, 60, 1) << 2) | (get_bits(blk, 70, 1) << 3) | (get_bits(blk, 76, 1) << 4));
            break;
        case 1:
            g[2] = static_cast<int>(get_bits(blk, 41, 4) | (get_bits(blk, 2, 1) << 4) | (get_bits(blk, 24, 1) << 5));
            b[2] = static_cast<int>(get_bits(blk, 51, 4) | (get_bits(blk, 3, 1) << 4) | (get_bits(blk, 34, 1) << 5));
            b[3] = static_cast<int>(get_bits(blk, 61, 4) | (get_bits(blk, 4, 1) << 4) | (get_bits(blk, 14, 1) << 5));
            r[2] = static_cast<int>(get_bits(blk, 65, 6));
            r[3] = static_cast<int>(get_bits(blk, 71, 6));
            g[3] = static_cast<int>(get_bits(blk, 40, 1) | (get_bits(blk, 50, 1) << 1) | (get_bits(blk, 60, 1) << 2) |
                                    (get_bits(blk, 70, 1) << 3) | (get_bits(blk, 33, 1) << 4) | (get_bits(blk, 23, 1) << 5));
            break;
        case 2:
            r[0] |= static_cast<int>(get_bits(blk, 40, 1)) << 10;
            g[0] |= static_cast<int>(get_bits(blk, 49, 1)) << 10;
            b[0] |= static_cast<int>(get_bits(blk, 59, 1)) << 10;
            g[2] = static_cast<int>(get_bits(blk, 41, 4));
            b[2] = static_cast<int>(get_bits(blk, 51, 4));
            b[3] = static_cast<int>(get_bits(blk, 61, 4));
            r[2] = static_cast<int>(get_bits(blk, 65, 5));
            r[3] = static_cast<int>(get_bits(blk, 71, 5));
            g[3] = static_cast<int>(get_bits(blk, 50, 1) | (get_bits(blk, 60, 1) << 1) |
                                    (get_bits(blk, 70, 1) << 2) | (get_bits(blk, 76, 1) << 3));
            break;
        case 3:
            r[0] |= static_cast<int>(get_bits(blk, 39, 1)) << 10;
            g[0] |= static_cast<int>(get_bits(blk, 50, 1)) << 10;
            b[0] |= static_cast<int>(get_bits(blk, 59, 1)) << 10;
            g[2] = static_cast<int>(get_bits(blk, 41, 4) | (get_bits(blk, 40, 1) << 4));
            b[2] = static_cast<int>(get_bits(blk, 51, 4));
            b[3] = static_cast<int>(get_bits(blk, 61, 4));
            r[2] = static_cast<int>(get_bits(blk, 65, 4));
            r[3] = static_cast<int>(get_bits(blk, 71, 4));
            g[3] = static_cast<int>(get_bits(blk, 69, 1) | (get_bits(blk, 60, 1) << 1) | (get_bits(blk, 70, 1) << 2) |
                                    (get_bits(blk, 76, 1) << 3) | (get_bits(blk, 75, 1) << 4));
            break;
        case 4:
            r[0] |= static_cast<int>(get_bits(blk, 39, 1)) << 10;
            g[0] |= static_cast<int>(get_bits(blk, 49, 1)) << 10;
            b[0] |= static_cast<int>(get_bits(blk, 60, 1)) << 10;
            g[2] = static_cast<int>(get_bits(blk, 41, 4));
            b[2] = static_cast<int>(get_bits(blk, 51, 4) | (get_bits(blk, 50, 1) << 4));
            b[3] = static_cast<int>(get_bits(blk, 61, 4) | (get_bits(blk, 40, 1) << 4));
            r[2] = static_cast<int>(get_bits(blk, 65, 4));
            r[3] = static_cast<int>(get_bits(blk, 71, 4));
            g[3] = static_cast<int>(get_bits(blk, 69, 1) | (get_bits(blk, 70, 1) << 1) |
                                    (get_bits(blk, 75, 1) << 2) | (get_bits(blk, 76, 1) << 3));
            break;
        case 5:
            g[2] = static_cast<int>(get_bits(blk, 41, 4) | (get_bits(blk, 40, 1) << 4));
            b[2] = static_cast<int>(get_bits(blk, 51, 4) | (get_bits(blk, 50, 1) << 4));
            b[3] = static_cast<int>(get_bits(blk, 61, 4) | (get_bits(blk, 60, 1) << 4));
            r[2] = static_cast<int>(get_bits(blk, 65, 5));
            r[3] = static_cast<int>(get_bits(blk, 71, 5));
            g[3] = static_cast<int>(get_bits(blk, 14, 1) | (get_bits(blk, 24, 1) << 1) | (get_bits(blk, 34, 1) << 2) |
                                    (get_bits(blk, 70, 1) << 3) | (get_bits(blk, 76, 1) << 4));
            break;
        case 6:
            g[2] = static_cast<int>(get_bits(blk, 41, 4) | (get_bits(blk, 23, 1) << 4));
            b[2] = static_cast<int>(get_bits(blk, 51, 4) | (get_bits(blk, 33, 1) << 4));
            b[3] = static_cast<int>(get_bits(blk, 61, 4) | (get_bits(blk, 13, 1) << 4));
            r[2] = static_cast<int>(get_bits(blk, 65, 6));
            r[3] = static_cast<int>(get_bits(blk, 71, 6));
            g[3] = static_cast<int>(get_bits(blk, 14, 1) | (get_bits(blk, 24, 1) << 1) | (get_bits(blk, 34, 1) << 2) |
                                    (get_bits(blk, 50, 1) << 3) | (get_bits(blk, 60, 1) << 4));
            break;
        case 7:
            g[2] = static_cast<int>(get_bits(blk, 41, 4) | (get_bits(blk, 23, 1) << 4) | (get_bits(blk, 40, 1) << 5));
            b[2] = static_cast<int>(get_bits(blk, 51, 4) | (get_bits(blk, 33, 1) << 4));
            b[3] = static_cast<int>(get_bits(blk, 61, 4) | (get_bits(blk, 13, 1) << 4));
            r[2] = static_cast<int>(get_bits(blk, 65, 5));
            r[3] = static_cast<int>(get_bits(blk, 71, 5));
            g[3] = static_cast<int>(get_bits(blk, 14, 1) | (get_bits(blk, 24, 1) << 1) | (get_bits(blk, 34, 1) << 2) |
                                    (get_bits(blk, 70, 1) << 3) | (get_bits(blk, 60, 1) << 4) | (get_bits(blk, 76, 1) << 5));
            break;
        case 8:
            g[2] = static_cast<int>(get_bits(blk, 41, 4) | (get_bits(blk, 23, 1) << 4));
            b[2] = static_cast<int>(get_bits(blk, 51, 4) | (get_bits(blk, 33, 1) << 4) | (get_bits(blk, 50, 1) << 5));
            b[3] = static_cast<int>(get_bits(blk, 61, 4) | (get_bits(blk, 13, 1) << 4) | (get_bits(blk, 40, 1) << 5));
            r[2] = static_cast<int>(get_bits(blk, 65, 5));
            r[3] = static_cast<int>(get_bits(blk, 71, 5));
            g[3] = static_cast<int>(get_bits(blk, 14, 1) | (get_bits(blk, 24, 1) << 1) | (get_bits(blk, 34, 1) << 2) |
                                    (get_bits(blk, 70, 1) << 3) | (get_bits(blk, 76, 1) << 4));
            break;
        case 9:
            r[0] = static_cast<int>(get_bits(blk, 5, 6));
            g[0] = static_cast<int>(get_bits(blk, 15, 6));
            b[0] = static_cast<int>(get_bits(blk, 25, 6));
            r[1] = static_cast<int>(get_bits(blk, 35, 6));
            g[1] = static_cast<int>(get_bits(blk, 45, 6));
            b[1] = static_cast<int>(get_bits(blk, 55, 6));
            r[2] = static_cast<int>(get_bits(blk, 65, 6));
            r[3] = static_cast<int>(get_bits(blk, 71, 6));
            g[2] = static_cast<int>(get_bits(blk, 41, 4) | (get_bits(blk, 24, 1) << 4) | (get_bits(blk, 23, 1) << 5));
            b[2] = static_cast<int>(get_bits(blk, 51, 4) | (get_bits(blk, 34, 1) << 4) | (get_bits(blk, 33, 1) << 5));
            b[3] = static_cast<int>(get_bits(blk, 61, 4) | (get_bits(blk, 14, 1) << 4) | (get_bits(blk, 13, 1) << 5));
            g[3] = static_cast<int>(get_bits(blk, 11, 1) | (get_bits(blk, 12, 1) << 1) | (get_bits(blk, 21, 1) << 2) |
                                    (get_bits(blk, 22, 1) << 3) | (get_bits(blk, 31, 1) << 4) | (get_bits(blk, 32, 1) << 5));
            break;
        default:
            break;
        }
        idx_pos = 82;
    }
    const int n_ep = two_sub ? 4 : 2;
    if (is_signed) {
        r[0] = sign_extend(r[0], ep_bits);
        g[0] = sign_extend(g[0], ep_bits);
        b[0] = sign_extend(b[0], ep_bits);
    }
    if (transformed) {
        const int mask = (1 << ep_bits) - 1;
        for (int i = 1; i < n_ep; ++i) {
            r[i] = r[0] + sign_extend(r[i], dr);
            g[i] = g[0] + sign_extend(g[i], dg);
            b[i] = b[0] + sign_extend(b[i], db);
            if (is_signed) {
                r[i] = sign_extend(r[i] & mask, ep_bits);
                g[i] = sign_extend(g[i] & mask, ep_bits);
                b[i] = sign_extend(b[i] & mask, ep_bits);
            } else {
                r[i] &= mask;
                g[i] &= mask;
                b[i] &= mask;
            }
        }
    } else if (is_signed) {
        for (int i = 1; i < n_ep; ++i) {
            r[i] = sign_extend(r[i], ep_bits);
            g[i] = sign_extend(g[i], ep_bits);
            b[i] = sign_extend(b[i], ep_bits);
        }
    }
    for (int i = 0; i < n_ep; ++i) {
        r[i] = unquant_bc6h_comp(r[i], ep_bits, is_signed);
        g[i] = unquant_bc6h_comp(g[i], ep_bits, is_signed);
        b[i] = unquant_bc6h_comp(b[i], ep_bits, is_signed);
    }
    static const int w3[8] = {0, 9, 18, 27, 37, 46, 55, 64};
    static const int w4[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
    const int idx_bits = two_sub ? 3 : 4;
    unsigned cur = idx_pos;
    for (int i = 0; i < 16; ++i) {
        const bool anchor = (i == 0) || (two_sub && i == kBc7Anchor2[part & 31u]);
        const unsigned nb = static_cast<unsigned>(idx_bits - (anchor ? 1 : 0));
        const unsigned idx = get_bits(blk, cur, nb);
        cur += nb;
        const int wt = two_sub ? w3[idx & 7u] : w4[idx & 15u];
        const unsigned s = two_sub ? kBc7Part2[part & 31u][i] : 0u;
        const int e0 = static_cast<int>(s * 2), e1 = e0 + 1;
        out[i * 4 + 0] = f16_from_bc6h_unquant(((64 - wt) * r[e0] + wt * r[e1] + 32) >> 6, is_signed);
        out[i * 4 + 1] = f16_from_bc6h_unquant(((64 - wt) * g[e0] + wt * g[e1] + 32) >> 6, is_signed);
        out[i * 4 + 2] = f16_from_bc6h_unquant(((64 - wt) * b[e0] + wt * b[e1] + 32) >> 6, is_signed);
        out[i * 4 + 3] = 0x3c00;  // 1.0 in fp16
    }
}

}  // namespace

bool is_bc_dxgi_format(std::uint32_t dxgi) {
    switch (dxgi) {
    case 71: case 72:  // BC1
    case 74: case 75:  // BC2
    case 77: case 78:  // BC3
    case 80: case 81:  // BC4
    case 83: case 84:  // BC5
    case 95: case 96:  // BC6H
    case 98: case 99:  // BC7
        return true;
    default:
        return false;
    }
}

std::uint32_t bc_decoded_bytes_per_pixel(std::uint32_t dxgi) {
    switch (dxgi) {
    case 80: case 81: return 1;
    case 83: case 84: return 2;
    case 95: case 96: return 8;
    default: return 4;
    }
}

bool decode_bc_image(std::uint32_t dxgi, std::uint32_t width, std::uint32_t height,
                     const std::uint8_t* src, std::uint32_t src_row_pitch,
                     std::uint8_t* dst, std::uint32_t dst_row_pitch,
                     std::size_t src_size, std::size_t dst_size) {
    if (!src || !dst || !width || !height || !is_bc_dxgi_format(dxgi)) return false;
    const std::uint64_t bw64 = (std::uint64_t(width) + 3u) / 4u;
    const std::uint64_t bh64 = (std::uint64_t(height) + 3u) / 4u;
    const std::uint32_t block_bytes = (dxgi == 71 || dxgi == 72 || dxgi == 80 || dxgi == 81) ? 8u : 16u;
    const std::uint32_t bpp = bc_decoded_bytes_per_pixel(dxgi);
    const std::uint64_t min_src_row = bw64 * block_bytes;
    const std::uint64_t min_dst_row = std::uint64_t(width) * bpp;
    if (src_row_pitch < min_src_row || dst_row_pitch < min_dst_row) return false;
    if (src_size && (bh64 - 1u) * src_row_pitch + min_src_row > src_size) return false;
    if (dst_size && (std::uint64_t(height) - 1u) * dst_row_pitch + min_dst_row > dst_size) return false;
    const std::uint32_t bw = static_cast<std::uint32_t>(bw64);
    const std::uint32_t bh = static_cast<std::uint32_t>(bh64);

    for (std::uint32_t by = 0; by < bh; ++by) {
        const std::uint8_t* row_src = src + std::size_t(by) * src_row_pitch;
        const std::uint32_t max_py = std::min<std::uint32_t>(4u, height - by * 4u);
        for (std::uint32_t bx = 0; bx < bw; ++bx) {
            const std::uint8_t* blk = row_src + std::size_t(bx) * block_bytes;
            const std::uint32_t max_px = std::min<std::uint32_t>(4u, width - bx * 4u);
            if (dxgi == 71 || dxgi == 72) {
                std::uint8_t px[16 * 4];
                decode_bc1_block(blk, px, true);
                for (std::uint32_t y = 0; y < max_py; ++y)
                    std::memcpy(dst + std::size_t(by * 4u + y) * dst_row_pitch + std::size_t(bx * 4u) * bpp,
                                px + y * 16, max_px * 4u);
            } else if (dxgi == 74 || dxgi == 75) {
                std::uint8_t px[16 * 4];
                decode_bc2_block(blk, px);
                for (std::uint32_t y = 0; y < max_py; ++y)
                    std::memcpy(dst + std::size_t(by * 4u + y) * dst_row_pitch + std::size_t(bx * 4u) * bpp,
                                px + y * 16, max_px * 4u);
            } else if (dxgi == 77 || dxgi == 78) {
                std::uint8_t px[16 * 4];
                decode_bc3_block(blk, px);
                for (std::uint32_t y = 0; y < max_py; ++y)
                    std::memcpy(dst + std::size_t(by * 4u + y) * dst_row_pitch + std::size_t(bx * 4u) * bpp,
                                px + y * 16, max_px * 4u);
            } else if (dxgi == 80) {
                std::uint8_t r[16];
                decode_bc4_unorm_block(blk, r);
                for (std::uint32_t y = 0; y < max_py; ++y)
                    std::memcpy(dst + std::size_t(by * 4u + y) * dst_row_pitch + std::size_t(bx * 4u),
                                r + y * 4, max_px);
            } else if (dxgi == 81) {
                std::int8_t r[16];
                decode_bc4_snorm_block(blk, r);
                for (std::uint32_t y = 0; y < max_py; ++y)
                    std::memcpy(dst + std::size_t(by * 4u + y) * dst_row_pitch + std::size_t(bx * 4u),
                                r + y * 4, max_px);
            } else if (dxgi == 83) {
                std::uint8_t r[16], g[16];
                decode_bc4_unorm_block(blk, r);
                decode_bc4_unorm_block(blk + 8, g);
                for (std::uint32_t y = 0; y < max_py; ++y) {
                    std::uint8_t* out_p = dst + std::size_t(by * 4u + y) * dst_row_pitch + std::size_t(bx * 4u) * 2u;
                    for (std::uint32_t x = 0; x < max_px; ++x) {
                        out_p[x * 2 + 0] = r[y * 4 + x];
                        out_p[x * 2 + 1] = g[y * 4 + x];
                    }
                }
            } else if (dxgi == 84) {
                std::int8_t r[16], g[16];
                decode_bc4_snorm_block(blk, r);
                decode_bc4_snorm_block(blk + 8, g);
                for (std::uint32_t y = 0; y < max_py; ++y) {
                    std::int8_t* out_p = reinterpret_cast<std::int8_t*>(
                        dst + std::size_t(by * 4u + y) * dst_row_pitch + std::size_t(bx * 4u) * 2u);
                    for (std::uint32_t x = 0; x < max_px; ++x) {
                        out_p[x * 2 + 0] = r[y * 4 + x];
                        out_p[x * 2 + 1] = g[y * 4 + x];
                    }
                }
            } else if (dxgi == 95 || dxgi == 96) {
                std::uint16_t px[16 * 4];
                decode_bc6h_block(blk, px, dxgi == 96);
                for (std::uint32_t y = 0; y < max_py; ++y)
                    std::memcpy(dst + std::size_t(by * 4u + y) * dst_row_pitch + std::size_t(bx * 4u) * bpp,
                                px + y * 16, max_px * 8u);
            } else if (dxgi == 98 || dxgi == 99) {
                std::uint8_t px[16 * 4];
                decode_bc7_block(blk, px);
                for (std::uint32_t y = 0; y < max_py; ++y)
                    std::memcpy(dst + std::size_t(by * 4u + y) * dst_row_pitch + std::size_t(bx * 4u) * bpp,
                                px + y * 16, max_px * 4u);
            }
        }
    }
    return true;
}

}  // namespace gta6rt::metal
