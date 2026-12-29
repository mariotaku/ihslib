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

/* Starting discovery and pairing while the client's own thread is busy. */

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "client/client_pri.h"
#include "ihslib.h"

static const uint8_t secretKey[32] = {1};
static const IHS_ClientConfig config = {1, secretKey, "test"};

/**
 * Takes the client's lock like every task that sends something, but gives the other thread more time to take it first.
 */
static uint64_t BusyTask(int runCount, void *context) {
    (void) runCount;
    IHS_Client *client = context;
    usleep(2000);
    IHS_BaseLock(&client->base);
    IHS_BaseUnlock(&client->base);
    return 1;
}

static void test_start_discovery_while_busy(void) {
    IHS_Client *client = IHS_ClientCreate(&config);
    IHS_TimerTaskStart(client->base.timers, BusyTask, NULL, 0, client);
    for (int i = 0; i < 20; i++) {
        assert(IHS_ClientStartDiscovery(client, 10000));
        assert(!IHS_ClientStartDiscovery(client, 10000));
        usleep(i * 100);
        assert(IHS_ClientStopDiscovery(client));
        assert(!IHS_ClientStopDiscovery(client));
    }
    IHS_ClientStop(client);
    IHS_ClientThreadedJoin(client);
    IHS_ClientDestroy(client);
}

static void test_start_pairing_while_busy(void) {
    IHS_Client *client = IHS_ClientCreate(&config);
    IHS_TimerTaskStart(client->base.timers, BusyTask, NULL, 0, client);
    // Nobody answers on this port
    IHS_HostInfo host = {.hostname = "nobody", .address.port = 9, .universe = IHS_SteamUniversePublic};
    assert(IHS_IPAddressFromString(&host.address.ip, "127.0.0.1"));
    for (int i = 0; i < 20; i++) {
        // Refused until the timer has cleaned up after the last one
        while (!IHS_ClientAuthorizationRequest(client, &host, "1234")) usleep(100);
        assert(!IHS_ClientAuthorizationRequest(client, &host, "1234"));
        usleep(i * 100);
        assert(IHS_ClientAuthorizationCancel(client));
    }
    IHS_ClientStop(client);
    IHS_ClientThreadedJoin(client);
    IHS_ClientDestroy(client);
}

/** A restarted discovery used to run next to the one it replaced, so every restart sent more messages. */
static void test_restart_replaces_discovery(void) {
    IHS_Client *client = IHS_ClientCreate(&config);
    assert(IHS_ClientStartDiscovery(client, 20));
    for (int i = 0; i < 10; i++) {
        assert(IHS_ClientStopDiscovery(client));
        assert(IHS_ClientStartDiscovery(client, 20));
    }
    usleep(400000);
    IHS_ClientStop(client);
    IHS_ClientThreadedJoin(client);
    // At most one for each start, and 20 for the time since. With 11 of them running it would be more than 200.
    assert(client->discoverySeq > 0);
    assert(client->discoverySeq < 60);
    IHS_ClientDestroy(client);
}

/** An interval of 0 sends one message and is over by itself. */
static void test_single_shot_discovery(void) {
    IHS_Client *client = IHS_ClientCreate(&config);
    assert(IHS_ClientStartDiscovery(client, 0));
    while (!IHS_ClientStartDiscovery(client, 0)) usleep(100);
    while (IHS_ClientStopDiscovery(client)) usleep(100);
    IHS_ClientStop(client);
    IHS_ClientThreadedJoin(client);
    assert(client->discoverySeq == 1 || client->discoverySeq == 2);
    IHS_ClientDestroy(client);
}

int main(void) {
    /* Two threads that wait for each other never end; let the alarm end the test then. */
    alarm(20);
    IHS_Init();
    test_start_discovery_while_busy();
    test_start_pairing_while_busy();
    test_restart_replaces_discovery();
    test_single_shot_discovery();
    IHS_Quit();
    printf("client start tests OK\n");
    return 0;
}
