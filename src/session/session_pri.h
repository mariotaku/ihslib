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

#include <stdatomic.h>

#include "ihslib/session.h"
#include "base.h"
#include "packet.h"
#include "retransmission.h"
#include "host_clock.h"
#include "input_mark.h"

#include "channels/channel.h"

#include "protobuf/remoteplay.pb-c.h"
#include "ihs_queue.h"

/**
 * Connection phase. Advances monotonically from Unconnected to Connected; never goes
 * backwards within a single session lifetime (a re-connect requires a fresh session).
 * Guards on the message-handling entry points use this to drop stale or replayed
 * packets that would otherwise re-trigger an earlier phase.
 *
 *   Unconnected   - IHS_SessionCreate just returned, no Connect packet sent yet.
 *   Connecting    - Connect packet sent on the discovery channel, waiting for ACK.
 *   Handshaking   - ConnectACK received, ClientHandshake sent, waiting for ServerHandshake.
 *   Authenticating- ServerHandshake received, AuthenticationRequest sent, waiting for response.
 *   Negotiating   - AuthenticationResponse = Succeeded, waiting for NegotiationInit / sending SetConfig.
 *   Connected     - NegotiationComplete sent, the stream is live.
 */
typedef enum IHS_SessionConnectionState {
    IHS_SessionConnectionStateUnconnected,
    IHS_SessionConnectionStateConnecting,
    IHS_SessionConnectionStateHandshaking,
    IHS_SessionConnectionStateAuthenticating,
    IHS_SessionConnectionStateNegotiating,
    IHS_SessionConnectionStateConnected,
} IHS_SessionConnectionState;

typedef struct IHS_SessionState {
    /**
     * Written by the worker only. Atomic, as every input function reads it on the application's threads, some with
     * locks held that the worker takes too.
     */
    _Atomic(IHS_SessionConnectionState) connectionState;
    int mtu;
    uint8_t connectionId;
    uint8_t hostConnectionId;
    /**
     * Negotiated stream-enable flags from CSetStreamingClientConfig. Default true at
     * session creation since the streaming request asked for all three; the server
     * confirms (or vetoes) via OnSetClientConfig. Mirrors Steam's BStreamingInput /
     * BStreamingAudio / BStreamingVideo accessors reading from
     * clientConfig.enable_*_streaming. Input is atomic for the same reason as the connection state.
     */
    atomic_bool streamingInput;
    /** Whether the host takes touches, from the config it sent at the end of the negotiation. Atomic, too. */
    atomic_bool touchInput;
    bool streamingAudio;
    bool streamingVideo;
} IHS_SessionState;

struct IHS_FrameStatsAggregator;

struct IHS_Session {
    IHS_Base base;
    IHS_SessionInfo info;
    IHS_SessionState state;
    uint8_t numChannels;
    IHS_SessionChannel *channels[16];
    IHS_Thread *sendThread;
    IHS_Cond *sendQueueCond;
    IHS_Mutex *sendQueueMutex;
    IHS_Queue *sendQueue;
    IHS_SessionRetransmission retransmission;
    IHS_HIDManager *hidManager;
    /**
     * Rolling input mark counter plus the ring the host's echoed marks are matched against.
     * Written from whatever thread sends input and read from the video channel thread, so it
     * carries its own lock rather than borrowing the base lock off the 60 fps path.
     */
    IHS_SessionInputMarks inputMarks;
    /** How far the host's clock is from ours, to compare the times in its packets with our own. */
    IHS_SessionHostClock hostClock;
    /**
     * Pending coalesced pointer motion, mirroring the per-source slot CStreamPlayer keeps at
     * +0x920 and folds together in QueueMouseMotion @ 0x22d120. Absolute position overwrites,
     * relative movement accumulates, and the whole thing goes out as one message on flush.
     * The reference has two slots (mouse and touch); ihslib has no such split, so one is enough.
     */
    struct {
        IHS_Mutex *lock;
        bool pending;
        /** True once an absolute position has been queued; x/y stay sticky across flushes. */
        bool hasPosition;
        float x;
        float y;
        int dx;
        int dy;
    } mouseMotion;
    struct IHS_FrameStatsAggregator *frameStats;
    /**
     * Most recent activity reported by the host. Written from the control channel thread and read
     * by IHS_SessionGetActivity from any thread, both under the base lock. `valid` stays false
     * until the host reports one.
     */
    struct {
        IHS_SessionActivityInfo info;
        bool valid;
    } activity;
    struct {
        const IHS_StreamSessionCallbacks *session;
        const IHS_StreamAudioCallbacks *audio;
        const IHS_StreamVideoCallbacks *video;
        const IHS_StreamInputCallbacks *input;
        const IHS_StreamMicrophoneCallbacks *microphone;
    } callbacks;
    struct {
        void *session;
        void *audio;
        void *video;
        void *input;
        void *microphone;
    } callbackContexts;
};

#define IHS_SessionLog(session, level, tag, ...) IHS_BaseLog((IHS_Base*) (session), (level), (tag), __VA_ARGS__)

void IHS_SessionInterrupt(IHS_Session *session);

/**
 * Record the activity reported by the host and notify the application. Internal: called from the
 * control channel on CSetActivityMsg.
 */
void IHS_SessionSetActivity(IHS_Session *session, const IHS_SessionActivityInfo *info);

bool IHS_SessionSendPacket(IHS_Session *session, IHS_SessionPacket *packet);

/**
 * Add packet to send queue
 * @param session Session instance
 * @param packet Packet
 * @param retransmit If true, the packet will be sent again until the host acknowledges it
 * @return
 */
bool IHS_SessionQueuePacket(IHS_Session *session, IHS_SessionPacket *packet, bool retransmit);

/**
 * Learn the host's clock from its answer to one of our packets: an ACK, or the one that accepts the connection. Both
 * start with the time of our packet.
 */
void IHS_SessionReceivedAnswer(IHS_Session *session, const IHS_SessionPacket *packet);

bool IHS_SessionSendControlMessage(IHS_Session *session, EStreamControlMessage type, const ProtobufCMessage *message);

/**
 * @return true if the session-state input flag is set. Outbound input/HID send sites should
 *   early-return false when this is false. Mirrors Steam's BStreamingInput().
 */
bool IHS_SessionInputEnabled(IHS_Session *session);
