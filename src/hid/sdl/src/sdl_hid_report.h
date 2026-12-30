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

#include <SDL2/SDL.h>

typedef enum IHS_HIDStateSDLFlags {
    /** The host turned the motion sensors on */
    IHS_HID_STATE_SDL_GYRO = 0x2,
    IHS_HID_STATE_SDL_ACCEL = 0x4,
} IHS_HIDStateSDLFlags;

typedef struct __attribute__((__packed__)) IHS_HIDReportSDL {
    int16_t axes[6];
    /** IHS_HIDStateSDLFlags */
    uint32_t flags;
    /** A bit for each SDL_GameControllerButton. Paddles start at bit 16. */
    uint32_t buttons;
    uint8_t padding1[7];
    uint8_t reportUnknown;
    int16_t gyro[3];
    int16_t accel[3];
    int16_t touch[2];
    uint8_t padding2[4];
} IHS_HIDStateSDL;

_Static_assert(sizeof(IHS_HIDStateSDL) == 48, "");

bool IHS_HIDReportSDLInit(IHS_HIDStateSDL *report);

bool IHS_HIDReportSDLSetRequestedReportVersion(IHS_HIDStateSDL *report, uint8_t version);

void IHS_HIDReportSDLSetSensorsEnabled(IHS_HIDStateSDL *report, bool enabled);

bool IHS_HIDReportSDLSetButton(IHS_HIDStateSDL *report, SDL_GameControllerButton button, bool pressed);

bool IHS_HIDReportSDLSetAxis(IHS_HIDStateSDL *report, SDL_GameControllerAxis axis, int16_t value);

bool IHS_HIDReportSDLSetAccel(IHS_HIDStateSDL *report, const float accel[3]);

bool IHS_HIDReportSDLSetGyro(IHS_HIDStateSDL *report, const float gyro[3]);

/** Release everything. What the host set stays: the version, and whether the sensors are on. */
bool IHS_HIDReportSDLClear(IHS_HIDStateSDL *report);