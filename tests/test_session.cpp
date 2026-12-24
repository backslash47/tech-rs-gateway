// SPDX-License-Identifier: MIT
#include "support/controller_peer.h"
#include <iostream>
using namespace tech_rs_gateway;

int main() {
    ControllerService cold_service;
    ControllerPeer cold_peer(cold_service);
    cold_peer.initialize(true, true);
    cold_peer.text("<MU|1.0.0|1|101,0,1,1,759,0,0,30,10,50,30,1035>");
    assert(cold_service.request_write("MU:101", "31", "30", cold_peer.now).accepted());
    cold_service.tick(++cold_peer.now);
    cold_peer.idle();
    cold_peer.ready();
    cold_peer.initialize(false, true);
    assert(cold_service.snapshot(cold_peer.now).result.code == ResultCode::Reconnected);
    assert(!cold_service.snapshot(cold_peer.now).busy());
    assert(!cold_service.next_item("", cold_peer.now)->fresh);
    cold_peer.frame({}, {3, 2});
    assert(!cold_service.snapshot(cold_peer.now).online); // Empty routes are not generally ACKs.

    ControllerService service;
    ControllerPeer peer(service);
    peer.initialize();
    const auto last_poll = service.snapshot(peer.now).poll_age_ms;
    peer.idle();
    peer.ack(4);
    assert(*service.snapshot(peer.now).poll_age_ms > *last_poll);
    peer.text("<MU|1.0.0|1|101,0,1,1,759,0,0,30,10,50,30,1035>");
    assert(service.request_write("MU:101", "31", "30", peer.now).accepted());
    service.tick(++peer.now);
    peer.idle();
    peer.ready();
    assert(service.snapshot(peer.now).write_state == WriteState::AwaitingAcknowledgment);
    peer.initialize(false); // Controller reboot, without resetting service internals.
    assert(service.snapshot(peer.now).result.code == ResultCode::Reconnected);
    assert(!service.next_item("", peer.now)->fresh);
    assert(!service.snapshot(peer.now).busy());
    const auto count = peer.transmitted.size();
    peer.idle();
    assert(peer.transmitted.size() == count + 1);
    assert(peer.last_data() == Bytes({3, 2}));
    peer.frame({4, 0, 0, 0, 0xff, 0xff}, {1, 1, 0, 0, 0, 0x49, 0, 100});
    peer.now += timing::SESSION_TIMEOUT_MS;
    peer.idle();
    assert(!service.snapshot(peer.now).online);
    assert(service.reconnect_due(peer.now, 100000));

    // Right after it resumed a session, a TECH i-3+ answered an announcement with route
    // 0202 FFFF. Its ST-507 announced again; a module that waits for the ready route instead
    // loses the session to the transfer timeout.
    ControllerService refusing_service;
    ControllerPeer refusing_peer(refusing_service);
    refusing_peer.initialize();
    const Bytes read_announcement{1, 1, 0, 0, 0, 0x50, 0, 4};

    for (int n = 0; n < 60 && refusing_peer.last_data() != read_announcement; ++n) {
        refusing_peer.now += 500;
        refusing_peer.idle();
    }

    assert(refusing_peer.last_data() == read_announcement);
    refusing_peer.frame({2, 2, 0xff, 0xff}, {3, 2});
    assert(refusing_peer.last_data() == read_announcement);
    refusing_peer.ready();
    assert(refusing_peer.last_data() == Bytes({3, 1, 3, 0x1e, 0, 1}));
    refusing_peer.ack(4);
    assert(refusing_peer.last_data() == Bytes({3, 1}));

    // The same holds for a write: the command is sent once, after the ready route.
    refusing_peer.text("<MU|1.0.0|1|101,0,1,1,759,0,0,30,10,50,30,1035>");
    assert(refusing_service.request_write("MU:101", "31", "30", refusing_peer.now).accepted());
    refusing_service.tick(++refusing_peer.now);
    refusing_peer.idle();
    const Bytes write_announcement{1, 1, 0, 0, 0, 0x49, 0, 16};
    assert(refusing_peer.last_data() == write_announcement);
    refusing_peer.frame({2, 2, 0xff, 0xff}, {3, 2});
    assert(refusing_peer.last_data() == write_announcement);
    assert(refusing_service.snapshot(refusing_peer.now).write_state == WriteState::AwaitingReady);
    refusing_peer.ready();
    const auto command = refusing_peer.last_data();
    assert(std::string(command.begin() + 2, command.end()) == "<X|0.0.1|101,31>");
    refusing_peer.ack(16);
    assert(refusing_peer.last_data() == Bytes({3, 1}));
    assert(refusing_service.snapshot(refusing_peer.now).online);

    // An announcement that gets no answer, as when its frame is lost, is sent again after a few
    // seconds instead of ending the session after the whole transfer timeout.
    ControllerService unanswered_service;
    ControllerPeer unanswered_peer(unanswered_service);
    unanswered_peer.initialize();
    const auto wait_for = [&](const Bytes& announcement, int frames, uint32_t step) {
        for (int n = 0; n < frames; ++n) {
            unanswered_peer.now += step;
            unanswered_peer.idle();

            if (unanswered_peer.last_data() == announcement) {
                return true;
            }
        }

        return false;
    };
    assert(wait_for(read_announcement, 60, 500));
    unanswered_peer.idle();
    assert(unanswered_peer.last_data() == Bytes({3, 2}));
    assert(wait_for(read_announcement, 8, 1000));
    unanswered_peer.ready();
    assert(unanswered_peer.last_data() == Bytes({3, 1, 3, 0x1e, 0, 1}));
    unanswered_peer.ack(4);
    assert(unanswered_peer.last_data() == Bytes({3, 1}));

    unanswered_peer.text("<MU|1.0.0|1|101,0,1,1,759,0,0,30,10,50,30,1035>");
    assert(unanswered_service.request_write("MU:101", "31", "30", unanswered_peer.now).accepted());
    unanswered_service.tick(++unanswered_peer.now);
    unanswered_peer.idle();
    assert(unanswered_peer.last_data() == write_announcement);
    unanswered_peer.idle();
    assert(unanswered_peer.last_data() == Bytes({3, 2}));
    assert(wait_for(write_announcement, 8, 1000));
    unanswered_peer.ready();
    const auto repeated = unanswered_peer.last_data();
    assert(std::string(repeated.begin() + 2, repeated.end()) == "<X|0.0.1|101,31>");
    unanswered_peer.ack(16);
    assert(unanswered_peer.last_data() == Bytes({3, 1}));
    assert(unanswered_service.snapshot(unanswered_peer.now).online);

    // A controller that never answers still ends the session at the transfer timeout.
    assert(wait_for(read_announcement, 60, 500));
    const auto silent_since = unanswered_peer.now;
    size_t repeats = 0;

    while (unanswered_service.snapshot(unanswered_peer.now).online &&
           unanswered_peer.now - silent_since < 2 * timing::TRANSFER_TIMEOUT_MS) {
        const auto sent = unanswered_peer.transmitted.size();
        unanswered_peer.now += 1000;
        unanswered_peer.idle();

        if (unanswered_peer.transmitted.size() > sent &&
            unanswered_peer.last_data() == read_announcement) {
            ++repeats;
        }
    }

    assert(repeats >= 4);
    assert(!unanswered_service.snapshot(unanswered_peer.now).online);
    assert(unanswered_peer.now - silent_since < timing::TRANSFER_TIMEOUT_MS + 5000);

    std::cout << "PASS: complete initialization, poll gating, reconnect cancellation, stalled "
                 "receive, refused and unanswered announcements\n";
}
