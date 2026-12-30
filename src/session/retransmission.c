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
#define RETRANSMISSION_ATTEMPTS 20

typedef struct IHS_QueueItem {
    IHS_SessionPacket packet;
    IHS_TimerTask *task;
    IHS_SessionRetransmission *retransmission;
} PendingRetransmission;

typedef struct RetransmissionQuery {
    IHS_SessionChannelId channelId;
    uint16_t packetId;
} RetransmissionQuery;

typedef struct StartedTask {
    const PendingRetransmission *item;
    IHS_TimerTask *task;
} StartedTask;

static void RetransmissionQueueItemDestroy(PendingRetransmission *item, void *context);

static uint64_t RetransmissionTimerRun(int runCount, void *context);

static void RetransmissionTimerEnd(void *context);

static bool RetransmissionIdenticalPredicate(PendingRetransmission *item, void *context);

static bool RetransmissionPacketPredicate(PendingRetransmission *item, void *context);

static bool RetransmissionUpToPredicate(PendingRetransmission *item, void *context);

static void StopEach(IHS_SessionRetransmission *retransmission, IHS_QueuePredicateFunction *predicate,
                     RetransmissionQuery *query);

static void AssignTask(PendingRetransmission *item, void *context);

static bool IsAcknowledged(const IHS_SessionRetransmission *retransmission, const IHS_SessionPacketHeader *header);

static inline bool IsUpTo(uint16_t packetId, uint16_t last);

void IHS_RetransmissionInit(IHS_SessionRetransmission *retransmission, IHS_Session *session) {
    retransmission->session = session;
    retransmission->lock = IHS_MutexCreate();
    retransmission->queue = IHS_QueueCreate(sizeof(PendingRetransmission));
    memset(retransmission->acknowledged, 0, sizeof(retransmission->acknowledged));
}

void IHS_RetransmissionDeinit(IHS_SessionRetransmission *retransmission) {
    IHS_MutexLock(retransmission->lock);
    // The timers must already be gone: IHS_TimerDestroy runs every task's end function, and
    // RetransmissionTimerEnd both unqueues and frees its item, so the queue is empty by now.
    // If it were not, RetransmissionQueueItemDestroy would stop the task, RetransmissionTimerEnd
    // would free the node, and IHS_QueueDestroy would free it a second time. Keep
    // IHS_TimerDestroy ahead of this call in IHS_SessionDestroy.
    assert(IHS_QueueIsEmpty(retransmission->queue));
    IHS_QueueDestroy(retransmission->queue, RetransmissionQueueItemDestroy, retransmission);
    IHS_MutexUnlock(retransmission->lock);
    IHS_MutexDestroy(retransmission->lock);
}

bool IHS_RetransmissionQueue(IHS_SessionRetransmission *retransmission, IHS_SessionPacket *packet) {
    assert(packet->body.data != NULL);
    assert(packet->body.offset == IHS_PACKET_HEADER_SIZE);
    // RetransmissionTimerRun already declines to re-queue at the limit, so this is a backstop for
    // a caller that queues an exhausted packet directly. It warns where the decision is made.
    if (packet->header.retransmitCount >= RETRANSMISSION_ATTEMPTS) {
        return false;
    }
    IHS_MutexLock(retransmission->lock);
    // The packet has been sent by now, so its ACK may have come already.
    if (IsAcknowledged(retransmission, &packet->header)) {
        IHS_MutexUnlock(retransmission->lock);
        return false;
    }
    PendingRetransmission *pending = IHS_QueueItemObtain(retransmission->queue);
    pending->packet = *packet;
    pending->task = NULL;
    pending->retransmission = retransmission;
    pending->packet.header.retransmitCount++;
    IHS_BufferTransferOwnership(&packet->body, &pending->packet.body);
    IHS_QueueAppend(retransmission->queue, pending);
    IHS_MutexUnlock(retransmission->lock);
    IHS_SessionLog(retransmission->session, IHS_LogLevelVerbose, "Retransmission",
                   "Queued Packet(channelId=%u, packetId=%u, fragmentId=%u), retransmitCount=%u",
                   packet->header.channelId, packet->header.packetId, packet->header.fragmentId,
                   packet->header.retransmitCount + 1);
    // Not with the lock held, because RetransmissionTimerEnd takes it with the timer's own lock held. The task may even
    // have ended and freed the item before we get to store it, so look the item up again.
    IHS_TimerTask *task = IHS_TimerTaskStart(retransmission->session->base.timers, RetransmissionTimerRun,
                                             RetransmissionTimerEnd, RETRANSMISSION_INTERVAL, pending);
    StartedTask started = {.item = pending, .task = task};
    IHS_MutexLock(retransmission->lock);
    IHS_QueueForEach(retransmission->queue, AssignTask, &started);
    IHS_MutexUnlock(retransmission->lock);
    return true;
}

void IHS_RetransmissionAcknowledge(IHS_SessionRetransmission *retransmission, IHS_SessionChannelId channelId,
                                   uint16_t packetId) {
    IHS_MutexLock(retransmission->lock);
    IHS_RetransmissionAcknowledged *acknowledged = &retransmission->acknowledged[channelId];
    if (!acknowledged->valid || !IsUpTo(packetId, acknowledged->packetId)) {
        acknowledged->valid = true;
        acknowledged->packetId = packetId;
    }
    IHS_MutexUnlock(retransmission->lock);
    RetransmissionQuery query = {.channelId = channelId, .packetId = packetId};
    StopEach(retransmission, RetransmissionUpToPredicate, &query);
}

void IHS_RetransmissionCancel(IHS_SessionRetransmission *retransmission, IHS_SessionChannelId channelId,
                              uint16_t packetId) {
    RetransmissionQuery query = {.channelId = channelId, .packetId = packetId};
    StopEach(retransmission, RetransmissionPacketPredicate, &query);
}

static void RetransmissionQueueItemDestroy(PendingRetransmission *item, void *context) {
    (void) context;
    IHS_TimerTask *task = item->task;
    item->task = NULL;
    if (task != NULL) {
        IHS_TimerTaskStopImmediate(task);
    }
}

static uint64_t RetransmissionTimerRun(int runCount, void *context) {
    (void) runCount;
    PendingRetransmission *pending = context;
    IHS_SessionRetransmission *retransmission = pending->retransmission;
    IHS_SessionPacket *packet = &pending->packet;
    IHS_MutexLock(retransmission->lock);
    // The ACK leaves an item alone while its task isn't known yet
    bool acknowledged = IsAcknowledged(retransmission, &packet->header);
    IHS_MutexUnlock(retransmission->lock);
    if (acknowledged) {
        return 0;
    }
    bool retransmit = packet->header.retransmitCount < RETRANSMISSION_ATTEMPTS;
    if (!retransmit) {
        // Twenty unacknowledged copies of one packet is not a lossy link, it is a packet the peer
        // never accepts. This is the last trace of a control message that never landed, and the
        // decision is made here — IHS_RetransmissionQueue is not even called once we stop asking
        // for a retransmit, so warning there would say nothing.
        IHS_SessionLog(retransmission->session, IHS_LogLevelWarn, "Retransmission",
                       "Giving up on Packet(channelId=%u, packetId=%u, fragmentId=%u) after %u attempts",
                       packet->header.channelId, packet->header.packetId, packet->header.fragmentId,
                       RETRANSMISSION_ATTEMPTS);
    }
    IHS_SessionQueuePacket(retransmission->session, packet, retransmit);
    assert(packet->body.data == NULL);
    return 0;
}

static void RetransmissionTimerEnd(void *context) {
    PendingRetransmission *pending = context;
    IHS_SessionRetransmission *retransmission = pending->retransmission;
    IHS_SessionLog(retransmission->session, IHS_LogLevelVerbose, "Retransmission",
                   "Timer ended for Packet(channelId=%u, packetId=%u, fragmentId=%u), retransmitCount=%u",
                   pending->packet.header.channelId, pending->packet.header.packetId, pending->packet.header.fragmentId,
                   pending->packet.header.retransmitCount);
    IHS_MutexLock(retransmission->lock);
    IHS_QueuePollBy(retransmission->queue, RetransmissionIdenticalPredicate, pending);
    IHS_MutexUnlock(retransmission->lock);
    IHS_SessionPacketClear(&pending->packet, true);
    IHS_QueueItemFree(pending);
}

static bool RetransmissionIdenticalPredicate(PendingRetransmission *item, void *context) {
    return item == context;
}

static bool RetransmissionPacketPredicate(PendingRetransmission *item, void *context) {
    const RetransmissionQuery *query = context;
    return item->task != NULL && item->packet.header.channelId == query->channelId &&
           item->packet.header.packetId == query->packetId;
}

static bool RetransmissionUpToPredicate(PendingRetransmission *item, void *context) {
    const RetransmissionQuery *query = context;
    return item->task != NULL && item->packet.header.channelId == query->channelId &&
           IsUpTo(item->packet.header.packetId, query->packetId);
}

static void StopEach(IHS_SessionRetransmission *retransmission, IHS_QueuePredicateFunction *predicate,
                     RetransmissionQuery *query) {
    for (;;) {
        IHS_MutexLock(retransmission->lock);
        PendingRetransmission *match = IHS_QueuePollBy(retransmission->queue, predicate, query);
        IHS_MutexUnlock(retransmission->lock);
        if (match == NULL) {
            return;
        }
        // Frees the item, see RetransmissionTimerEnd
        IHS_TimerTaskStopImmediate(match->task);
    }
}

static void AssignTask(PendingRetransmission *item, void *context) {
    const StartedTask *started = context;
    if (item == started->item) {
        item->task = started->task;
    }
}

static bool IsAcknowledged(const IHS_SessionRetransmission *retransmission, const IHS_SessionPacketHeader *header) {
    const IHS_RetransmissionAcknowledged *acknowledged = &retransmission->acknowledged[header->channelId];
    return acknowledged->valid && IsUpTo(header->packetId, acknowledged->packetId);
}

/** Packet ids wrap around, so only their distance tells which one is older. */
static inline bool IsUpTo(uint16_t packetId, uint16_t last) {
    return (int16_t) (packetId - last) <= 0;
}
