// The watch's own measuring, its health alerts and reminders (the watch has "measure now" itself).
//
// realme Link's frames (Realme Watch S5, logs of 2026-12-09..15, each setting changed and compared).
// AA is on and 55 off. Days are a mask: bit 1 Monday ... bit 7 Sunday (FE every day).
//   03 63 monitoring | 01 | high alert | low alert | high bpm | low bpm | 00 00 17 3B      heart rate
//   03 44 on | 00 00 17 3B | low alert | low % | 01                                     SpO2 all day
//   03 45 on | from h m | to h m | alert | days | every (min) | 00 50 00 01 50          stress (alert at >= 80)
//   03 E5 on | from h m | to h m | alert | dB | 00 | days | every (min)                noise; answered 03 E5 01
//   03 60 on 01/00 | from h m | to h m | days, bit 0 = on | every (min) | 00 | quiet 01/00 | quiet from h m | to h m
//          water (SET_DRINK_WATER_REMINDER)
//   03 47 on 01/00 | 64 00 | from h m | to h m | FF 00 01 | quiet 01/00 | 0C 00 0E 00    move (SET_WALK_REMINDER)
//   03 42 period days | ovulation days | h | m | 03 03 | period days | AA AA on / 55 55 off   cycle reminders
//   The watch answers with the same two bytes and zeros.
#pragma once
#include "bytes.h"

namespace ll::monitor {

constexpr uint8_t kEveryDay = 0xFE;
inline uint8_t DayBit(int monday0) { return uint8_t(1u << (monday0 + 1)); }

struct HeartRate {
    bool monitoring = true;
    bool highAlert = false, lowAlert = false;
    int high = 140, low = 50;  // bpm
};
Bytes HeartRateCmd(const HeartRate& h);

Bytes Spo2(bool on, bool lowAlert = false, int lowValue = 85);

struct Stress {
    bool on = true, alert = false;
    int from = 9, to = 18;  // hours of the alert
    uint8_t days = kEveryDay;
    int every = 15;  // minutes between alerts
};
Bytes StressCmd(const Stress& s);

struct Noise {
    bool on = true, alert = false;
    int dB = 84, from = 7, to = 19;
    uint8_t days = kEveryDay;
    int every = 15;
};
Bytes NoiseCmd(const Noise& n);

struct Water {
    bool on = false;
    int from = 8, to = 21;
    uint8_t days = kEveryDay;
    int every = 60;
    bool quiet = true;
    int quietFrom = 12, quietTo = 14;
};
Bytes WaterCmd(const Water& w);

struct Move {
    bool on = false;
    int from = 8, to = 21;
    bool quietAtNoon = true;  // 12:00-14:00
};
Bytes MoveCmd(const Move& m);

struct CycleReminder {
    bool on = true;
    int periodDays = 3, ovulationDays = 3, hour = 20, minute = 0;
};
Bytes CycleReminderCmd(const CycleReminder& c);

// The watch's answer says it took the setting.
bool Accepted(const Bytes& command, const Bytes& reply);

}  // namespace ll::monitor
