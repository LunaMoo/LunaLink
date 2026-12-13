// Watch faces: the ".iwf" archive and the tree it is built from.
//
//   archive : "iwf\0" | version u16 | count u16 | count x { name[32], offset u32, size u32 } | members
//   tree    : iwf.json, font.json, top-level pictures and one folder per font (iwf-tools "vendor" layout)
//   upload  : the archive FastLZ-packed (.iwf.lz), applied by its name without ".lz"
#pragma once
#include <map>
#include <string>
#include <vector>

#include "bytes.h"

namespace ll {

using FileTree = std::map<std::string, Bytes>;  // path ("time/0_24bit.png") -> contents

bool IsIwfArchive(const Bytes& b);

struct IwfMember {
    std::string name;
    Bytes data;
};
Bytes BuildIwfArchive(const std::vector<IwfMember>& members);  // throws on names >= 32 bytes
std::vector<IwfMember> ReadIwfArchive(const Bytes& archive);    // throws on a broken archive

// Reads every file of a zip; drops the folder that holds iwf.json so paths start at the face's root.
FileTree ReadFaceZip(const Bytes& zip);  // throws std::runtime_error

struct PackResult {
    Bytes archive;  // .iwf
    Bytes lz;       // .iwf.lz, what goes over the air
    std::vector<std::string> log;
};
// Builds the archive the way iwf-tools does (member order, picture encoding). Throws std::runtime_error.
PackResult PackFaceTree(const FileTree& tree);

// What the watch needs for an upload, from a .zip tree, a .iwf or a .iwf.lz.
struct FaceUpload {
    std::string name;     // applied name, e.g. "IceGrid.iwf"
    Bytes lz;             // sent bytes
    Bytes archive;        // the .iwf itself (kept on the phone for previews and saving)
    uint32_t originalSize = 0;
    std::vector<std::string> log;
};
FaceUpload PrepareFace(const std::string& fileName, const Bytes& contents);  // throws std::runtime_error

// The face's own preview picture, decoded to RGBA (the watch's RAW picture formats: LZ4 RGB565 LE + A8,
// or RGB565 BE + 4-bit alpha). false when the archive has none.
struct Picture {
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
};
bool DecodePicture(const Bytes& member, Picture& out);
Bytes EncodePictureForTest(const std::string& name, const uint8_t* rgba, int w, int h, bool hasAlpha);
bool FacePreview(const Bytes& archive, Picture& out);

// "IceGrid_slim (1).zip" -> "IceGrid_slim_1.iwf": the watch keys faces by this name, so keep it plain ASCII.
std::string FaceNameFromFile(const std::string& fileName);

}  // namespace ll
