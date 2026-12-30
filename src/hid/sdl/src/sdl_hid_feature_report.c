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
#include "sdl_hid_common.h"
#include "sdl_hid_power.h"
#include "sdl_hid_utils.h"

#include <string.h>

typedef enum GetFeatureReportCommand {
    GetFeatureReportGetPowerLevel = 0x02,
    GetFeatureReportGetCaps = 0x04,
    GetFeatureReportGetSerial = 0x07,
    // The next three are from 0x520200 in the client that came with Steam in December 2026
    GetFeatureReportGetFirmwareVersion = 0x0c,
    GetFeatureReportGetBattery = 0x0f,
    GetFeatureReportGetConnection = 0x10,
} GetFeatureReportCommand;

/**
 * @see https://github.com/libsdl-org/SDL/blob/53dea9830964eee8b5c2a7ee0a65d6e268dc78a1/src/joystick/controller_type.h
 */
typedef enum EControllerType {
    k_ControllerTypeNone = -1,
    k_ControllerTypeUnknown = 0,

    // Steam Controllers
    k_ControllerTypeUnknownSteamController = 1,
    k_ControllerTypeSteamController = 2,
    k_ControllerTypeSteamControllerV2 = 3,

    // Other Controllers
    k_ControllerTypeUnknownNonSteamController = 30,
    k_ControllerTypeXBox360Controller = 31,
    k_ControllerTypeXBoxOneController = 32,
    k_ControllerTypePS3Controller = 33,
    k_ControllerTypePS4Controller = 34,
    k_ControllerTypeWiiController = 35,
    k_ControllerTypeAppleController = 36,
    k_ControllerTypeAndroidController = 37,
    k_ControllerTypeSwitchProController = 38,
    k_ControllerTypeSwitchJoyConLeft = 39,
    k_ControllerTypeSwitchJoyConRight = 40,
    k_ControllerTypeSwitchJoyConPair = 41,
    k_ControllerTypeSwitchInputOnlyController = 42,
    k_ControllerTypeMobileTouch = 43,
    k_ControllerTypeXInputSwitchController = 44,  // Client-side only, used to mark Switch-compatible controllers as not supporting Switch controller protocol
    k_ControllerTypePS5Controller = 45,
    k_ControllerTypeXboxEliteController = 46,
    k_ControllerTypeLastController, // Don't add game controllers below this enumeration - this enumeration can change value
} EControllerType;

/** Kind of controller, for how Steam shows it. There are more for a few models, such as the GameCube controller. */
#define DEVICE_STYLE_GAMEPAD 1

/** From the client that came with Steam in December 2026 */
typedef struct __attribute__((__packed__)) {
    bool valid;
    bool xinput;
    EControllerType controllerType: 32;
    /** The lower 3 bits are the player if it uses XInput, otherwise all of them are set. The next one is always set. */
    uint8_t player: 4;
    uint8_t gameCube: 1;
    /** Bits 31 to 33 of the capabilities */
    uint8_t caps31: 3;
    /** Bits 34 and 35 */
    uint8_t caps34: 2;
    uint8_t padding1: 3;
    /** Bit 39 */
    uint8_t caps39: 1;
    uint8_t padding2: 2;
    uint8_t padding3[2];
    bool hid;
    uint32_t style;
    /** Bits 0 to 30 of the capabilities, and 31 again */
    uint32_t caps;
    uint8_t guidEnd;
} DeviceFeatureReport;

_Static_assert(sizeof(DeviceFeatureReport) == 20, "");

bool IsXinputDevice(const SDL_JoystickGUID *guid);

bool IsHIDAPIDevice(const SDL_JoystickGUID *guid);

EControllerType InferControllerType(const SDL_JoystickGUID *guid);

static SDL_JoystickPowerLevel PowerLevel(IHS_HIDDeviceSDL *sdl);

int IHS_HIDDeviceSDLGetFeatureReport(IHS_HIDDevice *device, const uint8_t *reportNumber, size_t reportNumberLen,
                                     IHS_Buffer *dest, size_t length) {
    if (reportNumberLen < 1) return -1;
    IHS_HIDDeviceSDL *sdl = (IHS_HIDDeviceSDL *) device;
    // The report number and 20 bytes, whatever the report has to say: GetFeatureReport @ 0x153620
    uint8_t report[1 + 20] = {reportNumber[0]};
    switch (reportNumber[0]) {
        case GetFeatureReportGetSerial: {
#if IHS_HID_SDL_TARGET_ATLEAST(2, 0, 14)
            const char *serial = SDL_GameControllerGetSerial(sdl->controller);
            if (serial != NULL) {
                SDL_strlcpy((char *) &report[1], serial, 20);
            }
#endif
            break;
        }
        case GetFeatureReportGetPowerLevel: {
            report[1] = (uint8_t) PowerLevel(sdl);
            break;
        }
        case GetFeatureReportGetFirmwareVersion: {
#if IHS_HID_SDL_TARGET_ATLEAST(2, 24, 0)
            const uint16_t version = SDL_GameControllerGetFirmwareVersion(sdl->controller);
            memcpy(&report[1], &version, sizeof(version));
#endif
            break;
        }
        case GetFeatureReportGetBattery: {
            const SDL_JoystickGUID guid = SDL_JoystickGetGUID(SDL_GameControllerGetJoystick(sdl->controller));
            const IHS_HIDBatterySDL battery = IHS_HIDDeviceSDLBattery(PowerLevel(sdl), &guid);
            memcpy(&report[1], &battery, sizeof(battery));
            break;
        }
        case GetFeatureReportGetConnection: {
            const SDL_JoystickGUID guid = SDL_JoystickGetGUID(SDL_GameControllerGetJoystick(sdl->controller));
            const uint32_t connection = IHS_HIDDeviceSDLConnection(PowerLevel(sdl), &guid);
            memcpy(&report[1], &connection, sizeof(connection));
            break;
        }
        case GetFeatureReportGetCaps: {
            uint8_t player = 7;
            SDL_JoystickGUID guid = SDL_JoystickGetGUID(SDL_GameControllerGetJoystick(sdl->controller));

            bool xinput = IsXinputDevice(&guid);
            // Initialize so the xinput-true branch doesn't leak uninitialized stack
            // contents through the wire report (DeviceFeatureReport.controllerType below).
            EControllerType controllerType = k_ControllerTypeUnknown;
            if (xinput) {
#if IHS_HID_SDL_TARGET_ATLEAST(2, 0, 9)
                player = SDL_GameControllerGetPlayerIndex(sdl->controller) & 7;
#else
                player = sdl->playerIndex & 7;
#endif
            } else {
#if IHS_HID_SDL_TARGET_ATLEAST(2, 0, 12)
                switch (SDL_GameControllerGetType(sdl->controller)) {
                    case SDL_CONTROLLER_TYPE_XBOX360:
                        controllerType = k_ControllerTypeXBox360Controller;
                        break;
                    case SDL_CONTROLLER_TYPE_XBOXONE:
                        controllerType = k_ControllerTypeXBoxOneController;
                        break;
                    case SDL_CONTROLLER_TYPE_PS3:
                        controllerType = k_ControllerTypePS3Controller;
                        break;
                    case SDL_CONTROLLER_TYPE_PS4:
                        controllerType = k_ControllerTypePS4Controller;
                        break;
                    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO:
                        controllerType = k_ControllerTypeSwitchProController;
                        break;
                    case SDL_CONTROLLER_TYPE_VIRTUAL:
                        controllerType = k_ControllerTypeMobileTouch;
                        break;
                    case SDL_CONTROLLER_TYPE_PS5:
                        controllerType = k_ControllerTypePS5Controller;
                        break;
#if SDL_VERSION_ATLEAST(2, 0, 16)
                    case SDL_CONTROLLER_TYPE_AMAZON_LUNA:
                        controllerType = k_ControllerTypeXBoxOneController;
                        break;
                    case SDL_CONTROLLER_TYPE_GOOGLE_STADIA:
                        controllerType = k_ControllerTypeUnknownNonSteamController;
                        break;
#endif
#if SDL_VERSION_ATLEAST(2, 24, 0)
                    case SDL_CONTROLLER_TYPE_NVIDIA_SHIELD:
                        controllerType = k_ControllerTypeXBoxOneController;
                        break;
                    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
                        controllerType = k_ControllerTypeSwitchJoyConLeft;
                        break;
                    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
                        controllerType = k_ControllerTypeSwitchJoyConRight;
                        break;
                    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
                        controllerType = k_ControllerTypeSwitchJoyConPair;
                        break;
#endif
                    default:
                        controllerType = k_ControllerTypeUnknownNonSteamController;
                        break;
                }
#else
                controllerType = InferControllerType(&guid);
#endif
            }
            uint64_t caps = IHS_HIDDeviceSDLControllerCaps(sdl->controller);
            DeviceFeatureReport attributes = {
                    .valid = true,
                    .xinput = xinput,
                    .controllerType = controllerType,
                    .player = player | 8,
                    .caps31 = (caps >> 31) & 7,
                    .caps34 = (caps >> 34) & 3,
                    .caps39 = (caps >> 39) & 1,
                    .hid = IsHIDAPIDevice(&guid),
                    .style = DEVICE_STYLE_GAMEPAD,
                    .caps = (uint32_t) caps,
                    .guidEnd = guid.data[15],
            };
            memcpy(&report[1], &attributes, 20);
            break;
        }
        default: {
            // A single 0 says that the report isn't known. With the number in front it would look like a
            // real answer.
            return (int) IHS_BufferFillMem(dest, 0, 0, length < 1 ? length : 1);
        }
    }
    return (int) IHS_BufferWriteMem(dest, 0, report, length < sizeof(report) ? length : sizeof(report));
}

static SDL_JoystickPowerLevel PowerLevel(IHS_HIDDeviceSDL *sdl) {
#if IHS_HID_SDL_TARGET_ATLEAST(2, 0, 4)
    return SDL_JoystickCurrentPowerLevel(SDL_GameControllerGetJoystick(sdl->controller));
#else
    (void) sdl;
    return SDL_JOYSTICK_POWER_UNKNOWN;
#endif
}

bool IsXinputDevice(const SDL_JoystickGUID *guid) {
    return guid->data[14] == 'x';
}

bool IsHIDAPIDevice(const SDL_JoystickGUID *guid) {
    return guid->data[14] == 'h';
}

enum UsbVendorId {
    UsbVendorIdMicrosoft = 0x045e,
    UsbVendorIdSony = 0x054c,
    UsbVendorIdNintendo = 0x057e,
    UsbVendorIdValve = 0x28de,
};

EControllerType InferControllerType(const SDL_JoystickGUID *guid) {
    uint16_t vendorId, productId;
    if (!IHS_HIDDeviceSDLGetJoystickGUIDInfo(guid, &vendorId, &productId, NULL, NULL)) {
        return k_ControllerTypeUnknownNonSteamController;
    }
    switch (vendorId) {
        case UsbVendorIdMicrosoft: {
            return k_ControllerTypeXBoxOneController;
        }
        case UsbVendorIdSony: {
            return k_ControllerTypePS4Controller;
        }
        case UsbVendorIdNintendo: {
            return k_ControllerTypeXInputSwitchController;
        }
        case UsbVendorIdValve: {
            return k_ControllerTypeSteamController;
        }
        default: {
            return k_ControllerTypeUnknownNonSteamController;
        }
    }
}