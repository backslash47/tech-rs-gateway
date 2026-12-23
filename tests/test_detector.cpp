// SPDX-License-Identifier: MIT
#include "../config/detector.h"
#include <cassert>
#include <iostream>
using namespace tech_rs_gateway;

int main() {
    Detector detector;
    uint32_t now = 0;
    Bytes last;
    auto send = [&](const Bytes& bytes) {
        for (auto b : bytes) {
            detector.feed(b, now++, [&](const char*, const Bytes& packet) {
                last = packet;
            });
        }
    };
    Bytes boot{2, 0x26, 0xff, 0xf4, 0x17, 0x88, 0, 0, 2, 0x18, 0x5d, 0x9f};
    auto bad = boot;
    bad.back() ^= 1;
    send(bad);
    assert(!detector.valid);
    send({0x11});
    send(boot);
    assert(last == boot && detector.candidates == 1 && detector.discarded == 13);
    send({2, 0x26, 0xff, 0xf4, 4, 0, 0, 0, 0x17, 0x88, 0,    8,
          1, 1,    0,    0,    0, 1, 2, 0, 2,    0x18, 0xdc, 0xd1});
    assert(detector.candidates == 2);
    send(encode(0xfff4, {{0x0400, {}}, {0x1788, {3, 1, 2, 0x18, 0, 0}}}));
    send(encode(0xfff4, {{0x0311, {}}}));
    send(encode(0xfffa, {{0x167f, {}}}));
    assert(detector.valid == 5 && detector.candidates == 3 && detector.registers == 1);
    send({2, 0x26, 0xff, 0xf4});
    now += 500;
    send(Bytes(boot.begin() + 4, boot.end()));
    assert(detector.valid == 5);
    std::cout << "PASS: passive detector, mixed traffic and CRC recovery\n";
}
