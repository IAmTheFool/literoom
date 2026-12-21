// webp_riff.hpp - What a WebP file says about itself OUTSIDE its pixels, read straight from the RIFF
// container: no libwebp, so the filmstrip, the Info pane and the orientation read stay cheap and work the
// same whatever the decoder does.
//
//   chunks        walk the top-level chunks (a seek per chunk: a 20 MB file costs a few reads)
//   iccProfileOf  the ICCP chunk (the picture's ICC profile), empty when there is none
//   orientationOf the EXIF orientation (1..8) from the EXIF chunk, 1 when absent or unreadable
//
// A WebP file is  "RIFF" <u32 size> "WEBP" followed by chunks  <fourcc> <u32 little-endian size> <payload>
// <pad byte if the size is odd>. A simple file has one image chunk ("VP8 " or "VP8L"); an extended one starts
// with "VP8X" and may carry ICCP (before the image), EXIF and XMP (after it). Every size read from the file
// is checked against the file's real length, so a damaged or hostile file yields "nothing" and never reads
// out of range.
#pragma once
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "engine/io/exif.hpp"       // exif::detail::Tiff: the orientation tag of the EXIF chunk
#include "engine/io/file_utils.hpp" // fsPath

namespace webp_riff
{
  // Larger than any real profile or EXIF block (exif.hpp carries up to 16 MiB of ICC for JPEG).
  inline constexpr uint32_t kMaxChunkBytes = 16u << 20;

  struct Chunk
  {
    char fourcc[5] = {0, 0, 0, 0, 0};
    uint64_t payloadOffset = 0;
    uint32_t size = 0; // payload bytes, without the pad byte
    bool is(const char *cc) const { return std::memcmp(fourcc, cc, 4) == 0; }
  };

  inline uint32_t le32(const unsigned char *p)
  {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
  }

  // Calls f(const Chunk&) for each top-level chunk in order; f returns false to stop. False if the file
  // is not a RIFF/WEBP container (or can't be read). A chunk that claims to run past the end of the file
  // ends the walk (the chunks before it were fine).
  template <class F>
  inline bool chunks(const std::string &path, F &&f)
  {
    std::ifstream in(fsPath(path), std::ios::binary | std::ios::ate);
    if (!in)
      return false;
    const std::streamoff total = in.tellg();
    if (total < 12)
      return false;
    in.seekg(0);
    unsigned char head[12];
    if (!in.read(reinterpret_cast<char *>(head), 12) || std::memcmp(head, "RIFF", 4) != 0 ||
        std::memcmp(head + 8, "WEBP", 4) != 0)
      return false;
    uint64_t pos = 12;
    const uint64_t end = static_cast<uint64_t>(total);
    while (pos + 8 <= end)
    {
      in.seekg(static_cast<std::streamoff>(pos));
      unsigned char h[8];
      if (!in.read(reinterpret_cast<char *>(h), 8))
        break;
      Chunk c;
      std::memcpy(c.fourcc, h, 4);
      c.size = le32(h + 4);
      c.payloadOffset = pos + 8;
      if (c.payloadOffset + c.size > end)
        break; // cut off: what follows can't be trusted
      if (!f(c))
        break;
      pos = c.payloadOffset + c.size + (c.size & 1u); // chunks are padded to an even size
    }
    return true;
  }

  // The payload of the first chunk named `fourcc` (at most kMaxChunkBytes). False if there is none.
  inline bool readChunk(const std::string &path, const char *fourcc, std::vector<uint8_t> *out)
  {
    out->clear();
    bool found = false;
    uint64_t off = 0;
    uint32_t size = 0;
    if (!chunks(path, [&](const Chunk &c) {
          if (c.is(fourcc))
          {
            found = true;
            off = c.payloadOffset;
            size = c.size;
            return false;
          }
          return true;
        }))
      return false;
    if (!found || size == 0 || size > kMaxChunkBytes)
      return false;
    std::ifstream in(fsPath(path), std::ios::binary);
    if (!in)
      return false;
    in.seekg(static_cast<std::streamoff>(off));
    out->resize(size);
    if (!in.read(reinterpret_cast<char *>(out->data()), static_cast<std::streamsize>(size)))
    {
      out->clear();
      return false;
    }
    return true;
  }

  // The picture's embedded ICC profile (the ICCP chunk), empty when it has none.
  inline std::vector<uint8_t> iccProfileOf(const std::string &path)
  {
    std::vector<uint8_t> icc;
    readChunk(path, "ICCP", &icc);
    return icc;
  }

  // The camera orientation in the EXIF chunk (1..8). The chunk holds a TIFF block; some writers put the
  // JPEG-style "Exif\0\0" in front of it, which is accepted too.
  inline int orientationOf(const std::string &path)
  {
    std::vector<uint8_t> block;
    if (!readChunk(path, "EXIF", &block))
      return 1;
    if (block.size() >= 6 && std::memcmp(block.data(), "Exif\0\0", 6) == 0)
      block.erase(block.begin(), block.begin() + 6);
    exif::detail::Tiff t{block};
    uint32_t ifd0 = 0, v = 0;
    if (!exif::detail::tiffHeader(t, &ifd0) || !exif::detail::uintTag(t, ifd0, 0x0112, &v))
      return 1;
    return v >= 1 && v <= 8 ? static_cast<int>(v) : 1;
  }
} // namespace webp_riff
