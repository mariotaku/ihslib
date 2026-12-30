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

#include <stdlib.h>
#include <memory.h>

#include "ihslib/session.h"
#include "ihslib/common.h"
#include "base.h"
#include "packet.h"
#include "crypto.h"

#include "session_pri.h"
#include "frame_stats.h"

#include "session/channels/channel.h"
#include "session/channels/ch_discovery.h"
#include "session/channels/ch_control.h"
#include "session/channels/ch_stats.h"

#include "hid/manager.h"

typedef struct IHS_QueueItem {
    IHS_SessionPacket packet;
    bool retransmit;
} QueuedPacket;

static void SessionRecvCallback(IHS_Base *base, const IHS_SocketAddress *address, IHS_Buffer *data);

static void OnNACK(IHS_Session *session, const IHS_SessionPacket *packet);

static void SessionInitialized(IHS_Base *base, void *context);

static void SessionFinalized(IHS_Base *base, void *context);

static void SessionSendWorker(void *context);

static QueuedPacket *QueuedPacketCreate(IHS_Session *session, IHS_SessionPacket *packet);

static void QueuedPacketDestroy(QueuedPacket *queued, void *unused);

static const IHS_BaseRunCallbacks SessionRunCallbacks = {
        .initialized = SessionInitialized,
        .finalized = SessionFinalized,
};

IHS_Session *IHS_SessionCreate(const IHS_ClientConfig *clientConfig, const IHS_SessionInfo *sessionInfo) {
    IHS_Session *session = calloc(1, sizeof(IHS_Session));
    IHS_BaseInit(&session->base, clientConfig, SessionRecvCallback, false);
    IHS_BaseSetRunCallbacks(&session->base, &SessionRunCallbacks, NULL);
    session->info = *sessionInfo;
    session->sendQueueMutex = IHS_MutexCreate();
    session->sendQueueCond = IHS_CondCreate();
    session->sendQueue = IHS_QueueCreate(sizeof(QueuedPacket));
    session->base.timers = IHS_TimerCreate();
    IHS_RetransmissionInit(&session->retransmission, session);
    session->hidManager = IHS_HIDManagerCreate();
    IHS_SessionInputMarksInit(&session->inputMarks);
    IHS_SessionHostClockInit(&session->hostClock);
    session->mouseMotion.lock = IHS_MutexCreate();
    session->frameStats = IHS_FrameStatsAggregatorCreate();

    // Default the negotiated-streaming flags to true; OnSetClientConfig will reflect the
    // server's actual answer once the SetStreamingClientConfig control message arrives.
    session->state.streamingInput = true;
    session->state.streamingAudio = true;
    session->state.streamingVideo = true;

    session->numChannels = 3;

    session->channels[IHS_SessionChannelIdDiscovery] = IHS_SessionChannelDiscoveryCreate(session);
    session->channels[IHS_SessionChannelIdControl] = IHS_SessionChannelControlCreate(session);
    session->channels[IHS_SessionChannelIdStats] = IHS_SessionChannelStatsCreate(session);
    char *ipStr = IHS_IPAddressToString(&sessionInfo->address.ip);
    IHS_SessionLog(session, IHS_LogLevelInfo, "Session", "Session created. IP address: %s", ipStr);
    free(ipStr);

    session->hidManager->session = session;
    return session;
}


bool IHS_SessionConnect(IHS_Session *session) {
    IHS_SessionLog(session, IHS_LogLevelInfo, "Session", "Starting session thread");
    // After worker ready, send connect packet
    return IHS_BaseStartWorker(&session->base, "IHSSession");
}

void IHS_SessionDisconnect(IHS_Session *session) {
    IHS_SessionChannel *discovery = IHS_SessionChannelFor(session, IHS_SessionChannelIdDiscovery);
    IHS_SessionChannelDiscoveryDisconnect(discovery);
}

void IHS_SessionThreadedJoin(IHS_Session *session) {
    IHS_BaseWaitWorker(&session->base);
}

void IHS_SessionDestroy(IHS_Session *session) {
    for (int i = 0; i < session->numChannels; ++i) {
        IHS_SessionChannelDestroy(session->channels[i]);
    }
    IHS_HIDManagerDestroy(session->hidManager);
    IHS_SessionInputMarksDeinit(&session->inputMarks);
    IHS_MutexDestroy(session->mouseMotion.lock);
    IHS_FrameStatsAggregatorDestroy(session->frameStats);
    IHS_TimerDestroy(session->base.timers);
    IHS_RetransmissionDeinit(&session->retransmission);
    IHS_CondDestroy(session->sendQueueCond);
    IHS_MutexDestroy(session->sendQueueMutex);
    IHS_QueueDestroy(session->sendQueue, QueuedPacketDestroy, NULL);
    IHS_SessionLog(session, IHS_LogLevelInfo, "Session", "Destroying session, bye!");
    IHS_BaseDestroy(&session->base);
    free(session);
}

/*
 * Private functions
 */

void IHS_SessionInterrupt(IHS_Session *session) {
    IHS_BaseInterruptWorker(&session->base);
    IHS_MutexLock(session->sendQueueMutex);
    IHS_CondSignal(session->sendQueueCond);
    IHS_MutexUnlock(session->sendQueueMutex);
    for (int i = session->numChannels - 1; i >= 0; --i) {
        IHS_SessionChannelStop(session->channels[i]);
    }
}

bool IHS_SessionSendPacket(IHS_Session *session, IHS_SessionPacket *packet) {
    const IHS_SessionInfo *config = &session->info;
    // Write header and CRC to the buffer
    IHS_SessionPacketPopulateBuffer(packet);
    // Shallow copied buffer - offset & suffix changes will be temporary
    IHS_Buffer serialized = packet->body;
    IHS_BufferExtendSize(&serialized);

    if (packet->header.retransmitCount > 0) {
        IHS_SessionLog(session, IHS_LogLevelVerbose, "Retransmission",
                       "Send Packet(channelId=%u, packetId=%u, fragmentId=%u), retransmitCount=%u",
                       packet->header.channelId, packet->header.packetId, packet->header.fragmentId,
                       packet->header.retransmitCount);
    }
    return IHS_BaseSend(&session->base, config->address, &serialized);
}

bool IHS_SessionQueuePacket(IHS_Session *session, IHS_SessionPacket *packet, bool retransmit) {
    assert(packet->body.offset == IHS_PACKET_HEADER_SIZE);
    // If the packet has CRC, require 4 bytes extra space at the end of body
    assert(!packet->header.hasCrc || packet->body.suffix == 4);
    IHS_MutexLock(session->sendQueueMutex);
    // Move buffer ownership from packet to QueuedPacket
    QueuedPacket *item = QueuedPacketCreate(session, packet);
    item->retransmit = retransmit;

    IHS_QueueAppend(session->sendQueue, item);

    IHS_CondSignal(session->sendQueueCond);
    IHS_MutexUnlock(session->sendQueueMutex);
    return true;
}

bool IHS_SessionSendControlMessage(IHS_Session *session, EStreamControlMessage type, const ProtobufCMessage *message) {
    IHS_SessionChannel *channel = IHS_SessionChannelFor(session, IHS_SessionChannelIdControl);
    return IHS_SessionChannelControlSend(channel, type, message, IHS_PACKET_ID_NEXT);
}

void IHS_SessionHIDAddProvider(IHS_Session *session, IHS_HIDProvider *provider) {
    IHS_BaseLock(&session->base);
    IHS_HIDManagerAddProvider(session->hidManager, provider);
    IHS_BaseUnlock(&session->base);
}

const IHS_SessionInfo *IHS_SessionGetInfo(const IHS_Session *session) {
    return &session->info;
}

static void SessionRecvCallback(IHS_Base *base, const IHS_SocketAddress *address, IHS_Buffer *data) {
    (void) address;
    IHS_Session *session = (IHS_Session *) base;
    IHS_SessionPacket packet;
    IHS_SessionPacketReturn ret = IHS_SessionPacketParse(&packet, data);
    if (ret != IHS_SessionPacketResultOK) {
        IHS_SessionLog(session, IHS_LogLevelDebug, "Session", "Discarding packet. Reason: %u", ret);
        return;
    }

    IHS_SessionChannelId channelId = packet.header.channelId;
    IHS_SessionPacketType packetType = packet.header.type;
    if (packetType == IHS_SessionPacketTypeACK) {
        IHS_RetransmissionAcknowledge(&session->retransmission, channelId, packet.header.packetId);
        IHS_SessionReceivedAnswer(session, &packet);
    } else if (packetType == IHS_SessionPacketTypeNACK) {
        OnNACK(session, &packet);
    }
    IHS_SessionChannel *channel = IHS_SessionChannelFor(session, channelId);
    if (channel != NULL) {
        IHS_SessionChannelReceivedPacket(channel, &packet);
    } else {
        IHS_SessionLog(session, IHS_LogLevelDebug, "Session", "Unknown channel for packet(type=%u, ch=%u)", packetType,
                       channelId);
    }
    IHS_SessionPacketClear(&packet, true);
}

void IHS_SessionReceivedAnswer(IHS_Session *session, const IHS_SessionPacket *packet) {
    if (packet->body.size < sizeof(uint32_t)) {
        return;
    }
    uint32_t echoed;
    IHS_ReadUInt32LE(IHS_BufferPointer(&packet->body), &echoed);
    IHS_SessionHostClockAnswered(&session->hostClock, echoed, packet->header.sendTimestamp,
                                 IHS_SessionPacketTimestamp());
}

/**
 * The host misses a packet, and tells which ones it has: CStreamChannel::HandleNackPacket @ 0x25b134. The missing ones
 * stay queued, so they are sent again soon anyway.
 */
static void OnNACK(IHS_Session *session, const IHS_SessionPacket *packet) {
    const IHS_Buffer *body = &packet->body;
    // Timestamp of the newest packet it has, and id of the last one before the gap
    const size_t bitsOffset = sizeof(uint32_t) + sizeof(uint16_t);
    if (body->size < bitsOffset) {
        return;
    }
    IHS_SessionChannelId channelId = packet->header.channelId;
    uint16_t lastInOrder;
    IHS_ReadUInt16LE(IHS_BufferPointerAt(body, sizeof(uint32_t)), &lastInOrder);
    IHS_RetransmissionAcknowledge(&session->retransmission, channelId, lastInOrder);
    // One bit per packet, from the one in the header on
    for (size_t i = 0; i < (body->size - bitsOffset) * 8; i++) {
        if (*IHS_BufferPointerAt(body, bitsOffset + i / 8) & (1 << (i % 8))) {
            IHS_RetransmissionCancel(&session->retransmission, channelId, (uint16_t) (packet->header.packetId + i));
        }
    }
}

static void SessionInitialized(IHS_Base *base, void *context) {
    (void) context;
    IHS_Session *session = (IHS_Session *) base;
    session->sendThread = IHS_ThreadCreate(SessionSendWorker, "IHSSessSend", session);

    if (session->callbacks.session && session->callbacks.session->initialized) {
        session->callbacks.session->initialized(session, session->callbackContexts.session);
    }

    if (session->callbacks.session && session->callbacks.session->connecting) {
        session->callbacks.session->connecting(session, session->callbackContexts.session);
    }

    IHS_BaseLock(&session->base);
    session->state.connectionId = IHS_CryptoRandomUInt32();
    session->state.connectionState = IHS_SessionConnectionStateConnecting;
    IHS_BaseUnlock(&session->base);

    /* crc32c(b'Connect') */
    const static uint8_t body[4] = {0xc7, 0x3d, 0x8f, 0x3c};

    IHS_SessionChannel *discovery = IHS_SessionChannelFor(session, IHS_SessionChannelIdDiscovery);
    IHS_SessionPacket packet;
    if (IHS_SessionChannelInitializePacket(discovery, &packet, IHS_SessionPacketTypeConnect, true, 0) &&
        IHS_BufferAppendMem(&packet.body, body, sizeof(body)) == sizeof(body)) {
        IHS_SessionQueuePacket(session, &packet, true);
    } else {
        IHS_SessionLog(session, IHS_LogLevelWarn, "Session", "No memory for connect packet");
    }
    IHS_SessionPacketClear(&packet, true);
}

static void SessionFinalized(IHS_Base *base, void *context) {
    (void) context;
    IHS_Session *session = (IHS_Session *) base;
    IHS_ThreadJoin(session->sendThread);
    session->sendThread = NULL;
    if (session->callbacks.session && session->callbacks.session->finalized) {
        session->callbacks.session->finalized(session, session->callbackContexts.session);
    }
}

static void SessionSendWorker(void *context) {
    IHS_Session *session = (IHS_Session *) context;
    while (!session->base.interrupted) {
        IHS_MutexLock(session->sendQueueMutex);
        QueuedPacket *queued;
        // Poll the first item in the queue
        while ((queued = IHS_QueuePoll(session->sendQueue)) == NULL) {
            // Wait till someone add item into the queue. Check for the interruption with the mutex held first: it may
            // have come after the check above, and its signal would be missed.
            if (!session->base.interrupted) {
                IHS_CondWait(session->sendQueueCond, session->sendQueueMutex);
            }
            if (session->base.interrupted) {
                IHS_MutexUnlock(session->sendQueueMutex);
                return;
            }
        }
        IHS_MutexUnlock(session->sendQueueMutex);

        if (!IHS_SessionSendPacket(session, &queued->packet)) {
            // A packet the socket refuses looks exactly like one the peer ignores: both are sent again
            // until the session gives up. No errno here — IHS_BaseSend returns false without
            // any syscall when the socket is already closed, and takes a lock either way, so the
            // value would be stale as often as not.
            IHS_SessionLog(session, IHS_LogLevelWarn, "Session",
                           "Failed to send Packet(channelId=%u, packetId=%u, fragmentId=%u)",
                           queued->packet.header.channelId, queued->packet.header.packetId,
                           queued->packet.header.fragmentId);
        }

        if (queued->retransmit) {
            IHS_RetransmissionQueue(&session->retransmission, &queued->packet);
        }
        QueuedPacketDestroy(queued, NULL);
        IHS_QueueItemFree(queued);
    }
}

static QueuedPacket *QueuedPacketCreate(IHS_Session *session, IHS_SessionPacket *packet) {
    QueuedPacket *item = IHS_QueueItemObtain(session->sendQueue);
    item->packet.header = packet->header;
    item->packet.crc = packet->crc;
    IHS_BufferTransferOwnership(&packet->body, &item->packet.body);
    return item;
}

static void QueuedPacketDestroy(QueuedPacket *queued, void *unused) {
    (void) unused;
    IHS_SessionPacketClear(&queued->packet, true);
}