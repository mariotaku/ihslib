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

/*
 * Disconnecting from a host that sends nothing, neither a reply nor its video. The session thread waits for a packet that
 * never comes, so something else has to end the wait. With real Steam gone silent in the middle of a stream, the
 * client never finished disconnecting.
 */

#include <arpa/inet.h>
#include <assert.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "ihs_timer.h"
#include "test_session.h"

/* A socket that takes what the session sends and never answers. */
static int SilentHostOpen(uint16_t *port) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    assert(fd >= 0);
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t length = sizeof(address);
    assert(bind(fd, (struct sockaddr *) &address, length) == 0);
    assert(getsockname(fd, (struct sockaddr *) &address, &length) == 0);
    struct timeval timeout = {.tv_sec = 5};
    assert(setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0);
    *port = ntohs(address.sin_port);
    return fd;
}

int main(void) {
    /* A session that doesn't end hangs in the join; let the alarm end the test then. */
    alarm(20);
    IHS_Init();
    IHS_SessionInfo info = {.sessionKeyLen = 32};
    int host = SilentHostOpen(&info.address.port);
    assert(IHS_IPAddressFromString(&info.address.ip, "127.0.0.1"));
    static const uint8_t secretKey[32] = {1};
    const IHS_ClientConfig config = {1, secretKey, "test"};
    IHS_Session *session = IHS_SessionCreate(&config, &info);
    assert(IHS_SessionConnect(session));

    /* Once the first packet is here, the session is running. The application may try to send input all the time, which
     * is refused until the session is connected. */
    uint8_t packet[2048];
    do {
        assert(!IHS_SessionSendMouseMotionRelative(session, 0, 1, 1));
    } while (recv(host, packet, sizeof(packet), MSG_DONTWAIT) <= 0);

    uint64_t asked = IHS_TimerNow();
    IHS_SessionDisconnect(session);
    IHS_SessionThreadedJoin(session);
    /* It tells the host 11 times, 100 ms apart. */
    assert(IHS_TimerNow() - asked < 5000);

    IHS_SessionDestroy(session);
    close(host);
    IHS_Quit();
    return 0;
}
