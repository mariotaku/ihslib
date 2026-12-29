/*
 *  _____  _   _  _____  _  _  _
 * |_   _|| | | |/  ___|| |(_)| |     Steam
 *   | |  | |_| |\ `--. | | _ | |__     In-Home
 *   | |  |  _  | `--. \| || || '_ \      Streaming
 *  _| |_ | | | |/\__/ /| || || |_) |       Library
 *  \___/ \_| |_/\____/ |_||_||_.__/
 *
 * Copyright (c) 2022 Mariotaku <https://github.com/mariotaku>.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program. If not, see <http://www.gnu.org/licenses/>.
 *
 */

/*
 * The control channel's receive window, fed the way Steam feeds it on Wi-Fi: most packets come
 * again after we have polled them, and some arrive out of order. Each id must come out once, in
 * order, with its own payload.
 */

#include <assert.h>
#include <string.h>

#include "session/window.h"

#define CAPACITY 128
#define PACKETS 5000

static bool AddOfType(IHS_SessionPacketsWindow *window, IHS_SessionPacketType type, uint16_t id) {
    IHS_SessionPacket packet;
    memset(&packet, 0, sizeof(packet));
    packet.header.type = type;
    packet.header.packetId = id;
    IHS_BufferInit(&packet.body, 8, 8);
    IHS_BufferAppendMem(&packet.body, (const uint8_t *) &id, sizeof(id));
    bool ok = IHS_SessionPacketsWindowAdd(window, &packet);
    /* Ignored packets keep their body. */
    IHS_BufferClear(&packet.body, true);
    return ok;
}

static bool Add(IHS_SessionPacketsWindow *window, uint16_t id) {
    return AddOfType(window, IHS_SessionPacketTypeReliable, id);
}

/* Polls everything ready; checks it continues from *next and advances it. */
static void Drain(IHS_SessionPacketsWindow *window, uint16_t *next) {
    IHS_SessionFrame frame;
    IHS_BufferInit(&frame.body, 16, 1024);
    for (; IHS_SessionPacketsWindowPoll(window, &frame); IHS_SessionPacketsWindowReleaseFrame(&frame)) {
        uint16_t payload;
        assert(frame.body.size == sizeof(payload));
        memcpy(&payload, IHS_BufferPointer(&frame.body), sizeof(payload));
        assert(frame.header.packetId == *next);
        assert(payload == *next);
        (*next)++;
    }
    IHS_BufferClear(&frame.body, true);
}

/* Every packet comes twice, the second time after it was polled. */
static void ResendAfterPoll(void) {
    IHS_SessionPacketsWindow *window = IHS_SessionPacketsWindowCreate(CAPACITY);
    uint16_t next = 0;
    for (uint16_t id = 0; id < PACKETS; id++) {
        assert(Add(window, id));
        Drain(window, &next);
        assert(Add(window, id));
        if (id > 0) {
            assert(Add(window, (uint16_t) (id - 1)));
        }
        Drain(window, &next);
        assert(next == (uint16_t) (id + 1));
    }
    IHS_SessionPacketsWindowDestroy(window);
}

/* Pairs arrive swapped, and the early one comes again while the hole is open. */
static void OutOfOrder(void) {
    IHS_SessionPacketsWindow *window = IHS_SessionPacketsWindowCreate(CAPACITY);
    uint16_t next = 0;
    /* The first packet sets where the window starts. */
    assert(Add(window, 0));
    Drain(window, &next);
    for (uint16_t id = 1; id < PACKETS; id += 2) {
        assert(Add(window, (uint16_t) (id + 1)));
        assert(Add(window, (uint16_t) (id + 1)));
        /* The packet just before the hole, polled already. */
        assert(Add(window, (uint16_t) (id - 1)));
        Drain(window, &next);
        assert(next == id);
        assert(Add(window, id));
        Drain(window, &next);
        assert(next == (uint16_t) (id + 2));
        assert(Add(window, id));
        assert(Add(window, (uint16_t) (id + 1)));
        Drain(window, &next);
        assert(next == (uint16_t) (id + 2));
    }
    IHS_SessionPacketsWindowDestroy(window);
}

/* Every reliable packet matters, so one that is too far ahead must leave the window as it is. */
static void KeepsReliablePackets(void) {
    IHS_SessionPacketsWindow *window = IHS_SessionPacketsWindowCreate(CAPACITY);
    uint16_t next = 0;
    assert(Add(window, 0));
    Drain(window, &next);
    assert(Add(window, 2));
    assert(!Add(window, CAPACITY + 1));
    assert(Add(window, CAPACITY * 2));
    assert(Add(window, 40000));
    assert(IHS_SessionPacketsWindowSize(window) == 2);
    assert(Add(window, 1));
    Drain(window, &next);
    assert(next == 3);
    IHS_SessionPacketsWindowDestroy(window);
}

/* An unreliable packet that doesn't fit replaces the others, and the caller is told each time. */
static void ReplacesUnreliablePackets(void) {
    IHS_SessionPacketsWindow *window = IHS_SessionPacketsWindowCreate(CAPACITY);
    uint16_t next = 0;
    assert(AddOfType(window, IHS_SessionPacketTypeUnreliable, 0));
    Drain(window, &next);
    /* Packet 1 is missing. The last slot is never used. */
    for (uint16_t id = 2; id < CAPACITY; id++) {
        assert(AddOfType(window, IHS_SessionPacketTypeUnreliable, id));
        assert(IHS_SessionPacketsWindowSize(window) == id);
    }
    assert(!AddOfType(window, IHS_SessionPacketTypeUnreliable, CAPACITY));
    assert(IHS_SessionPacketsWindowSize(window) == 1);
    next = CAPACITY;
    Drain(window, &next);
    assert(next == CAPACITY + 1);

    assert(!AddOfType(window, IHS_SessionPacketTypeUnreliable, 30000));
    next = 30000;
    Drain(window, &next);
    assert(next == 30001);
    IHS_SessionPacketsWindowDestroy(window);
}

int main(void) {
    ResendAfterPoll();
    OutOfOrder();
    KeepsReliablePackets();
    ReplacesUnreliablePackets();
    return 0;
}
