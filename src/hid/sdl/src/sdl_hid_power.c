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

#include "sdl_hid_power.h"

/** SDL_HARDWARE_BUS_BLUETOOTH in SDL's source */
#define BUS_BLUETOOTH 0x05

static bool IsBluetooth(const SDL_JoystickGUID *guid);

static bool IsOnBattery(SDL_JoystickPowerLevel level);

IHS_HIDBatterySDL IHS_HIDDeviceSDLBattery(SDL_JoystickPowerLevel level, const SDL_JoystickGUID *guid) {
    IHS_HIDBatterySDL battery = {
            .wireless = IsOnBattery(level) || IsBluetooth(guid),
            .state = IsOnBattery(level) ? IHS_HID_POWER_STATE_SDL_ON_BATTERY : IHS_HID_POWER_STATE_SDL_UNKNOWN,
            .percent = 100,
    };
    switch (level) {
        case SDL_JOYSTICK_POWER_EMPTY:
            battery.percent = 5;
            break;
        case SDL_JOYSTICK_POWER_LOW:
            battery.percent = 20;
            break;
        case SDL_JOYSTICK_POWER_MEDIUM:
            battery.percent = 70;
            break;
        default:
            break;
    }
    return battery;
}

IHS_HIDConnectionSDL IHS_HIDDeviceSDLConnection(SDL_JoystickPowerLevel level, const SDL_JoystickGUID *guid) {
    if (guid->data[14] == 'x') {
        return IHS_HID_CONNECTION_SDL_UNKNOWN;
    }
    if (IsBluetooth(guid)) {
        return IHS_HID_CONNECTION_SDL_BLUETOOTH;
    }
    return IsOnBattery(level) ? IHS_HID_CONNECTION_SDL_WIRELESS : IHS_HID_CONNECTION_SDL_WIRED;
}

static bool IsBluetooth(const SDL_JoystickGUID *guid) {
    return guid->data[0] == BUS_BLUETOOTH;
}

static bool IsOnBattery(SDL_JoystickPowerLevel level) {
    return level >= SDL_JOYSTICK_POWER_EMPTY && level <= SDL_JOYSTICK_POWER_FULL;
}
