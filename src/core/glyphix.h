// Glyphix: the watch system's own link to the phone (realme Link's "MAS" service), used by the watch's mini
// apps: replying to WhatsApp messages, the network, location, map tiles. It runs over Bluetooth Classic
// RFCOMM, service 23121567-6c79-7068-6978-00805f9b34fb (channel 11 on the S5), opened by the phone.
//
//   frame   FC | length u16 BE (whole frame) | sequence (per direction) | 00 01 | 00 01 phone->watch,
//           01 00 watch->phone | id | type | body | CRC-16/MODBUS of length..body, BE | CF
//   type    10 message, 14 call (answered), 04 call answered later by a message, 40 answer (same id)
//   body    call / message: name 0 01 arguments (UBJSON for exec_*; JSON text for _link_up2,
//           time_sync_svc, exec_rpc_native "params"); answer: JSON text, or EC CD ("delivered") for messages
//   UBJSON  object { key: U length + bytes }, strings S + U/I length, byte arrays [$U# + U/I length,
//           F / T, integers U / I / l / L (big-endian)
//
// From an HCI snoop log of realme Link and a Realme Watch S5 (2026-12-14).
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "bytes.h"

namespace ll::glyphix {

constexpr const char* kServiceUuid = "23121567-6c79-7068-6978-00805f9b34fb";

enum Type : uint8_t { Async = 0x04, Message = 0x10, Call = 0x14, Answer = 0x40 };

struct Frame {
    uint8_t seq = 0;
    bool fromWatch = false;
    uint8_t id = 0;
    uint8_t type = 0;
    Bytes body;
};

uint16_t Crc(const uint8_t* p, size_t n);
Bytes Encode(const Frame& f);

class Assembler {
public:
    std::vector<Frame> Push(const Bytes& chunk);

private:
    Bytes buf_;
};

// name 0 01 args
Bytes CallBody(const std::string& name, const Bytes& args);
// Splits a call / message body; false when it is not one.
bool SplitCall(const Bytes& body, std::string& name, Bytes& args);

// UBJSON as Glyphix writes it. Strings marked binary in the json (nlohmann binary) become [$U# arrays.
Bytes ToUbjson(const nlohmann::json& j);
Bytes ToUbjson(const nlohmann::ordered_json& j);
nlohmann::json FromUbjson(const Bytes& b);

// exec_recv_message arguments: an app-to-app message carrying text (JSON usually).
Bytes AppMessage(const std::string& from, const std::string& to, const std::string& tag, const std::string& app,
                 const Bytes& msg, int64_t timestamp);

// gx.fetch's answer to mas_http_fetch: header length u16 BE | {"error":0,"status":...,"headers":{...}} | body
Bytes FetchResult(int status, const std::string& contentType, const std::string& body);

// "ffi": the phone calls functions of the watch (file access for the map app's tiles). Arguments:
//   04 int32 LE | 81 length u16 LE + bytes (strings carry their 0) | C1 size u16 LE (a buffer to fill)
// The name is a byte argument without the 0. The answer: 04 result int32, then the filled buffers as
// C1 size + bytes.
struct FfiArg {
    enum Kind : uint8_t { Int = 0x04, Buffer = 0x81, Out = 0xC1 } kind = Int;
    int32_t value = 0;
    Bytes bytes;
};
FfiArg FfiInt(int32_t v);
FfiArg FfiString(const std::string& s);
FfiArg FfiBytes(const Bytes& b);
FfiArg FfiOut(uint16_t size);
Bytes FfiCall(const std::string& function, const std::vector<FfiArg>& args);  // the whole "ffi" call body
bool FfiResult(const Bytes& answer, int32_t& result);

}  // namespace ll::glyphix
