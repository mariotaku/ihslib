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
/**
 * The ACKs of the control channel. Steam takes one to cover every packet up to its id, and never sends those again, so
 * it must not name a packet behind a gap. Its body is the host's clock, from which the host tells the round trip time.
 */

#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "ihs_buffer.h"
#include "ihs_timer.h"
#include "ihs_queue.h"
#include "endianness.h"
#include "session/frame.h"
#include "session/session_pri.h"
#include "protobuf/remoteplay.pb-c.h"

#include "test_session.h"

/** Mirrors the definition in session.c; IHS_QueueItem is deliberately owner-defined. */
typedef struct IHS_QueueItem {
    IHS_SessionPacket packet;
    bool retransmit;
} QueuedPacket;

/** What the client sent since the last look. */
typedef struct Sent {
    int acks;
    uint16_t id;
    uint32_t timestamp;
    int disconnects;
} Sent;

static IHS_Session *session;

/** Messages the channel has handled. */
static uint32_t handled;

static void OnActivity(IHS_Session *s, const IHS_SessionActivityInfo *info, void *context) {
    (void) s;
    (void) context;
    // Each message names its number, so they must come once each, in order
    assert(info->appId == handled);
    handled++;
}

static const IHS_StreamSessionCallbacks callbacks = {
        .activity = OnActivity,
};

static void HostSendsPacket(IHS_SessionPacketType type, uint16_t packetId, int16_t fragmentId, uint32_t sendTimestamp,
                            const uint8_t *data, size_t size) {
    IHS_SessionPacket packet = {.header = {
            .type = type,
            .hasCrc = true,
            .channelId = IHS_SessionChannelIdControl,
            .packetId = packetId,
            .fragmentId = fragmentId,
            .sendTimestamp = sendTimestamp,
    }};
    assert(IHS_SessionPacketBodyInitialize(&packet.body, true));
    assert(IHS_BufferAppendMem(&packet.body, data, size) == size);
    IHS_SessionPacketPopulateBuffer(&packet);
    IHS_BufferExtendSize(&packet.body);
    session->base.callbacks.received(&session->base, NULL, &packet.body);
    IHS_BufferClear(&packet.body, true);
}

/**
 * The host's packet with its message number `index`, through the same function as one from the network. The number is
 * also the encryption sequence, which the channel checks.
 */
static void HostSendsAt(uint16_t packetId, uint32_t index, uint32_t sendTimestamp) {
    CSetActivityMsg message = CSET_ACTIVITY_MSG__INIT;
    message.has_appid = 1;
    message.appid = index;
    uint8_t plain[64], cipher[129] = {k_EStreamControlSetActivity};
    size_t plainLen = cset_activity_msg__pack(&message, plain), cipherLen = sizeof(cipher) - 1;
    assert(IHS_SessionFrameEncrypt(session, plain, plainLen, &cipher[1], &cipherLen, index) == 0);
    HostSendsPacket(IHS_SessionPacketTypeReliable, packetId, 0, sendTimestamp, cipher, cipherLen + 1);
}

/** The message number `index` of a stream starting with packet 0. */
static void HostSends(uint32_t index) {
    HostSendsAt((uint16_t) index, index, index);
}

static Sent Look(void) {
    Sent sent = {0};
    IHS_TimerRunPending(session->base.timers);
    QueuedPacket *item;
    while ((item = IHS_QueuePoll(session->sendQueue)) != NULL) {
        if (item->packet.header.type == IHS_SessionPacketTypeDisconnect) {
            sent.disconnects++;
        } else {
            assert(item->packet.header.type == IHS_SessionPacketTypeACK);
            assert(item->packet.header.channelId == IHS_SessionChannelIdControl);
            assert(item->packet.body.size == 4);
            assert(!item->retransmit);
            sent.acks++;
            sent.id = item->packet.header.packetId;
            IHS_ReadUInt32LE(IHS_BufferPointer(&item->packet.body), &sent.timestamp);
        }
        IHS_SessionPacketClear(&item->packet, true);
        IHS_QueueItemFree(item);
    }
    assert(sent.disconnects == 0);
    return sent;
}

#define ASSERT_ACK(expected) do { \
    Sent sent = Look(); \
    assert(sent.acks == 1); \
    assert(sent.id == (expected)); \
} while (0)

#define ASSERT_NO_ACK() assert(Look().acks == 0)

static void Begin(void) {
    session = IHS_TestSessionCreate();
    assert(session != NULL);
    IHS_SessionSetSessionCallbacks(session, &callbacks, NULL);
    handled = 0;
}

static void End(void) {
    IHS_SessionDestroy(session);
    session = NULL;
}

static void TestInOrder(void) {
    Begin();
    for (uint32_t i = 0; i < 3; i++) {
        HostSends(i);
        ASSERT_ACK(i);
    }
    assert(handled == 3);
    End();
}

static void TestGap(void) {
    Begin();
    HostSends(0);
    ASSERT_ACK(0);
    for (uint32_t i = 2; i < 5; i++) {
        HostSends(i);
        ASSERT_NO_ACK();
    }
    assert(handled == 1);
    HostSends(1);
    ASSERT_ACK(4);
    assert(handled == 5);
    End();
}

static void TestFirstPacketLost(void) {
    Begin();
    HostSends(1);
    ASSERT_NO_ACK();
    // A resend of it changes nothing, there is still nothing to acknowledge
    HostSends(1);
    HostSends(2);
    ASSERT_NO_ACK();
    assert(handled == 0);
    HostSends(0);
    ASSERT_ACK(2);
    assert(handled == 3);
    End();
}

/** The host sends a packet again when our ACK got lost, so it needs another one. */
static void TestDuplicate(void) {
    Begin();
    HostSends(0);
    ASSERT_ACK(0);
    HostSends(1);
    ASSERT_ACK(1);
    HostSends(1);
    ASSERT_ACK(1);
    HostSends(0);
    ASSERT_ACK(1);
    // Behind a gap, though, there is nothing new to say
    HostSends(3);
    ASSERT_NO_ACK();
    HostSends(3);
    ASSERT_NO_ACK();
    assert(handled == 2);
    End();
}

#define MANY 1500

/** More than the window holds. What doesn't fit isn't acknowledged, so the host sends it again. */
static void TestLongGap(uint32_t lost) {
    Begin();
    for (uint32_t i = 0; i < lost; i++) {
        HostSends(i);
        ASSERT_ACK(i);
    }
    for (uint32_t i = lost + 1; i < MANY; i++) {
        HostSends(i);
        ASSERT_NO_ACK();
    }
    assert(handled == lost);
    HostSends(lost);
    Sent sent = Look();
    assert(sent.acks == 1);
    assert(sent.id > lost && sent.id < MANY);
    assert(handled == sent.id + 1u);
    for (uint32_t i = sent.id + 1; i < MANY; i++) {
        HostSends(i);
        ASSERT_ACK(i);
    }
    assert(handled == MANY);
    End();
}

#define FRAGMENT_SIZE 1400

/** Nearly the largest message there is, and one of its packets comes last. */
static void TestLargeMessage(void) {
    Begin();
    const size_t nameLen = 1000000;
    CSetActivityMsg message = CSET_ACTIVITY_MSG__INIT;
    message.has_appid = 1;
    message.appid = 0;
    message.game_name = malloc(nameLen + 1);
    memset(message.game_name, 'a', nameLen);
    message.game_name[nameLen] = '\0';
    uint8_t *plain = malloc(cset_activity_msg__get_packed_size(&message));
    size_t plainLen = cset_activity_msg__pack(&message, plain), cipherLen = plainLen + 64;
    uint8_t *cipher = malloc(1 + cipherLen);
    cipher[0] = k_EStreamControlSetActivity;
    assert(IHS_SessionFrameEncrypt(session, plain, plainLen, &cipher[1], &cipherLen, 0) == 0);

    const size_t size = 1 + cipherLen;
    const int count = (int) ((size + FRAGMENT_SIZE - 1) / FRAGMENT_SIZE), lost = 300;
    assert(count > 700);
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < count; i++) {
            if ((i == lost) != (pass == 1)) continue;
            size_t offset = (size_t) i * FRAGMENT_SIZE;
            HostSendsPacket(i == 0 ? IHS_SessionPacketTypeReliable : IHS_SessionPacketTypeReliableFrag, i,
                            (int16_t) (i == 0 ? count - 1 : i - 1), i, &cipher[offset],
                            size - offset < FRAGMENT_SIZE ? size - offset : FRAGMENT_SIZE);
        }
        Sent sent = Look();
        // Each packet up to the gap has its own, though the message isn't complete yet
        assert(sent.acks == (pass == 0 ? lost : 1));
        assert(sent.id == (pass == 0 ? lost : count) - 1);
        assert(handled == (uint32_t) pass);
    }
    free(cipher);
    free(plain);
    free(message.game_name);
    End();
}

static void TestIdsWrapAround(void) {
    Begin();
    uint32_t i;
    for (i = 0; i < 65534; i++) {
        HostSends(i);
        ASSERT_ACK(i);
    }
    // 65534 is lost, and 65535, 0 and 1 arrive
    for (i = 65535; i < 65538; i++) {
        HostSends(i);
        ASSERT_NO_ACK();
    }
    HostSends(65534);
    ASSERT_ACK(1);
    assert(handled == 65538);
    // An old one from before the wrap
    HostSends(65535);
    ASSERT_ACK(1);
    HostSends(65538);
    ASSERT_ACK(2);
    End();
}

/** The host's newest send timestamp, plus the time we held it. Timestamps wrap around too. */
static void TestTimestamp(uint32_t base) {
    Begin();
    uint32_t before = IHS_SessionPacketTimestamp();
    HostSendsAt(0, 0, base);
    Sent sent = Look();
    assert(sent.acks == 1);
    assert(sent.timestamp - base <= IHS_SessionPacketTimestamp() - before);

    // Packet 1 is lost. The newest one is behind the gap, and then waits
    before = IHS_SessionPacketTimestamp();
    HostSendsAt(2, 2, base + 2000);
    usleep(50000);
    // Sending it again doesn't make it newer
    HostSendsAt(2, 2, base + 2000);
    HostSendsAt(1, 1, base + 1000);
    sent = Look();
    assert(sent.acks == 1 && sent.id == 2);
    uint32_t held = sent.timestamp - (base + 2000);
    assert(held >= IHS_SESSION_PACKET_TIMESTAMP_FROM_MILLIS(45));
    assert(held <= IHS_SessionPacketTimestamp() - before);
    End();
}

int main(void) {
    IHS_Init();
    TestInOrder();
    TestGap();
    TestFirstPacketLost();
    TestDuplicate();
    TestLongGap(0);
    TestLongGap(1);
    TestLargeMessage();
    TestIdsWrapAround();
    TestTimestamp(1000000);
    TestTimestamp(UINT32_MAX - 500);
    IHS_Quit();
    return 0;
}
