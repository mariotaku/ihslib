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
 * Frames are recorded by the video channel itself and by the aggregator the application reports to.
 * The host must get one CFrameStatsListMsg a second either way, never one from each.
 */

#include <assert.h>
#include <stdio.h>

#include "session/session_pri.h"
#include "session/channels/ch_data.h"
#include "session/channels/video/ch_data_video.h"
#include "endianness.h"
#include "ihs_queue.h"
#include "protobuf/pb_utils.h"

#include "test_session.h"

/** Mirrors session.c — the queue item layout is private there. */
typedef struct IHS_QueueItem {
    IHS_SessionPacket packet;
    bool retransmit;
} QueuedPacket;

#define VIDEO_HEADER_SIZE 7

static IHS_StreamVideoSubmitResult OnSubmit(IHS_Session *session, IHS_Buffer *data, IHS_StreamVideoFrameFlag flags,
                                            void *context) {
    (void) session;
    (void) data;
    (void) flags;
    (void) context;
    return IHS_StreamVideoSubmitOK;
}

static const IHS_StreamVideoCallbacks videoCallbacks = {
        .submit = OnSubmit,
};

static IHS_Session *session = NULL;
static IHS_SessionChannel *channel = NULL;

/** Feed one frame that fits a single fragment. */
static void Feed(uint16_t frameId, uint8_t flags) {
    static uint16_t sequence = 0;
    IHS_Buffer body = IHS_BUFFER_INIT(VIDEO_HEADER_SIZE + 1, 4096);
    uint8_t data[VIDEO_HEADER_SIZE + 1] = {0};
    IHS_WriteUInt16LE(&data[0], sequence++);
    data[2] = flags | VideoFrameFlagSubFrameAdvance | VideoFrameFlagFrameFinish;
    IHS_BufferAppendMem(&body, data, sizeof(data));

    uint32_t now = IHS_SessionPacketTimestamp();
    IHS_SessionDataFrameHeader header = {.id = frameId, .timestamp = now, .sendTimestamp = now, .recvTimestamp = now};
    ((const IHS_SessionChannelDataClass *) channel->cls)->dataFrame(channel, &header, &body);
    IHS_BufferClear(&body, true);
}

/**
 * Send the report that is due once a second.
 * @param last The last message sent, if there was any. Free it after use
 * @return Number of frame statistics messages sent
 */
static size_t RunReport(CFrameStatsListMsg **last) {
    *last = NULL;
    IHS_SessionChannelVideoReportStats(channel);

    size_t count = 0;
    IHS_QueueItem *item;
    IHS_MutexLock(session->sendQueueMutex);
    while ((item = IHS_QueuePoll(session->sendQueue)) != NULL) {
        IHS_SessionPacket *packet = &((QueuedPacket *) item)->packet;
        if (packet->header.channelId == IHS_SessionChannelIdStats) {
            const uint8_t *payload = IHS_BufferPointer(&packet->body);
            assert(payload[0] == k_EStreamStatsFrameEvents);
            if (*last != NULL) {
                cframe_stats_list_msg__free_unpacked(*last, NULL);
            }
            *last = cframe_stats_list_msg__unpack(NULL, packet->body.size - 1, &payload[1]);
            assert(*last != NULL);
            count++;
        }
        IHS_SessionPacketClear(packet, true);
        IHS_QueueItemFree(item);
    }
    IHS_MutexUnlock(session->sendQueueMutex);
    return count;
}

static const CFrameStatAccumulatedValue *Stat(const CFrameStatsListMsg *message, EFrameAccumulatedStat type) {
    for (size_t i = 0; i < message->n_accumulated_stats; i++) {
        if (message->accumulated_stats[i]->stat_type == type) {
            return message->accumulated_stats[i];
        }
    }
    return NULL;
}

int main(void) {
    IHS_Init();
    session = IHS_TestSessionCreate();
    IHS_SessionSetVideoCallbacks(session, &videoCallbacks, NULL);
    CStartVideoDataMsg start = CSTART_VIDEO_DATA_MSG__INIT;
    start.channel = 3;
    PROTOBUF_C_SET_VALUE(start, codec, k_EStreamVideoCodecH264);
    PROTOBUF_C_SET_VALUE(start, width, 1280);
    PROTOBUF_C_SET_VALUE(start, height, 720);
    channel = IHS_SessionChannelDataVideoCreate(session, &start);
    assert(channel != NULL);

    CFrameStatsListMsg *message;

    // The application reports nothing: the channel sends what it saw.
    Feed(1, VideoFrameFlagKeyFrame);
    Feed(2, 0);
    assert(RunReport(&message) == 1);
    assert(message->latest_frame_id == 2);
    assert(Stat(message, k_EFrameStatClientDurationMS)->count == 2);
    assert(Stat(message, k_EFrameStatDecodeDurationMS) == NULL);
    cframe_stats_list_msg__free_unpacked(message, NULL);

    // The application reports: its message replaces the channel's.
    Feed(3, 0);
    uint32_t now = IHS_SessionPacketTimestamp();
    IHS_SessionReportVideoFrameStage(session, 3, IHS_VideoFrameStageDecodeBegin, now);
    IHS_SessionReportVideoFrameStage(session, 3, IHS_VideoFrameStageDecodeEnd, now + 65536 / 100);
    IHS_SessionReportVideoFrameComplete(session, 3, IHS_VideoFrameResultDisplayed);
    assert(RunReport(&message) == 1);
    assert(message->latest_frame_id == 3);
    assert(Stat(message, k_EFrameStatDecodeDurationMS)->count == 1);
    cframe_stats_list_msg__free_unpacked(message, NULL);

    // A frame the application has not displayed yet must not go out as displayed by the channel.
    Feed(4, 0);
    assert(RunReport(&message) == 0);

    channel->cls->stopped(channel);
    IHS_SessionChannelDestroy(channel);
    IHS_SessionDestroy(session);
    IHS_Quit();
    printf("stats report tests OK\n");
    return 0;
}
