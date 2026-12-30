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
 * Only gamepads are listed, wherever they are among the joysticks.
 */

#include <SDL2/SDL.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "ihslib.h"
#include "ihslib/hid.h"
#include "ihslib/hid/sdl.h"

#include "hid/provider.h"
#include "ihs_enumeration.h"

#if IHS_HID_SDL_TARGET_ATLEAST(2, 0, 6)

static void ListExpecting(IHS_HIDProvider *provider, size_t count, const int indices[]) {
    IHS_Enumeration *enumeration = IHS_HIDProviderEnumerateDevices(provider);
    assert(IHS_EnumerationCount(enumeration) == count);
    // It starts at the first gamepad, and does so again after a reset
    for (int round = 0; round < 2; round++) {
        size_t listed = 0;
        for (; !IHS_EnumerationEnded(enumeration); IHS_EnumerationNext(enumeration)) {
            IHS_HIDDeviceInfo info = {NULL};
            IHS_HIDProviderDeviceInfo(provider, enumeration, &info);
            assert(listed < count);
            char path[16];
            snprintf(path, sizeof(path), "sdl://%d", SDL_JoystickGetDeviceInstanceID(indices[listed++]));
            assert(strcmp(info.path, path) == 0);
        }
        assert(listed == count);
        IHS_EnumerationReset(enumeration);
    }
    IHS_EnumerationFree(enumeration);
}

#endif

int main(void) {
    IHS_Init();
    SDL_Init(SDL_INIT_GAMECONTROLLER);
#if IHS_HID_SDL_TARGET_ATLEAST(2, 0, 6)
    IHS_HIDProvider *provider = IHS_HIDProviderSDLCreateManaged();
    ListExpecting(provider, 0, NULL);
    assert(SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_WHEEL, 4, 8, 0) == 0);
    ListExpecting(provider, 0, NULL);
    assert(SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER, 6, 16, 0) == 1);
    ListExpecting(provider, 1, (const int[]) {1});
    assert(SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_THROTTLE, 4, 8, 0) == 2);
    assert(SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER, 6, 16, 0) == 3);
    ListExpecting(provider, 2, (const int[]) {1, 3});
    IHS_HIDProviderSDLDestroy(provider);
#endif
    SDL_Quit();
    IHS_Quit();
    return 0;
}
