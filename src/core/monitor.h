// How often the watch measures by itself (its own "measure now" is on the watch).
//
//   03 25 mode | has time range | start h | start m | end h | end m | interval min
//          heart rate; realme Link sends mode 0x88 (automatic), all day, interval 0 (the watch's default).
//          IDO's model: interval 10, 20 or 30 minutes for automatic measuring. 0xAA: off.
//   03 44 on | start h | start m | end h | end m | low alert | low value | notify [| interval min]
//          all-day SpO2; realme Link: 55 00 00 17 3B 55 FF 01 (on 0x55, off 0xAA). IDO's model adds an
//          interval (30, 60 or 120 minutes) as the ninth field.
//   03 45 on | start h | start m | end h | end m | ... (13 bytes)
//          stress; realme Link: 55 00 00 17 3B and zeros when on all day.
//   The watch answers with the same two bytes and zeros.
// From realme Link logs of a Realme Watch S5 (2026-12-09..13) and IDO's SDK documentation.
#pragma once
#include "bytes.h"

namespace ll::monitor {

// minutes: 0 off; otherwise 10, 20 or 30 (other values go to the nearest).
Bytes HeartRate(int minutes);
// minutes: 0 off; otherwise 30, 60 or 120.
Bytes Spo2(int minutes);
Bytes Stress(bool on);
// The watch's answer says it took the setting.
bool Accepted(const Bytes& command, const Bytes& reply);

}  // namespace ll::monitor
