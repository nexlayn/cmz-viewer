#include "parsing/XnbFile.h"
#include "parsing/Lzx.h"

#include <cstring>
#include <fstream>

namespace cmz {

namespace {

// ---------------------------------------------------------------------------
// Minimal LZ4 block-stream decoder (matches MonoGame's Lz4DecoderStream:
// a continuous sequence of LZ4 blocks, decoded until the expected output
// size is reached or the input is exhausted). Unused by CastleMiner Z assets
// (they only use LZX / uncompressed), kept for completeness.
// ---------------------------------------------------------------------------
std::vector<uint8_t> lz4_decompress(const uint8_t* data, std::size_t size, std::size_t expected) {
    std::vector<uint8_t> out(expected);
    std::size_t ip = 0, op = 0;

    auto need = [&](std::size_t n) {
        if (ip + n > size) throw XnbException("LZ4: truncated input");
    };

    while (op < expected) {
        need(1);
        uint8_t tok = data[ip++];
        std::size_t litLen = tok >> 4;
        if (litLen == 15) {
            for (;;) {
                need(1);
                uint8_t b = data[ip++];
                litLen += b;
                if (b != 255) break;
            }
        }
        need(litLen);
        if (op + litLen > expected) throw XnbException("LZ4: literals exceed expected size");
        std::memcpy(out.data() + op, data + ip, litLen);
        ip += litLen;
        op += litLen;

        if (op == expected) break;
        if (ip >= size) throw XnbException("LZ4: unexpected end of input");

        need(2);
        std::uint32_t offset = static_cast<std::uint16_t>(data[ip]) |
                               (static_cast<std::uint16_t>(data[ip + 1]) << 8);
        ip += 2;
        if (offset == 0 || offset > op) throw XnbException("LZ4: invalid match offset");

        std::size_t matLen = tok & 0xF;
        if (matLen == 15) {
            for (;;) {
                need(1);
                uint8_t b = data[ip++];
                matLen += b;
                if (b != 255) break;
            }
        }
        matLen += 4;
        if (op + matLen > expected) throw XnbException("LZ4: match exceeds expected size");

        std::size_t src = op - offset;
        for (std::size_t i = 0; i < matLen; i++) out[op++] = out[src++];
    }

    if (op != expected) throw XnbException("LZ4: output size mismatch");
    return out;
}

std::vector<uint8_t> readFileBytes(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw XnbException("cannot open file: " + path);
    f.seekg(0, std::ios::end);
    auto size = static_cast<std::size_t>(f.tellg());
    f.seekg(0, std::ios::beg);
    std::vector<uint8_t> buf(size);
    if (size && !f.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(size)))
        throw XnbException("failed reading file: " + path);
    return buf;
}

}  // namespace

XnbHeader parseXnbHeader(const uint8_t* data, std::size_t size) {
    if (size < 14) throw XnbException("file too small to be an XNB");
    if (data[0] != 'X' || data[1] != 'N' || data[2] != 'B')
        throw XnbException("bad magic (not an XNB file)");

    XnbHeader h;
    std::memcpy(h.magic, "XNB", 4);
    h.platform = data[3];
    h.version = data[4];
    h.flags = data[5];
    std::memcpy(&h.fileSize, data + 6, 4);
    h.lzx = (h.flags & 0x80) != 0;
    h.lz4 = (h.flags & 0x40) != 0;
    h.hiDef = (h.flags & 0x01) != 0;
    h.compressed = h.lzx || h.lz4;

    std::size_t off = 10;
    if (h.compressed) {
        if (size < 14) throw XnbException("compressed XNB missing decompressed-size field");
        std::memcpy(&h.decompressedSize, data + 10, 4);
        off = 14;
    }
    h.payloadOffset = off;

    if (h.version != 4 && h.version != 5)
        throw XnbException("unsupported XNB version " + std::to_string(h.version));
    if (static_cast<std::size_t>(h.fileSize) != size)
        throw XnbException("XNB header size field (" + std::to_string(h.fileSize) +
                           ") does not match actual file size (" + std::to_string(size) + ")");
    if (h.compressed && h.decompressedSize <= 0)
        throw XnbException("invalid decompressed size " + std::to_string(h.decompressedSize));
    return h;
}

XnbHeader loadXnbHeaderOnly(const std::string& path) {
    auto buf = readFileBytes(path);
    return parseXnbHeader(buf.data(), buf.size());
}

std::vector<uint8_t> loadXnbPayload(const std::string& path, XnbHeader* outHeader) {
    auto buf = readFileBytes(path);
    XnbHeader h = parseXnbHeader(buf.data(), buf.size());

    const uint8_t* payload = buf.data() + h.payloadOffset;
    std::size_t payloadSize = buf.size() - h.payloadOffset;

    std::vector<uint8_t> result;
    if (h.lzx) {
        result = lzx_decompress(payload, payloadSize, static_cast<std::size_t>(h.decompressedSize));
    } else if (h.lz4) {
        result = lz4_decompress(payload, payloadSize, static_cast<std::size_t>(h.decompressedSize));
    } else {
        result.assign(payload, payload + payloadSize);
    }

    if (outHeader) *outHeader = h;
    return result;
}

}  // namespace cmz
