// XNB container parsing: header + (de)compression.
//
// Layout (XNA 4.0 / MonoGame content, verified against the game's assets):
//   [0..2]  'X' 'N' 'B'
//   [3]     platform byte ('w' = Windows)
//   [4]     format version (4 or 5)
//   [5]     flags: bit 0x80 = LZX compressed, bit 0x40 = LZ4 compressed,
//                  bit 0x01 = HiDef profile (informational)
//   [6..9]  int32 total file size
//   [10..13] int32 decompressed size (only when a compression flag is set)
//   [..]    payload (LZX block-framed stream, LZ4 stream, or raw content)
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "parsing/XnbTypes.h"

namespace cmz {

struct XnbHeader {
    char magic[4] = {0, 0, 0, 0};  // "XNB\0"
    uint8_t platform = 0;
    uint8_t version = 0;
    uint8_t flags = 0;
    int32_t fileSize = 0;
    int32_t decompressedSize = 0;  // valid only when compressed
    bool compressed = false;
    bool lzx = false;
    bool lz4 = false;
    bool hiDef = false;
    std::size_t payloadOffset = 0;  // where the (compressed) payload begins
};

// Parses the container header and returns the decompressed payload.
// Throws XnbException on any structural problem.
XnbHeader parseXnbHeader(const uint8_t* data, std::size_t size);

// Full load: reads the file at `path`, validates and decompresses it.
// The returned buffer is the raw content stream (type table + object graph).
std::vector<uint8_t> loadXnbPayload(const std::string& path, XnbHeader* outHeader = nullptr);

// Convenience: load + parse header only (for scanning type tables).
XnbHeader loadXnbHeaderOnly(const std::string& path);

}  // namespace cmz
