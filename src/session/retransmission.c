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

#include "retransmission.h"
#include "session_pri.h"

#include <string.h>
#include <assert.h>

#define RETRANSMISSION_INTERVAL 10
/* Only the oldest packets are sent again. The host needs those first, and a long outage mustn't flood the network. */
#define RETRANSMISSION_WINDOW 128
/* Steam ends a connection after this long without anything from the peer */
#define RETRANSMISSION_TIMEOUT 15000

/*
 * Waits before the tries, the last one for all further ones. Steam waits 1.25 round trips, 62.5 ms at most, and never
 * gives up on a packet. It limits its bandwidth too, which we don't, so the wait grows here.
 */
static const uint64_t RetryWaits[] = {10, 20, 40, 60};

#define RETRY_WAITS (sizeof(RetryWaits) / sizeof(RetryWaits[0]))

typedef struct IHS_QueueItem {
    IHS_SessionPacket packet;
    uint64_t nextTry;
    uint32_t tries;
} PendingRetransmission;

typedef struct RetransmissionQuery {
    IHS_SessionChannelId channelId;
    uint16_t packetId;
} RetransmissionQuery;

typedef struct ResendPass {
    IHS_SessionRetransmission *retransmission;
    uint64_t now;
    int position;
} ResendPass;

static uint64_t RetransmissionTimerRun(int runCount, void *context);

static void ResendIfDue(PendingRetransmission *item, void *context);

static bool CopyPacket(const IHS_SessionPacket *from, IHS_SessionPacket *to);

static void PendingDestroy(PendingRetransmission *item, void *context);

static bool RetransmissionPacketPredicate(PendingRetransmission *item, void *context);

static bool RetransmissionUpToPredicate(PendingRetransmission *item, void *context);

static void Remove(IHS_SessionRetransmission *retransmission, IHS_QueuePredicateFunction *predicate,
                   RetransmissionQuery *query);

static bool IsAcknowledged(const IHS_SessionRetransmission *retransmission, const IHS_SessionPacketHeader *header);

static inline bool IsUpTo(uint16_t packetId, uint16_t last);

void IHS_RetransmissionInit(IHS_SessionRetransmission *retransmission, IHS_Session *session) {
    retransmission->session = session;
    retransmission->lock = IHS_MutexCreate();
    retransmission->queue = IHS_QueueCreate(sizeof(PendingRetransmission));
    memset(retransmission->acknowledged, 0, sizeof(retransmission->acknowledged));
    retransmission->waitingSince = 0;
    retransmission->running = false;
    retransmission->gaveUp = false;
}

void IHS_RetransmissionDeinit(IHS_SessionRetransmission *retransmission) {
    // The timers are gone by now, so nothing else looks at the queue
    IHS_QueueDestroy(retransmission->queue, PendingDestroy, retransmission);
    IHS_MutexDestroy(retransmission->lock);
}

bool IHS_RetransmissionQueue(IHS_SessionRetransmission *retransmission, IHS_SessionPacket *packet) {
    assert(packet->body.data != NULL);
    assert(packet->body.offset == IHS_PACKET_HEADER_SIZE);
    PendingRetransmission *pending = IHS_QueueItemObtain(retransmission->queue);
    if (!CopyPacket(packet, &pending->packet)) {
        IHS_QueueItemFree(pending);
        IHS_SessionLog(retransmission->session, IHS_LogLevelWarn, "Retransmission",
                       "No memory to keep Packet(channelId=%u, packetId=%u, fragmentId=%u)",
                       packet->header.channelId, packet->header.packetId, packet->header.fragmentId);
        return false;
    }
    IHS_MutexLock(retransmission->lock);
    // The packet has been sent by now, so its ACK may have come already.
    if (retransmission->gaveUp || IsAcknowledged(retransmission, &packet->header)) {
        IHS_MutexUnlock(retransmission->lock);
        IHS_SessionPacketClear(&pending->packet, true);
        IHS_QueueItemFree(pending);
        return false;
    }
    uint64_t now = IHS_TimerNow();
    if (IHS_QueueIsEmpty(retransmission->queue)) {
        retransmission->waitingSince = now;
    }
    pending->tries = 0;
    pending->nextTry = now + RetryWaits[0];
    IHS_QueueAppend(retransmission->queue, pending);
    bool start = !retransmission->running;
    retransmission->running = true;
    IHS_MutexUnlock(retransmission->lock);
    IHS_SessionLog(retransmission->session, IHS_LogLevelVerbose, "Retransmission",
                   "Queued Packet(channelId=%u, packetId=%u, fragmentId=%u)",
                   packet->header.channelId, packet->header.packetId, packet->header.fragmentId);
    // Not with the lock held, because the task takes it with the timer's own lock held
    if (start) {
        IHS_TimerTaskStart(retransmission->session->base.timers, RetransmissionTimerRun, NULL,
                           RETRANSMISSION_INTERVAL, retransmission);
    }
    return true;
}

void IHS_RetransmissionAcknowledge(IHS_SessionRetransmission *retransmission, IHS_SessionChannelId channelId,
                                   uint16_t packetId) {
    RetransmissionQuery query = {.channelId = channelId, .packetId = packetId};
    IHS_MutexLock(retransmission->lock);
    IHS_RetransmissionAcknowledged *acknowledged = &retransmission->acknowledged[channelId];
    if (!acknowledged->valid || !IsUpTo(packetId, acknowledged->packetId)) {
        acknowledged->valid = true;
        acknowledged->packetId = packetId;
    }
    Remove(retransmission, RetransmissionUpToPredicate, &query);
    IHS_MutexUnlock(retransmission->lock);
}

void IHS_RetransmissionCancel(IHS_SessionRetransmission *retransmission, IHS_SessionChannelId channelId,
                              uint16_t packetId) {
    RetransmissionQuery query = {.channelId = channelId, .packetId = packetId};
    IHS_MutexLock(retransmission->lock);
    Remove(retransmission, RetransmissionPacketPredicate, &query);
    IHS_MutexUnlock(retransmission->lock);
}

static uint64_t RetransmissionTimerRun(int runCount, void *context) {
    (void) runCount;
    IHS_SessionRetransmission *retransmission = context;
    IHS_MutexLock(retransmission->lock);
    if (retransmission->gaveUp || IHS_QueueIsEmpty(retransmission->queue)) {
        retransmission->running = false;
        IHS_MutexUnlock(retransmission->lock);
        return 0;
    }
    uint64_t now = IHS_TimerNow();
    if (now - retransmission->waitingSince > RETRANSMISSION_TIMEOUT) {
        retransmission->gaveUp = true;
        IHS_MutexUnlock(retransmission->lock);
        IHS_SessionLog(retransmission->session, IHS_LogLevelWarn, "Retransmission",
                       "Nothing acknowledged for %u ms, disconnecting", RETRANSMISSION_TIMEOUT);
        IHS_SessionDisconnect(retransmission->session);
        // End on the next run: a task that starts another one and ends in the same run can lose the new task
        return RETRANSMISSION_INTERVAL;
    }
    ResendPass pass = {.retransmission = retransmission, .now = now};
    IHS_QueueForEach(retransmission->queue, ResendIfDue, &pass);
    IHS_MutexUnlock(retransmission->lock);
    return RETRANSMISSION_INTERVAL;
}

static void ResendIfDue(PendingRetransmission *item, void *context) {
    ResendPass *pass = context;
    if (pass->position++ >= RETRANSMISSION_WINDOW || pass->now < item->nextTry) {
        return;
    }
    if (item->tries < UINT32_MAX) {
        item->tries++;
    }
    item->nextTry = pass->now + RetryWaits[item->tries < RETRY_WAITS ? item->tries : RETRY_WAITS - 1];
    if (item->packet.header.retransmitCount < UINT8_MAX) {
        item->packet.header.retransmitCount++;
    }
    IHS_Session *session = pass->retransmission->session;
    IHS_SessionPacket copy;
    if (!CopyPacket(&item->packet, &copy)) {
        IHS_SessionLog(session, IHS_LogLevelWarn, "Retransmission",
                       "No memory to send Packet(channelId=%u, packetId=%u, fragmentId=%u) again",
                       item->packet.header.channelId, item->packet.header.packetId, item->packet.header.fragmentId);
        return;
    }
    IHS_SessionQueuePacket(session, &copy, false);
}

/* Only as large as the packet needs: thousands of them may wait, and the original buffers are 2 KB each. */
static bool CopyPacket(const IHS_SessionPacket *from, IHS_SessionPacket *to) {
    size_t suffix = from->header.hasCrc ? 4 : 0;
    size_t capacity = IHS_PACKET_HEADER_SIZE + from->body.size + suffix;
    to->header = from->header;
    to->crc = from->crc;
    IHS_BufferInit(&to->body, capacity, capacity);
    if (!IHS_BufferEnsureCapacityExact(&to->body, capacity)) {
        return false;
    }
    memset(to->body.data, 0, capacity);
    memcpy(to->body.data + IHS_PACKET_HEADER_SIZE, from->body.data + from->body.offset, from->body.size);
    to->body.offset = IHS_PACKET_HEADER_SIZE;
    to->body.size = from->body.size;
    to->body.suffix = suffix;
    return true;
}

static void PendingDestroy(PendingRetransmission *item, void *context) {
    IHS_SessionRetransmission *retransmission = context;
    // Whatever leaves the queue is progress
    retransmission->waitingSince = IHS_TimerNow();
    IHS_SessionPacketClear(&item->packet, true);
}

static bool RetransmissionPacketPredicate(PendingRetransmission *item, void *context) {
    const RetransmissionQuery *query = context;
    return item->packet.header.channelId == query->channelId && item->packet.header.packetId == query->packetId;
}

static bool RetransmissionUpToPredicate(PendingRetransmission *item, void *context) {
    const RetransmissionQuery *query = context;
    return item->packet.header.channelId == query->channelId && IsUpTo(item->packet.header.packetId, query->packetId);
}

static void Remove(IHS_SessionRetransmission *retransmission, IHS_QueuePredicateFunction *predicate,
                   RetransmissionQuery *query) {
    IHS_QueuePollEach(retransmission->queue, predicate, query, PendingDestroy, retransmission);
}

static bool IsAcknowledged(const IHS_SessionRetransmission *retransmission, const IHS_SessionPacketHeader *header) {
    const IHS_RetransmissionAcknowledged *acknowledged = &retransmission->acknowledged[header->channelId];
    return acknowledged->valid && IsUpTo(header->packetId, acknowledged->packetId);
}

/** Packet ids wrap around, so only their distance tells which one is older. */
static inline bool IsUpTo(uint16_t packetId, uint16_t last) {
    return (int16_t) (packetId - last) <= 0;
}
