// LZX decoder for XNB content files.
//
// Ported from MonoGame's LzxDecoder.cs (MonoGame.Framework/Content/LzxDecoder.cs),
// which is itself derived from libmspack's lzxd.c (C) 2003-2004 Stuart Caie and
// (C) 2011 Ali Scissons.
//
// The original file is dual licensed under LGPL 2.1 or MS-PL; see
// THIRD_PARTY_NOTICES.md in this repository for the full license texts.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace cmz {

// Decompresses a block-framed LZX stream as used inside XNB containers
// (XNA 4.0 / MonoGame content pipeline, 64 KiB window).
//
// data        - pointer to the first compressed byte (payload start)
// size        - number of compressed bytes available
// expected    - expected decompressed size (from the XNB header); the result
//               must match exactly or an exception is thrown.
//
// Throws cmz::XnbException on malformed input.
std::vector<uint8_t> lzx_decompress(const uint8_t* data, std::size_t size, std::size_t expected);

}  // namespace cmz
