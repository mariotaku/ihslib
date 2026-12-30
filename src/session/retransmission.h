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

#pragma once

#include "ihs_thread.h"
#include "ihs_queue.h"
#include "ihs_timer.h"
#include "packet.h"

typedef struct IHS_Session IHS_Session;

/** The newest packet of a channel the host has acknowledged. */
typedef struct IHS_RetransmissionAcknowledged {
    bool valid;
    uint16_t packetId;
} IHS_RetransmissionAcknowledged;

typedef struct IHS_SessionRetransmission {
    IHS_Session *session;
    IHS_Mutex *lock;
    IHS_Queue *queue;
    /**
     * By channel id. A packet joins the queue only after it was sent, so its ACK may come before that and find nothing
     * to stop. This keeps such a packet from being sent again.
     */
    IHS_RetransmissionAcknowledged acknowledged[IHS_SessionChannelIdMax + 1];
    /** When the host last confirmed a packet, or the first of the waiting ones was queued. */
    uint64_t waitingSince;
    /** A timer task is sending the queued packets again. */
    bool running;
    /** The host confirmed nothing for too long, and the session is being disconnected. */
    bool gaveUp;
} IHS_SessionRetransmission;

void IHS_RetransmissionInit(IHS_SessionRetransmission *retransmission, IHS_Session *session);

void IHS_RetransmissionDeinit(IHS_SessionRetransmission *retransmission);

/**
 * Send a packet again and again until the host acknowledges it. Call it after the packet was sent. The queue keeps its
 * own copy, so the packet still belongs to the caller.
 * @return \p false if the packet won't be sent again
 */
bool IHS_RetransmissionQueue(IHS_SessionRetransmission *retransmission, IHS_SessionPacket *packet);

/**
 * The host has every packet of the channel up to this one. It sends one ACK for all packets that arrived together, and
 * never names the older ones.
 */
void IHS_RetransmissionAcknowledge(IHS_SessionRetransmission *retransmission, IHS_SessionChannelId channelId,
                                   uint16_t packetId);

/** The host has this packet, but one before it is missing. */
void IHS_RetransmissionCancel(IHS_SessionRetransmission *retransmission, IHS_SessionChannelId channelId,
                              uint16_t packetId);
