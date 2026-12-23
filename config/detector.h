// SPDX-License-Identifier: MIT
#pragma once
#include "protocol_constants.h"
#include "wire.h"
#include <algorithm>

namespace tech_rs_gateway {
/// Passive stream scanner. Only complete CRC-valid envelopes reach the callback.
struct Detector {
    unsigned rx = 0, valid = 0, candidates = 0, registers = 0, discarded = 0;

    /// Feed one octet at monotonic time now (ms). Packet storage is callback-scoped.
    template <class Report> void feed(uint8_t byte, uint32_t now, Report report) {
        if (now - last > timing::FRAME_GAP_MS || buffer.size() >= protocol::MAX_FRAME_BYTES) {
            discarded += buffer.size();
            buffer.clear();
        }
        last = now;
        ++rx;
        buffer.push_back(byte);
        const auto n = buffer.size();
        if (n < 12 || word(&buffer[n - 4]) != 0x0218) {
            return;
        }
        // A bad frame may precede a good one without a gap. Test aligned suffixes;
        // an embedded end marker alone must not truncate a packet.
        for (size_t start = n - 12;; start -= 4) {
            const auto* p = buffer.data() + start;
            if (word(p) == 0x0226 && crc16(p, n - start - 4) == word(&buffer[n - 2])) {
                Bytes packet(buffer.begin() + start, buffer.end());
                Frame frame;
                const char* kind = "OTHER";
                if (word(p + 2) == protocol::INTERNET_ADDRESS && decode(packet, frame) &&
                    ((frame.bootstrap && frame.bootstrap_code == 0) ||
                     (frame.fields.size() == 2 && frame.fields[0].tag == protocol::CONTROLLER_TAG &&
                      frame.fields[1].tag == protocol::MODULE_TAG))) {
                    ++candidates;
                    kind = "ST505_CANDIDATE";
                } else if (word(p + 2) == 0xfffa && word(p + 4) != protocol::CONTROLLER_TAG &&
                           word(p + 4) != protocol::MODULE_TAG) {
                    ++registers;
                    kind = "FFFA_REGISTER_LIKE";
                }
                ++valid;
                discarded += start;
                report(kind, packet);
                buffer.clear();
                return;
            }
            if (start < 4) {
                break;
            }
        }
    }

  private:
    Bytes buffer;
    uint32_t last = 0;
};
} // namespace tech_rs_gateway
