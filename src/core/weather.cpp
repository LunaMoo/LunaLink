#include "weather.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <nlohmann/json.hpp>

namespace ll::weather {

using nlohmann::json;

namespace {
uint8_t T(int c) { return uint8_t(std::max(0, std::min(255, c + 100))); }

std::string UrlEncode(const std::string& s) {
    std::string o;
    char b[4];
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += char(c);
        else {
            std::snprintf(b, sizeof b, "%%%02X", c);
            o += b;
        }
    }
    return o;
}

// Day of the week (0 Sunday) for a Gregorian date.
int Weekday(int y, int m, int d) {
    static const int t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 3) y -= 1;
    return (y + y / 4 - y / 100 + y / 400 + t[(m - 1) % 12] + d) % 7;
}

// "2026-12-14T07:54" -> its parts; false when it doesn't look like that.
bool Time(const std::string& s, int& y, int& mo, int& d, int& h, int& mi) {
    h = mi = 0;
    return std::sscanf(s.c_str(), "%d-%d-%dT%d:%d", &y, &mo, &d, &h, &mi) >= 3;
}

void Days(Bytes& p, const Weather& w) {
    for (size_t i = 0; i < 7; ++i) {
        if (i < w.days.size()) {
            p.push_back(uint8_t(w.days[i].code));
            p.push_back(T(w.days[i].max));
            p.push_back(T(w.days[i].min));
        } else {
            p.insert(p.end(), 3, 0);
        }
    }
}
}  // namespace

Bytes Payload(const Weather& w) {
    size_t cut = std::min<size_t>(w.city.size(), 29);
    while (cut > 0 && cut < w.city.size() && (uint8_t(w.city[cut]) & 0xC0) == 0x80) --cut;  // whole characters
    std::string name = w.city.substr(0, cut);
    Bytes p = {3, uint8_t(w.month), uint8_t(w.day), uint8_t(w.hour), uint8_t(w.minute), uint8_t(w.second),
               uint8_t(w.weekday), uint8_t(w.code), T(w.now), T(w.max), T(w.min), 0, 0, 0, 0,
               uint8_t(w.humidity), uint8_t(w.uv), 2, 1, 0x30, 7, 9, uint8_t(w.wind)};
    p.insert(p.end(), 9, 0);
    Bytes sun = {uint8_t(w.sunriseH), uint8_t(w.sunriseM), uint8_t(w.sunsetH), uint8_t(w.sunsetM)};
    Append(p, sun);
    p.insert(p.end(), 76, 0);
    p.push_back(uint8_t(w.humidity));
    p.push_back(uint8_t(w.uv));
    p.push_back(uint8_t(w.wind));
    Append(p, sun);
    Days(p, w);
    p.push_back(2);
    p.insert(p.end(), 9, 0);
    p.push_back(uint8_t(name.size()));
    p.insert(p.end(), name.begin(), name.end());
    p.insert(p.end(), 29 - name.size(), 0);
    Days(p, w);
    p.insert(p.end(), name.begin(), name.end());
    return p;
}

int FromWmo(int wmo, bool day) {
    switch (wmo) {
        case 0: return day ? 0x01 : 0x0B;
        case 1: case 2: return day ? 0x02 : 0x0C;
        case 3: return 0x03;
        case 45: case 48: return 0x11;
        case 51: case 53: case 55: case 61: case 63: return 0x04;
        case 65: return 0x05;
        case 56: case 57: case 66: case 67: return 0x08;
        case 71: case 73: case 75: case 77: case 85: case 86: return 0x07;
        case 80: case 81: case 82: return 0x12;
        case 95: case 96: case 99: return 0x06;
        default: return 0x00;
    }
}

const char* Describe(int wmo) {
    switch (wmo) {
        case 0: return "clear sky";
        case 1: return "mainly clear";
        case 2: return "partly cloudy";
        case 3: return "overcast";
        case 45: case 48: return "fog";
        case 51: case 53: case 55: return "drizzle";
        case 56: case 57: return "freezing drizzle";
        case 61: return "light rain";
        case 63: return "rain";
        case 65: return "heavy rain";
        case 66: case 67: return "freezing rain";
        case 71: return "light snow";
        case 73: return "snow";
        case 75: return "heavy snow";
        case 77: return "snow grains";
        case 80: case 81: case 82: return "rain showers";
        case 85: case 86: return "snow showers";
        case 95: return "thunderstorm";
        case 96: case 99: return "thunderstorm with hail";
        default: return "unknown";
    }
}

assistant::HttpRequest GeocodeRequest(const std::string& city, const std::string& language) {
    assistant::HttpRequest r;
    r.get = true;
    r.url = "https://geocoding-api.open-meteo.com/v1/search?count=1&format=json&name=" + UrlEncode(city) +
            (language.empty() ? "" : "&language=" + UrlEncode(language));
    return r;
}

bool ParseGeocode(const Bytes& body, double& lat, double& lon, std::string& name) {
    json j = json::parse(body.begin(), body.end(), nullptr, false);
    if (!j.is_object() || !j.contains("results") || !j["results"].is_array() || j["results"].empty()) return false;
    const json& r = j["results"][0];
    if (!r.contains("latitude") || !r.contains("longitude")) return false;
    lat = r["latitude"].get<double>();
    lon = r["longitude"].get<double>();
    name = r.value("name", "");
    return true;
}

assistant::HttpRequest ForecastRequest(double lat, double lon) {
    char b[400];
    std::snprintf(b, sizeof b,
                  "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
                  "&current=temperature_2m,relative_humidity_2m,weather_code,wind_speed_10m,is_day"
                  "&daily=weather_code,temperature_2m_max,temperature_2m_min,sunrise,sunset,uv_index_max"
                  "&timezone=auto&forecast_days=8",
                  lat, lon);
    assistant::HttpRequest r;
    r.get = true;
    r.url = b;
    return r;
}

bool ParseForecast(const Bytes& body, Weather& w, std::string& error) {
    json j = json::parse(body.begin(), body.end(), nullptr, false);
    if (!j.is_object() || !j.contains("current") || !j.contains("daily")) {
        error = j.is_object() && j.contains("reason") ? j["reason"].get<std::string>() : "unexpected reply";
        return false;
    }
    try {
        const json& c = j["current"];
        const json& d = j["daily"];
        int y, mo, dd, h, mi;
        if (!Time(c.value("time", ""), y, mo, dd, h, mi)) {
            error = "no time in the reply";
            return false;
        }
        w.month = mo;
        w.day = dd;
        w.hour = h;
        w.minute = mi;
        w.second = 0;
        w.weekday = Weekday(y, mo, dd);
        int wmo = c.value("weather_code", 0);
        w.code = FromWmo(wmo, c.value("is_day", 1) != 0);
        w.description = Describe(wmo);
        w.now = int(std::lround(c.value("temperature_2m", 0.0)));
        w.humidity = int(std::lround(c.value("relative_humidity_2m", 0.0)));
        w.wind = int(std::lround(c.value("wind_speed_10m", 0.0)));
        auto num = [&](const char* k, size_t i) {
            const json& a = d[k];
            return i < a.size() && a[i].is_number() ? a[i].get<double>() : 0.0;
        };
        w.max = int(std::lround(num("temperature_2m_max", 0)));
        w.min = int(std::lround(num("temperature_2m_min", 0)));
        w.uv = int(std::lround(num("uv_index_max", 0)));
        int a, b, e;
        if (Time(d["sunrise"][0].get<std::string>(), a, b, e, w.sunriseH, w.sunriseM) &&
            Time(d["sunset"][0].get<std::string>(), a, b, e, w.sunsetH, w.sunsetM)) {
        }
        w.days.clear();
        for (size_t i = 1; i < d["time"].size() && w.days.size() < 7; ++i) {
            Day day;
            day.date = d["time"][i].get<std::string>();
            day.wmo = int(num("weather_code", i));
            day.code = FromWmo(day.wmo);
            day.max = int(std::lround(num("temperature_2m_max", i)));
            day.min = int(std::lround(num("temperature_2m_min", i)));
            w.days.push_back(day);
        }
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
    return true;
}

bool ParseOffset(const Bytes& body, int& minutes) {
    json j = json::parse(body.begin(), body.end(), nullptr, false);
    if (!j.is_object() || !j.contains("utc_offset_seconds") || !j["utc_offset_seconds"].is_number()) return false;
    minutes = j["utc_offset_seconds"].get<int>() / 60;
    return true;
}

std::string Summary(const Weather& w) {
    static const char* names[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    char b[200];
    std::snprintf(b, sizeof b,
                  "Weather in %s now (%02d:%02d): %d °C, %s, humidity %d%%, wind %d km/h; today %d..%d °C, "
                  "sunrise %02d:%02d, sunset %02d:%02d.",
                  w.city.c_str(), w.hour, w.minute, w.now, w.description.c_str(), w.humidity, w.wind, w.min, w.max,
                  w.sunriseH, w.sunriseM, w.sunsetH, w.sunsetM);
    std::string s = b;
    s += " Forecast:";
    for (size_t i = 0; i < w.days.size(); ++i) {
        int y, mo, d, h, mi;
        std::string label = w.days[i].date;
        if (Time(w.days[i].date, y, mo, d, h, mi)) label = std::string(names[Weekday(y, mo, d)]) + " " + w.days[i].date;
        std::snprintf(b, sizeof b, " %s %d..%d °C (%s);", label.c_str(), w.days[i].min, w.days[i].max,
                      Describe(w.days[i].wmo));
        s += b;
    }
    return s;
}

}  // namespace ll::weather
