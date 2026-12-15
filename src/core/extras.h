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

// Favourite contacts, v3 0x39: 10 01 | count | 00 | count | per contact: number length | number[15] |
// name length | name[32] (UTF-8). The watch answers 10 00 01 count count 00. At most 40.
constexpr uint16_t kCmdContacts = 0x0039;
struct Contact {
    std::string name, number;
};
Bytes Contacts(const std::vector<Contact>& list);

// Quick replies, v3 0x0FFF: kind (0 messages, 1 calls) | count | per reply: id u16 | length | text[68].
// The watch answers 01.
constexpr uint16_t kCmdQuickReplies = 0x0FFF;
// 05 07 AA / 55: quick replies to calls on / off (realme Link sends it with the replies, 2026-12-15).
Bytes QuickRepliesOn(bool on);
Bytes QuickReplies(int kind, const std::vector<std::string>& texts);

// Event reminders, v3 0x36 (244 bytes): 00 | 1 add, 2 delete | 01 | id | 00 00 00 | year u16 | month | day |
// hour | minute | 00 | repeat | 01 02 | title length | note length | title[75] | note[150].
// Repeat as realme Link sends it: 1 once, 3 weekly, 4 another choice (2, 5 likely daily, yearly).
// The watch answers 01 00 <op>.
constexpr uint16_t kCmdReminder = 0x0036;
struct Reminder {
    int id = 1;
    int year = 2026, month = 1, day = 1, hour = 9, minute = 0;
    int repeat = 1;
    std::string title;
};
Bytes ReminderCmd(const Reminder& r, bool remove);

// Mini apps on the watch, v3 0x62: list 02 03 00 01 00 00 00 -> entries with size u32, name length,
// version length, 16 x 0, package name, version; uninstall 02 02 | name length + 1 | 01 00 00 00 | name 0.
constexpr uint16_t kCmdApps = 0x0062;
struct App {
    std::string package, version;
    uint32_t size = 0;
};
Bytes ListApps();
std::vector<App> ParseApps(const Bytes& reply);
// A mini app package (.app: D9 C8 B2 A1, a file table of "/<package>/..." paths): its package name, or "".
std::string AppPackageName(const Bytes& app);
Bytes UninstallApp(const std::string& package);

// A notification, v3 0x60: 01 01 00 01 | app id u16 | number u32 | title length u32 | text length u16 | 01 |
// app name length | app name length (WhatsApp: 08 08; which byte is what is unknown) | app name | title | text.
// The app id is the one under which the watch keeps the app's icon (v3 0x3C list); realme Link's ids for
// common apps are in AppId. The watch answers 01 00.
constexpr uint16_t kCmdNotification = 0x0060;
Bytes Notification(uint16_t appId, uint32_t number, const std::string& app, const std::string& title,
                   const std::string& text);
// realme Link's id for an Android package (its icon is on the watch once realme Link sent it), or 0.
uint16_t AppId(const std::string& package);

}  // namespace ll::extras
