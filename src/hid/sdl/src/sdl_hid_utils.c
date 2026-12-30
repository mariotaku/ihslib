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

#include "sdl_hid_utils.h"

#include <string.h>

#include "ihslib/hid.h"

/** What PS4 and PS5 controllers have besides buttons and axes. EnumerateDevices @ 0x1551bc claims the same for them. */
#define PLAYSTATION_CAPS (IHS_HID_CAP_GYRO | IHS_HID_CAP_UNCALIBRATED_IMU | IHS_HID_CAP_LED | IHS_HID_CAP_LED_COLOR)

static bool HasInput(const char *mapping, const char *name);

void IHS_HIDSDLLockJoysticks(void) {
#if IHS_HID_SDL_TARGET_ATLEAST(2, 0, 7)
    SDL_LockJoysticks();
#endif
}

void IHS_HIDSDLUnlockJoysticks(void) {
#if IHS_HID_SDL_TARGET_ATLEAST(2, 0, 7)
    SDL_UnlockJoysticks();
#endif
}

bool IHS_HIDDeviceSDLGetJoystickGUIDInfo(const SDL_JoystickGUID *guid, Uint16 *vendor, Uint16 *product, Uint16 *version,
                                         Uint16 *crc16) {
    const Uint16 *guid16 = (const Uint16 *) guid->data;
    Uint16 bus = SDL_SwapLE16(guid16[0]);

    if (bus < ' ' && guid16[3] == 0x0000 && guid16[5] == 0x0000) {
        /* This GUID fits the standard form:
         * 16-bit bus
         * 16-bit CRC16 of the joystick name (can be zero)
         * 16-bit vendor ID
         * 16-bit zero
         * 16-bit product ID
         * 16-bit zero
         * 16-bit version
         * 8-bit driver identifier ('h' for HIDAPI, 'x' for XInput, etc.)
         * 8-bit driver-dependent type info
         */
        if (vendor) {
            *vendor = SDL_SwapLE16(guid16[2]);
        }
        if (product) {
            *product = SDL_SwapLE16(guid16[4]);
        }
        if (version) {
            *version = SDL_SwapLE16(guid16[6]);
        }
        if (crc16) {
            *crc16 = SDL_SwapLE16(guid16[1]);
        }
    } else {
        return false;
    }
    return true;
}

uint64_t IHS_HIDDeviceSDLMappingCaps(const char *mapping) {
    // Touchpads are left out, as nothing sends what they feel. So is IHS_HID_CAP_NINTENDO_LAYOUT: SDL2 already swaps the
    // buttons to match what is printed on them.
    uint64_t caps = IHS_HID_CAP_SDL_BINDINGS;
    if (mapping == NULL) {
        return caps | IHS_HID_CAP_ABXY | IHS_HID_CAP_DPAD | IHS_HID_CAP_LSTICK | IHS_HID_CAP_RSTICK |
               IHS_HID_CAP_STICKBTNS | IHS_HID_CAP_SHOULDERS | IHS_HID_CAP_TRIGGERS | IHS_HID_CAP_BACK |
               IHS_HID_CAP_START | IHS_HID_CAP_GUIDE;
    }
    if (HasInput(mapping, "a") && HasInput(mapping, "b") && HasInput(mapping, "x") && HasInput(mapping, "y")) {
        caps |= IHS_HID_CAP_ABXY;
    }
    if (HasInput(mapping, "dpup") && HasInput(mapping, "dpdown") && HasInput(mapping, "dpleft") &&
        HasInput(mapping, "dpright")) {
        caps |= IHS_HID_CAP_DPAD;
    }
    if (HasInput(mapping, "leftx") && HasInput(mapping, "lefty")) {
        caps |= IHS_HID_CAP_LSTICK;
    }
    if (HasInput(mapping, "rightx") && HasInput(mapping, "righty")) {
        caps |= IHS_HID_CAP_RSTICK;
    }
    if (HasInput(mapping, "leftstick") || HasInput(mapping, "rightstick")) {
        caps |= IHS_HID_CAP_STICKBTNS;
    }
    if (HasInput(mapping, "leftshoulder") || HasInput(mapping, "rightshoulder")) {
        caps |= IHS_HID_CAP_SHOULDERS;
    }
    if (HasInput(mapping, "lefttrigger") || HasInput(mapping, "righttrigger")) {
        caps |= IHS_HID_CAP_TRIGGERS;
    }
    if (HasInput(mapping, "back")) {
        caps |= IHS_HID_CAP_BACK;
    }
    if (HasInput(mapping, "start")) {
        caps |= IHS_HID_CAP_START;
    }
    if (HasInput(mapping, "guide")) {
        caps |= IHS_HID_CAP_GUIDE;
    }
    if (HasInput(mapping, "misc1")) {
        caps |= IHS_HID_CAP_CAPTURE;
    }
    const bool firstPair = HasInput(mapping, "paddle1") || HasInput(mapping, "paddle2");
    const bool secondPair = HasInput(mapping, "paddle3") || HasInput(mapping, "paddle4");
    if (firstPair || secondPair) {
        caps |= IHS_HID_CAP_GRIPS;
    }
    if (firstPair && secondPair) {
        caps |= IHS_HID_CAP_UPPER_GRIPS;
    } else if (firstPair) {
        caps |= IHS_HID_CAP_GRIPS_FLIPPED;
    }
    return caps;
}

uint64_t IHS_HIDDeviceSDLModelCaps(uint16_t vendor, uint16_t product) {
    // Before 2.0.14, ihslib has no way to read the sensors or set the light
#if IHS_HID_SDL_TARGET_ATLEAST(2, 0, 14)
    if (vendor != 0x054c /* Sony */) {
        return 0;
    }
    switch (product) {
        case 0x05c4: // DualShock 4
        case 0x09cc: // DualShock 4, second model
        case 0x0ba0: // DualShock 4 wireless adapter
        case 0x0ce6: // DualSense
        case 0x0df2: // DualSense Edge
            return PLAYSTATION_CAPS;
        default:
            return 0;
    }
#else
    (void) vendor;
    (void) product;
    return 0;
#endif
}

uint64_t IHS_HIDDeviceSDLControllerCaps(SDL_GameController *controller) {
    char *mapping = SDL_GameControllerMapping(controller);
    uint64_t caps = IHS_HIDDeviceSDLMappingCaps(mapping);
    SDL_free(mapping);
#if IHS_HID_SDL_TARGET_ATLEAST(2, 0, 14)
    if (SDL_GameControllerHasLED(controller)) {
        // SDL2 doesn't tell if it has colors
        const SDL_GameControllerType type = SDL_GameControllerGetType(controller);
        const bool color = type == SDL_CONTROLLER_TYPE_PS4 || type == SDL_CONTROLLER_TYPE_PS5;
        caps |= color ? IHS_HID_CAP_LED | IHS_HID_CAP_LED_COLOR : IHS_HID_CAP_LED;
    }
    if (SDL_GameControllerHasSensor(controller, SDL_SENSOR_GYRO)) {
        caps |= IHS_HID_CAP_GYRO | IHS_HID_CAP_UNCALIBRATED_IMU;
    }
#endif
#if IHS_HID_SDL_TARGET_ATLEAST(2, 0, 18)
    if (SDL_GameControllerHasRumble(controller)) {
        caps |= IHS_HID_CAP_RUMBLE;
    }
#else
    // Not known. If it's wrong, the host only sends rumble for nothing
    caps |= IHS_HID_CAP_RUMBLE;
#endif
    return caps;
}

#if IHS_HID_SDL_TARGET_ATLEAST(2, 0, 6)

uint64_t IHS_HIDDeviceSDLIndexCaps(int index) {
    // Another thread may close the controller
    IHS_HIDSDLLockJoysticks();
    SDL_GameController *controller = SDL_GameControllerFromInstanceID(SDL_JoystickGetDeviceInstanceID(index));
    const uint64_t openCaps = controller != NULL ? IHS_HIDDeviceSDLControllerCaps(controller) : 0;
    IHS_HIDSDLUnlockJoysticks();
    if (controller != NULL) {
        return openCaps;
    }
#if IHS_HID_SDL_TARGET_ATLEAST(2, 0, 9)
    char *mapping = SDL_GameControllerMappingForDeviceIndex(index);
#else
    char *mapping = SDL_GameControllerMappingForGUID(SDL_JoystickGetDeviceGUID(index));
#endif
    // As above, rumble isn't known. SDL_GameControllerTypeForIndex could tell the type, but leaks memory in SDL 2.32.
    uint64_t caps = IHS_HIDDeviceSDLMappingCaps(mapping) | IHS_HID_CAP_RUMBLE |
                    IHS_HIDDeviceSDLModelCaps(SDL_JoystickGetDeviceVendor(index), SDL_JoystickGetDeviceProduct(index));
    SDL_free(mapping);
    return caps;
}

#endif

/** The mapping is a GUID, a name, and then the inputs, as in "a:b0". One half of an axis has a sign: "-leftx:h0.8". */
static bool HasInput(const char *mapping, const char *name) {
    const size_t length = strlen(name);
    const char *comma = strchr(mapping, ',');
    while (comma != NULL && (comma = strchr(comma + 1, ',')) != NULL) {
        const char *input = comma + 1;
        if (*input == '+' || *input == '-') {
            input++;
        }
        if (strncmp(input, name, length) == 0 && input[length] == ':') {
            return true;
        }
    }
    return false;
}
