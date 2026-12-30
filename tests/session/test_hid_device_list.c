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

/*
 * Announces devices, and checks what the host is told. Nothing may be left of their texts once the message is sent,
 * which the leak check of the ASan build finds out.
 */

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include "session/session_pri.h"
#include "session/frame.h"
#include "hid/manager.h"
#include "hid/provider.h"
#include "ihs_enumeration.h"
#include "ihs_queue.h"
#include "protobuf/hiddevices.pb-c.h"
#include "protobuf/remoteplay.pb-c.h"

#include "test_session.h"

/** The definition in session.c. Keep the two in step. */
typedef struct IHS_QueueItem {
    IHS_SessionPacket packet;
    bool retransmit;
} QueuedPacket;

/** Paths of the devices. NULL is one that was unplugged after the provider listed it. */
static const char *listed[8];
static size_t listedCount;
/** How many devices the provider says there are, before one more is plugged in or it's asked for them */
static size_t claimedCount;

/** An array, except for what it says about its size */
static size_t EnumerationCount(const IHS_Enumeration *enumeration) {
    (void) enumeration;
    return claimedCount;
}

static IHS_HIDProvider *ProviderAlloc(const IHS_HIDProviderClass *cls) {
    IHS_HIDProvider *provider = calloc(1, sizeof(IHS_HIDProvider));
    provider->cls = cls;
    return provider;
}

static void ProviderFree(IHS_HIDProvider *provider) { free(provider); }

static IHS_Enumeration *ProviderEnumerate(IHS_HIDProvider *provider) {
    (void) provider;
    IHS_Enumeration *enumeration = IHS_EnumerationArrayCreate(listed, sizeof(listed[0]), listedCount, NULL);
    static IHS_EnumerationClass cls;
    cls = *enumeration->cls;
    cls.count = EnumerationCount;
    enumeration->cls = &cls;
    return enumeration;
}

static void ProviderDeviceInfo(IHS_HIDProvider *provider, IHS_Enumeration *enumeration, IHS_HIDDeviceInfo *info) {
    (void) provider;
    info->path = *(const char **) IHS_EnumerationGet(enumeration);
    if (info->path == NULL) {
        return;
    }
    info->product_string = "Test";
    info->serial_number = "0123456789";
}

static const IHS_HIDProviderClass ProviderClass = {
        .alloc = ProviderAlloc,
        .free = ProviderFree,
        .enumerateDevices = ProviderEnumerate,
        .deviceInfo = ProviderDeviceInfo,
};

/** List devices for the host, and check that it's told about the ones that are still there. */
static void ListExpecting(IHS_Session *session, size_t claimed, size_t count, const char *const paths[]) {
    static uint64_t sequence = 0;
    claimedCount = claimed;
    listedCount = count;
    memcpy(listed, paths, count * sizeof(listed[0]));
    assert(IHS_SessionHIDNotifyDeviceChange(session));

    QueuedPacket *queued = IHS_QueuePoll(session->sendQueue);
    assert(queued != NULL);
    IHS_Buffer cipher = queued->packet.body, plain = IHS_BUFFER_INIT(1024, 8192);
    IHS_BufferOffsetBy(&cipher, 1);
    uint64_t actual;
    assert(IHS_SessionFrameDecrypt(session, &cipher, &plain, sequence++, &actual) == IHS_SessionFrameDecryptOK);
    CRemoteHIDMsg *wrapped = cremote_hidmsg__unpack(NULL, plain.size, IHS_BufferPointer(&plain));
    assert(wrapped != NULL);
    CHIDMessageFromRemote *message = chidmessage_from_remote__unpack(NULL, wrapped->data.len, wrapped->data.data);
    assert(message != NULL && message->command_case == CHIDMESSAGE_FROM_REMOTE__COMMAND_UPDATE_DEVICE_LIST);
    size_t told = 0;
    for (size_t i = 0; i < count; i++) {
        if (paths[i] == NULL) continue;
        assert(told < message->update_device_list->n_devices);
        const CHIDDeviceInfo *info = message->update_device_list->devices[told++];
        assert(strcmp(info->path, paths[i]) == 0);
        assert(strcmp(info->product_string, "Test") == 0);
        assert(strcmp(info->serial_number, "0123456789") == 0);
    }
    assert(told == message->update_device_list->n_devices);

    chidmessage_from_remote__free_unpacked(message, NULL);
    cremote_hidmsg__free_unpacked(wrapped, NULL);
    IHS_BufferClear(&plain, true);
    IHS_SessionPacketClear(&queued->packet, true);
    IHS_QueueItemFree(queued);
}

int main(void) {
    IHS_Init();
    IHS_Session *session = IHS_TestSessionCreate();
    session->state.streamingInput = true;
    session->state.connectionState = IHS_SessionConnectionStateConnected;
    IHS_HIDProvider *provider = IHS_SessionHIDProviderCreate(&ProviderClass);
    IHS_SessionHIDAddProvider(session, provider);

    ListExpecting(session, 0, 0, (const char *[]) {NULL});
    ListExpecting(session, 1, 1, (const char *[]) {"test://0"});
    // More devices than the provider said, as some were plugged in just then
    ListExpecting(session, 1, 4, (const char *[]) {"test://0", "test://1", "test://2", "test://3"});
    ListExpecting(session, 0, 1, (const char *[]) {"test://0"});
    // Unplugged just then
    ListExpecting(session, 3, 3, (const char *[]) {"test://0", NULL, "test://2"});
    ListExpecting(session, 1, 1, (const char *[]) {NULL});

    IHS_HIDManagerRemoveProvider(session->hidManager, provider);
    IHS_SessionHIDProviderDestroy(provider);
    IHS_SessionDestroy(session);
    IHS_Quit();
    return 0;
}
