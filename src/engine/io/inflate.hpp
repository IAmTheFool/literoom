// inflate.hpp - A small, safe zlib / deflate DECODER, header-only, with no dependency.
//
// Why it exists: a PNG stores its ICC profile deflate-compressed (the iCCP chunk), so reading the profile's
// primaries and curves (engine/io/icc.hpp) needs an inflater. LiteUI decodes whole pictures through libpng
// or WIC, which does not expose the chunk, and Literoom has no zlib of its own. The profile is a few hundred
// bytes to about a megabyte, so a plain bit-at-a-time decoder in the style of zlib's reference "puff" is fast
// enough and short enough to read in one sitting. It is a DECODER only: nothing in the app compresses.
//
// What it handles: stored, fixed-Huffman and dynamic-Huffman blocks (the whole of RFC 1951), inside the zlib
// wrapper of RFC 1950 (header check, no preset dictionary, Adler-32 verified). What it refuses, with a reason
// and without touching memory it does not own: a truncated stream, an over-subscribed or incomplete code, a
// distance that reaches before the start of the output, an invalid block type or symbol, a wrong Adler-32,
// and any output larger than the caller's limit (so a hostile file cannot inflate into gigabytes).
// Every input byte is bounds-checked; damaged data gives false, never a crash and never a hang (each loop
// consumes input or output, and the output limit stops runaway copies).
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace inflate
{
  // Adler-32 as zlib computes it (the checksum that ends a zlib stream). adler32(nullptr, 0) is 1.
  inline uint32_t adler32(const uint8_t *p, size_t n)
  {
    uint32_t a = 1, b = 0;
    while (n > 0)
    {
      const size_t block = std::min<size_t>(n, 5552); // the most that can't overflow 32 bits
      for (size_t i = 0; i < block; ++i)
      {
        a += p[i];
        b += a;
      }
      a %= 65521u;
      b %= 65521u;
      p += block;
      n -= block;
    }
    return (b << 16) | a;
  }

  namespace detail
  {
    constexpr int kMaxBits = 15;
    constexpr int kMaxLitLen = 286; // literal / length codes that may be used
    constexpr int kMaxDist = 30;
    constexpr int kFixedLitLen = 288;

    struct Huffman
    {
      std::array<uint16_t, kMaxBits + 1> count{}; // number of codes of each length
      std::array<uint16_t, kFixedLitLen> symbol{}; // symbols, ordered by code
    };

    // The state of one inflate: the input with a bit reader, and the output with its size limit.
    struct State
    {
      const uint8_t *in = nullptr;
      size_t inLen = 0, inPos = 0;
      uint32_t bitBuf = 0;
      int bitCnt = 0;
      std::vector<uint8_t> *out = nullptr;
      size_t outLimit = 0;
      const char *error = nullptr;

      bool fail(const char *why)
      {
        if (!error)
          error = why;
        return false;
      }
      // `need` bits (0..16), least significant first.
      bool bits(int need, uint32_t *v)
      {
        uint32_t val = bitBuf;
        while (bitCnt < need)
        {
          if (inPos >= inLen)
            return fail("compressed data ends early");
          val |= uint32_t{in[inPos++]} << bitCnt;
          bitCnt += 8;
        }
        bitBuf = val >> need;
        bitCnt -= need;
        *v = val & ((uint32_t{1} << need) - 1);
        return true;
      }
      bool put(uint8_t b)
      {
        if (out->size() >= outLimit)
          return fail("output larger than the limit");
        out->push_back(b);
        return true;
      }
    };

    // Builds the decoding table for `n` code lengths. Returns 0 for a complete code, > 0 for an incomplete
    // one (the number of unused code space), < 0 for an over-subscribed one.
    inline int construct(Huffman *h, const uint16_t *length, int n)
    {
      h->count.fill(0);
      for (int s = 0; s < n; ++s)
        ++h->count[length[s]];
      if (h->count[0] == n)
        return 0; // no codes at all: complete (a block of only literals-free data)
      int left = 1;
      for (int len = 1; len <= kMaxBits; ++len)
      {
        left <<= 1;
        left -= h->count[len];
        if (left < 0)
          return left;
      }
      std::array<uint16_t, kMaxBits + 1> offs{};
      for (int len = 1; len < kMaxBits; ++len)
        offs[len + 1] = static_cast<uint16_t>(offs[len] + h->count[len]);
      for (int s = 0; s < n; ++s)
        if (length[s] != 0)
          h->symbol[offs[length[s]]++] = static_cast<uint16_t>(s);
      return left;
    }

    // The next symbol, or -1 (and an error) for bad data.
    inline int decodeSymbol(State &s, const Huffman &h)
    {
      int code = 0, first = 0, index = 0;
      for (int len = 1; len <= kMaxBits; ++len)
      {
        uint32_t bit = 0;
        if (!s.bits(1, &bit))
          return -1;
        code |= static_cast<int>(bit);
        const int count = h.count[len];
        if (code - count < first)
          return h.symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
      }
      s.fail("invalid Huffman code");
      return -1;
    }

    inline bool codes(State &s, const Huffman &lencode, const Huffman &distcode)
    {
      static constexpr uint16_t kLenBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                                31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
      static constexpr uint16_t kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                                 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
      static constexpr uint16_t kDistBase[30] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,
                                                 33,  49,  65,  97,  129, 193,  257,  385,  513,  769,
                                                 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
      static constexpr uint16_t kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                                  6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
      for (;;)
      {
        const int sym = decodeSymbol(s, lencode);
        if (sym < 0)
          return false;
        if (sym < 256)
        {
          if (!s.put(static_cast<uint8_t>(sym)))
            return false;
          continue;
        }
        if (sym == 256)
          return true;
        const int li = sym - 257;
        if (li >= 29)
          return s.fail("invalid length symbol");
        uint32_t extra = 0;
        if (!s.bits(kLenExtra[li], &extra))
          return false;
        const size_t len = size_t{kLenBase[li]} + extra;
        const int ds = decodeSymbol(s, distcode);
        if (ds < 0)
          return false;
        if (ds >= 30)
          return s.fail("invalid distance symbol");
        if (!s.bits(kDistExtra[ds], &extra))
          return false;
        const size_t dist = size_t{kDistBase[ds]} + extra;
        if (dist > s.out->size())
          return s.fail("distance reaches before the start");
        if (len > s.outLimit - s.out->size())
          return s.fail("output larger than the limit");
        for (size_t k = 0; k < len; ++k) // may overlap: byte by byte
          s.out->push_back((*s.out)[s.out->size() - dist]);
      }
    }

    inline bool stored(State &s)
    {
      s.bitBuf = 0; // drop the rest of the current byte
      s.bitCnt = 0;
      if (s.inLen - s.inPos < 4 || s.inPos > s.inLen)
        return s.fail("compressed data ends early");
      const uint32_t len = s.in[s.inPos] | (uint32_t{s.in[s.inPos + 1]} << 8);
      const uint32_t nlen = s.in[s.inPos + 2] | (uint32_t{s.in[s.inPos + 3]} << 8);
      s.inPos += 4;
      if (len != (~nlen & 0xFFFFu))
        return s.fail("stored block length check failed");
      if (len > s.inLen - s.inPos)
        return s.fail("compressed data ends early");
      if (len > s.outLimit - s.out->size())
        return s.fail("output larger than the limit");
      s.out->insert(s.out->end(), s.in + s.inPos, s.in + s.inPos + len);
      s.inPos += len;
      return true;
    }

    inline bool fixedBlock(State &s)
    {
      static const Huffman kLit = []
      {
        uint16_t l[kFixedLitLen];
        int i = 0;
        for (; i < 144; ++i)
          l[i] = 8;
        for (; i < 256; ++i)
          l[i] = 9;
        for (; i < 280; ++i)
          l[i] = 7;
        for (; i < kFixedLitLen; ++i)
          l[i] = 8;
        Huffman h;
        construct(&h, l, kFixedLitLen);
        return h;
      }();
      static const Huffman kDist = []
      {
        uint16_t l[kMaxDist];
        for (int i = 0; i < kMaxDist; ++i)
          l[i] = 5;
        Huffman h;
        construct(&h, l, kMaxDist);
        return h;
      }();
      return codes(s, kLit, kDist);
    }

    inline bool dynamicBlock(State &s)
    {
      static constexpr uint8_t kOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
      uint32_t nlen = 0, ndist = 0, ncode = 0;
      if (!s.bits(5, &nlen) || !s.bits(5, &ndist) || !s.bits(4, &ncode))
        return false;
      nlen += 257;
      ndist += 1;
      ncode += 4;
      if (nlen > kMaxLitLen || ndist > kMaxDist)
        return s.fail("too many length or distance codes");
      uint16_t lengths[kMaxLitLen + kMaxDist] = {};
      for (uint32_t i = 0; i < ncode; ++i)
      {
        uint32_t v = 0;
        if (!s.bits(3, &v))
          return false;
        lengths[kOrder[i]] = static_cast<uint16_t>(v);
      }
      Huffman lencode;
      if (construct(&lencode, lengths, 19) != 0)
        return s.fail("the code-length code is not complete");
      uint32_t index = 0;
      std::fill(std::begin(lengths), std::end(lengths), uint16_t{0});
      while (index < nlen + ndist)
      {
        const int sym = decodeSymbol(s, lencode);
        if (sym < 0)
          return false;
        if (sym < 16)
        {
          lengths[index++] = static_cast<uint16_t>(sym);
          continue;
        }
        uint16_t prev = 0;
        uint32_t rep = 0;
        if (sym == 16)
        {
          if (index == 0)
            return s.fail("repeat with nothing to repeat");
          prev = lengths[index - 1];
          if (!s.bits(2, &rep))
            return false;
          rep += 3;
        }
        else if (sym == 17)
        {
          if (!s.bits(3, &rep))
            return false;
          rep += 3;
        }
        else
        {
          if (!s.bits(7, &rep))
            return false;
          rep += 11;
        }
        if (index + rep > nlen + ndist)
          return s.fail("too many code lengths");
        while (rep--)
          lengths[index++] = prev;
      }
      if (lengths[256] == 0)
        return s.fail("no end-of-block code");
      Huffman lit, dist;
      int err = construct(&lit, lengths, static_cast<int>(nlen));
      if (err < 0 || (err > 0 && static_cast<int>(nlen) - lit.count[0] != 1))
        return s.fail("the literal / length code is not usable");
      err = construct(&dist, lengths + nlen, static_cast<int>(ndist));
      if (err < 0 || (err > 0 && static_cast<int>(ndist) - dist.count[0] != 1))
        return s.fail("the distance code is not usable");
      return codes(s, lit, dist);
    }
  } // namespace detail

  // Raw deflate (RFC 1951) from `in`, appended to *out. `*consumed` (if given) is how many input bytes the
  // stream used. False on any error, with *err (if given) saying why; *out then holds whatever was decoded
  // before the error and should be discarded.
  inline bool rawInflate(const uint8_t *in, size_t n, std::vector<uint8_t> *out, size_t maxOut,
                         size_t *consumed = nullptr, std::string *err = nullptr)
  {
    detail::State s;
    s.in = in;
    s.inLen = n;
    s.out = out;
    s.outLimit = maxOut;
    bool last = false;
    bool ok = true;
    while (ok && !last)
    {
      uint32_t isLast = 0, type = 0;
      if (!s.bits(1, &isLast) || !s.bits(2, &type))
      {
        ok = false;
        break;
      }
      last = isLast != 0;
      switch (type)
      {
      case 0:
        ok = detail::stored(s);
        break;
      case 1:
        ok = detail::fixedBlock(s);
        break;
      case 2:
        ok = detail::dynamicBlock(s);
        break;
      default:
        ok = s.fail("invalid block type");
        break;
      }
    }
    if (consumed)
      *consumed = s.inPos;
    if (!ok && err)
      *err = s.error ? s.error : "bad deflate data";
    return ok;
  }

  // A zlib stream (RFC 1950): the 2-byte header, a deflate stream, the Adler-32 of the output. *out is
  // replaced. Refuses a preset dictionary, a compression method other than deflate, a failed header check, a
  // wrong checksum, trailing garbage is ignored (a PNG chunk ends where it ends).
  inline bool zlibDecompress(const uint8_t *in, size_t n, std::vector<uint8_t> *out, size_t maxOut,
                             std::string *err = nullptr)
  {
    auto fail = [&](const char *why)
    {
      if (err)
        *err = why;
      out->clear();
      return false;
    };
    out->clear();
    if (!in || n < 2 + 2 + 4) // header, at least an empty final block, the checksum
      return fail("too short for a zlib stream");
    const uint32_t cmf = in[0], flg = in[1];
    if ((cmf & 0x0F) != 8 || (cmf >> 4) > 7)
      return fail("not a deflate stream");
    if (((cmf << 8) | flg) % 31 != 0)
      return fail("the zlib header check failed");
    if (flg & 0x20)
      return fail("a preset dictionary is not supported");
    size_t used = 0;
    std::string why;
    if (!rawInflate(in + 2, n - 2, out, maxOut, &used, &why))
    {
      out->clear();
      if (err)
        *err = why;
      return false;
    }
    const size_t at = 2 + used;
    if (at + 4 > n)
      return fail("the checksum is missing");
    const uint32_t want = (uint32_t{in[at]} << 24) | (uint32_t{in[at + 1]} << 16) | (uint32_t{in[at + 2]} << 8) |
                          uint32_t{in[at + 3]};
    if (want != adler32(out->data(), out->size()))
      return fail("the checksum does not match");
    return true;
  }
} // namespace inflate
