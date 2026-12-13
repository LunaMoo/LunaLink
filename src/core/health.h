// Health data from the watch: v3 command 0x04 replies, decoded into per-day JSON.
//
// Request payload : operate (0 start, 1 stop) | type | day (1 = newest, 0 = the next older one) | offset u16
// Reply payload   : operate | type | day | flag | flag | items u16 | headSize u16 | dataSize u32 | 0 | head | data
// The stop reply's last common byte is 1 while the watch still holds an older day of that type.
//
// Layouts below come from realme Link logs of a Realme Watch S5 (Glyphix OS 2.6.8), checked
// against the values realme Link printed for the same replies.
#pragma once
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "bytes.h"

namespace ll::health {

constexpr uint16_t kCmd = 0x0004;

enum Type : uint8_t {
    SpO2 = 0x01,
    Stress = 0x02,
    HeartRate = 0x03,
    Workout = 0x05,
    Swim = 0x06,
    Activity = 0x08,
    Sleep = 0x09,
    Noise = 0x0B,
    Plan = 0x0E,
    Hrv = 0x11,
};

// The order realme Link asks in.
const std::vector<Type>& SyncOrder();
const char* Key(Type t);  // "heart", "sleep", ... (the JSON member name)

// The day value to start with: 1 for per-day types, 0 for the ones realme Link reads once.
uint8_t FirstDay(Type t);
Bytes StartRequest(Type t, uint8_t day);
Bytes StopRequest(Type t, uint8_t day);

struct Reply {
    uint8_t operate = 0, type = 0, day = 0;
    uint16_t items = 0;
    Bytes head, data;
    bool more = false;  // stop reply: an older day is waiting
};
std::optional<Reply> ParseReply(const Bytes& payload);

// "YYYY-MM-DD" the reply belongs to (sleep: the day you woke up), empty when the reply has no data.
std::string DateOf(const Reply& r);
// Decoded fields; null when the type is kept only raw.
nlohmann::json Decode(const Reply& r);

// One JSON file per day in dir: {"heart": {...}, "sleep": {...}, ..., "raw": {"03": "hex", ...}}
class Store {
public:
    explicit Store(std::string dir);
    void Put(const Reply& r);  // replaces that type's entry for the day
    nlohmann::json Load(const std::string& date) const;
    std::vector<std::string> Days() const;  // sorted, oldest first

private:
    std::string dir_;
};

}  // namespace ll::health
