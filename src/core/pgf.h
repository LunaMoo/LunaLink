// "PGF": the picture format of the watch's map app (Glyphix), as realme Link's phone side writes map tiles to
// the watch (HCI snoop 2026-12-14). Not the wavelet PGF format.
//
//   0   "PGF" 0, 16 x 0, 01 00 00 00, 1C 00 00 00 (offset of the picture header)
//   28  width u16 | height u16 | 00 01 | 06 (8-bit palette) | compressed 0/1 | colours u16 | colours x 4 u16 |
//       01 00 | (compressed only) size of what follows u32
//   then width x height palette indices and the palette as R G B A, in one LZ4 block when compressed
//   (satellite photos are sent uncompressed when LZ4 would not make them smaller)
#pragma once
#include <cstdint>
#include <vector>

#include "bytes.h"

namespace ll::pgf {

// RGBA in, at most 256 colours kept (more are reduced to the most used ones).
Bytes Encode(const uint8_t* rgba, int width, int height);
// A PNG or JPEG tile straight to PGF; empty when it cannot be read.
Bytes FromImage(const Bytes& pngOrJpeg);
// RGBA out; false when it is not such a picture.
bool Decode(const Bytes& pgf, std::vector<uint8_t>& rgba, int& width, int& height);

}  // namespace ll::pgf
