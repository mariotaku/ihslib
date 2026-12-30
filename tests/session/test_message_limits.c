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
 * The size limits of outgoing messages: what is larger than the initial buffer goes out whole, and what is larger than
 * the maximum is not sent at all, without leaving a gap in the packet ids or the encryption sequence.
 */

#include <assert.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include "session/window.h"
#include "session/frame.h"
#include "session/session_pri.h"
#include "session/channels/channel.h"
#include "session/channels/ch_stats.h"
#include "protobuf/discovery.pb-c.h"
#include "protobuf/remoteplay.pb-c.h"
#include "protobuf/pb_utils.h"
#include "ihs_buffer_ext.h"
#include "ihs_queue.h"

#include "test_session.h"

/** Mirrors the definition in session.c; IHS_QueueItem is deliberately owner-defined. */
typedef struct IHS_QueueItem {
    IHS_SessionPacket packet;
    bool retransmit;
} QueuedPacket;

/** Takes everything queued for sending, into a receiver's window if given, and returns how many packets there were */
static size_t ReceiveQueued(IHS_Session *session, IHS_SessionPacketsWindow *window, uint16_t *firstId,
                            uint16_t *lastId) {
    size_t count = 0;
    for (IHS_QueueItem *item = IHS_QueuePoll(session->sendQueue); item != NULL;
         item = IHS_QueuePoll(session->sendQueue)) {
        QueuedPacket *queued = (QueuedPacket *) item;
        if (count == 0 && firstId != NULL) {
            *firstId = queued->packet.header.packetId;
        }
        if (lastId != NULL) {
            *lastId = queued->packet.header.packetId;
        }
        if (window != NULL) {
            assert(IHS_SessionPacketsWindowAdd(window, &queued->packet));
        }
        IHS_SessionPacketClear(&queued->packet, true);
        IHS_QueueItemFree(item);
        count++;
    }
    return count;
}

static bool SendHIDMessage(IHS_Session *session, const uint8_t *data, size_t len) {
    CRemoteHIDMsg message = CREMOTE_HIDMSG__INIT;
    message.has_data = true;
    message.data.data = (uint8_t *) data;
    message.data.len = len;
    return IHS_SessionSendControlMessage(session, k_EStreamControlRemoteHID, (const ProtobufCMessage *) &message);
}

/** Reassembles and decrypts one control message, and checks it carries `data` */
static void AssertReceived(IHS_Session *session, IHS_SessionPacketsWindow *window, uint64_t sequence,
                           const uint8_t *data, size_t len) {
    IHS_SessionFrame frame;
    memset(&frame, 0, sizeof(frame));
    IHS_BufferInit(&frame.body, 64, 1024 * 1024);
    assert(IHS_SessionPacketsWindowPoll(window, &frame));
    assert(*IHS_BufferPointer(&frame.body) == k_EStreamControlRemoteHID);
    IHS_BufferOffsetBy(&frame.body, 1);

    IHS_Buffer plain = IHS_BUFFER_INIT(64, 1024 * 1024);
    assert(IHS_SessionFrameDecrypt(session, &frame.body, &plain, sequence, NULL) == IHS_SessionFrameDecryptOK);
    CRemoteHIDMsg *message = IHS_UNPACK_BUFFER(cremote_hidmsg__unpack, &plain);
    assert(message != NULL);
    assert(message->data.len == len);
    assert(memcmp(message->data.data, data, len) == 0);
    cremote_hidmsg__free_unpacked(message, NULL);

    IHS_BufferClear(&plain, true);
    IHS_BufferClear(&frame.body, true);
}

static uint8_t *Payload(size_t len) {
    uint8_t *data = malloc(len);
    for (size_t i = 0; i < len; i++) {
        data[i] = (uint8_t) (i * 31 + 7);
    }
    return data;
}

/** Larger than the 2048 bytes a frame starts with: fragmented, and whole on the other side */
static void TestControlFragmented(void) {
    IHS_Session *session = IHS_TestSessionCreate();
    IHS_SessionPacketsWindow *window = IHS_SessionPacketsWindowCreate(64);
    uint8_t *data = Payload(4000);

    assert(SendHIDMessage(session, data, 4000));
    assert(ReceiveQueued(session, window, NULL, NULL) > 1);
    AssertReceived(session, window, 0, data, 4000);

    free(data);
    IHS_SessionPacketsWindowDestroy(window);
    IHS_SessionDestroy(session);
}

/** A refused message uses up neither a packet id nor an encryption sequence */
static void TestControlTooLarge(void) {
    IHS_Session *session = IHS_TestSessionCreate();
    IHS_SessionPacketsWindow *window = IHS_SessionPacketsWindowCreate(64);
    uint8_t *data = Payload(1024 * 1024);
    uint16_t first, next;

    assert(SendHIDMessage(session, data, 16));
    assert(ReceiveQueued(session, window, &first, NULL) == 1);
    AssertReceived(session, window, 0, data, 16);

    assert(!SendHIDMessage(session, data, 1024 * 1024));
    assert(ReceiveQueued(session, NULL, NULL, NULL) == 0);

    assert(SendHIDMessage(session, data, 32));
    assert(ReceiveQueued(session, window, &next, NULL) == 1);
    assert(next == (uint16_t) (first + 1));
    AssertReceived(session, window, 1, data, 32);

    free(data);
    IHS_SessionPacketsWindowDestroy(window);
    IHS_SessionDestroy(session);
}

static void TestLargeStats(void) {
    IHS_Session *session = IHS_TestSessionCreate();
    uint8_t *data = Payload(4000);
    CRemoteHIDMsg message = CREMOTE_HIDMSG__INIT; // Any message will do
    message.has_data = true;
    message.data.data = data;
    message.data.len = 4000;
    size_t size = protobuf_c_message_get_packed_size((const ProtobufCMessage *) &message);

    assert(IHS_SessionChannelStatsSend(session->channels[IHS_SessionChannelIdStats], k_EStreamStatsFrameEvents,
                                       (const ProtobufCMessage *) &message, IHS_PACKET_ID_NEXT));
    QueuedPacket *queued = (QueuedPacket *) IHS_QueuePoll(session->sendQueue);
    assert(queued != NULL);
    assert(queued->packet.body.size == 1 + size);
    uint16_t id = queued->packet.header.packetId;
    assert(memcmp(IHS_BufferPointerAt(&queued->packet.body, 1 + size - 4000), data, 4000) == 0);
    IHS_SessionPacketClear(&queued->packet, true);
    IHS_QueueItemFree((IHS_QueueItem *) queued);
    assert(IHS_QueuePoll(session->sendQueue) == NULL);

    // One that can't be sent leaves no gap in the packet ids
    uint8_t *tooLarge = Payload(70000);
    message.data.data = tooLarge;
    message.data.len = 70000;
    assert(!IHS_SessionChannelStatsSend(session->channels[IHS_SessionChannelIdStats], k_EStreamStatsFrameEvents,
                                        (const ProtobufCMessage *) &message, IHS_PACKET_ID_NEXT));
    assert(ReceiveQueued(session, NULL, NULL, NULL) == 0);
    message.data.len = 16;
    uint16_t next;
    assert(IHS_SessionChannelStatsSend(session->channels[IHS_SessionChannelIdStats], k_EStreamStatsFrameEvents,
                                       (const ProtobufCMessage *) &message, IHS_PACKET_ID_NEXT));
    assert(ReceiveQueued(session, NULL, &next, NULL) == 1);
    assert(next == (uint16_t) (id + 1));

    free(tooLarge);
    free(data);
    IHS_SessionDestroy(session);
}

static void ReceivePingRequest(IHS_Session *session, uint32_t sizeRequested) {
    CDiscoveryPingRequest request = CDISCOVERY_PING_REQUEST__INIT;
    PROTOBUF_C_SET_VALUE(request, sequence, 1);
    PROTOBUF_C_SET_VALUE(request, packet_size_requested, sizeRequested);

    IHS_SessionPacket packet;
    memset(&packet, 0, sizeof(packet));
    packet.header.type = IHS_SessionPacketTypeUnconnected;
    IHS_BufferInit(&packet.body, 64, 64);
    IHS_BufferAppendUInt8(&packet.body, k_EStreamDiscoveryPingRequest);
    IHS_BufferAppendUInt32LE(&packet.body, cdiscovery_ping_request__get_packed_size(&request));
    IHS_BufferAppendMessage(&packet.body, (const ProtobufCMessage *) &request);
    IHS_SessionChannelReceivedPacket(session->channels[IHS_SessionChannelIdDiscovery], &packet);
    IHS_SessionPacketClear(&packet, true);
}

/** The ping response is padded to the size the host asks for, or not sent at all */
static void TestPingSize(void) {
    IHS_Session *session = IHS_TestSessionCreate();

    const uint32_t tooLarge[] = {65508, UINT32_MAX};
    for (size_t i = 0; i < sizeof(tooLarge) / sizeof(tooLarge[0]); i++) {
        ReceivePingRequest(session, tooLarge[i]);
        assert(IHS_QueuePoll(session->sendQueue) == NULL);
    }

    ReceivePingRequest(session, 9000);
    QueuedPacket *queued = (QueuedPacket *) IHS_QueuePoll(session->sendQueue);
    assert(queued != NULL);
    assert(IHS_PACKET_HEADER_SIZE + queued->packet.body.size == 9000);
    IHS_SessionPacketClear(&queued->packet, true);
    IHS_QueueItemFree((IHS_QueueItem *) queued);

    IHS_SessionDestroy(session);
}

int main(void) {
    IHS_Init();
    TestControlFragmented();
    TestControlTooLarge();
    TestLargeStats();
    TestPingSize();
    IHS_Quit();
    printf("message limit tests OK\n");
    return 0;
}
