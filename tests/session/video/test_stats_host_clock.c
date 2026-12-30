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
 * Host and client count time since they started, so their clocks differ by hours. The network time reported to the host
 * must not contain that. Everything here goes through the same functions as packets from the network.
 */

#include <assert.h>
#include <string.h>
#include <unistd.h>

#include "session/session_pri.h"
#include "session/channels/ch_data.h"
#include "session/channels/video/ch_data_video.h"
#include "endianness.h"
#include "ihs_queue.h"
#include "protobuf/pb_utils.h"

#include "test_session.h"

#define MS(ms) IHS_SESSION_PACKET_TIMESTAMP_FROM_MILLIS(ms)
#define SECONDS(s) ((uint32_t) (s) * 65536u)
#define VIDEO_CHANNEL 3
#define VIDEO_HEADER_SIZE 7
#define FRAMES 5
/** How long each frame was on its way. Long, so that a busy computer running this doesn't matter. */
#define NETWORK_MS 200

/** Mirrors session.c — the queue item layout is private there. */
typedef struct IHS_QueueItem {
    IHS_SessionPacket packet;
    bool retransmit;
} QueuedPacket;

static atomic_int submitted;
static bool reportFrames;

static IHS_StreamVideoSubmitResult OnSubmit(IHS_Session *session, IHS_Buffer *data, IHS_StreamVideoFrameFlag flags,
                                            void *context) {
    (void) data;
    (void) flags;
    (void) context;
    int frame = atomic_load(&submitted) + 1;
    if (reportFrames) {
        IHS_SessionReportVideoFrameComplete(session, frame, IHS_VideoFrameResultDisplayed);
    }
    atomic_store(&submitted, frame);
    return IHS_StreamVideoSubmitOK;
}

static const IHS_StreamVideoCallbacks videoCallbacks = {
        .submit = OnSubmit,
};

static void HostSends(IHS_Session *session, IHS_SessionPacketType type, uint8_t channelId, uint16_t packetId,
                      uint32_t sendTimestamp, const uint8_t *data, size_t size) {
    IHS_SessionPacket packet = {.header = {
            .type = type,
            .hasCrc = true,
            .channelId = channelId,
            .packetId = packetId,
            .sendTimestamp = sendTimestamp,
    }};
    assert(IHS_SessionPacketBodyInitialize(&packet.body, true));
    assert(IHS_BufferAppendMem(&packet.body, data, size) == size);
    IHS_SessionPacketPopulateBuffer(&packet);
    IHS_BufferExtendSize(&packet.body);
    session->base.callbacks.received(&session->base, NULL, &packet.body);
    IHS_BufferClear(&packet.body, true);
}

/** The host sent the frame NETWORK_MS ago. */
static void HostSendsFrame(IHS_Session *session, uint16_t frame, uint32_t hostClock) {
    uint32_t sent = IHS_SessionPacketTimestamp() - MS(NETWORK_MS) + hostClock;
    uint8_t data[1 + IHS_SESSION_DATA_FRAME_HEADER_SIZE + VIDEO_HEADER_SIZE + 1] = {k_EStreamDataPacket};
    IHS_WriteUInt16LE(&data[1], frame);
    IHS_WriteUInt32LE(&data[3], sent);
    uint8_t *video = &data[1 + IHS_SESSION_DATA_FRAME_HEADER_SIZE];
    IHS_WriteUInt16LE(&video[0], frame);
    video[2] = VideoFrameFlagSubFrameAdvance | VideoFrameFlagFrameFinish | (frame == 1 ? VideoFrameFlagKeyFrame : 0);
    HostSends(session, IHS_SessionPacketTypeUnreliable, VIDEO_CHANNEL, frame, sent, data, sizeof(data));
    for (int waited = 0; atomic_load(&submitted) < frame; waited++) {
        assert(waited < 10000);
        usleep(1000);
    }
}

/** @return Average of the network time that was reported */
static float ReportedNetworkTime(IHS_Session *session) {
    // Frames are complete right after they were submitted, so let the channel finish that
    usleep(20000);
    IHS_SessionChannelVideoReportStats(IHS_SessionChannelFor(session, VIDEO_CHANNEL));
    float result = -1;
    IHS_QueueItem *item;
    IHS_MutexLock(session->sendQueueMutex);
    while ((item = IHS_QueuePoll(session->sendQueue)) != NULL) {
        IHS_SessionPacket *packet = &((QueuedPacket *) item)->packet;
        if (packet->header.channelId == IHS_SessionChannelIdStats) {
            CFrameStatsListMsg *message = cframe_stats_list_msg__unpack(NULL, packet->body.size - 1,
                                                                        IHS_BufferPointerAt(&packet->body, 1));
            assert(message != NULL);
            for (size_t i = 0; i < message->n_accumulated_stats; i++) {
                if (message->accumulated_stats[i]->stat_type == k_EFrameStatNetworkDurationMS) {
                    assert(message->accumulated_stats[i]->count == FRAMES);
                    result = message->accumulated_stats[i]->average;
                }
            }
            cframe_stats_list_msg__free_unpacked(message, NULL);
        }
        IHS_SessionPacketClear(packet, true);
        IHS_QueueItemFree(item);
    }
    IHS_MutexUnlock(session->sendQueueMutex);
    return result;
}

/**
 * @param hostClock The host's clock minus ours
 * @param handshake The host's clock is learned when it accepts the connection, or else from an ACK
 * @param appReports The application reports its frames, so its own statistics are sent
 */
static void TestNetworkTime(uint32_t hostClock, bool handshake, bool appReports) {
    IHS_Session *session = IHS_TestSessionCreate();
    atomic_store(&submitted, 0);
    reportFrames = appReports;
    IHS_SessionSetVideoCallbacks(session, &videoCallbacks, NULL);
    CStartVideoDataMsg start = CSTART_VIDEO_DATA_MSG__INIT;
    start.channel = VIDEO_CHANNEL;
    PROTOBUF_C_SET_VALUE(start, codec, k_EStreamVideoCodecH264);
    PROTOBUF_C_SET_VALUE(start, width, 1280);
    PROTOBUF_C_SET_VALUE(start, height, 720);
    IHS_SessionChannelAdd(session, IHS_SessionChannelDataVideoCreate(session, &start));

    // We sent a packet 4 ms ago, and the host answered 2 ms ago
    uint32_t now = IHS_SessionPacketTimestamp();
    uint8_t echoed[4];
    IHS_WriteUInt32LE(echoed, now - MS(4));
    if (handshake) {
        session->state.connectionState = IHS_SessionConnectionStateConnecting;
        HostSends(session, IHS_SessionPacketTypeConnectACK, IHS_SessionChannelIdDiscovery, 0, now - MS(2) + hostClock,
                  echoed, sizeof(echoed));
    } else {
        HostSends(session, IHS_SessionPacketTypeACK, IHS_SessionChannelIdControl, 0, now - MS(2) + hostClock,
                  echoed, sizeof(echoed));
    }
    for (uint16_t frame = 1; frame <= FRAMES; frame++) {
        HostSendsFrame(session, frame, hostClock);
    }
    float network = ReportedNetworkTime(session);
    assert(network > NETWORK_MS / 2 && network < NETWORK_MS + 5000);
    IHS_SessionInterrupt(session);
    IHS_SessionDestroy(session);
}

int main(void) {
    IHS_Init();
    const uint32_t hostClocks[] = {0, SECONDS(1000), -SECONDS(1000), SECONDS(32768)};
    for (size_t i = 0; i < sizeof(hostClocks) / sizeof(hostClocks[0]); i++) {
        TestNetworkTime(hostClocks[i], false, false);
        TestNetworkTime(hostClocks[i], true, false);
        TestNetworkTime(hostClocks[i], false, true);
    }
    IHS_Quit();
    return 0;
}
