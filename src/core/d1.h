// "D1" file transfer: how faces (.iwf.lz), mini apps (.app), AGPS (EPO.DAT) and music reach the watch.
//   D1 08 FF size u32 comp name   set file info (size = original, uncompressed)
//   D1 01 FF size u32 comp name   start transfer (size = bytes that will be sent)
//   D1 05 batch                   packets per batch
//   D1 02 00 <data...>            data
//   D1 03 sum u32                 end transfer, sum = 32-bit sum of every byte sent
//   D1 03 sum u32 md5 (hex text, 0-padded to 128)   the same for mini apps (realme Link, 2026-12-14);
//                                 apps start with D1 01 directly (no D1 08)
// The watch answers each control step with D1 <op> <status>, status 0 = ok.
#pragma once
#include <string>

#include "bytes.h"

namespace ll {

enum class Comp : uint8_t { None = 0x00, FastLZ = 0x02 };

namespace d1 {
constexpr uint8_t kTag = 0xD1;
constexpr uint8_t kStart = 0x01, kData = 0x02, kEnd = 0x03, kBatch = 0x05, kFileInfo = 0x08;
constexpr size_t kDataHeader = 3;

Bytes FileInfo(uint32_t originalSize, Comp comp, const std::string& name);
Bytes Start(uint32_t sendSize, Comp comp, const std::string& name);
Bytes Batch(uint8_t packets);
Bytes Data(const uint8_t* p, size_t n);
Bytes End(uint32_t sum);
Bytes End(uint32_t sum, const std::string& md5Hex);
// true when raw is the watch's "ok" for op
bool Ok(const Bytes& raw, uint8_t op);
bool IsReply(const Bytes& raw, uint8_t op);
uint32_t Sum32(const Bytes& data);
std::string Md5Hex(const Bytes& data);
}  // namespace d1

// FastLZ level 2 in the watch's container: blocks of <= 4096 input bytes, each u32 BE length + stream.
Bytes FastLzPack(const Bytes& data);
Bytes FastLzUnpack(const Bytes& packed);  // throws std::runtime_error on bad input

// Standard LZ4 block format (no frame); used inside face pictures.
Bytes Lz4Compress(const Bytes& data);
Bytes Lz4Decompress(const Bytes& data, size_t outSize);  // throws std::runtime_error

}  // namespace ll
