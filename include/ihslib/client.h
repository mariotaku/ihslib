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

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "common.h"

typedef struct IHS_Client IHS_Client;


/**
 * Corresponding to ERemoteDeviceAuthorizationResult
 */
typedef enum IHS_AuthorizationResult {
    IHS_AuthorizationSuccess = 0,
    IHS_AuthorizationDenied = 1,
    IHS_AuthorizationNotLoggedIn = 2,
    IHS_AuthorizationOffline = 3,
    IHS_AuthorizationBusy = 4,
    IHS_AuthorizationInProgress = 5,
    IHS_AuthorizationTimedOut = 6,
    IHS_AuthorizationFailed = 7,
    IHS_AuthorizationCanceled = 8,
} IHS_AuthorizationResult;

typedef enum IHS_StreamingResult {
    IHS_StreamingSuccess = 0,
    IHS_StreamingUnauthorized = 1,
    IHS_StreamingScreenLocked = 2,
    IHS_StreamingFailed = 3,
    IHS_StreamingBusy = 4,
    IHS_StreamingInProgress = 5,
    IHS_StreamingCanceled = 6,
    IHS_StreamingDriversNotInstalled = 7,
    IHS_StreamingDisabled = 8,
    IHS_StreamingBroadcastingActive = 9,
    IHS_StreamingVRActive = 10,
    IHS_StreamingPINRequired = 11,
    IHS_StreamingTransportUnavailable = 12,
    IHS_StreamingInvisible = 13,
    IHS_StreamingGameLaunchFailed = 14,
    IHS_StreamingTimeout = -1,
} IHS_StreamingResult;

typedef enum IHS_StreamInterface {
    IHS_StreamInterfaceDefault = 0,
    IHS_StreamInterfaceRecentGames = 1,
    IHS_StreamInterfaceBigPicture = 2,
    IHS_StreamInterfaceDesktop = 3
} IHS_StreamInterface;

typedef struct IHS_StreamingRequest {
    char pin[16];
    struct {
        bool video;
        bool audio;
        bool input;
    } streamingEnable;
    struct {
        int32_t x;
        int32_t y;
    } maxResolution;
    int32_t audioChannelCount;
    IHS_StreamInterface streamingInterface;
} IHS_StreamingRequest;

typedef struct IHS_ClientDiscoveryCallbacks {
    void (*discovered)(IHS_Client *client, const IHS_HostInfo *host, void *context);
} IHS_ClientDiscoveryCallbacks;

typedef struct IHS_ClientAuthorizationCallbacks {
    void (*progress)(IHS_Client *client, const IHS_HostInfo *host, void *context);

    /**
     * The host accepted the PIN. The client's secret key is now the one negotiated with this host, see
     * IHS_ClientGetSecretKey.
     */
    void (*success)(IHS_Client *client, const IHS_HostInfo *host, uint64_t steamId, void *context);

    void (*failed)(IHS_Client *client, const IHS_HostInfo *host, IHS_AuthorizationResult result, void *context);
} IHS_ClientAuthorizationCallbacks;

typedef struct IHS_ClientStreamingCallbacks {
    void (*progress)(IHS_Client *client, const IHS_HostInfo *host, void *context);

    void (*success)(IHS_Client *client, const IHS_HostInfo *host, const IHS_SocketAddress *address,
                    const uint8_t *sessionKey, size_t sessionKeyLen, void *context);

    void (*failed)(IHS_Client *client, const IHS_HostInfo *host, IHS_StreamingResult result, void *context);
} IHS_ClientStreamingCallbacks;


IHS_Client *IHS_ClientCreate(const IHS_ClientConfig *config);

void IHS_ClientSetLogFunction(IHS_Client *client, IHS_LogFunction *logFunction);

/**
 * Get the current 32 byte secret key.
 *
 * Steam pairs devices with a key exchange, so the secret key is specific to each host. After a successful
 * authorization the client switches to the key negotiated with that host: store it, and set it again (here or with
 * IHS_ClientConfig.secretKey) before requesting streaming from the same host.
 */
void IHS_ClientGetSecretKey(IHS_Client *client, uint8_t *secretKey);

/**
 * Switch to another 32 byte secret key, e.g. the one stored for the host you're about to stream from.
 */
void IHS_ClientSetSecretKey(IHS_Client *client, const uint8_t *secretKey);

void IHS_ClientStop(IHS_Client *client);

void IHS_ClientThreadedJoin(IHS_Client *client);

void IHS_ClientDestroy(IHS_Client *client);

/**
 * Callbacks can be changed at any time, also from within one. The client's thread may just be running one of the old
 * callbacks, so stop the client before freeing the old context.
 */
void IHS_ClientSetDiscoveryCallbacks(IHS_Client *client, const IHS_ClientDiscoveryCallbacks *callbacks, void *context);

void IHS_ClientSetAuthorizationCallbacks(IHS_Client *client, const IHS_ClientAuthorizationCallbacks *callbacks,
                                         void *context);

void IHS_ClientSetStreamingCallbacks(IHS_Client *client, const IHS_ClientStreamingCallbacks *callbacks, void *context);

const char *IHS_ClientError(IHS_Client *client);

/* ----------------------------------------------------
 * - Discovery functions
 * ---------------------------------------------------- */

/**
 * Start discovery
 * @param client Client instance
 * @param interval Milliseconds between each discovery request. 0 for single-shot
 * @return
 */
bool IHS_ClientStartDiscovery(IHS_Client *client, uint32_t interval);

bool IHS_ClientStopDiscovery(IHS_Client *client);

/**
 * Send a single discovery probe directly to one host address, on Steam's discovery port.
 *
 * Independent of IHS_ClientStartDiscovery - use it when the periodic broadcast never reaches the
 * host, such as on an access point with client isolation, or with the host on a different VLAN.
 * Replies arrive through the discovery callbacks like any broadcast reply.
 *
 * @param client Client instance
 * @param ip Address of the host to probe
 * @return true if the probe was sent
 */
bool IHS_ClientDiscoverAt(IHS_Client *client, const IHS_IPAddress *ip);

/* ----------------------------------------------------
 * - Authorization functions
 * ---------------------------------------------------- */

/**
 * Request authorization
 * @param client Client instance
 * @param host Host information
 * @param pin PIN code
 * @return false if another request is in progress, or if the host's universe is not one of IHS_SteamUniverse. Then
 * there is no public key to encrypt the request with, and nothing is sent.
 */
bool IHS_ClientAuthorizationRequest(IHS_Client *client, const IHS_HostInfo *host, const char *pin);

/**
 * Cancel a request started by IHS_ClientAuthorizationRequest.
 *
 * Tells the host to stop asking for the PIN code. A new request can be started right away.
 *
 * @param client Client instance
 * @return true if the request was cancelled. Neither the success nor the failed callback will be called for it.
 * false if there was nothing to cancel: one of them has been called, or is being called on the client's thread.
 */
bool IHS_ClientAuthorizationCancel(IHS_Client *client);


/* ----------------------------------------------------
 * - Streaming functions
 * ---------------------------------------------------- */

bool IHS_ClientStreamingRequest(IHS_Client *client, const IHS_HostInfo *host, const IHS_StreamingRequest *request);

/**
 * Cancel a streaming request started by IHS_ClientStreamingRequest.
 *
 * Tells the host to drop the request. A new one can be started right away.
 *
 * @param client Client instance
 * @return true if the request was cancelled. Neither the success nor the failed callback will be called for it.
 * false if there was nothing to cancel: one of them has been called, or is being called on the client's thread.
 */
bool IHS_ClientStreamingCancel(IHS_Client *client);
