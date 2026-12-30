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

/* The client's requests, against a fake host on this machine. */

#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "crypto.h"
#include "endianness.h"
#include "ihslib.h"
#include "ihs_thread.h"
#include "ihs_timer.h"
#include "protobuf/discovery.pb-c.h"

static const uint8_t secretKey[32] = {1};
static const IHS_ClientConfig config = {1, secretKey, "test"};
static const uint8_t magic[8] = {0xff, 0xff, 0xff, 0xff, 0x21, 0x4c, 0x5f, 0xa0};

typedef struct Host {
    int fd;
    struct sockaddr_in client;
    ERemoteClientBroadcastMsg type;
    size_t size;
    uint8_t payload[2048];
} Host;

/* Written by the client's thread */
typedef struct Results {
    IHS_Mutex *lock;
    int discovered, success, failed;
    /* IHS_StreamingResult or IHS_AuthorizationResult */
    int lastFailure;
} Results;

/** @return false if something else, such as Steam, uses the port */
static bool HostOpen(Host *host, uint16_t port, IHS_HostInfo *info) {
    memset(host, 0, sizeof(*host));
    host->fd = socket(AF_INET, SOCK_DGRAM, 0);
    assert(host->fd >= 0);
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons(port),
            .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t length = sizeof(address);
    if (bind(host->fd, (struct sockaddr *) &address, length) != 0) {
        assert(port != 0 && errno == EADDRINUSE);
        close(host->fd);
        return false;
    }
    assert(getsockname(host->fd, (struct sockaddr *) &address, &length) == 0);
    struct timeval timeout = {.tv_sec = 10};
    assert(setsockopt(host->fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0);
    memset(info, 0, sizeof(*info));
    strcpy(info->hostname, "fake host");
    assert(IHS_IPAddressFromString(&info->address.ip, "127.0.0.1"));
    info->address.port = ntohs(address.sin_port);
    info->universe = IHS_SteamUniversePublic;
    return true;
}

static void HostReceive(Host *host) {
    uint8_t data[4096];
    socklen_t length = sizeof(host->client);
    ssize_t size = recvfrom(host->fd, data, sizeof(data), 0, (struct sockaddr *) &host->client, &length);
    assert(size >= 16);
    assert(memcmp(data, magic, sizeof(magic)) == 0);
    uint32_t headerSize, payloadSize;
    IHS_ReadUInt32LE(&data[8], &headerSize);
    IHS_ReadUInt32LE(&data[12 + headerSize], &payloadSize);
    assert(16 + headerSize + payloadSize == (size_t) size);
    CMsgRemoteClientBroadcastHeader *header = cmsg_remote_client_broadcast_header__unpack(NULL, headerSize, &data[12]);
    assert(header != NULL);
    host->type = header->msg_type;
    cmsg_remote_client_broadcast_header__free_unpacked(header, NULL);
    assert(payloadSize <= sizeof(host->payload));
    host->size = payloadSize;
    memcpy(host->payload, &data[16 + headerSize], payloadSize);
}

static uint32_t HostReceiveStreamingRequest(Host *host) {
    HostReceive(host);
    assert(host->type == k_ERemoteDeviceStreamingRequest);
    CMsgRemoteDeviceStreamingRequest *request =
            cmsg_remote_device_streaming_request__unpack(NULL, host->size, host->payload);
    assert(request != NULL);
    uint32_t id = request->request_id;
    cmsg_remote_device_streaming_request__free_unpacked(request, NULL);
    return id;
}

static uint32_t HostReceiveStreamingCancel(Host *host) {
    HostReceive(host);
    assert(host->type == k_ERemoteDeviceStreamingCancelRequest);
    CMsgRemoteDeviceStreamingCancelRequest *request =
            cmsg_remote_device_streaming_cancel_request__unpack(NULL, host->size, host->payload);
    assert(request != NULL);
    uint32_t id = request->request_id;
    cmsg_remote_device_streaming_cancel_request__free_unpacked(request, NULL);
    return id;
}

static void HostSend(Host *host, ERemoteClientBroadcastMsg type, const ProtobufCMessage *message) {
    uint8_t data[2048];
    CMsgRemoteClientBroadcastHeader header = CMSG_REMOTE_CLIENT_BROADCAST_HEADER__INIT;
    header.has_client_id = 1;
    header.client_id = 2;
    header.has_msg_type = 1;
    header.msg_type = type;
    memcpy(data, magic, sizeof(magic));
    size_t headerSize = cmsg_remote_client_broadcast_header__pack(&header, &data[12]);
    IHS_WriteUInt32LE(&data[8], headerSize);
    size_t payloadSize = protobuf_c_message_pack(message, &data[16 + headerSize]);
    IHS_WriteUInt32LE(&data[12 + headerSize], payloadSize);
    ssize_t size = (ssize_t) (16 + headerSize + payloadSize);
    assert(sendto(host->fd, data, size, 0, (struct sockaddr *) &host->client, sizeof(host->client)) == size);
}

static void HostSendResult(Host *host, uint32_t requestId, ERemoteDeviceStreamingResult result) {
    CMsgRemoteDeviceStreamingResponse response = CMSG_REMOTE_DEVICE_STREAMING_RESPONSE__INIT;
    response.request_id = requestId;
    response.result = result;
    uint8_t encrypted[64];
    if (result == k_ERemoteDeviceStreamingSuccess) {
        static const uint8_t sessionKey[16] = {2};
        size_t size = sizeof(encrypted);
        assert(IHS_CryptoSymmetricEncrypt(sessionKey, sizeof(sessionKey), secretKey, sizeof(secretKey), encrypted,
                                          &size) == 0);
        response.has_port = 1;
        response.port = 27031;
        response.has_encrypted_session_key = 1;
        response.encrypted_session_key.data = encrypted;
        response.encrypted_session_key.len = size;
    }
    HostSend(host, k_ERemoteDeviceStreamingResponse, (const ProtobufCMessage *) &response);
}

/** @return the auth_key of the request */
static ProtobufCBinaryData HostReceivePairingRequest(Host *host) {
    static uint8_t authKey[IHS_CRYPTO_X25519_KEY_SIZE];
    // Requests are repeated every second, and nobody waits for the cancellations here
    do {
        HostReceive(host);
    } while (host->type != k_ERemoteDeviceAuthorizationRequest);
    CMsgRemoteDeviceAuthorizationRequest *request =
            cmsg_remote_device_authorization_request__unpack(NULL, host->size, host->payload);
    assert(request != NULL);
    assert(request->has_auth_key && request->auth_key.len == sizeof(authKey));
    memcpy(authKey, request->auth_key.data, sizeof(authKey));
    cmsg_remote_device_authorization_request__free_unpacked(request, NULL);
    return (ProtobufCBinaryData) {.data = authKey, .len = sizeof(authKey)};
}

static void HostSendPairingResult(Host *host, ERemoteDeviceAuthorizationResult result) {
    CMsgRemoteDeviceAuthorizationResponse response = CMSG_REMOTE_DEVICE_AUTHORIZATION_RESPONSE__INIT;
    response.result = result;
    HostSend(host, k_ERemoteDeviceAuthorizationResponse, (const ProtobufCMessage *) &response);
}

/** What the host does when somebody enters the PIN there: it adds its half of the key exchange. */
static void HostSendPaired(Host *host, ProtobufCBinaryData deviceAuthKey, const char *pin) {
    uint8_t pinHash[IHS_CRYPTO_SHA256_SIZE], privateKey[IHS_CRYPTO_X25519_KEY_SIZE];
    uint8_t deviceKey[IHS_CRYPTO_X25519_KEY_SIZE], authKey[IHS_CRYPTO_X25519_KEY_SIZE];
    uint8_t secret[IHS_CRYPTO_SHA256_SIZE], deviceId[8], token[64];
    size_t tokenLen = sizeof(token);
    assert(IHS_CryptoSHA256((const uint8_t *) pin, strlen(pin), pinHash) == 0);
    assert(IHS_CryptoRandomBytes(privateKey, sizeof(privateKey)) == 0);
    assert(IHS_CryptoX25519PublicKey(privateKey, authKey) == 0);
    for (size_t i = 0; i < sizeof(authKey); i++) {
        deviceKey[i] = deviceAuthKey.data[i] ^ pinHash[i];
        authKey[i] ^= pinHash[i];
    }
    assert(IHS_CryptoKeyExchange(privateKey, deviceKey, secret) == 0);
    IHS_WriteUInt64LE(deviceId, config.deviceId);
    assert(IHS_CryptoSymmetricEncrypt(deviceId, sizeof(deviceId), secret, sizeof(secret), token, &tokenLen) == 0);

    CMsgRemoteDeviceAuthorizationResponse response = CMSG_REMOTE_DEVICE_AUTHORIZATION_RESPONSE__INIT;
    response.result = k_ERemoteDeviceAuthorizationSuccess;
    response.has_auth_key = 1;
    response.auth_key = (ProtobufCBinaryData) {.data = authKey, .len = sizeof(authKey)};
    response.has_device_token = 1;
    response.device_token = (ProtobufCBinaryData) {.data = token, .len = tokenLen};
    HostSend(host, k_ERemoteDeviceAuthorizationResponse, (const ProtobufCMessage *) &response);
}

static void OnDiscovered(IHS_Client *client, const IHS_HostInfo *info, void *context) {
    (void) client;
    Results *results = context;
    assert(strcmp(info->hostname, "fake host") == 0);
    IHS_MutexLock(results->lock);
    results->discovered++;
    IHS_MutexUnlock(results->lock);
}

static void OnSuccess(IHS_Client *client, const IHS_HostInfo *host, const IHS_SocketAddress *address,
                      const uint8_t *sessionKey, size_t sessionKeyLen, void *context) {
    (void) client;
    (void) host;
    (void) address;
    (void) sessionKey;
    (void) sessionKeyLen;
    Results *results = context;
    IHS_MutexLock(results->lock);
    results->success++;
    IHS_MutexUnlock(results->lock);
}

static void OnFailed(IHS_Client *client, const IHS_HostInfo *host, IHS_StreamingResult result, void *context) {
    (void) client;
    (void) host;
    Results *results = context;
    IHS_MutexLock(results->lock);
    results->failed++;
    results->lastFailure = result;
    IHS_MutexUnlock(results->lock);
}

static void OnPaired(IHS_Client *client, const IHS_HostInfo *host, uint64_t steamId, void *context) {
    (void) steamId;
    OnSuccess(client, host, NULL, NULL, 0, context);
}

static void OnPairingFailed(IHS_Client *client, const IHS_HostInfo *host, IHS_AuthorizationResult result,
                            void *context) {
    OnFailed(client, host, (IHS_StreamingResult) result, context);
}

/** Wait until one of the counters has a value, and return a copy of the results. */
static Results WaitFor(Results *results, const int *counter, int value) {
    while (true) {
        IHS_MutexLock(results->lock);
        Results copy = *results;
        bool done = *counter >= value;
        IHS_MutexUnlock(results->lock);
        if (done) return copy;
        usleep(1000);
    }
}

static const IHS_ClientDiscoveryCallbacks discoveryCallbacks = {.discovered = OnDiscovered};
static const IHS_ClientStreamingCallbacks streamingCallbacks = {.success = OnSuccess, .failed = OnFailed};
static const IHS_ClientAuthorizationCallbacks pairingCallbacks = {.success = OnPaired, .failed = OnPairingFailed};

static IHS_Client *ClientOpen(Results *results) {
    memset(results, 0, sizeof(*results));
    results->lock = IHS_MutexCreate();
    IHS_Client *client = IHS_ClientCreate(&config);
    IHS_ClientSetDiscoveryCallbacks(client, &discoveryCallbacks, results);
    IHS_ClientSetStreamingCallbacks(client, &streamingCallbacks, results);
    IHS_ClientSetAuthorizationCallbacks(client, &pairingCallbacks, results);
    return client;
}

static void ClientClose(IHS_Client *client, Results *results) {
    IHS_ClientStop(client);
    IHS_ClientThreadedJoin(client);
    IHS_ClientDestroy(client);
    IHS_MutexDestroy(results->lock);
}

/**
 * Steam answers a request about 100 ms later, and also answers a cancelled one, with Canceled. Neither may reach the
 * application, and the next request has to work right away.
 */
static void test_cancelled_request_stays_quiet(ERemoteDeviceStreamingResult lateResult) {
    Host host;
    IHS_HostInfo info;
    assert(HostOpen(&host, 0, &info));
    Results results;
    IHS_Client *client = ClientOpen(&results);
    const IHS_StreamingRequest request = {.streamingEnable = {true, true, true}, .audioChannelCount = 2};

    assert(!IHS_ClientStreamingCancel(client));

    assert(IHS_ClientStreamingRequest(client, &info, &request));
    uint32_t cancelled = HostReceiveStreamingRequest(&host);
    assert(!IHS_ClientStreamingRequest(client, &info, &request));
    assert(IHS_ClientStreamingCancel(client));
    assert(!IHS_ClientStreamingCancel(client));
    assert(HostReceiveStreamingCancel(&host) == cancelled);

    // The late answer comes first, so once the second request has its result, the client is done with both.
    HostSendResult(&host, cancelled, lateResult);
    assert(IHS_ClientStreamingRequest(client, &info, &request));
    uint32_t next = HostReceiveStreamingRequest(&host);
    assert(next != cancelled);
    HostSendResult(&host, next, k_ERemoteDeviceStreamingBusy);

    Results now = WaitFor(&results, &results.failed, 1);
    assert(now.failed == 1);
    assert(now.lastFailure == IHS_StreamingBusy);
    assert(now.success == 0);
    // Its result is known, so there is nothing left to cancel
    assert(!IHS_ClientStreamingCancel(client));

    ClientClose(client, &results);
    close(host.fd);
}

/** Without a cancellation, the result arrives. */
static void test_result_arrives(void) {
    Host host;
    IHS_HostInfo info;
    assert(HostOpen(&host, 0, &info));
    Results results;
    IHS_Client *client = ClientOpen(&results);
    const IHS_StreamingRequest request = {.streamingEnable = {true, true, true}, .audioChannelCount = 2};

    assert(IHS_ClientStreamingRequest(client, &info, &request));
    HostSendResult(&host, HostReceiveStreamingRequest(&host), k_ERemoteDeviceStreamingSuccess);
    Results now = WaitFor(&results, &results.success, 1);
    assert(now.success == 1 && now.failed == 0);
    assert(!IHS_ClientStreamingCancel(client));

    ClientClose(client, &results);
    close(host.fd);
}

/** Cancel while the host's answer comes in: either the request is cancelled, or its result arrives. Never both. */
static void test_cancel_or_result(void) {
    Host host;
    IHS_HostInfo info;
    assert(HostOpen(&host, 0, &info));
    Results results;
    IHS_Client *client = ClientOpen(&results);
    const IHS_StreamingRequest request = {.streamingEnable = {true, true, true}, .audioChannelCount = 2};

    int expected = 0;
    for (int i = 0; i < 300; i++) {
        // Refused while the timer still cleans up after a result
        while (!IHS_ClientStreamingRequest(client, &info, &request)) usleep(100);
        uint32_t id;
        do {
            HostReceive(&host);
        } while (host.type != k_ERemoteDeviceStreamingRequest);
        CMsgRemoteDeviceStreamingRequest *received =
                cmsg_remote_device_streaming_request__unpack(NULL, host.size, host.payload);
        assert(received != NULL);
        id = received->request_id;
        cmsg_remote_device_streaming_request__free_unpacked(received, NULL);
        HostSendResult(&host, id, k_ERemoteDeviceStreamingSuccess);
        usleep(i % 60);
        if (!IHS_ClientStreamingCancel(client)) {
            expected++;
        }
        Results now = WaitFor(&results, &results.success, expected);
        assert(now.success == expected);
    }
    ClientClose(client, &results);
    assert(results.success == expected);
    close(host.fd);
}

/**
 * Steam answers every cancelled pairing request with Canceled, a few milliseconds later and without saying which
 * request it means. The application must not hear about it, and it must not end the next request.
 */
static void test_cancelled_pairing_stays_quiet(int cancelled) {
    Host host;
    IHS_HostInfo info;
    assert(HostOpen(&host, 0, &info));
    Results results;
    IHS_Client *client = ClientOpen(&results);

    assert(!IHS_ClientAuthorizationCancel(client));
    for (int i = 0; i < cancelled; i++) {
        assert(IHS_ClientAuthorizationRequest(client, &info, "1234"));
        assert(!IHS_ClientAuthorizationRequest(client, &info, "1234"));
        HostReceivePairingRequest(&host);
        assert(IHS_ClientAuthorizationCancel(client));
        assert(!IHS_ClientAuthorizationCancel(client));
    }
    assert(IHS_ClientAuthorizationRequest(client, &info, "5678"));
    ProtobufCBinaryData authKey = HostReceivePairingRequest(&host);
    for (int i = 0; i < cancelled; i++) {
        HostSendPairingResult(&host, k_ERemoteDeviceAuthorizationInProgress);
        HostSendPairingResult(&host, k_ERemoteDeviceAuthorizationCanceled);
    }
    HostSendPaired(&host, authKey, "5678");

    Results now = WaitFor(&results, &results.success, 1);
    assert(now.success == 1 && now.failed == 0);
    // Its result is known, so there is nothing left to cancel
    assert(!IHS_ClientAuthorizationCancel(client));

    ClientClose(client, &results);
    close(host.fd);
}

/** Somebody enters the PIN of a request that is being cancelled. That's no answer to the next one either. */
static void test_pairing_accepted_after_cancel(void) {
    Host host;
    IHS_HostInfo info;
    assert(HostOpen(&host, 0, &info));
    Results results;
    IHS_Client *client = ClientOpen(&results);

    assert(IHS_ClientAuthorizationRequest(client, &info, "1234"));
    ProtobufCBinaryData authKey = HostReceivePairingRequest(&host);
    assert(IHS_ClientAuthorizationCancel(client));
    assert(IHS_ClientAuthorizationRequest(client, &info, "5678"));
    HostSendPaired(&host, authKey, "1234");
    HostSendPairingResult(&host, k_ERemoteDeviceAuthorizationCanceled);
    HostSendPairingResult(&host, k_ERemoteDeviceAuthorizationBusy);

    Results now = WaitFor(&results, &results.failed, 1);
    assert(now.failed == 1 && now.lastFailure == IHS_AuthorizationBusy);
    assert(now.success == 0);

    ClientClose(client, &results);
    close(host.fd);
}

/** The answer to a cancellation can get lost. The next request must not wait for it forever. */
static void test_unanswered_pairing_cancel(void) {
    Host host;
    IHS_HostInfo info;
    assert(HostOpen(&host, 0, &info));
    Results results;
    IHS_Client *client = ClientOpen(&results);

    assert(IHS_ClientAuthorizationRequest(client, &info, "1234"));
    HostReceivePairingRequest(&host);
    assert(IHS_ClientAuthorizationCancel(client));
    assert(IHS_ClientAuthorizationRequest(client, &info, "5678"));
    int failed = 0;
    for (int i = 0; i < 4 && failed == 0; i++) {
        HostReceivePairingRequest(&host);
        HostSendPairingResult(&host, k_ERemoteDeviceAuthorizationBusy);
        usleep(100000);
        IHS_MutexLock(results.lock);
        failed = results.failed;
        IHS_MutexUnlock(results.lock);
    }
    assert(failed == 1);

    ClientClose(client, &results);
    close(host.fd);
}

/** Without a cancellation from this side, the application hears about every result. Steam sends Denied if refused. */
static void test_pairing_refused(ERemoteDeviceAuthorizationResult result) {
    Host host;
    IHS_HostInfo info;
    assert(HostOpen(&host, 0, &info));
    Results results;
    IHS_Client *client = ClientOpen(&results);

    assert(IHS_ClientAuthorizationRequest(client, &info, "1234"));
    HostReceivePairingRequest(&host);
    HostSendPairingResult(&host, result);
    Results now = WaitFor(&results, &results.failed, 1);
    assert(now.failed == 1 && now.lastFailure == (int) result);
    assert(!IHS_ClientAuthorizationCancel(client));

    ClientClose(client, &results);
    close(host.fd);
}

/** Cancel while the host's answer comes in: either the request is cancelled, or its result arrives. Never both. */
static void test_cancel_or_pairing_result(void) {
    Host host;
    IHS_HostInfo info;
    assert(HostOpen(&host, 0, &info));
    Results results;
    IHS_Client *client = ClientOpen(&results);

    int expected = 0;
    for (int i = 0; i < 200; i++) {
        // Refused while the failed callback is still running
        while (!IHS_ClientAuthorizationRequest(client, &info, "1234")) usleep(100);
        HostReceivePairingRequest(&host);
        HostSendPairingResult(&host, k_ERemoteDeviceAuthorizationDenied);
        usleep(i % 60);
        if (IHS_ClientAuthorizationCancel(client)) {
            HostSendPairingResult(&host, k_ERemoteDeviceAuthorizationCanceled);
        } else {
            expected++;
        }
        Results now = WaitFor(&results, &results.failed, expected);
        assert(now.failed == expected);
        assert(expected == 0 || now.lastFailure == IHS_AuthorizationDenied);
    }
    ClientClose(client, &results);
    assert(results.failed == expected);
    close(host.fd);
}

/**
 * The PIN and the secret key are encrypted with a public key that depends on the host's universe. Without one, nothing
 * may be sent: it would be whatever was in that memory before.
 */
static void test_pairing_unknown_universe(int universe) {
    Host host;
    IHS_HostInfo info;
    assert(HostOpen(&host, 0, &info));
    Results results;
    IHS_Client *client = ClientOpen(&results);

    info.universe = (IHS_SteamUniverse) universe;
    assert(!IHS_ClientAuthorizationRequest(client, &info, "1234"));
    assert(!IHS_ClientAuthorizationCancel(client));
    // Requests go out on the timer's thread
    struct timeval timeout = {.tv_usec = 200000};
    assert(setsockopt(host.fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0);
    uint8_t byte;
    assert(recv(host.fd, &byte, 1, 0) < 0);
    assert(results.success == 0 && results.failed == 0);

    ClientClose(client, &results);
    close(host.fd);
}

/** All of Steam's public keys have 2048 bits, and so does what they encrypt. */
static void test_pairing_known_universe(IHS_SteamUniverse universe) {
    Host host;
    IHS_HostInfo info;
    assert(HostOpen(&host, 0, &info));
    Results results;
    IHS_Client *client = ClientOpen(&results);

    info.universe = universe;
    assert(IHS_ClientAuthorizationRequest(client, &info, "1234"));
    HostReceive(&host);
    assert(host.type == k_ERemoteDeviceAuthorizationRequest);
    CMsgRemoteDeviceAuthorizationRequest *request =
            cmsg_remote_device_authorization_request__unpack(NULL, host.size, host.payload);
    assert(request != NULL);
    assert(request->encrypted_request.len == 256);
    cmsg_remote_device_authorization_request__free_unpacked(request, NULL);
    assert(IHS_ClientAuthorizationCancel(client));

    ClientClose(client, &results);
    close(host.fd);
}

static void test_discover_at(void) {
    Host host;
    IHS_HostInfo info;
    if (!HostOpen(&host, 27036, &info)) {
        printf("skipped discovery of one host: port 27036 is in use, probably by Steam\n");
        return;
    }
    Results results;
    IHS_Client *client = ClientOpen(&results);
    assert(!IHS_ClientDiscoverAt(client, NULL));
    // The client's thread may not have opened its socket yet
    while (!IHS_ClientDiscoverAt(client, &info.address.ip)) usleep(1000);
    HostReceive(&host);
    assert(host.type == k_ERemoteClientBroadcastMsgDiscovery);

    CMsgRemoteClientBroadcastStatus status = CMSG_REMOTE_CLIENT_BROADCAST_STATUS__INIT;
    status.hostname = "fake host";
    HostSend(&host, k_ERemoteClientBroadcastMsgStatus, (const ProtobufCMessage *) &status);
    assert(WaitFor(&results, &results.discovered, 1).discovered == 1);

    // One call sends one message
    struct timeval timeout = {.tv_usec = 200000};
    assert(setsockopt(host.fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0);
    uint8_t byte;
    assert(recv(host.fd, &byte, 1, 0) < 0);

    ClientClose(client, &results);
    close(host.fd);
}

/** Set together with the callbacks, which check that they get their own */
static int contexts[2];
static atomic_int called[2];

static void ContextExpecting(int i, void *context) {
    assert(context == &contexts[i]);
    called[i]++;
}

static void OnDiscovered0(IHS_Client *client, const IHS_HostInfo *info, void *context) {
    (void) client;
    (void) info;
    ContextExpecting(0, context);
}

static void OnDiscovered1(IHS_Client *client, const IHS_HostInfo *info, void *context) {
    (void) client;
    (void) info;
    ContextExpecting(1, context);
}

static void OnProgress0(IHS_Client *client, const IHS_HostInfo *info, void *context) {
    OnDiscovered0(client, info, context);
}

static void OnProgress1(IHS_Client *client, const IHS_HostInfo *info, void *context) {
    OnDiscovered1(client, info, context);
}

static void OnPairingFailed0(IHS_Client *client, const IHS_HostInfo *info, IHS_AuthorizationResult result,
                             void *context) {
    (void) result;
    OnDiscovered0(client, info, context);
}

static void OnPairingFailed1(IHS_Client *client, const IHS_HostInfo *info, IHS_AuthorizationResult result,
                             void *context) {
    (void) result;
    OnDiscovered1(client, info, context);
}

static void OnLog(IHS_LogLevel level, const char *tag, const char *message) {
    (void) level;
    (void) tag;
    (void) message;
}

typedef struct AnswerThread {
    Host *host;
    uint32_t requestId;
    atomic_bool stop;
} AnswerThread;

static void AnswerThreadRun(AnswerThread *thread) {
    CMsgRemoteClientBroadcastStatus status = CMSG_REMOTE_CLIENT_BROADCAST_STATUS__INIT;
    status.hostname = "fake host";
    while (!thread->stop) {
        HostSend(thread->host, k_ERemoteClientBroadcastMsgStatus, (const ProtobufCMessage *) &status);
        HostSendResult(thread->host, thread->requestId, k_ERemoteDeviceStreamingInProgress);
        HostSendPairingResult(thread->host, k_ERemoteDeviceAuthorizationInProgress);
        usleep(20);
    }
}

/** The host answers while the application changes its callbacks and its log function. */
static void test_changing_callbacks(void) {
    static const IHS_ClientDiscoveryCallbacks discovery[2] = {{OnDiscovered0}, {OnDiscovered1}};
    static const IHS_ClientStreamingCallbacks streaming[2] = {{.progress = OnProgress0}, {.progress = OnProgress1}};
    static const IHS_ClientAuthorizationCallbacks pairing[2] = {
            {.progress = OnProgress0, .failed = OnPairingFailed0}, {.progress = OnProgress1, .failed = OnPairingFailed1}};
    Host host;
    IHS_HostInfo info;
    assert(HostOpen(&host, 0, &info));
    IHS_Client *client = IHS_ClientCreate(&config);
    const IHS_StreamingRequest request = {.streamingEnable = {true, true, true}, .audioChannelCount = 2};
    assert(IHS_ClientStreamingRequest(client, &info, &request));
    AnswerThread answers = {.host = &host, .requestId = HostReceiveStreamingRequest(&host)};
    assert(IHS_ClientAuthorizationRequest(client, &info, "1234"));
    IHS_Thread *thread = IHS_ThreadCreate((IHS_ThreadFunction *) AnswerThreadRun, "Answers", &answers);

    for (int i = 0; called[0] < 1000 || called[1] < 1000; i ^= 1) {
        IHS_ClientSetDiscoveryCallbacks(client, &discovery[i], &contexts[i]);
        IHS_ClientSetStreamingCallbacks(client, &streaming[i], &contexts[i]);
        IHS_ClientSetAuthorizationCallbacks(client, &pairing[i], &contexts[i]);
        IHS_ClientSetLogFunction(client, i == 0 ? OnLog : NULL);
    }

    answers.stop = true;
    IHS_ThreadJoin(thread);
    IHS_ClientStop(client);
    IHS_ClientThreadedJoin(client);
    IHS_ClientDestroy(client);
    close(host.fd);
}

int main(void) {
    /* A result that never arrives would hang the test; let the alarm end it then. */
    alarm(40);
    IHS_Init();
    test_cancelled_request_stays_quiet(k_ERemoteDeviceStreamingCanceled);
    test_cancelled_request_stays_quiet(k_ERemoteDeviceStreamingSuccess);
    test_result_arrives();
    test_cancel_or_result();
    test_cancelled_pairing_stays_quiet(1);
    test_cancelled_pairing_stays_quiet(3);
    test_pairing_accepted_after_cancel();
    test_unanswered_pairing_cancel();
    test_pairing_refused(k_ERemoteDeviceAuthorizationDenied);
    test_pairing_refused(k_ERemoteDeviceAuthorizationCanceled);
    test_cancel_or_pairing_result();
    test_pairing_unknown_universe(0);
    test_pairing_unknown_universe(5);
    test_pairing_known_universe(IHS_SteamUniversePublic);
    test_pairing_known_universe(IHS_SteamUniverseBeta);
    test_pairing_known_universe(IHS_SteamUniverseInternal);
    test_pairing_known_universe(IHS_SteamUniverseDev);
    test_discover_at();
    test_changing_callbacks();
    IHS_Quit();
    printf("client request tests OK\n");
    return 0;
}
