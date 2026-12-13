#include "monitor.h"

#include <cstdlib>

namespace ll::monitor {

namespace {
int Nearest(int v, std::initializer_list<int> options) {
    int best = *options.begin();
    for (int o : options)
        if (std::abs(o - v) < std::abs(best - v)) best = o;
    return best;
}
}  // namespace

Bytes HeartRate(int minutes) {
    if (minutes <= 0) return {0x03, 0x25, 0xAA, 0x01, 0x00, 0x00, 0x17, 0x3B, 0x00};
    return {0x03, 0x25, 0x88, 0x01, 0x00, 0x00, 0x17, 0x3B, uint8_t(Nearest(minutes, {10, 20, 30}))};
}

Bytes Spo2(int minutes) {
    if (minutes <= 0) return {0x03, 0x44, 0xAA, 0x00, 0x00, 0x17, 0x3B, 0x55, 0xFF, 0x01, 0x00};
    return {0x03, 0x44, 0x55, 0x00, 0x00, 0x17, 0x3B, 0x55, 0xFF, 0x01, uint8_t(Nearest(minutes, {30, 60, 120}))};
}

Bytes Stress(bool on) {
    Bytes b = {0x03, 0x45, uint8_t(on ? 0x55 : 0xAA), 0x00, 0x00, 0x17, 0x3B};
    b.resize(2 + 13, 0);
    return b;
}

bool Accepted(const Bytes& command, const Bytes& reply) {
    return reply.size() >= 3 && command.size() >= 2 && reply[0] == command[0] && reply[1] == command[1] && reply[2] == 0;
}

}  // namespace ll::monitor
