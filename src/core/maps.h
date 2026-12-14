// The watch's map app (com.xfaith.map). Its phone half runs on the phone: the watch asks it for missing tiles
// (exec_plugin_route_v2, route "missTile"), the phone answers the task at once, then downloads each tile,
// turns it into the watch's PGF picture and writes it to the watch with ffi calls:
//   access(path) (0 = already there) | prefix_open(dir, path.cache, 0x242) -> handle |
//   write_by_offset(handle, offset, up to 19942 bytes)... | suffix_close(handle, path.cache, path)
// then tells the map app (message from com.xfaith.map.@server, empty) to redraw.
// From an HCI snoop log of realme Link and a Realme Watch S5 (2026-12-14).
#pragma once
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace ll::maps {

constexpr const char* kApp = "com.xfaith.map";
constexpr const char* kServer = "com.xfaith.map.@server";
constexpr size_t kChunk = 19942;  // the most realme Link writes in one call (frames stay under 20000)

struct Tile {
    int z = 0, x = 0, y = 0;
    bool operator<(const Tile& o) const { return z != o.z ? z < o.z : x != o.x ? x < o.x : y < o.y; }
};

struct Request {
    std::string taskId, provider = "google_map", language;
    int tileType = 0;  // 0 map, 1 satellite
    std::vector<Tile> tiles;
};

// From exec_plugin_route_v2's decoded arguments; false when it is not a missTile request.
bool ParseRoute(const nlohmann::json& callArgs, std::string& route, std::string& taskId, nlohmann::json& args);
bool ParseMissTile(const nlohmann::json& callArgs, Request& r);

std::string TileDir(const Request& r, const Tile& t);   // /data/files/com.xfaith.map/tiles/google_map/z/x/y
std::string TilePath(const Request& r, const Tile& t);  // .../normal.png or .../satellite.png

// The answer to a route task (realme Link answers "data": false at once and sends the tiles after).
std::string TaskAnswer();

// Where tiles come from: OpenStreetMap and Esri World Imagery, or Google's Map Tiles API with the user's own
// key (session from GoogleSessionRequest's answer).
std::string TileUrl(int tileType, const Tile& t, const std::string& googleKey = {},
                    const std::string& googleSession = {});
std::string GoogleSessionBody(int tileType, const std::string& language);  // POST to GoogleSessionUrl
std::string GoogleSessionUrl(const std::string& key);
std::string ParseGoogleSession(const std::string& answer);

}  // namespace ll::maps
