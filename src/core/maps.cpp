#include "maps.h"

#include "glyphix.h"

namespace ll::maps {

using nlohmann::json;

namespace {
json Inner(const json& v) {
    if (v.is_binary()) {
        try {
            return glyphix::FromUbjson(Bytes(v.get_binary().begin(), v.get_binary().end()));
        } catch (...) {
            return {};
        }
    }
    if (v.is_string()) return json::parse(v.get<std::string>(), nullptr, false);
    return v;
}
}  // namespace

bool ParseRoute(const json& a, std::string& route, std::string& taskId, json& args) {
    if (!a.is_object() || !a.contains("params")) return false;
    json p = Inner(a["params"]);
    if (!p.is_object()) return false;
    route = p.value("route", "");
    taskId = p.value("taskId", "");
    args = p.contains("args") ? Inner(p["args"]) : json::object();
    return !route.empty();
}

bool ParseMissTile(const json& a, Request& r) {
    std::string route;
    json args;
    if (!ParseRoute(a, route, r.taskId, args) || route != "missTile" || !args.is_object()) return false;
    r.tileType = args.value("tileType", 0);
    r.provider = args.value("provider", "google_map");
    r.language = args.value("language", "");
    if (r.provider.empty() || r.provider.find('/') != std::string::npos || r.provider.find("..") != std::string::npos)
        r.provider = "google_map";
    r.tiles.clear();
    if (args.contains("tiles") && args["tiles"].is_array())
        for (auto& t : args["tiles"])
            if (t.is_object()) r.tiles.push_back({t.value("z", 0), t.value("x", 0), t.value("y", 0)});
    return true;
}

std::string TileDir(const Request& r, const Tile& t) {
    return "/data/files/com.xfaith.map/tiles/" + r.provider + "/" + std::to_string(t.z) + "/" + std::to_string(t.x) +
           "/" + std::to_string(t.y);
}

std::string TilePath(const Request& r, const Tile& t) {
    return TileDir(r, t) + (r.tileType == 1 ? "/satellite.png" : "/normal.png");
}

std::string TaskAnswer() { return R"({"code":200,"msg":"","data":"{\"code\":200,\"data\":false}"})"; }

std::string TileUrl(int tileType, const Tile& t, const std::string& key, const std::string& session) {
    std::string z = std::to_string(t.z), x = std::to_string(t.x), y = std::to_string(t.y);
    if (!key.empty() && !session.empty())
        return "https://tile.googleapis.com/v1/2dtiles/" + z + "/" + x + "/" + y + "?session=" + session + "&key=" + key;
    if (tileType == 1)
        return "https://server.arcgisonline.com/ArcGIS/rest/services/World_Imagery/MapServer/tile/" + z + "/" + y + "/" + x;
    return "https://tile.openstreetmap.org/" + z + "/" + x + "/" + y + ".png";
}

std::string GoogleSessionUrl(const std::string& key) { return "https://tile.googleapis.com/v1/createSession?key=" + key; }

std::string GoogleSessionBody(int tileType, const std::string& language) {
    json j = {{"mapType", tileType == 1 ? "satellite" : "roadmap"}, {"language", language.empty() ? "en-US" : language}};
    std::string region = language.size() >= 5 ? language.substr(3, 2) : "US";
    j["region"] = region;
    return j.dump();
}

std::string ParseGoogleSession(const std::string& answer) {
    json j = json::parse(answer, nullptr, false);
    return j.is_object() ? j.value("session", "") : "";
}

}  // namespace ll::maps
