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
 * Announces a device with all of its texts. Nothing may be left of them once the message is sent, which the leak check
 * of the ASan build finds out.
 */

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include "session/session_pri.h"
#include "hid/manager.h"
#include "hid/provider.h"
#include "ihs_enumeration.h"

#include "test_session.h"

static int listed[1];

static IHS_HIDProvider *ProviderAlloc(const IHS_HIDProviderClass *cls) {
    IHS_HIDProvider *provider = calloc(1, sizeof(IHS_HIDProvider));
    provider->cls = cls;
    return provider;
}

static void ProviderFree(IHS_HIDProvider *provider) { free(provider); }

static IHS_Enumeration *ProviderEnumerate(IHS_HIDProvider *provider) {
    (void) provider;
    return IHS_EnumerationArrayCreate(listed, sizeof(int), 1, NULL);
}

static void ProviderDeviceInfo(IHS_HIDProvider *provider, IHS_Enumeration *enumeration, IHS_HIDDeviceInfo *info) {
    (void) provider;
    (void) enumeration;
    info->path = "test://0";
    info->product_string = "Test";
    info->serial_number = "0123456789";
}

static const IHS_HIDProviderClass ProviderClass = {
        .alloc = ProviderAlloc,
        .free = ProviderFree,
        .enumerateDevices = ProviderEnumerate,
        .deviceInfo = ProviderDeviceInfo,
};

int main(void) {
    IHS_Init();
    IHS_Session *session = IHS_TestSessionCreate();
    session->state.streamingInput = true;
    session->state.connectionState = IHS_SessionConnectionStateConnected;
    IHS_HIDProvider *provider = IHS_SessionHIDProviderCreate(&ProviderClass);
    IHS_SessionHIDAddProvider(session, provider);

    assert(IHS_SessionHIDNotifyDeviceChange(session));

    IHS_HIDManagerRemoveProvider(session->hidManager, provider);
    IHS_SessionHIDProviderDestroy(provider);
    IHS_SessionDestroy(session);
    IHS_Quit();
    return 0;
}
