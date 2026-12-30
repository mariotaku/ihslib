/*
 *  _____  _   _  _____  _  _  _
 * |_   _|| | | |/  ___|| |(_)| |     Steam
 *   | |  | |_| |\ `--. | | _ | |__     In-Home
 *   | |  |  _  | `--. \| || || '_ \      Streaming
 *  _| |_ | | | |/\__/ /| || || |_) |       Library
 *  \___/ \_| |_/\____/ |_||_||_.__/
 *
 * Copyright (c) 2026 Mariotaku <https://github.com/mariotaku>.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

/**
 * Which packets are sent again, depending on what the host acknowledges. Steam sends one ACK for all packets that
 * arrived together, with the id of the last one, and never names the others. Until then, a packet is sent again.
 */

#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "ihs_buffer.h"
#include "ihs_thread.h"
#include "ihs_timer.h"
#include "session/retransmission.h"
#include "session/session_pri.h"

#include "test_session.h"

#define CONTROL IHS_SessionChannelIdControl
#define STATS IHS_SessionChannelIdStats

/** Mirrors the definition in session.c; IHS_QueueItem is deliberately owner-defined. */
typedef struct IHS_QueueItem {
    IHS_SessionPacket packet;
    bool retransmit;
} QueuedPacket;

static IHS_Session *session;

/** What the send worker does once a packet has left. */
static bool Sent(IHS_SessionChannelId channelId, uint16_t packetId, uint8_t retransmitCount) {
    IHS_SessionPacket packet = {.header = {
            .type = IHS_SessionPacketTypeReliable,
            .hasCrc = true,
            .channelId = channelId,
            .packetId = packetId,
            .retransmitCount = retransmitCount,
    }};
    assert(IHS_SessionPacketBodyInitialize(&packet.body, true));
    assert(IHS_BufferAppendMem(&packet.body, (const uint8_t *) "test", 4) == 4);
    bool queued = IHS_RetransmissionQueue(&session->retransmission, &packet);
    IHS_SessionPacketClear(&packet, true);
    return queued;
}

/** A packet from the host, through the same function as one from the network. */
static void HostSends(IHS_SessionPacketType type, IHS_SessionChannelId channelId, uint16_t packetId,
                      const uint8_t *body, size_t bodyLen) {
    IHS_SessionPacket packet = {.header = {
            .type = type,
            .hasCrc = true,
            .channelId = channelId,
            .packetId = packetId,
    }};
    assert(IHS_SessionPacketBodyInitialize(&packet.body, true));
    assert(IHS_BufferAppendMem(&packet.body, body, bodyLen) == bodyLen);
    IHS_SessionPacketPopulateBuffer(&packet);
    IHS_BufferExtendSize(&packet.body);
    session->base.callbacks.received(&session->base, NULL, &packet.body);
    IHS_BufferClear(&packet.body, true);
}

static void HostAcknowledges(IHS_SessionChannelId channelId, uint16_t packetId) {
    HostSends(IHS_SessionPacketTypeACK, channelId, packetId, (const uint8_t[4]) {0}, 4);
}

/** What the send worker has to send. The retransmitted packets are only counted and listed. */
typedef struct Outgoing {
    int count;
    uint16_t ids[512];
    uint8_t retransmitCount;
    int disconnects;
} Outgoing;

/** Run the timers, and take everything off the send queue the way the send worker does. */
static void Run(Outgoing *outgoing) {
    IHS_TimerRunPending(session->base.timers);
    QueuedPacket *item;
    while ((item = IHS_QueuePoll(session->sendQueue)) != NULL) {
        if (item->packet.header.type == IHS_SessionPacketTypeDisconnect) {
            outgoing->disconnects++;
        } else {
            assert(item->packet.header.type == IHS_SessionPacketTypeReliable);
            assert(item->packet.header.retransmitCount > 0);
            assert(item->packet.body.size == 4);
            assert(memcmp(IHS_BufferPointer(&item->packet.body), "test", 4) == 0);
            assert(item->packet.body.suffix == 4);
            // Writes the header and CRC around the body, as sending does
            IHS_SessionPacketPopulateBuffer(&item->packet);
            assert(outgoing->count < 512);
            outgoing->ids[outgoing->count++] = item->packet.header.packetId;
            outgoing->retransmitCount = item->packet.header.retransmitCount;
            if (item->retransmit) {
                IHS_RetransmissionQueue(&session->retransmission, &item->packet);
            }
        }
        IHS_SessionPacketClear(&item->packet, true);
        IHS_QueueItemFree(item);
    }
}

/** Keep running for some time, and count what is sent. */
static void RunFor(uint64_t millis, Outgoing *outgoing) {
    uint64_t end = IHS_TimerNow() + millis;
    do {
        usleep(5000);
        Run(outgoing);
    } while (IHS_TimerNow() < end);
}

/** Longer than the longest wait between two tries, so every packet which may be sent again is due. */
static void RunAllDue(Outgoing *outgoing) {
    usleep(70000);
    memset(outgoing, 0, sizeof(Outgoing));
    Run(outgoing);
}

/** List the packets which are sent again. */
static const char *SentAgain(void) {
    static char list[256];
    list[0] = '\0';
    Outgoing outgoing;
    RunAllDue(&outgoing);
    for (int i = 0; i < outgoing.count; i++) {
        size_t length = strlen(list);
        snprintf(list + length, sizeof(list) - length, "%s%u", length ? " " : "", outgoing.ids[i]);
    }
    return list;
}

#define ASSERT_SENT_AGAIN(expected) do { \
    const char *actual = SentAgain(); \
    if (strcmp(actual, expected) != 0) { \
        fprintf(stderr, "%s: sent \"%s\" again, expected \"%s\"\n", __func__, actual, expected); \
        assert(false); \
    } \
} while (0)

static void Begin(void) {
    session = IHS_TestSessionCreate();
    assert(session != NULL);
}

static void End(void) {
    IHS_SessionDestroy(session);
    session = NULL;
}

static void TestNoAnswer(void) {
    Begin();
    assert(Sent(CONTROL, 0, 0));
    assert(Sent(CONTROL, 1, 0));
    ASSERT_SENT_AGAIN("0 1");
    ASSERT_SENT_AGAIN("0 1");
    End();
}

/** A button press and its release: they arrive together, and Steam acknowledges the release only. */
static void TestOneAckForTwoPackets(void) {
    Begin();
    Sent(CONTROL, 24, 0);
    Sent(CONTROL, 25, 0);
    HostAcknowledges(CONTROL, 25);
    ASSERT_SENT_AGAIN("");
    End();
}

static void TestLaterPacketsStay(void) {
    Begin();
    for (uint16_t id = 5; id < 10; id++) {
        Sent(CONTROL, id, 0);
    }
    HostAcknowledges(CONTROL, 7);
    ASSERT_SENT_AGAIN("8 9");
    End();
}

static void TestOtherChannelStays(void) {
    Begin();
    Sent(CONTROL, 1, 0);
    Sent(STATS, 1, 0);
    HostAcknowledges(STATS, 2);
    ASSERT_SENT_AGAIN("1");
    End();
}

/** On a fast network, the ACK comes before the send worker gets to queue the packet. */
static void TestAckBeforeQueue(void) {
    Begin();
    HostAcknowledges(CONTROL, 3);
    assert(!Sent(CONTROL, 2, 0));
    assert(!Sent(CONTROL, 3, 0));
    assert(Sent(CONTROL, 4, 0));
    ASSERT_SENT_AGAIN("4");
    End();
}

/** The same, while a packet is on its way through the send queue for the second time. */
static void TestAckBetweenTwoSends(void) {
    Begin();
    Sent(CONTROL, 8, 0);
    ASSERT_SENT_AGAIN("8");
    HostAcknowledges(CONTROL, 9);
    assert(!Sent(CONTROL, 8, 1));
    ASSERT_SENT_AGAIN("");
    End();
}

static void TestLateAck(void) {
    Begin();
    HostAcknowledges(CONTROL, 20);
    HostAcknowledges(CONTROL, 15);
    assert(!Sent(CONTROL, 18, 0));
    Sent(CONTROL, 21, 0);
    ASSERT_SENT_AGAIN("21");
    End();
}

static void TestIdsWrapAround(void) {
    Begin();
    Sent(CONTROL, 65534, 0);
    Sent(CONTROL, 65535, 0);
    Sent(CONTROL, 0, 0);
    Sent(CONTROL, 1, 0);
    HostAcknowledges(CONTROL, 0);
    ASSERT_SENT_AGAIN("1");
    assert(Sent(CONTROL, 2, 0));
    ASSERT_SENT_AGAIN("1 2");
    End();
}

/** The host has 10, 12, 14 and 21, so 11 is the first one missing. The header names the packet after the gap. */
static void TestMissingPackets(void) {
    Begin();
    for (uint16_t id = 10; id < 23; id++) {
        Sent(CONTROL, id, 0);
    }
    static const uint8_t body[] = {0, 0, 0, 0, 10, 0, 1 << 0 | 1 << 2, 1 << 1};
    HostSends(IHS_SessionPacketTypeNACK, CONTROL, 12, body, sizeof(body));
    ASSERT_SENT_AGAIN("11 13 15 16 17 18 19 20 22");
    End();
}

/** Too short to say what the host has, so nothing may be taken off the queue. */
static void TestShortNack(void) {
    Begin();
    Sent(CONTROL, 1, 0);
    Sent(CONTROL, 2, 0);
    HostSends(IHS_SessionPacketTypeNACK, CONTROL, 2, (const uint8_t[5]) {0}, 5);
    ASSERT_SENT_AGAIN("1 2");
    End();
}

/** Much longer than the 20 tries, 10 ms apart, after which packets used to be given up. */
static void TestNeverGivesUp(void) {
    Begin();
    Sent(CONTROL, 1, 0);
    Outgoing outgoing = {0};
    RunFor(500, &outgoing);
    assert(outgoing.count > 0);
    ASSERT_SENT_AGAIN("1");
    HostAcknowledges(CONTROL, 1);
    ASSERT_SENT_AGAIN("");
    End();
}

static void TestTriesGetRarer(void) {
    Begin();
    Sent(CONTROL, 1, 0);
    Outgoing outgoing = {0};
    RunFor(300, &outgoing);
    assert(outgoing.count > 0);
    assert(outgoing.count <= 8);
    End();
}

/** The count is a byte on the wire. */
static void TestRetransmitCountStays(void) {
    Begin();
    Sent(CONTROL, 1, 254);
    Outgoing outgoing;
    for (int i = 0; i < 2; i++) {
        RunAllDue(&outgoing);
        assert(outgoing.count == 1);
        assert(outgoing.retransmitCount == 255);
    }
    End();
}

/** A long outage: only the oldest packets are sent again, the next ones when those have arrived. */
static void TestOldestFirst(void) {
    Begin();
    for (uint16_t id = 0; id < 300; id++) {
        Sent(CONTROL, id, 0);
    }
    Outgoing outgoing;
    RunAllDue(&outgoing);
    assert(outgoing.count == 128);
    for (int i = 0; i < outgoing.count; i++) {
        assert(outgoing.ids[i] == i);
    }
    HostAcknowledges(CONTROL, 63);
    RunAllDue(&outgoing);
    assert(outgoing.count == 128);
    for (int i = 0; i < outgoing.count; i++) {
        assert(outgoing.ids[i] == 64 + i);
    }
    End();
}

static void TestDestroyWithPending(void) {
    Begin();
    for (uint16_t id = 0; id < 300; id++) {
        Sent(CONTROL, id, 0);
    }
    // Some copies are still in the send queue
    usleep(20000);
    IHS_TimerRunPending(session->base.timers);
    End();
}

/** As if nothing had been confirmed for this long. */
static void Wait(uint64_t millis) {
    session->retransmission.waitingSince -= millis;
}

static void TestDisconnectsWithoutAnswer(void) {
    Begin();
    Sent(CONTROL, 1, 0);
    Wait(15001);
    Outgoing outgoing = {0};
    // The disconnect is a timer task of its own, so it takes another round
    RunFor(100, &outgoing);
    assert(outgoing.disconnects > 0);
    assert(outgoing.count == 0);
    // Nothing is sent again after that
    assert(!Sent(CONTROL, 2, 0));
    RunAllDue(&outgoing);
    assert(outgoing.count == 0);
    End();
}

static void TestProgressKeepsConnection(void) {
    Begin();
    Sent(CONTROL, 1, 0);
    Sent(CONTROL, 2, 0);
    Wait(16000);
    HostAcknowledges(CONTROL, 1);
    Outgoing outgoing = {0};
    RunFor(100, &outgoing);
    assert(outgoing.disconnects == 0);
    assert(outgoing.count > 0);
    // The time without any answer starts over with the next packet, too
    HostAcknowledges(CONTROL, 2);
    Wait(16000);
    Sent(CONTROL, 3, 0);
    memset(&outgoing, 0, sizeof(outgoing));
    RunFor(100, &outgoing);
    assert(outgoing.disconnects == 0);
    assert(outgoing.count > 0);
    End();
}

#define PACKETS 2000

static atomic_int newest;

static void SendAll(void *context) {
    (void) context;
    for (int id = 1; id <= PACKETS; id++) {
        atomic_store(&newest, id);
        Sent(CONTROL, (uint16_t) id, 0);
    }
}

/** ACKs and timers run on another thread than the send worker. This is mainly for the sanitizers. */
static void TestAckWhileSending(void) {
    Begin();
    atomic_store(&newest, 0);
    IHS_Thread *sender = IHS_ThreadCreate(SendAll, "sender", NULL);
    int id;
    do {
        id = atomic_load(&newest);
        if (id > 0) {
            HostAcknowledges(CONTROL, (uint16_t) id);
        }
        IHS_TimerRunPending(session->base.timers);
    } while (id < PACKETS);
    IHS_ThreadJoin(sender);
    // On a slow machine, some may have been sent again before their ACK
    SentAgain();
    ASSERT_SENT_AGAIN("");
    End();
}

int main(void) {
    IHS_Init();
    TestNoAnswer();
    TestOneAckForTwoPackets();
    TestLaterPacketsStay();
    TestOtherChannelStays();
    TestAckBeforeQueue();
    TestAckBetweenTwoSends();
    TestLateAck();
    TestIdsWrapAround();
    TestMissingPackets();
    TestShortNack();
    TestNeverGivesUp();
    TestTriesGetRarer();
    TestRetransmitCountStays();
    TestOldestFirst();
    TestDestroyWithPending();
    TestDisconnectsWithoutAnswer();
    TestProgressKeepsConnection();
    TestAckWhileSending();
    IHS_Quit();
    return 0;
}
