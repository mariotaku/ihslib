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

#pragma once

#include <SDL2/SDL.h>

#include <stdbool.h>
#include <stdint.h>

/** Values of SDL3's SDL_PowerState, which the host expects. */
typedef enum IHS_HIDPowerStateSDL {
    IHS_HID_POWER_STATE_SDL_UNKNOWN = 0,
    IHS_HID_POWER_STATE_SDL_ON_BATTERY = 1,
} IHS_HIDPowerStateSDL;

typedef struct __attribute__((__packed__)) IHS_HIDBatterySDL {
    bool wireless;
    /** IHS_HIDPowerStateSDL */
    uint8_t state;
    /** 100 if it isn't known */
    uint8_t percent;
} IHS_HIDBatterySDL;

typedef enum IHS_HIDConnectionSDL {
    /** XInput doesn't tell */
    IHS_HID_CONNECTION_SDL_UNKNOWN = 0,
    IHS_HID_CONNECTION_SDL_WIRED = 1,
    IHS_HID_CONNECTION_SDL_BLUETOOTH = 2,
    /** Wireless with its own adapter */
    IHS_HID_CONNECTION_SDL_WIRELESS = 3,
} IHS_HIDConnectionSDL;

/**
 * SDL2 only knows a few levels of the battery, so this takes the most that each stands for. A controller that runs on
 * its battery counts as wireless.
 */
IHS_HIDBatterySDL IHS_HIDDeviceSDLBattery(SDL_JoystickPowerLevel level, const SDL_JoystickGUID *guid);

IHS_HIDConnectionSDL IHS_HIDDeviceSDLConnection(SDL_JoystickPowerLevel level, const SDL_JoystickGUID *guid);
