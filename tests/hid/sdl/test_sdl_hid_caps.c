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
 * What a gamepad has, read from its SDL mapping. The host believes it, so nothing may be claimed that isn't there.
 */

#include <assert.h>
#include <stddef.h>

#include "ihslib/hid.h"
#include "hid/sdl/src/sdl_hid_utils.h"

#define FACE_AND_MENU "a:b0,b:b1,x:b2,y:b3,back:b6,start:b7,guide:b8,"
#define DPAD "dpup:h0.1,dpright:h0.2,dpdown:h0.4,dpleft:h0.8,"
#define STICKS "leftx:a0,lefty:a1,rightx:a3,righty:a4,leftstick:b9,rightstick:b10,"
#define SHOULDERS "leftshoulder:b4,rightshoulder:b5,lefttrigger:a2,righttrigger:a5,"
#define FULL "030000005e0400008e02000014010000,X360 Controller," FACE_AND_MENU DPAD STICKS SHOULDERS

/** Everything on a gamepad like the Xbox 360 one: bits 0 to 9, and SDL's order */
#define FULL_CAPS 0x001003ff

static const struct {
    const char *mapping;
    uint64_t caps;
} Cases[] = {
        {FULL "platform:Linux,", FULL_CAPS},
        // No mapping, so it's taken for one like that
        {NULL, FULL_CAPS},
        // Two sticks and the start button are missing
        {"0300000000000000,SNES," "a:b0,b:b1,x:b2,y:b3,back:b6," DPAD "leftshoulder:b4,rightshoulder:b5,",
                IHS_HID_CAP_SDL_BINDINGS | IHS_HID_CAP_ABXY | IHS_HID_CAP_DPAD | IHS_HID_CAP_SHOULDERS |
                IHS_HID_CAP_BACK},
        // Half of the diamond, half of the D-pad and half a stick aren't one
        {"0300000000000000,Half," "a:b0,b:b1,dpup:b2,dpdown:b3,leftx:a0,", IHS_HID_CAP_SDL_BINDINGS},
        // Hat or buttons that stand in for a stick, each for one half of an axis
        {"0300000000000000,Arcade," "a:b0,b:b1,x:b2,y:b3,-leftx:h0.8,+leftx:h0.2,-lefty:h0.1,+lefty:h0.4,",
                IHS_HID_CAP_SDL_BINDINGS | IHS_HID_CAP_ABXY | IHS_HID_CAP_LSTICK},
        // A share button
        {FULL "misc1:b11,", FULL_CAPS | IHS_HID_CAP_CAPTURE},
        // Paddles: four, the first pair, the second pair, and only one
        {FULL "paddle1:b12,paddle2:b13,paddle3:b14,paddle4:b15,",
                FULL_CAPS | IHS_HID_CAP_GRIPS | IHS_HID_CAP_UPPER_GRIPS},
        {FULL "paddle1:b12,paddle2:b13,", FULL_CAPS | IHS_HID_CAP_GRIPS | IHS_HID_CAP_GRIPS_FLIPPED},
        {FULL "paddle3:b12,paddle4:b13,", FULL_CAPS | IHS_HID_CAP_GRIPS},
        {FULL "paddle1:b12,paddle3:b13,", FULL_CAPS | IHS_HID_CAP_GRIPS | IHS_HID_CAP_UPPER_GRIPS},
        // Not claimed, as ihslib doesn't send what it feels
        {FULL "touchpad:b12,", FULL_CAPS},
        // The name isn't an input, even if it looks like one
        {"0300000000000000,misc1:b0 paddle1:b0,", IHS_HID_CAP_SDL_BINDINGS},
        {"", IHS_HID_CAP_SDL_BINDINGS},
};

int main(void) {
    for (size_t i = 0; i < sizeof(Cases) / sizeof(Cases[0]); i++) {
        assert(IHS_HIDDeviceSDLMappingCaps(Cases[i].mapping) == Cases[i].caps);
    }
    // DualSense, an Xbox pad, and something else from Sony
#if IHS_HID_SDL_TARGET_ATLEAST(2, 0, 14)
    const uint64_t light = IHS_HID_CAP_LED | IHS_HID_CAP_LED_COLOR, motion = IHS_HID_CAP_GYRO;
    assert((IHS_HIDDeviceSDLModelCaps(0x054c, 0x0ce6) & (light | motion)) == (light | motion));
#else
    // ihslib can use neither its light nor its sensors with such an old SDL
    assert(IHS_HIDDeviceSDLModelCaps(0x054c, 0x0ce6) == 0);
#endif
    assert(IHS_HIDDeviceSDLModelCaps(0x045e, 0x0ce6) == 0);
    assert(IHS_HIDDeviceSDLModelCaps(0x054c, 0x0001) == 0);
    return 0;
}
