#include "monitor.h"

#include <algorithm>

namespace ll::monitor {

namespace {
// AA on, 55 off, as the watch's other switches (realme Link switching each on, log 2026-12-15; read the other
// way round before, which switched off whatever LunaLink showed on)
uint8_t OnOff(bool on) { return on ? 0xAA : 0x55; }
}  // namespace

Bytes HeartRateCmd(const HeartRate& h) {
    return {0x03, 0x63, OnOff(h.monitoring), 0x01, OnOff(h.highAlert), OnOff(h.lowAlert),
            uint8_t(std::clamp(h.high, 60, 220)), uint8_t(std::clamp(h.low, 30, 100)), 0x00, 0x00, 0x17, 0x3B};
}

Bytes Spo2(bool on, bool lowAlert, int lowValue) {
    return {0x03, 0x44, OnOff(on), 0x00, 0x00, 0x17, 0x3B, OnOff(lowAlert), uint8_t(std::clamp(lowValue, 70, 99)), 0x01};
}

// realme Link's own frames when its switches are flipped (log 2026-12-15, SET_PRESSURE / SET_V3_NOISE); only the
// third byte changes. The rest (a 09:00-18:00 and a 07:00-19:00 window, AA, FE 0F, 50 / 54) is copied as it is.
Bytes Stress(bool on) {
    return {0x03, 0x45, OnOff(on), 0x09, 0x00, 0x12, 0x00, 0xAA, 0xFE, 0x0F, 0x00, 0x50, 0x00, 0x01, 0x50};
}

Bytes Noise(bool on) {
    return {0x03, 0xE5, OnOff(on), 0x07, 0x00, 0x13, 0x00, 0xAA, 0x54, 0x00, 0xFE, 0x0F};
}

namespace {
uint8_t Hour(int h) { return uint8_t(std::clamp(h, 0, 23)); }
}  // namespace

Bytes MoveReminder(const Reminder& r) {
    return {0x03, 0x60, uint8_t(r.on ? 1 : 0), Hour(r.from), 0x00, Hour(r.to), 0x00, uint8_t(r.on ? 0xFF : 0xFE),
            0x0F, 0x00, uint8_t(r.quietAtNoon ? 1 : 0), 0x0C, 0x00, 0x0E, 0x00};
}

Bytes WaterReminder(const Reminder& r) {
    return {0x03, 0x47, uint8_t(r.on ? 1 : 0), 0x64, 0x00, Hour(r.from), 0x00, Hour(r.to), 0x00, 0xFF, 0x00, 0x01,
            uint8_t(r.quietAtNoon ? 1 : 0), 0x0C, 0x00, 0x0E, 0x00};
}

Bytes CycleReminderCmd(const CycleReminder& c) {
    uint8_t p = uint8_t(std::clamp(c.periodDays, 0, 7)), o = uint8_t(std::clamp(c.ovulationDays, 0, 7));
    return {0x03, 0x42, p, o, Hour(c.hour), uint8_t(std::clamp(c.minute, 0, 59)), 0x03, 0x03, p, 0xAA, 0xAA};
}

bool Accepted(const Bytes& command, const Bytes& reply) {
    if (reply.size() < 2 || command.size() < 2 || reply[0] != command[0] || reply[1] != command[1]) return false;
    // the reply's trailing zeros may be cut; the noise setting is answered 01 (as to realme Link, 2026-12-13)
    uint8_t status = reply.size() >= 3 ? reply[2] : 0;
    return status == 0 || (command[1] == 0xE5 && status == 1);
}

}  // namespace ll::monitor
