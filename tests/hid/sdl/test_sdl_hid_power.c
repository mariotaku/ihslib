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
 * What the host is told about the battery and the connection. The numbers are the ones that Steam's own client sends.
 */

#include <assert.h>
#include <stddef.h>
#include <string.h>

#include "hid/sdl/src/sdl_hid_power.h"

#define BLUETOOTH {.data = {0x05}}
#define USB {.data = {0x03}}
#define XINPUT {.data = {0x03, [14] = 'x'}}

static const struct {
    SDL_JoystickPowerLevel level;
    SDL_JoystickGUID guid;
    /** Wireless, state, percent */
    uint8_t battery[3];
    uint32_t connection;
} Cases[] = {
        // With a cable, SDL2 doesn't tell if it's charging
        {SDL_JOYSTICK_POWER_WIRED, USB, {0, 0, 100}, 1},
        {SDL_JOYSTICK_POWER_UNKNOWN, USB, {0, 0, 100}, 1},
        // On its battery without Bluetooth, so it has its own adapter
        {SDL_JOYSTICK_POWER_EMPTY, USB, {1, 1, 5}, 3},
        {SDL_JOYSTICK_POWER_LOW, USB, {1, 1, 20}, 3},
        {SDL_JOYSTICK_POWER_MEDIUM, USB, {1, 1, 70}, 3},
        {SDL_JOYSTICK_POWER_FULL, USB, {1, 1, 100}, 3},
        {SDL_JOYSTICK_POWER_LOW, BLUETOOTH, {1, 1, 20}, 2},
        {SDL_JOYSTICK_POWER_UNKNOWN, BLUETOOTH, {1, 0, 100}, 2},
        // XInput doesn't tell how it's connected
        {SDL_JOYSTICK_POWER_MEDIUM, XINPUT, {1, 1, 70}, 0},
};

int main(void) {
    for (size_t i = 0; i < sizeof(Cases) / sizeof(Cases[0]); i++) {
        const IHS_HIDBatterySDL battery = IHS_HIDDeviceSDLBattery(Cases[i].level, &Cases[i].guid);
        assert(sizeof(battery) == 3);
        assert(memcmp(&battery, Cases[i].battery, 3) == 0);
        assert(IHS_HIDDeviceSDLConnection(Cases[i].level, &Cases[i].guid) == Cases[i].connection);
    }
    return 0;
}
