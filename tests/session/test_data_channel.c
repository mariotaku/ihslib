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
 * The data channel's worker thread, driven through a real channel with a test consumer. It must stay close to
 * live after the consumer stalls and after a packet is lost, deliver large frames whole, and always stop when told to.
 */

#include <assert.h>
#include <string.h>
#include <unistd.h>

#include "ihs_thread.h"
#include "session/channels/ch_data.h"
#include "test_session.h"

#define FRAME_MS 20
#define WAIT_MS 10000

static IHS_Mutex *lock;
static IHS_Cond *released;
static bool hold;
static int delivered[128];
static int deliveredCount;
static size_t lastSize;

static void OnInit(IHS_SessionChannel *channel, const void *config) {
    (void) config;
    IHS_SessionChannelDataInit(channel, 256);
}

static bool OnStart(IHS_SessionChannel *channel) {
    (void) channel;
    return true;
}

static void OnStop(IHS_SessionChannel *channel) {
    (void) channel;
}

static void OnFrame(IHS_SessionChannel *channel, const IHS_SessionDataFrameHeader *header, IHS_Buffer *body) {
    (void) channel;
    assert(header != NULL);
    IHS_MutexLock(lock);
    lastSize = body->size;
    assert(deliveredCount < (int) (sizeof(delivered) / sizeof(delivered[0])));
    delivered[deliveredCount++] = header->id;
    while (hold) {
        IHS_CondWait(released, lock);
    }
    IHS_MutexUnlock(lock);
}

static const IHS_SessionChannelDataClass ChannelClass = {
        .base = {
                .init = OnInit,
                .deinit = IHS_SessionChannelDataDeinit,
                .received = IHS_SessionChannelDataReceived,
                .stopped = IHS_SessionChannelDataStopped,
                .instanceSize = sizeof(IHS_SessionChannelData),
        },
        .start = OnStart,
        .dataFrame = OnFrame,
        .stop = OnStop,
};

/* Every frame is two packets, FRAME_MS after the one before. */
static void SendFrame(IHS_SessionChannel *channel, uint16_t frame, bool complete) {
    for (int fragment = 0; fragment < (complete ? 2 : 1); fragment++) {
        IHS_SessionPacket packet;
        memset(&packet, 0, sizeof(packet));
        packet.header.type = fragment == 0 ? IHS_SessionPacketTypeUnreliable : IHS_SessionPacketTypeUnreliableFrag;
        packet.header.fragmentId = 1;
        packet.header.packetId = (uint16_t) (frame * 2 + fragment);
        packet.header.sendTimestamp = IHS_SESSION_PACKET_TIMESTAMP_FROM_MILLIS(60000 + frame * FRAME_MS);
        uint8_t data[1 + IHS_SESSION_DATA_FRAME_HEADER_SIZE] = {0};
        if (fragment == 0) {
            data[0] = k_EStreamDataPacket;
            data[1] = (uint8_t) frame;
            data[2] = (uint8_t) (frame >> 8);
        }
        IHS_BufferInit(&packet.body, sizeof(data), sizeof(data));
        IHS_BufferAppendMem(&packet.body, data, sizeof(data));
        IHS_SessionChannelReceivedPacket(channel, &packet);
        IHS_BufferClear(&packet.body, true);
    }
}

static void WaitForFrame(int frame) {
    for (int waited = 0; waited < WAIT_MS; waited++) {
        IHS_MutexLock(lock);
        bool found = deliveredCount > 0 && delivered[deliveredCount - 1] == frame;
        IHS_MutexUnlock(lock);
        if (found) {
            return;
        }
        usleep(1000);
    }
    assert(!"The channel stopped delivering frames");
}

static IHS_SessionChannel *Open(IHS_Session *session) {
    deliveredCount = 0;
    hold = false;
    return IHS_SessionChannelDataCreate(&ChannelClass, session, IHS_SessionChannelTypeDataAudio, 5, NULL);
}

static void Close(IHS_SessionChannel *channel) {
    IHS_SessionChannelStop(channel);
    IHS_SessionChannelDestroy(channel);
}

/* The consumer hangs on frame 0 while one second of complete frames arrives. It must skip to recent ones. */
static void SkipsBacklogAfterStall(IHS_Session *session) {
    IHS_SessionChannel *channel = Open(session);
    hold = true;
    SendFrame(channel, 0, true);
    WaitForFrame(0);
    for (uint16_t frame = 1; frame <= 50; frame++) {
        SendFrame(channel, frame, true);
    }
    IHS_MutexLock(lock);
    assert(deliveredCount == 1);
    hold = false;
    IHS_CondSignal(released);
    IHS_MutexUnlock(lock);
    WaitForFrame(50);

    /* Nothing more than 200 ms older than frame 50, and nothing missing after the skip. */
    assert(delivered[1] >= 50 - 200 / FRAME_MS);
    assert(deliveredCount == 1 + 50 - delivered[1] + 1);
    Close(channel);
}

/* Frame 1 never completes. The channel must give it up and go on without waiting for the window to fill. */
static void ResumesAfterLoss(IHS_Session *session) {
    IHS_SessionChannel *channel = Open(session);
    SendFrame(channel, 0, true);
    WaitForFrame(0);
    SendFrame(channel, 1, false);
    for (uint16_t frame = 2; frame <= 30; frame++) {
        SendFrame(channel, frame, true);
    }
    WaitForFrame(30);
    for (int i = 0; i < deliveredCount; i++) {
        assert(delivered[i] != 1);
    }
    Close(channel);
}

/* A keyframe can come as one piece, far larger than 1 MB. */
static void DeliversLargeFrame(IHS_Session *session) {
    enum { FRAGMENTS = 250, FRAGMENT_SIZE = 10000 };
    static uint8_t data[FRAGMENT_SIZE];
    data[0] = k_EStreamDataPacket;
    IHS_SessionChannel *channel = Open(session);
    for (int fragment = 0; fragment < FRAGMENTS; fragment++) {
        IHS_SessionPacket packet;
        memset(&packet, 0, sizeof(packet));
        packet.header.type = fragment == 0 ? IHS_SessionPacketTypeUnreliable : IHS_SessionPacketTypeUnreliableFrag;
        packet.header.fragmentId = (int16_t) (fragment == 0 ? FRAGMENTS - 1 : fragment - 1);
        packet.header.packetId = (uint16_t) fragment;
        packet.header.sendTimestamp = IHS_SESSION_PACKET_TIMESTAMP_FROM_MILLIS(60000);
        IHS_BufferInit(&packet.body, FRAGMENT_SIZE, FRAGMENT_SIZE);
        IHS_BufferAppendMem(&packet.body, data, FRAGMENT_SIZE);
        IHS_SessionChannelReceivedPacket(channel, &packet);
        IHS_BufferClear(&packet.body, true);
    }
    WaitForFrame(0);
    assert(lastSize == FRAGMENTS * FRAGMENT_SIZE - 1 - IHS_SESSION_DATA_FRAME_HEADER_SIZE);
    Close(channel);
}

/* Fragments of a frame leave one after the other, and the frame is MOVIE_MS after the one before. */
enum { MOVIE_PACKETS = 40, MOVIE_MS = 10 };

static void SendFragments(IHS_SessionChannel *channel, uint16_t frame, int start, int end) {
    for (int fragment = start; fragment < end; fragment++) {
        IHS_SessionPacket packet;
        memset(&packet, 0, sizeof(packet));
        packet.header.type = fragment == 0 ? IHS_SessionPacketTypeUnreliable : IHS_SessionPacketTypeUnreliableFrag;
        packet.header.fragmentId = (int16_t) (fragment == 0 ? MOVIE_PACKETS - 1 : fragment - 1);
        packet.header.packetId = (uint16_t) (frame * MOVIE_PACKETS + fragment);
        packet.header.sendTimestamp = IHS_SESSION_PACKET_TIMESTAMP_FROM_MILLIS(60000 + frame * MOVIE_MS) + fragment;
        uint8_t data[1 + IHS_SESSION_DATA_FRAME_HEADER_SIZE] = {k_EStreamDataPacket, (uint8_t) frame,
                                                                (uint8_t) (frame >> 8)};
        IHS_BufferInit(&packet.body, sizeof(data), sizeof(data));
        IHS_BufferAppendMem(&packet.body, data, sizeof(data));
        IHS_SessionChannelReceivedPacket(channel, &packet);
        IHS_BufferClear(&packet.body, true);
    }
}

static void SendMovieFrame(IHS_SessionChannel *channel, uint16_t frame, int lostFragment) {
    if (lostFragment < 0) {
        SendFragments(channel, frame, 0, MOVIE_PACKETS);
        return;
    }
    SendFragments(channel, frame, 0, lostFragment);
    SendFragments(channel, frame, lostFragment + 1, MOVIE_PACKETS);
}

/* A lost packet holds up the window until it is full, and around then another one goes missing. */
static void ResumesAfterFullWindow(IHS_Session *session) {
    for (int lost = MOVIE_PACKETS - 1; lost > 0; lost--) {
        IHS_SessionChannel *channel = Open(session);
        SendMovieFrame(channel, 0, -1);
        WaitForFrame(0);
        SendMovieFrame(channel, 1, 20);
        for (uint16_t frame = 2; frame < 10; frame++) {
            /* The window holds 256 packets, so it is full somewhere in frame 7. */
            SendMovieFrame(channel, frame, frame == 7 ? lost : -1);
        }
        WaitForFrame(9);
        Close(channel);
    }
}

/* More packets in a row are lost than the window holds, up to almost all the ids there are. */
static void ResumesAfterLongGap(IHS_Session *session) {
    static const uint16_t frames[] = {8, 100, 410, 800, 900, 1600};
    for (size_t i = 0; i < sizeof(frames) / sizeof(frames[0]); i++) {
        IHS_SessionChannel *channel = Open(session);
        SendMovieFrame(channel, 0, -1);
        WaitForFrame(0);
        SendMovieFrame(channel, frames[i], -1);
        WaitForFrame(frames[i]);
        Close(channel);
    }
}

/* A packet that was on its way for long comes in the middle of a frame. It must not cost that frame. */
static void IgnoresLatePackets(IHS_Session *session) {
    IHS_SessionChannel *channel = Open(session);
    SendMovieFrame(channel, 100, -1);
    WaitForFrame(100);
    for (uint16_t frame = 101; frame <= 110; frame++) {
        SendFragments(channel, frame, 0, MOVIE_PACKETS / 2);
        SendMovieFrame(channel, 50, -1);
        SendFragments(channel, frame, MOVIE_PACKETS / 2, MOVIE_PACKETS);
        WaitForFrame(frame);
    }
    assert(deliveredCount == 11);
    Close(channel);
}

/* Stop at a slightly different moment each time, so some land just before the worker starts to wait. */
static void StopsAtAnyMoment(IHS_Session *session) {
    for (int i = 0; i < 2000; i++) {
        IHS_SessionChannel *channel = Open(session);
        for (volatile int spin = 0; spin < i % 400 * 50; spin++) {}
        Close(channel);
    }
}

int main(void) {
    /* A worker that misses the stop hangs in Close; let the alarm end the test then. */
    alarm(60);
    IHS_Init();
    lock = IHS_MutexCreate();
    released = IHS_CondCreate();
    IHS_Session *session = IHS_TestSessionCreate();
    SkipsBacklogAfterStall(session);
    ResumesAfterLoss(session);
    ResumesAfterFullWindow(session);
    ResumesAfterLongGap(session);
    IgnoresLatePackets(session);
    DeliversLargeFrame(session);
    StopsAtAnyMoment(session);
    IHS_SessionDestroy(session);
    IHS_CondDestroy(released);
    IHS_MutexDestroy(lock);
    IHS_Quit();
    return 0;
}
