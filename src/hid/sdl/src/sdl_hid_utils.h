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

#include <SDL2/SDL.h>

#include <stdbool.h>
#include <stdint.h>

#include "ihslib/hid/sdl.h"

bool IHS_HIDDeviceSDLGetJoystickGUIDInfo(const SDL_JoystickGUID *guid, Uint16 *vendor, Uint16 *product, Uint16 *version,
                                         Uint16 *crc16);

/**
 * While the joysticks are locked, no other thread can open, close or unplug one. SDL has this lock since 2.0.7. Don't
 * call the application meanwhile, as it may have locks of its own.
 */
void IHS_HIDSDLLockJoysticks(void);

void IHS_HIDSDLUnlockJoysticks(void);

/**
 * Buttons and axes of a gamepad: GetSteamInputCaps @ 0x1a35a0 in streaming_client_920 reads them from the mapping too.
 * @param mapping Mapping from SDL. NULL is a gamepad with everything that all of them have
 * @return IHS_HID_CAP_* values
 */
uint64_t IHS_HIDDeviceSDLMappingCaps(const char *mapping);

/** What a model has besides buttons and axes, for one that isn't open. 0 if it isn't known. */
uint64_t IHS_HIDDeviceSDLModelCaps(uint16_t vendor, uint16_t product);

/** Everything SDL knows about an open gamepad. */
uint64_t IHS_HIDDeviceSDLControllerCaps(SDL_GameController *controller);

#if IHS_HID_SDL_TARGET_ATLEAST(2, 0, 6)

/**
 * The same for the joystick at an index, which may not be open. SDL can't tell then if it has rumble, a light or motion
 * sensors, so this goes by the model.
 */
uint64_t IHS_HIDDeviceSDLIndexCaps(int index);

#endif
