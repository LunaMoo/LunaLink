#include "monitor.h"

#include <algorithm>

namespace ll::monitor {

namespace {
uint8_t OnOff(bool on) { return on ? 0xAA : 0x55; }
uint8_t Hour(int h) { return uint8_t(std::clamp(h, 0, 23)); }
uint8_t Minutes(int m) { return uint8_t(std::clamp(m, 1, 255)); }
uint8_t Days(uint8_t d) { return uint8_t(d & 0xFE); }
}  // namespace

Bytes HeartRateCmd(const HeartRate& h) {
    return {0x03, 0x63, OnOff(h.monitoring), 0x01, OnOff(h.highAlert), OnOff(h.lowAlert),
            uint8_t(std::clamp(h.high, 60, 220)), uint8_t(std::clamp(h.low, 30, 100)), 0x00, 0x00, 0x17, 0x3B};
}

Bytes Spo2(bool on, bool lowAlert, int lowValue) {
    return {0x03, 0x44, OnOff(on), 0x00, 0x00, 0x17, 0x3B, OnOff(lowAlert), uint8_t(std::clamp(lowValue, 70, 99)), 0x01};
}

Bytes StressCmd(const Stress& s) {
    return {0x03, 0x45, OnOff(s.on), Hour(s.from), 0x00, Hour(s.to), 0x00, OnOff(s.alert), Days(s.days),
            Minutes(s.every), 0x00, 0x50, 0x00, 0x01, 0x50};
}

Bytes NoiseCmd(const Noise& n) {
    return {0x03, 0xE5, OnOff(n.on), Hour(n.from), 0x00, Hour(n.to), 0x00, OnOff(n.alert),
            uint8_t(std::clamp(n.dB, 60, 120)), 0x00, Days(n.days), Minutes(n.every)};
}

Bytes WaterCmd(const Water& w) {
    return {0x03, 0x60, uint8_t(w.on ? 1 : 0), Hour(w.from), 0x00, Hour(w.to), 0x00,
            uint8_t(Days(w.days) | (w.on ? 1 : 0)), Minutes(w.every), 0x00, uint8_t(w.quiet ? 1 : 0),
            Hour(w.quietFrom), 0x00, Hour(w.quietTo), 0x00};
}

Bytes MoveCmd(const Move& m) {
    return {0x03, 0x47, uint8_t(m.on ? 1 : 0), 0x64, 0x00, Hour(m.from), 0x00, Hour(m.to), 0x00, 0xFF, 0x00, 0x01,
            uint8_t(m.quietAtNoon ? 1 : 0), 0x0C, 0x00, 0x0E, 0x00};
}

Bytes CycleReminderCmd(const CycleReminder& c) {
    uint8_t p = uint8_t(std::clamp(c.periodDays, 0, 7)), o = uint8_t(std::clamp(c.ovulationDays, 0, 7));
    return {0x03, 0x42, p, o, Hour(c.hour), uint8_t(std::clamp(c.minute, 0, 59)), 0x03, 0x03, p, OnOff(c.on), OnOff(c.on)};
}

namespace {
void U16(Bytes& b, int v) { b.push_back(uint8_t(v)); b.push_back(uint8_t(v >> 8)); }
void U32(Bytes& b, uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back(uint8_t(v >> (8 * i))); }
}  // namespace

Bytes CycleCmd(const Cycle& c) {
    Bytes b{0x03, 0x41, OnOff(c.on), uint8_t(std::clamp(c.periodDays, 1, 15)), uint8_t(std::clamp(c.cycleDays, 15, 60))};
    U16(b, c.year);
    b.push_back(uint8_t(c.month));
    b.push_back(uint8_t(c.day));
    for (uint8_t x : {0x0E, 0x05, 0x05, 0x01, 0x55}) b.push_back(x);
    return b;
}

int Age(const Profile& p, int year, int month, int day) {
    int age = year - p.year;
    if (month < p.month || (month == p.month && day < p.day)) --age;
    return std::clamp(age, 1, 120);
}

Bytes UserInfoCmd(const Profile& p, uint32_t unixTime) {
    Bytes b{0x03, 0x10, uint8_t(std::clamp(p.heightCm, 50, 250))};
    U16(b, int(std::clamp(p.weightKg, 20.0, 300.0) * 100 + 0.5));
    b.push_back(p.woman ? 1 : 0);
    U16(b, p.year);
    b.push_back(uint8_t(p.month));
    b.push_back(uint8_t(p.day));
    U32(b, unixTime);
    b.push_back(0x01);
    return b;
}

Bytes HeartZonesCmd(int age) {
    int max = 220 - std::clamp(age, 1, 120);
    auto z = [&](int pct) { return uint8_t(max * pct / 100); };
    return {0x03, 0x24, z(60), z(70), z(90), uint8_t(max), z(50), z(60), z(70), z(80), z(90),
            0x14, 0x01, 0x01, 0x00, 0x00, 0x17, 0x3B};
}

Bytes StepGoalCmd(const Goals& g) {
    Bytes b{0x03, 0x03, 0x00};
    U32(b, uint32_t(std::clamp(g.steps, 1000, 100000)));
    b.insert(b.end(), 6, 0);
    b.push_back(uint8_t(std::clamp(g.stand, 1, 24)));
    b.push_back(0x01);
    return b;
}

Bytes CalorieGoalCmd(const Goals& g) {
    Bytes b{0x03, 0x43};
    U32(b, uint32_t(std::clamp(g.kcal, 50, 5000)));
    U32(b, 5000);
    U32(b, uint32_t(std::clamp(g.trainingMin, 5, 600) * 60));
    for (uint8_t x : {0xFA, 0x00, 0x0E, 0x06}) b.push_back(x);
    b.push_back(uint8_t(std::clamp(g.stand, 1, 24)));
    b.push_back(0x00);
    return b;
}

Bytes UnitsCmd(const Units& u) {
    uint8_t len = u.miles ? 2 : 1;
    return {0x03, 0x11, len, uint8_t(u.pounds ? 2 : 1), uint8_t(u.fahrenheit ? 2 : 1), 0x4B, 0x08, 0x01, 0x00, 0x00,
            0x01, 0x01, 0x00, 0x00, len};
}

bool Accepted(const Bytes& command, const Bytes& reply) {
    if (reply.size() < 2 || command.size() < 2 || reply[0] != command[0] || reply[1] != command[1]) return false;
    // the reply's trailing zeros may be cut; the noise setting is answered 01 (as to realme Link, 2026-12-13)
    uint8_t status = reply.size() >= 3 ? reply[2] : 0;
    return status == 0 || (command[1] == 0xE5 && status == 1);
}

}  // namespace ll::monitor
