// SPDX-License-Identifier: MIT
#include "support/controller_peer.h"
#include <iostream>
using namespace tech_rs_gateway;

static void load_group(ControllerPeer& peer, const std::string& group, size_t count) {
    // Reuse numeric IDs across groups and split the transfer into small blocks.
    for (size_t first = 1; first <= count; first += 24) {
        std::string block = "<" + group + "|1.0.0|" + (first == 1 ? "1" : "0");

        for (size_t id = first; id < first + 24 && id <= count; ++id) {
            block += "|" + std::to_string(id) + ",0,1,1,759,0,0,30,10,50,30,1035";
        }

        peer.text(block + ">");
    }
}

static void test_shared_capacity(bool user_first) {
    ControllerService service;
    ControllerPeer peer(service);
    peer.initialize();

    if (user_first) {
        load_group(peer, "MU", 61);
        load_group(peer, "MI", 468);
    } else {
        load_group(peer, "MI", 468);
        load_group(peer, "MU", 61);
    }

    assert(service.page("MU", 0, peer.now).total == 61);
    assert(service.page("MI", 0, peer.now).total == 468);
    assert(!service.snapshot(peer.now).overflow);

    // 61 user + 468 installation + 239 service items fill all 768 slots.
    load_group(peer, "MS", 239);
    assert(service.page("MS", 0, peer.now).total == 239);
    assert(!service.snapshot(peer.now).overflow);

    // At capacity, updates still apply and repeated misses count only once.
    const std::string update = "1,0,1,1,759,0,0,31,10,50,30,1035";
    peer.text("<MU|1.0.0|0|" + update + ">");
    const auto updated = service.page("MU", 0, peer.now);
    assert(!updated.rows.empty() && updated.rows.front().raw == update);
    assert(!updated.status.overflow);

    const std::string extra = "<SU|1.0.0|0|1,0,1,1,0,759,230>";
    peer.text(extra);
    peer.text(extra);
    const auto full = service.snapshot(peer.now);
    assert(full.overflow && full.missing_items == 1);
    assert(service.page("SU", 0, peer.now).total == 0);

    load_group(peer, "MS", 1);
    assert(service.snapshot(peer.now).overflow);
    peer.text(extra);
    const auto recovered = service.page("SU", 0, peer.now);
    assert(recovered.total == 1 && !recovered.status.overflow &&
           recovered.status.missing_items == 0);
    assert(service.page("MI", 0, peer.now).total == 468);
    assert(service.page("MU", 0, peer.now).total == 61);
}

int main() {
    test_shared_capacity(true);
    test_shared_capacity(false);
    int parsed = 0;
    assert(DynamicMenu::integer("2147483647", parsed) && parsed == INT_MAX);
    assert(DynamicMenu::integer("-2147483648", parsed) && parsed == INT_MIN);

    for (const auto* input :
         {"2147483648", "-2147483649", "9999999999", "-9999999999", "", "-", "1x"}) {
        parsed = 123;
        assert(!DynamicMenu::integer(input, parsed) && parsed == 123);
    }

    const std::string menu = "<MU|1.0.0|1|0,0,0,1,388,0,0|101,0,1,1,759,0,0,30,10,50,30,1035|102,0,"
                             "20,1,312,0,0,319,1,-1,0>";
    ControllerService service;
    ControllerPeer peer(service);
    peer.initialize();
    peer.text(menu);
    auto page = service.page("MU", 0, peer.now);
    assert(page.total == 3 && !page.status.overflow);
    assert(!page.rows.back().actionable);
    assert(service.request_write("MU:102", "1", page.rows.back().raw, peer.now, true).code ==
           ResultCode::NotWritable);
    assert(service.request_write("MU:101", "99", "30", peer.now).code == ResultCode::OutOfRange);
    assert(service.request_write("MU:101", "31", "29", peer.now).code == ResultCode::Conflict);
    assert(service.request_write("MU:101", "31", "30", peer.now).accepted());
    assert(peer.dispatch_write() == "<X|0.0.1|101,31>");
    assert(service.snapshot(peer.now).write_state == WriteState::AwaitingReadback);
    peer.idle();
    peer.ready();
    peer.ack(4);
    assert(service.snapshot(peer.now).busy());
    peer.text("<MU|1.0.0|0|101,0,1,1,759,0,0,31,10,50,30,1035>");
    assert(service.snapshot(peer.now).result.code == ResultCode::Confirmed);
    assert(!service.snapshot(peer.now).busy());
    service.set_experimental_actions(true);
    page = service.page("MU", 0, peer.now);
    assert(page.rows.back().actionable);
    assert(service.request_write("MU:102", "1", page.rows.back().raw, peer.now, true).accepted());
    peer.dispatch_write();
    assert(service.snapshot(peer.now).result.code == ResultCode::ActionDelivered);

    peer.text("<MU|1.0.0|0|101,0,1,1,759,0,0,0,-10,10,0,1035>");
    assert(service.request_write("MU:101", "-1", "0", peer.now).accepted());
    peer.dispatch_write();
    peer.text("<MU|1.0.0|0|101,0,1,1,759,0,0,invalid,-10,10,0,1035>");
    assert(service.snapshot(peer.now).write_state == WriteState::AwaitingReadback);
    peer.text("<MU|1.0.0|0|101,0,1,1,759,0,0,-1,-10,10,0,1035>");
    assert(service.snapshot(peer.now).result.code == ResultCode::Confirmed);

    peer.now += 7200000;
    assert(!service.next_item("MU:0", peer.now)->fresh);
    peer.idle();
    peer.ready();
    peer.ack(4);
    assert(service.next_item("MU:0", peer.now)->fresh);
    service.restart(++peer.now);
    assert(!service.next_item("MU:0", peer.now)->fresh);

    peer.initialize();
    peer.text("<MU|1.0.0|1|70000,0,1,1,759,0,0,30,10,50,30,1035|70001,0,20,1,312,0,0,319,1,-1,0>");
    service.set_experimental_actions(true);
    const auto unsupported = service.page("MU", 0, peer.now);
    assert(!unsupported.rows[0].writable && !unsupported.rows[1].actionable);
    assert(service.request_write("MU:70000", "31", "30", peer.now).code == ResultCode::NotWritable);
    assert(service.request_write("MU:70001", "1", unsupported.rows[1].raw, peer.now, true).code ==
           ResultCode::NotWritable);
    assert(!service.snapshot(peer.now).busy());
    peer.text("<MU|1.0.0|1|65535,0,1,1,759,0,0,30,10,50,30,1035>");
    assert(service.request_write("MU:65535", "31", "30", peer.now).accepted());
    assert(peer.dispatch_write() == "<X|0.0.1|65535,31>");

    size_t heap = 47000;
    ControllerService limited([&] {
        return heap;
    });
    ControllerPeer limited_peer(limited);
    limited_peer.initialize();
    limited_peer.text(menu);
    assert(limited.snapshot(limited_peer.now).missing_items == 3);
    heap = 100000;
    limited_peer.text(menu);
    assert(!limited.snapshot(limited_peer.now).overflow);
    assert(limited.page("MU", 0, limited_peer.now).total == 3);

    // Under memory pressure the missing-ID list still stops at its original bound.
    heap = limits::MIN_MENU_HEAP_BYTES - 1;
    load_group(limited_peer, "MI", 513);
    const auto low = limited.page("MI", 0, limited_peer.now);
    assert(low.total == 0 && low.status.overflow && low.status.missing_items == 512);
    heap = 100000;
    load_group(limited_peer, "MI", 513);
    const auto restored = limited.page("MI", 0, limited_peer.now);
    assert(restored.total == 513 && !restored.status.overflow &&
           restored.status.missing_items == 0);
    std::cout << "PASS: public service validation, write states, fresh readback, actions, shared "
                 "menu capacity and memory recovery\n";
}
