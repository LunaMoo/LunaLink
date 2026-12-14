// Smaller watch features, from realme Link's log of 2026-12-14 (Realme Watch S5) and IDO's SDK docs.
//
//   find the watch     phone -> watch  06 04 00 00 00 00 (start); 06 04 01 ... stop (IDO's pair, not seen)
//   find the phone     watch -> phone  07 02 00 <s> (start, s = 0x0F), 07 02 01 <s> (stopped on the watch)
//   auto-detect sports phone -> watch  03 49 + 9 switches (0x55 on, 0xAA off): walking, running, cycling,
//                      auto-pause, end reminder, elliptical, rowing, swimming, smart rope; read: 02 EA ->
//                      02 EA 00 + the same 9
//   world clock        v3 0x3B: 00 | count | per city (82 bytes): id | UTC offset minutes i32 | name length |
//                      name[60] | sunrise h m | sunset h m | 1 east / 2 west | longitude x100 u16 |
//                      1 north / 2 south | latitude x100 u16 | 6 x 0; the watch answers 00 00
//   sports list        v3 0x41: read 00 01 00 00 -> 00 00 01 03 | most shown (20) | shown | total |
//                      (sport, 03) x total; write 00 02 | shown | total | sports x total (the shown first)
//                      Sport numbers are IDO's sport types.
#pragma once
#include <array>
#include <optional>
#include <string>
#include <vector>

#include "bytes.h"

namespace ll::extras {

Bytes FindWatch(bool start);
// 07 02: Some(true) the watch looks for the phone, Some(false) it stopped.
std::optional<bool> FindPhone(const Bytes& raw);

constexpr int kActivitySwitches = 9;
using ActivitySwitches = std::array<bool, kActivitySwitches>;
extern const char* const kActivityNames[kActivitySwitches];
Bytes ReadActivitySwitches();
std::optional<ActivitySwitches> ParseActivitySwitches(const Bytes& reply);
Bytes SetActivitySwitches(const ActivitySwitches& s);

constexpr uint16_t kCmdWorldClock = 0x003B;
struct City {
    std::string name;
    int offsetMinutes = 0;
    int sunriseH = 0, sunriseM = 0, sunsetH = 0, sunsetM = 0;
    double lat = 0, lon = 0;
};
Bytes WorldClock(const std::vector<City>& cities);

constexpr uint16_t kCmdSports = 0x0041;
Bytes ReadSports();
struct Sports {
    int maxShown = 20;
    std::vector<int> shown, hidden;
};
std::optional<Sports> ParseSports(const Bytes& reply);
Bytes WriteSports(const Sports& s);
const char* SportName(int type);  // English, IDO's names

}  // namespace ll::extras
