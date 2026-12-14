// Glyphix mini app packages (.app), as the realme store ships them (reversed 2026-12-14; repacking the store's
// packages with this code gives them back byte for byte).
//
// .app      A1B2C8D9 LE | 0x20 | 0x0C | files u16 | CRC-16/MODBUS of everything after the header u16 |
//           size after the header u32 | name table size u32 | 12 x 0
//           name table: "/<package>/<file>" 0 ... | per file: name offset, size, CRC-16/MODBUS, data offset
//           (u32 each; data offsets count from 16 bytes into this table) | data
//           files: manifest.json (text), icon.bin (RAW picture, 108 x 108), bundle.pkg
// bundle    "CR" 0 0 | files u32 | 24 x 0 | per file sorted by hash: FNV-1a of the name, offset, size,
//           name length (u32 each) | names | data
//           inside: app.js and pages' .js (QuickJS 2021-03-27 module bytecode, no BigNum: F2 DA 50 01, a 4-byte
//           hash, then version 1), .uo (compiled templates), i18n/<locale> (see I18n), manifest.json
//           (binary), images (PGF pictures, see pgf.h)
// i18n      count u16 | per entry, sorted by key: key length u16, key, text length u16, text (UTF-8)
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "bytes.h"

namespace ll::miniapp {

struct File {
    std::string name;  // relative: "bundle.pkg", "app.js", "i18n/default"
    Bytes data;
};

uint16_t Crc16(const Bytes& b);      // CRC-16/MODBUS
uint32_t Fnv1a(const std::string& s);

// .app <-> package name + files (in the package's order). Unpack throws std::runtime_error on bad input.
Bytes Pack(const std::string& package, const std::vector<File>& files);
std::vector<File> Unpack(const Bytes& app, std::string& package);

// bundle.pkg <-> files (Pack sorts them as the watch looks them up).
Bytes PackBundle(const std::vector<File>& files);
std::vector<File> UnpackBundle(const Bytes& bundle);

// What a library shows of a package: names and version from its manifests (the app's name in the
// bundle, else its i18n "app_name"), and its icon.bin decoded to RGBA.
struct Info {
    std::string package, name, versionName;
    uint32_t versionCode = 0;
    int iconW = 0, iconH = 0;
    std::vector<uint8_t> icon;  // RGBA, empty when there is none
};
bool ReadInfo(const Bytes& app, Info& out, const std::string& language = "en-US");

using Texts = std::vector<std::pair<std::string, std::string>>;
Bytes WriteI18n(const Texts& texts);
Texts ReadI18n(const Bytes& data);

}  // namespace ll::miniapp
