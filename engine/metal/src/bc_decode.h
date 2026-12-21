#pragma once

#include <cstddef>
#include <cstdint>

namespace gta6rt::metal {

// True when the DXGI format is a BC1-BC7 block-compressed format that our
// software decoder can expand when the GPU lacks hardware BC support (A15 / Apple8).
bool is_bc_dxgi_format(std::uint32_t dxgi);

// Bytes per decoded pixel for a BC DXGI format (1 for BC4, 2 for BC5, 8 for BC6H, 4 for BC1/2/3/7).
std::uint32_t bc_decoded_bytes_per_pixel(std::uint32_t dxgi);

// Decodes a 2D block-compressed image region (width x height texels) from `src`
// (with `src_row_pitch` bytes per 4-texel block row) into `dst`
// (with `dst_row_pitch` bytes per texel row). Optional `src_size`/`dst_size` enable
// strict bounds checking (0 = caller guarantees sizing). Returns false if format unsupported
// or bounds check fails.
bool decode_bc_image(std::uint32_t dxgi, std::uint32_t width, std::uint32_t height,
                     const std::uint8_t* src, std::uint32_t src_row_pitch,
                     std::uint8_t* dst, std::uint32_t dst_row_pitch,
                     std::size_t src_size = 0, std::size_t dst_size = 0);

}  // namespace gta6rt::metal
