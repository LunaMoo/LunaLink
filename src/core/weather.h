// Weather: the forecast from Open-Meteo (free, no key), sent to the watch's weather screen and given to the
// assistant.
//
//   phone -> watch  v3 0x003A (realme Link sends it on connect and when the weather changes); payload:
//     0      version 3
//     1..5   month, day, hour, minute, second of the reading
//     6      weekday (0 Sunday)
//     7      condition (IDO codes: 1 sunny, 2 cloudy, 3 overcast, 4 rain, 5 heavy rain, 6 thunderstorm,
//            7 snow, 8 sleet, 0x0B clear night, 0x0C cloudy night, 0x11 haze/fog, 0x12 showers)
//     8..10  temperature now, today's max, today's min, each + 100 (°C)
//     11..14 0
//     15     humidity %
//     16     UV index (0 in all of December's captures)
//     17     2 or 3 (also at 140; unknown), 18..21 01 30 07 09 (unknown, constant), 22 wind km/h (likely)
//     23..31 0
//     32..35 sunrise hour, minute, sunset hour, minute
//     36..111 0
//     112..118 humidity, byte 16, byte 22, sunrise and sunset again
//     119..139 seven days from tomorrow: (condition, max + 100, min + 100); realme Link fills five
//     140    = byte 17, 141..149 0
//     150    city name length, 151..179 the name (UTF-8, padded with 0)
//     180..200 the seven days again, then the name again, unpadded
//   The watch replies with the same command, payload 03 00.
// From realme Link logs of a Realme Watch S5 (2026-12-09..13).
#pragma once
#include <string>
#include <vector>

#include "assistant.h"
#include "bytes.h"

namespace ll::weather {

constexpr uint16_t kCmd = 0x003A;

struct Day {
    int code = 0, max = 0, min = 0;  // IDO condition, °C
    int wmo = 0;                     // Open-Meteo's code (for the description)
    std::string date;                // YYYY-MM-DD
};

struct Weather {
    std::string city;
    int month = 1, day = 1, hour = 0, minute = 0, second = 0, weekday = 0;
    int code = 0, now = 0, max = 0, min = 0, humidity = 0, uv = 0, wind = 0;
    int sunriseH = 0, sunriseM = 0, sunsetH = 0, sunsetM = 0;
    std::string description;  // e.g. "light snow"
    std::vector<Day> days;    // from tomorrow
};

Bytes Payload(const Weather& w);

// IDO condition for a WMO weather code (Open-Meteo's weather_code).
int FromWmo(int wmo, bool day = true);
const char* Describe(int wmo);

assistant::HttpRequest GeocodeRequest(const std::string& city, const std::string& language);
// Fills lat/lon and the place's own name; false when nothing matched.
bool ParseGeocode(const Bytes& body, double& lat, double& lon, std::string& name);
assistant::HttpRequest ForecastRequest(double lat, double lon);
// now: the reading's local time (month..second, weekday) comes from the caller.
bool ParseForecast(const Bytes& body, Weather& w, std::string& error);

// The place's UTC offset (minutes) from a forecast reply (timezone=auto).
bool ParseOffset(const Bytes& body, int& minutes);

// A few lines for the assistant's instructions.
std::string Summary(const Weather& w);

}  // namespace ll::weather
