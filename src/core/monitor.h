// The watch's own measuring and its health alerts (the watch has "measure now" itself).
//
// What realme Link sends (Realme Watch S5, logs of 2026-12-09..14; 0x55 = on, 0xAA = off):
//   03 63 monitoring | notify 01 | high alert | low alert | high bpm | low bpm | 00 00 17 3B (all day)
//          heart rate (IDO's "smart heart rate" model). Changing realme Link's switches gave
//          AA 01 55 55 64 28 -> AA 01 AA 55 8C 28 -> AA 01 AA AA 8C 32 -> 55 01 AA AA 8C 32.
//          The S5 gets no measuring interval: realme Link never sends 03 25 to it.
//   03 44 on | 00 00 17 3B | low alert | low value | notify 01
//          all-day SpO2: 55 00 00 17 3B 55 FF 01 (on), AA 00 00 17 3B AA 55 01 (off, alert off, 85 %)
//   03 45 on | start h m | end h m | reminder | days | reminder interval | 00 | 50 | 00 | 01 | 50
//          stress: 55 00 00 17 3B and zeros (on all day), AA 09 00 12 00 AA FE 0F 00 50 00 01 50 (off)
//   03 E5 on | 09 00 12 00 | reminder | dB limit | 00 | days | interval     noise
//   The watch answers with the same two bytes and zeros.
#pragma once
#include "bytes.h"

namespace ll::monitor {

struct HeartRate {
    bool monitoring = true;
    bool highAlert = false, lowAlert = false;
    int high = 140, low = 50;  // bpm
};

Bytes HeartRateCmd(const HeartRate& h);
Bytes Spo2(bool on, bool lowAlert = false, int lowValue = 85);
Bytes Stress(bool on);
Bytes Noise(bool on);
// Reminders to move (03 60) and to drink (03 47), between two hours, every day, optionally quiet at
// 12:00-14:00. realme Link's frames (log 2026-12-15); the bytes not exposed here are copied as they were:
//   03 60 on 01/00 | from h m | to h m | FF on / FE off | 0F 00 | quiet 01/00 | 0C 00 0E 00
//   03 47 on 01/00 | 64 00 | from h m | to h m | FF 00 01 | quiet 01/00 | 0C 00 0E 00
struct Reminder {
    bool on = false;
    int from = 8, to = 21;  // hours
    bool quietAtNoon = true;
};
Bytes MoveReminder(const Reminder& r);
// Cycle reminders (03 42, SET_MENSTRUATION_REMIND): days before the period and before ovulation, and the time.
//   03 42 period days | ovulation days | hour | minute | 03 03 | period days again | AA AA
// realme Link, 2026-12-15: 3, 3, 20:00 -> 03 42 03 03 14 00 03 03 03 AA AA; 1, 2, 19:59 -> 03 42 01 02 13 3B 03 03 01 AA AA.
// The unchanged bytes are copied; switching the reminders off has not been seen.
struct CycleReminder {
    int periodDays = 3, ovulationDays = 3, hour = 20, minute = 0;
};
Bytes CycleReminderCmd(const CycleReminder& c);
Bytes WaterReminder(const Reminder& r);
// The watch's answer says it took the setting.
bool Accepted(const Bytes& command, const Bytes& reply);

}  // namespace ll::monitor
