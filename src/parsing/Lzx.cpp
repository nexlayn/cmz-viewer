// LZX decoder implementation - faithful C++20 port of MonoGame's LzxDecoder.cs
// (derived from libmspack lzxd.c). Dual licensed LGPL 2.1 / MS-PL upstream;
// see THIRD_PARTY_NOTICES.md.
//
// The C# version decompresses one "frame" per call while keeping sliding-window
// and R0/R1/R2 state across calls; XNB files are a sequence of such frames,
// each preceded by a big-endian block header (see lzx_decompress below).

#include "parsing/Lzx.h"

#include <array>
#include <cstring>
#include <memory>
#include <stdexcept>

namespace cmz {

namespace {

struct XnbException : std::runtime_error {
    explicit XnbException(const std::string& msg) : std::runtime_error("LZX: " + msg) {}
};

// ---------------------------------------------------------------------------
// Constants (MonoGame LzxConstants)
// ---------------------------------------------------------------------------
constexpr uint16_t MIN_MATCH = 2;
constexpr uint16_t NUM_CHARS = 256;
constexpr uint16_t NUM_PRIMARY_LENGTHS = 7;
constexpr uint16_t NUM_SECONDARY_LENGTHS = 249;

constexpr uint16_t PRETREE_MAXSYMBOLS = 20;
constexpr uint16_t PRETREE_TABLEBITS = 6;
constexpr uint16_t MAINTREE_MAXSYMBOLS = NUM_CHARS + 50 * 8;  // 656
constexpr uint16_t MAINTREE_TABLEBITS = 12;
constexpr uint16_t LENGTH_MAXSYMBOLS = NUM_SECONDARY_LENGTHS + 1;  // 250
constexpr uint16_t LENGTH_TABLEBITS = 12;
constexpr uint16_t ALIGNED_MAXSYMBOLS = 8;
constexpr uint16_t ALIGNED_TABLEBITS = 7;
constexpr uint16_t LENTABLE_SAFETY = 64;

enum BlockType : uint8_t {
    BLOCK_INVALID = 0,
    BLOCK_VERBATIM = 1,
    BLOCK_ALIGNED = 2,
    BLOCK_UNCOMPRESSED = 3,
};

// ---------------------------------------------------------------------------
// Bit buffer (MonoGame BitBuffer): 32-bit buffer filled 16 bits at a time,
// little-endian byte order.
// ---------------------------------------------------------------------------
struct BitBuffer {
    const uint8_t* stream;
    std::size_t streamSize;
    std::size_t pos;  // current read position in the stream
    uint32_t buffer = 0;
    uint8_t bitsleft = 0;

    BitBuffer(const uint8_t* s, std::size_t size, std::size_t p)
        : stream(s), streamSize(size), pos(p) {}

    void init() {
        buffer = 0;
        bitsleft = 0;
    }

    // Reads one byte from the stream (may read past the current frame end;
    // the caller restores the position after each frame, exactly like the
    // C# Stream.Seek reset in LzxDecoderStream).
    uint8_t readByte() {
        if (pos >= streamSize) throw XnbException("read past end of compressed stream");
        return stream[pos++];
    }

    void ensureBits(uint8_t bits) {
        while (bitsleft < bits) {
            uint8_t lo = readByte();
            uint8_t hi = readByte();
            buffer |= static_cast<uint32_t>((static_cast<uint32_t>(hi) << 8) | lo)
                      << (32 - 16 - bitsleft);
            bitsleft += 16;
        }
    }

    uint32_t peekBits(uint8_t bits) { return buffer >> (32 - bits); }

    void removeBits(uint8_t bits) {
        buffer <<= bits;
        bitsleft -= bits;
    }

    uint32_t readBits(uint8_t bits) {
        uint32_t ret = 0;
        if (bits > 0) {
            ensureBits(bits);
            ret = peekBits(bits);
            removeBits(bits);
        }
        return ret;
    }

    uint32_t getBuffer() const { return buffer; }
    uint8_t getBitsLeft() const { return bitsleft; }
};

// ---------------------------------------------------------------------------
// Decoder state
// ---------------------------------------------------------------------------
struct LzxState {
    uint32_t R0 = 1, R1 = 1, R2 = 1;
    uint16_t mainElements = 0;
    int headerRead = 0;
    BlockType blockType = BLOCK_INVALID;
    uint32_t blockLength = 0;
    uint32_t blockRemaining = 0;
    uint32_t framesRead = 0;
    int intelFilesize = 0;
    int intelCurpos = 0;
    int intelStarted = 0;

    std::vector<uint16_t> pretreeTable;
    std::vector<uint8_t> pretreeLen;
    std::vector<uint16_t> maintreeTable;
    std::vector<uint8_t> maintreeLen;
    std::vector<uint16_t> lengthTable;
    std::vector<uint8_t> lengthLen;
    std::vector<uint16_t> alignedTable;
    std::vector<uint8_t> alignedLen;

    std::vector<uint8_t> window;
    uint32_t windowSize = 0;
    uint32_t windowPosn = 0;
};

std::array<uint8_t, 52>& extraBitsTable() {
    static std::array<uint8_t, 52> t{};
    static bool init = false;
    if (!init) {
        for (int i = 0, j = 0; i <= 50; i += 2) {
            t[i] = t[i + 1] = static_cast<uint8_t>(j);
            if ((i != 0) && (j < 17)) j++;
        }
        init = true;
    }
    return t;
}

std::array<uint32_t, 51>& positionBaseTable() {
    static std::array<uint32_t, 51> t{};
    static bool init = false;
    if (!init) {
        auto& eb = extraBitsTable();
        uint32_t j = 0;
        for (int i = 0; i <= 50; i++) {
            t[i] = j;
            j += 1u << eb[i];
        }
        init = true;
    }
    return t;
}

// ---------------------------------------------------------------------------
// MakeDecodeTable (MonoGame LzxDecoder.MakeDecodeTable)
// ---------------------------------------------------------------------------
int makeDecodeTable(uint32_t nsyms, uint32_t nbits, const uint8_t* length, uint16_t* table) {
    uint16_t sym;
    uint32_t leaf;
    uint8_t bitNum = 1;
    uint32_t fill;
    uint32_t pos = 0;
    uint32_t tableMask = 1u << nbits;
    uint32_t bitMask = tableMask >> 1;  // don't do 0 length codes
    uint32_t nextSymbol = bitMask;      // base of allocation for long codes

    // fill entries for codes short enough for a direct mapping
    while (bitNum <= nbits) {
        for (sym = 0; sym < nsyms; sym++) {
            if (length[sym] == bitNum) {
                leaf = pos;
                if ((pos += bitMask) > tableMask) return 1;  // table overrun

                // fill all possible lookups of this symbol with the symbol itself
                fill = bitMask;
                while (fill-- > 0) table[leaf++] = sym;
            }
        }
        bitMask >>= 1;
        bitNum++;
    }

    // if there are any codes longer than nbits
    if (pos != tableMask) {
        // clear the remainder of the table
        for (sym = static_cast<uint16_t>(pos); sym < tableMask; sym++) table[sym] = 0;

        // give ourselves room for codes to grow by up to 16 more bits
        pos <<= 16;
        tableMask <<= 16;
        bitMask = 1u << 15;

        while (bitNum <= 16) {
            for (sym = 0; sym < nsyms; sym++) {
                if (length[sym] == bitNum) {
                    leaf = pos >> 16;
                    for (fill = 0; fill < bitNum - nbits; fill++) {
                        // if this path hasn't been taken yet, 'allocate' two entries
                        if (table[leaf] == 0) {
                            table[nextSymbol << 1] = 0;
                            table[(nextSymbol << 1) + 1] = 0;
                            table[leaf] = static_cast<uint16_t>(nextSymbol++);
                        }
                        // follow the path and select either left or right for next bit
                        leaf = static_cast<uint32_t>(table[leaf]) << 1;
                        if (((pos >> (15 - fill)) & 1) == 1) leaf++;
                    }
                    table[leaf] = sym;

                    if ((pos += bitMask) > tableMask) return 1;
                }
            }
            bitMask >>= 1;
            bitNum++;
        }
    }

    // full table?
    if (pos == tableMask) return 0;

    // either erroneous table, or all elements are 0 - let's find out.
    for (sym = 0; sym < nsyms; sym++)
        if (length[sym] != 0) return 1;
    return 0;
}

// Forward declaration
struct LzxDecoder;
void readLengths(LzxDecoder& dec, uint8_t* lens, uint32_t first, uint32_t last, BitBuffer& bitbuf);
uint32_t readHuffSym(LzxDecoder& dec, const uint16_t* table, const uint8_t* lengths, uint32_t nsyms,
                     uint32_t nbits, BitBuffer& bitbuf);

struct LzxDecoder {
    LzxState st;
    uint8_t windowBits = 0;

    explicit LzxDecoder(int window) {
        if (window < 15 || window > 21) throw XnbException("unsupported window size range");
        windowBits = static_cast<uint8_t>(window);
        uint32_t wndsize = 1u << window;

        st.window.assign(wndsize, 0xDC);
        st.windowSize = wndsize;
        st.windowPosn = 0;

        int posnSlots;
        if (window == 20) posnSlots = 42;
        else if (window == 21) posnSlots = 50;
        else posnSlots = window << 1;

        st.R0 = st.R1 = st.R2 = 1;
        st.mainElements = static_cast<uint16_t>(NUM_CHARS + (posnSlots << 3));
        st.headerRead = 0;
        st.framesRead = 0;
        st.blockRemaining = 0;
        st.blockType = BLOCK_INVALID;
        st.intelCurpos = 0;
        st.intelStarted = 0;

        st.pretreeTable.assign((1u << PRETREE_TABLEBITS) + (PRETREE_MAXSYMBOLS << 1), 0);
        st.pretreeLen.assign(PRETREE_MAXSYMBOLS + LENTABLE_SAFETY, 0);
        st.maintreeTable.assign((1u << MAINTREE_TABLEBITS) + (MAINTREE_MAXSYMBOLS << 1), 0);
        st.maintreeLen.assign(MAINTREE_MAXSYMBOLS + LENTABLE_SAFETY, 0);
        st.lengthTable.assign((1u << LENGTH_TABLEBITS) + (LENGTH_MAXSYMBOLS << 1), 0);
        st.lengthLen.assign(LENGTH_MAXSYMBOLS + LENTABLE_SAFETY, 0);
        st.alignedTable.assign((1u << ALIGNED_TABLEBITS) + (ALIGNED_MAXSYMBOLS << 1), 0);
        st.alignedLen.assign(ALIGNED_MAXSYMBOLS + LENTABLE_SAFETY, 0);
    }

    // Decompress one frame spanning [frameStart, frameEnd) of the stream.
    // Returns 0 on success, -1 on error (matching the C# return convention).
    int decompress(const uint8_t* streamBase, std::size_t streamSize, std::size_t frameStart,
                   std::size_t frameEnd, uint8_t* out, std::size_t outLen);
};

uint32_t readHuffSym(LzxDecoder& dec, const uint16_t* table, const uint8_t* lengths, uint32_t nsyms,
                     uint32_t nbits, BitBuffer& bitbuf) {
    uint32_t i, j;
    bitbuf.ensureBits(16);
    if ((i = table[bitbuf.peekBits(static_cast<uint8_t>(nbits))]) >= nsyms) {
        j = 1u << (32 - nbits);
        do {
            j >>= 1;
            i <<= 1;
            i |= (bitbuf.getBuffer() & j) != 0 ? 1u : 0u;
            if (j == 0) throw XnbException("corrupt huffman table (j == 0)");
        } while ((i = table[i]) >= nsyms);
    }
    j = lengths[i];
    bitbuf.removeBits(static_cast<uint8_t>(j));
    return i;
}

void readLengths(LzxDecoder& dec, uint8_t* lens, uint32_t first, uint32_t last, BitBuffer& bitbuf) {
    uint32_t x, y;
    int z;

    for (x = 0; x < 20; x++) {
        y = bitbuf.readBits(4);
        dec.st.pretreeLen[x] = static_cast<uint8_t>(y);
    }
    if (makeDecodeTable(PRETREE_MAXSYMBOLS, PRETREE_TABLEBITS, dec.st.pretreeLen.data(),
                        dec.st.pretreeTable.data()) != 0)
        throw XnbException("corrupt pretree table");

    for (x = first; x < last;) {
        z = static_cast<int>(readHuffSym(dec, dec.st.pretreeTable.data(), dec.st.pretreeLen.data(),
                                         PRETREE_MAXSYMBOLS, PRETREE_TABLEBITS, bitbuf));
        if (z == 17) {
            y = bitbuf.readBits(4);
            y += 4;
            while (y-- != 0) lens[x++] = 0;
        } else if (z == 18) {
            y = bitbuf.readBits(5);
            y += 20;
            while (y-- != 0) lens[x++] = 0;
        } else if (z == 19) {
            y = bitbuf.readBits(1);
            y += 4;
            z = static_cast<int>(readHuffSym(dec, dec.st.pretreeTable.data(), dec.st.pretreeLen.data(),
                                              PRETREE_MAXSYMBOLS, PRETREE_TABLEBITS, bitbuf));
            z = lens[x] - z;
            if (z < 0) z += 17;
            while (y-- != 0) lens[x++] = static_cast<uint8_t>(z);
        } else {
            z = lens[x] - z;
            if (z < 0) z += 17;
            lens[x++] = static_cast<uint8_t>(z);
        }
    }
}

int LzxDecoder::decompress(const uint8_t* streamBase, std::size_t streamSize, std::size_t frameStart,
                           std::size_t frameEnd, uint8_t* out, std::size_t outLen) {
    BitBuffer bitbuf(streamBase, streamSize, frameStart);
    const std::size_t endPos = frameEnd;

    uint8_t* window = st.window.data();
    uint32_t windowPosn = st.windowPosn;
    const uint32_t windowSize = st.windowSize;
    uint32_t R0 = st.R0, R1 = st.R1, R2 = st.R2;

    int togo = static_cast<int>(outLen);
    int thisRun, mainElement, matchLength, matchOffset, lengthFooter, extra, verbatimBits;
    int rundest, runsrc, copyLength, alignedBits;
    uint32_t i, j;

    bitbuf.init();

    // read header if necessary
    if (st.headerRead == 0) {
        uint32_t intel = bitbuf.readBits(1);
        if (intel != 0) {
            i = bitbuf.readBits(16);
            j = bitbuf.readBits(16);
            st.intelFilesize = static_cast<int>((i << 16) | j);
        }
        st.headerRead = 1;
    }

    // main decoding loop
    while (togo > 0) {
        // last block finished, new block expected
        if (st.blockRemaining == 0) {
            if (st.blockType == BLOCK_UNCOMPRESSED) {
                if ((st.blockLength & 1) == 1) bitbuf.readByte();  // realign bitstream to word
                bitbuf.init();
            }

            st.blockType = static_cast<BlockType>(bitbuf.readBits(3));
            i = bitbuf.readBits(16);
            j = bitbuf.readBits(8);
            st.blockRemaining = st.blockLength = (i << 8) | j;

            switch (st.blockType) {
                case BLOCK_ALIGNED: {
                    for (i = 0, j = 0; i < 8; i++) {
                        j = bitbuf.readBits(3);
                        st.alignedLen[i] = static_cast<uint8_t>(j);
                    }
                    if (makeDecodeTable(ALIGNED_MAXSYMBOLS, ALIGNED_TABLEBITS, st.alignedLen.data(),
                                        st.alignedTable.data()) != 0)
                        throw XnbException("corrupt aligned table");
                    // fall through: rest of aligned header is same as verbatim
                    [[fallthrough]];
                }
                case BLOCK_VERBATIM: {
                    readLengths(*this, st.maintreeLen.data(), 0, 256, bitbuf);
                    readLengths(*this, st.maintreeLen.data(), 256, st.mainElements, bitbuf);
                    if (makeDecodeTable(MAINTREE_MAXSYMBOLS, MAINTREE_TABLEBITS, st.maintreeLen.data(),
                                        st.maintreeTable.data()) != 0)
                        throw XnbException("corrupt maintree table");
                    if (st.maintreeLen[0xE8] != 0) st.intelStarted = 1;

                    readLengths(*this, st.lengthLen.data(), 0, NUM_SECONDARY_LENGTHS, bitbuf);
                    if (makeDecodeTable(LENGTH_MAXSYMBOLS, LENGTH_TABLEBITS, st.lengthLen.data(),
                                        st.lengthTable.data()) != 0)
                        throw XnbException("corrupt length table");
                    break;
                }
                case BLOCK_UNCOMPRESSED: {
                    st.intelStarted = 1;  // because we can't assume otherwise
                    bitbuf.ensureBits(16);  // get up to 16 pad bits into the buffer
                    if (bitbuf.getBitsLeft() > 16) {
                        // align the bitstream: give back the two bytes we peeked
                        // (the C# original does inData.Seek(-2, Current) on the
                        // shared stream; our BitBuffer owns the cursor)
                        bitbuf.pos -= 2;
                    }
                    uint8_t lo = bitbuf.readByte(), ml = bitbuf.readByte(),
                            mh = bitbuf.readByte(), hi = bitbuf.readByte();
                    R0 = lo | (static_cast<uint32_t>(ml) << 8) | (static_cast<uint32_t>(mh) << 16) |
                         (static_cast<uint32_t>(hi) << 24);
                    lo = bitbuf.readByte(); ml = bitbuf.readByte(); mh = bitbuf.readByte();
                    hi = bitbuf.readByte();
                    R1 = lo | (static_cast<uint32_t>(ml) << 8) | (static_cast<uint32_t>(mh) << 16) |
                         (static_cast<uint32_t>(hi) << 24);
                    lo = bitbuf.readByte(); ml = bitbuf.readByte(); mh = bitbuf.readByte();
                    hi = bitbuf.readByte();
                    R2 = lo | (static_cast<uint32_t>(ml) << 8) | (static_cast<uint32_t>(mh) << 16) |
                         (static_cast<uint32_t>(hi) << 24);
                    break;
                }
                default:
                    return -1;
            }
        }

        // buffer exhaustion check (mirrors the C# position check)
        if (bitbuf.pos > endPos) {
            if (bitbuf.pos > endPos + 2 || bitbuf.getBitsLeft() < 16) return -1;
        }

        while ((thisRun = static_cast<int>(st.blockRemaining)) > 0 && togo > 0) {
            if (thisRun > togo) thisRun = togo;
            togo -= thisRun;
            st.blockRemaining -= static_cast<uint32_t>(thisRun);

            // apply 2^x-1 mask
            windowPosn &= windowSize - 1;
            // runs can't straddle the window wraparound
            if ((windowPosn + static_cast<uint32_t>(thisRun)) > windowSize) return -1;

            switch (st.blockType) {
                case BLOCK_VERBATIM: {
                    while (thisRun > 0) {
                        mainElement = static_cast<int>(readHuffSym(
                            *this, st.maintreeTable.data(), st.maintreeLen.data(),
                            MAINTREE_MAXSYMBOLS, MAINTREE_TABLEBITS, bitbuf));
                        if (mainElement < NUM_CHARS) {
                            // literal: 0 to NUM_CHARS-1
                            window[windowPosn++] = static_cast<uint8_t>(mainElement);
                            thisRun--;
                        } else {
                            // match: NUM_CHARS + ((slot<<3) | length_header (3 bits))
                            mainElement -= NUM_CHARS;

                            matchLength = mainElement & NUM_PRIMARY_LENGTHS;
                            if (matchLength == NUM_PRIMARY_LENGTHS) {
                                lengthFooter = static_cast<int>(readHuffSym(
                                    *this, st.lengthTable.data(), st.lengthLen.data(),
                                    LENGTH_MAXSYMBOLS, LENGTH_TABLEBITS, bitbuf));
                                matchLength += lengthFooter;
                            }
                            matchLength += MIN_MATCH;

                            matchOffset = mainElement >> 3;

                            if (matchOffset > 2) {
                                // not repeated offset
                                if (matchOffset != 3) {
                                    extra = extraBitsTable()[matchOffset];
                                    verbatimBits = static_cast<int>(bitbuf.readBits(static_cast<uint8_t>(extra)));
                                    matchOffset = static_cast<int>(positionBaseTable()[matchOffset]) - 2 + verbatimBits;
                                } else {
                                    matchOffset = 1;
                                }
                                // update repeated offset LRU queue
                                R2 = R1; R1 = R0; R0 = static_cast<uint32_t>(matchOffset);
                            } else if (matchOffset == 0) {
                                matchOffset = static_cast<int>(R0);
                            } else if (matchOffset == 1) {
                                matchOffset = static_cast<int>(R1);
                                R1 = R0; R0 = static_cast<uint32_t>(matchOffset);
                            } else {  // matchOffset == 2
                                matchOffset = static_cast<int>(R2);
                                R2 = R0; R0 = static_cast<uint32_t>(matchOffset);
                            }

                            rundest = static_cast<int>(windowPosn);
                            thisRun -= matchLength;

                            // copy any wrapped around source data
                            if (windowPosn >= static_cast<uint32_t>(matchOffset)) {
                                // no wrap
                                runsrc = rundest - matchOffset;
                            } else {
                                runsrc = rundest + (static_cast<int>(windowSize) - matchOffset);
                                copyLength = matchOffset - static_cast<int>(windowPosn);
                                if (copyLength < matchLength) {
                                    matchLength -= copyLength;
                                    windowPosn += static_cast<uint32_t>(copyLength);
                                    while (copyLength-- > 0) window[rundest++] = window[runsrc++];
                                    runsrc = 0;
                                }
                            }
                            windowPosn += static_cast<uint32_t>(matchLength);

                            // copy match data - no worries about destination wraps
                            while (matchLength-- > 0) window[rundest++] = window[runsrc++];
                        }
                    }
                    break;
                }

                case BLOCK_ALIGNED: {
                    while (thisRun > 0) {
                        mainElement = static_cast<int>(readHuffSym(
                            *this, st.maintreeTable.data(), st.maintreeLen.data(),
                            MAINTREE_MAXSYMBOLS, MAINTREE_TABLEBITS, bitbuf));

                        if (mainElement < NUM_CHARS) {
                            // literal 0 to NUM_CHARS-1
                            window[windowPosn++] = static_cast<uint8_t>(mainElement);
                            thisRun--;
                        } else {
                            // match: NUM_CHARS + ((slot<<3) | length_header (3 bits))
                            mainElement -= NUM_CHARS;

                            matchLength = mainElement & NUM_PRIMARY_LENGTHS;
                            if (matchLength == NUM_PRIMARY_LENGTHS) {
                                lengthFooter = static_cast<int>(readHuffSym(
                                    *this, st.lengthTable.data(), st.lengthLen.data(),
                                    LENGTH_MAXSYMBOLS, LENGTH_TABLEBITS, bitbuf));
                                matchLength += lengthFooter;
                            }
                            matchLength += MIN_MATCH;

                            matchOffset = mainElement >> 3;

                            if (matchOffset > 2) {
                                // not repeated offset
                                extra = extraBitsTable()[matchOffset];
                                matchOffset = static_cast<int>(positionBaseTable()[matchOffset]) - 2;
                                if (extra > 3) {
                                    // verbatim and aligned bits
                                    extra -= 3;
                                    verbatimBits = static_cast<int>(bitbuf.readBits(static_cast<uint8_t>(extra)));
                                    matchOffset += verbatimBits << 3;
                                    alignedBits = static_cast<int>(readHuffSym(
                                        *this, st.alignedTable.data(), st.alignedLen.data(),
                                        ALIGNED_MAXSYMBOLS, ALIGNED_TABLEBITS, bitbuf));
                                    matchOffset += alignedBits;
                                } else if (extra == 3) {
                                    // aligned bits only
                                    alignedBits = static_cast<int>(readHuffSym(
                                        *this, st.alignedTable.data(), st.alignedLen.data(),
                                        ALIGNED_MAXSYMBOLS, ALIGNED_TABLEBITS, bitbuf));
                                    matchOffset += alignedBits;
                                } else if (extra > 0) {  // extra==1, extra==2
                                    // verbatim bits only
                                    verbatimBits = static_cast<int>(bitbuf.readBits(static_cast<uint8_t>(extra)));
                                    matchOffset += verbatimBits;
                                } else {  // extra == 0
                                    matchOffset = 1;
                                }
                                // update repeated offset LRU queue
                                R2 = R1; R1 = R0; R0 = static_cast<uint32_t>(matchOffset);
                            } else if (matchOffset == 0) {
                                matchOffset = static_cast<int>(R0);
                            } else if (matchOffset == 1) {
                                matchOffset = static_cast<int>(R1);
                                R1 = R0; R0 = static_cast<uint32_t>(matchOffset);
                            } else {  // matchOffset == 2
                                matchOffset = static_cast<int>(R2);
                                R2 = R0; R0 = static_cast<uint32_t>(matchOffset);
                            }

                            rundest = static_cast<int>(windowPosn);
                            thisRun -= matchLength;

                            // copy any wrapped around source data
                            if (windowPosn >= static_cast<uint32_t>(matchOffset)) {
                                runsrc = rundest - matchOffset;
                            } else {
                                runsrc = rundest + (static_cast<int>(windowSize) - matchOffset);
                                copyLength = matchOffset - static_cast<int>(windowPosn);
                                if (copyLength < matchLength) {
                                    matchLength -= copyLength;
                                    windowPosn += static_cast<uint32_t>(copyLength);
                                    while (copyLength-- > 0) window[rundest++] = window[runsrc++];
                                    runsrc = 0;
                                }
                            }
                            windowPosn += static_cast<uint32_t>(matchLength);

                            while (matchLength-- > 0) window[rundest++] = window[runsrc++];
                        }
                    }
                    break;
                }

                case BLOCK_UNCOMPRESSED: {
                    if ((bitbuf.pos + static_cast<std::size_t>(thisRun)) > endPos) return -1;
                    std::memcpy(window + windowPosn, streamBase + bitbuf.pos, static_cast<size_t>(thisRun));
                    bitbuf.pos += static_cast<std::size_t>(thisRun);
                    windowPosn += static_cast<uint32_t>(thisRun);
                    break;
                }

                default:
                    return -1;
            }
        }
    }

    if (togo != 0) return -1;

    std::size_t startWindowPos = windowPosn;
    if (startWindowPos == 0) startWindowPos = windowSize;
    startWindowPos -= outLen;
    std::memcpy(out, window + startWindowPos, outLen);

    st.windowPosn = windowPosn;
    st.R0 = R0;
    st.R1 = R1;
    st.R2 = R2;

    // NOTE: the Intel E8 transform tail of the C# implementation is a no-op for
    // XNB content (intel_filesize is always 0 there); omitted intentionally.
    return 0;
}

}  // namespace

std::vector<uint8_t> lzx_decompress(const uint8_t* data, std::size_t size, std::size_t expected) {
    std::vector<uint8_t> out(expected);
    LzxDecoder dec(16);  // XNB uses a 64 KiB window

    std::size_t pos = 0;  // cursor over the block-framed stream
    std::size_t produced = 0;

    while (pos < size && produced < expected) {
        if (pos + 2 > size) throw XnbException("truncated block header");
        int hi = static_cast<uint8_t>(data[pos++]);
        int lo = static_cast<uint8_t>(data[pos++]);
        std::uint32_t blockSize = static_cast<std::uint32_t>((hi << 8) | lo);
        std::uint32_t frameSize = 0x8000;  // default 32 KiB output frame

        // Extended header (mirrors LzxDecoderStream): when the first byte is
        // 0xFF, the second byte becomes the frame-size high byte, followed by
        // the frame low byte and the block size: [FF][fHi][fLo][bHi][bLo].
        if (hi == 0xFF) {
            if (pos + 3 > size) throw XnbException("truncated extended block header");
            hi = lo;
            lo = static_cast<uint8_t>(data[pos++]);
            frameSize = static_cast<std::uint32_t>((hi << 8) | lo);
            hi = static_cast<uint8_t>(data[pos++]);
            lo = static_cast<uint8_t>(data[pos++]);
            blockSize = static_cast<std::uint32_t>((hi << 8) | lo);
        }

        if (blockSize == 0 || frameSize == 0) break;  // nothing left to decode

        std::size_t blockStart = pos;
        std::size_t blockEnd = pos + blockSize;
        if (blockEnd > size) throw XnbException("block extends past end of stream");

        int rc = dec.decompress(data, size, blockStart, blockEnd, out.data() + produced, frameSize);
        if (rc != 0) throw XnbException("decompression failed (frame error)");

        produced += frameSize;
        if (produced > expected) throw XnbException("decompressed output exceeds expected size");

        // The bit buffer may have read past the block boundary; reset to the
        // next block header exactly like the C# Stream.Seek.
        pos = blockEnd;
    }

    if (produced != expected)
        throw XnbException("decompressed size mismatch: got " + std::to_string(produced) +
                           ", expected " + std::to_string(expected));

    return out;
}

}  // namespace cmz
