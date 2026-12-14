#include "monitor.h"

#include <algorithm>

namespace ll::monitor {

namespace {
uint8_t OnOff(bool on) { return on ? 0x55 : 0xAA; }
}  // namespace

Bytes HeartRateCmd(const HeartRate& h) {
    return {0x03, 0x63, OnOff(h.monitoring), 0x01, OnOff(h.highAlert), OnOff(h.lowAlert),
            uint8_t(std::clamp(h.high, 60, 220)), uint8_t(std::clamp(h.low, 30, 100)), 0x00, 0x00, 0x17, 0x3B};
}

Bytes Spo2(bool on, bool lowAlert, int lowValue) {
    return {0x03, 0x44, OnOff(on), 0x00, 0x00, 0x17, 0x3B, OnOff(lowAlert), uint8_t(std::clamp(lowValue, 70, 99)), 0x01};
}

Bytes Stress(bool on) {
    Bytes b = {0x03, 0x45, OnOff(on), 0x00, 0x00, 0x17, 0x3B};
    b.resize(2 + 13, 0);
    return b;
}

Bytes Noise(bool on) {
    return {0x03, 0xE5, OnOff(on), 0x09, 0x00, 0x12, 0x00, 0xAA, 0x5A, 0x00, 0x3E, 0x1E};
}

bool Accepted(const Bytes& command, const Bytes& reply) {
    return reply.size() >= 3 && command.size() >= 2 && reply[0] == command[0] && reply[1] == command[1] && reply[2] == 0;
}

}  // namespace ll::monitor
