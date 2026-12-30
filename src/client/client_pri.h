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

#include "ihslib/client.h"

#include "protobuf/discovery.pb-c.h"
#include "base.h"
#include "ihs_timer.h"


typedef void (IHS_MessageCallback)(IHS_Client *client, const IHS_SocketAddress *address,
                                   CMsgRemoteClientBroadcastHeader *header, ProtobufCMessage *message);

struct IHS_Client {
    IHS_Base base;
    /**
     * The running discovery, NULL if it's stopped. Guarded by the lock of base.
     */
    struct IHS_DiscoveryState *discovery;
    uint32_t discoverySeq;
    /**
     * The application can change these and their contexts at any time. Guarded by the lock of base, so get both with the
     * functions below.
     */
    struct {
        const IHS_ClientDiscoveryCallbacks *discovery;
        const IHS_ClientAuthorizationCallbacks *authorization;
        const IHS_ClientStreamingCallbacks *streaming;
    } callbacks;
    struct {
        void *discovery;
        void *authorization;
        void *streaming;
    } callbackContexts;
    struct {
        IHS_MessageCallback *discovery;
        IHS_MessageCallback *authorization;
        IHS_MessageCallback *streaming;
    } privCallbacks;
    /**
     * The pairing request in progress, NULL if there is none. Guarded by the lock of base.
     */
    struct IHS_AuthorizationState *authorizationRequest;
    /**
     * Cancelled pairing requests that the host may still answer, and when the last of them was cancelled. Guarded by
     * the lock of base.
     */
    uint32_t authorizationCancels;
    uint64_t authorizationCancelTime;
    /**
     * The streaming request in progress, NULL if there is none. Guarded by the lock of base.
     */
    struct IHS_StreamingState *streamingRequest;
};

/**
 * Get the callbacks that the application has set. Call them without the lock, as they may call the client again.
 * @param context Set to the context that belongs to them
 * @return NULL if there are none
 */
const IHS_ClientDiscoveryCallbacks *IHS_ClientGetDiscoveryCallbacks(IHS_Client *client, void **context);

const IHS_ClientAuthorizationCallbacks *IHS_ClientGetAuthorizationCallbacks(IHS_Client *client, void **context);

const IHS_ClientStreamingCallbacks *IHS_ClientGetStreamingCallbacks(IHS_Client *client, void **context);

#define IHS_ClientLog(client, level, tag, ...) IHS_BaseLog((IHS_Base*) (client), (level), (tag), __VA_ARGS__)

bool IHS_ClientSend(IHS_Client *client, IHS_SocketAddress address, ERemoteClientBroadcastMsg type,
                    ProtobufCMessage *message);

bool IHS_ClientBroadcast(IHS_Client *client, ERemoteClientBroadcastMsg type,
                         ProtobufCMessage *message);

bool IHS_ClientAuthorizationPubKey(IHS_Client *client, IHS_SteamUniverse universe, uint8_t *key, size_t *keyLen);

void IHS_ClientDiscoveryCallback(IHS_Client *client, const IHS_SocketAddress *address,
                                 CMsgRemoteClientBroadcastHeader *header, ProtobufCMessage *message);

void IHS_ClientAuthorizationCallback(IHS_Client *client, const IHS_SocketAddress *address,
                                     CMsgRemoteClientBroadcastHeader *header, ProtobufCMessage *message);

void IHS_ClientStreamingCallback(IHS_Client *client, const IHS_SocketAddress *address,
                                 CMsgRemoteClientBroadcastHeader *header, ProtobufCMessage *message);
