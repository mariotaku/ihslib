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

#include <stdbool.h>
#include <stdint.h>
#include <wchar.h>

#include "buffer.h"
#include "enumeration.h"

typedef struct IHS_Session IHS_Session;

typedef struct IHS_HIDDevice IHS_HIDDevice;

typedef struct IHS_HIDManager IHS_HIDManager;

typedef struct IHS_HIDDeviceInfo IHS_HIDDeviceInfo;

#pragma clang diagnostic push
#pragma ide diagnostic ignored "OCUnusedGlobalDeclarationInspection"
/**
 * What a gamepad has, as the host is told. Names and values are from Steam's own interface (ATTRIBCAP_*, December 2026).
 * The rest are the IHS_HID_CAP_* macros below, as an enum can't hold them.
 *
 * Steam believes these. For example, it only sets the light of a gamepad with IHS_HID_CAP_LED_COLOR.
 */
typedef enum IHS_HIDDeviceCaps {
    IHS_HID_CAP_ABXY = 0x00000001,
    IHS_HID_CAP_DPAD = 0x00000002,
    IHS_HID_CAP_LSTICK = 0x00000004,
    IHS_HID_CAP_RSTICK = 0x00000008,
    IHS_HID_CAP_STICKBTNS = 0x00000010,
    IHS_HID_CAP_SHOULDERS = 0x00000020,
    IHS_HID_CAP_TRIGGERS = 0x00000040,
    IHS_HID_CAP_BACK = 0x00000080,
    IHS_HID_CAP_START = 0x00000100,
    IHS_HID_CAP_GUIDE = 0x00000200,
    /** Any button on the back */
    IHS_HID_CAP_GRIPS = 0x00000400,
    IHS_HID_CAP_GYRO = 0x00000800,
    IHS_HID_CAP_TRACKPAD = 0x00001000,
    IHS_HID_CAP_HAPTICS = 0x00002000,
    IHS_HID_CAP_RUMBLE = 0x00004000,
    IHS_HID_CAP_PRESSURE = 0x00008000,
    /** A light, possibly with a single color */
    IHS_HID_CAP_LED = 0x00010000,
    IHS_HID_CAP_LED_COLOR = 0x00020000,
    /** The motion sensors need calibration by Steam. Steam's client says this of every gyro that SDL reads. */
    IHS_HID_CAP_UNCALIBRATED_IMU = 0x00040000,
    IHS_HID_CAP_GENERATED_SERIAL = 0x00080000,
    /** Buttons are in SDL's order. Steam's client says this of every gamepad. */
    IHS_HID_CAP_SDL_BINDINGS = 0x00100000,
    IHS_HID_CAP_EMULATED_RUMBLE = 0x00200000,
    /** Two buttons on each side of the back. Comes with IHS_HID_CAP_GRIPS. */
    IHS_HID_CAP_UPPER_GRIPS = 0x00400000,
    /** The capture, share or microphone button. It's SDL_CONTROLLER_BUTTON_MISC1. */
    IHS_HID_CAP_CAPTURE = 0x00800000,
    /** Sticks that feel a touch */
    IHS_HID_CAP_TOUCH_STICKS = 0x01000000,
    /** The trackpad is in the middle, as on PS4 and PS5 controllers. Comes with IHS_HID_CAP_TRACKPAD. */
    IHS_HID_CAP_CENTER_TRACKPAD = 0x02000000,
    /** A is on the right and B at the bottom, while the state has the bottom one as A */
    IHS_HID_CAP_NINTENDO_LAYOUT = 0x04000000,
    /** The system takes the guide button for itself */
    IHS_HID_CAP_CANT_READ_GUIDE = 0x08000000,
    /** Of the buttons on the back, there are only SDL's paddles 1 and 2. Comes with IHS_HID_CAP_GRIPS. */
    IHS_HID_CAP_GRIPS_FLIPPED = 0x10000000,
    /** Lights that show the number of the player */
    IHS_HID_CAP_PLAYER_LED = 0x20000000,
    IHS_HID_CAP_AUX_CAPACITANCE = 0x40000000,

    /* Names from before the meaning was known. The values are the same. */
    IHS_HID_CAP_PADDLE_1 = IHS_HID_CAP_GRIPS,
    IHS_HID_CAP_UNK_1 = IHS_HID_CAP_GYRO,
    IHS_HID_CAP_UNK_2 = IHS_HID_CAP_TRACKPAD,
    IHS_HID_CAP_XINPUT_OR_HIDAPI = IHS_HID_CAP_RUMBLE,
    IHS_HID_CAP_UNK_3 = IHS_HID_CAP_LED,
    IHS_HID_CAP_UNK_4 = IHS_HID_CAP_LED_COLOR,
    IHS_HID_CAP_UNK_5 = IHS_HID_CAP_UNCALIBRATED_IMU,
    IHS_HID_CAP_NOT_XINPUT_HIDAPI = IHS_HID_CAP_SDL_BINDINGS,
    IHS_HID_CAP_PADDLE_3 = IHS_HID_CAP_UPPER_GRIPS,
    IHS_HID_CAP_MISC_1 = IHS_HID_CAP_CAPTURE,
    IHS_HID_CAP_UNK_6 = IHS_HID_CAP_TOUCH_STICKS,
    IHS_HID_CAP_UNK_7 = IHS_HID_CAP_CENTER_TRACKPAD,
} IHS_HIDDeviceCaps;

/** More buttons without a name. Steam counts from 0, SDL3 from 2: these are its SDL_GAMEPAD_BUTTON_MISC2 to 6. */
#define IHS_HID_CAP_MISC0_BUTTON (UINT64_C(1) << 31)
#define IHS_HID_CAP_MISC1_BUTTON (UINT64_C(1) << 32)
#define IHS_HID_CAP_MISC2_BUTTON (UINT64_C(1) << 33)
#define IHS_HID_CAP_MISC3_BUTTON (UINT64_C(1) << 34)
#define IHS_HID_CAP_MISC4_BUTTON (UINT64_C(1) << 35)
/** Steam's client never sets the next three. */
#define IHS_HID_CAP_MISC5_BUTTON (UINT64_C(1) << 36)
#define IHS_HID_CAP_MISC6_BUTTON (UINT64_C(1) << 37)
#define IHS_HID_CAP_MISC7_BUTTON (UINT64_C(1) << 38)
/** A second gyro in the left half */
#define IHS_HID_CAP_GYRO_LEFT (UINT64_C(1) << 39)
#pragma clang diagnostic pop

typedef struct IHS_HIDDeviceInfo {
    /** Platform-specific device path */
    const char *path;
    const char *product_string;
    const char *serial_number;
    /** Device Vendor ID */
    uint16_t vendor_id;
    /** Device Product ID */
    uint16_t product_id;
    uint16_t product_version;
    /**
     * What the device has: IHS_HID_CAP_* values. Like Steam's client, ihslib adds the buttons and triggers from
     * IHS_HID_CAP_STICKBTNS to IHS_HID_CAP_GUIDE to all devices.
     *
     * 0 means that it's not known. The host is then told what it was before this member existed: a gamepad with rumble,
     * a colored light and a capture button.
     */
    uint64_t caps;
} IHS_HIDDeviceInfo;

typedef struct IHS_HIDDeviceClass IHS_HIDDeviceClass;
typedef struct IHS_HIDDevice IHS_HIDDevice;

typedef struct IHS_HIDManagedDevice IHS_HIDManagedDevice;

typedef struct IHS_HIDProviderClass IHS_HIDProviderClass;
typedef struct IHS_HIDProvider IHS_HIDProvider;

struct IHS_HIDDevice {
    const IHS_HIDDeviceClass *cls;
    /**
     * Opaque pointer to report holder
     */
    IHS_HIDManagedDevice *managed;
};

struct IHS_HIDDeviceClass {
    IHS_HIDDevice *(*alloc)(const IHS_HIDDeviceClass *cls);

    void (*free)(IHS_HIDDevice *device);

    void (*opened)(IHS_HIDDevice *device);

    /**
     * Close underlying resources
     * @param device Device instance
     */
    void (*close)(IHS_HIDDevice *device);

    int (*write)(IHS_HIDDevice *device, const uint8_t *data, size_t dataLen);

    /**
     * Read at most \p length bytes from the device into \p dest.
     *
     * @attention Returns the **number of bytes read**, 0 when nothing was available, negative on
     * error — hidraw's convention, and what the host expects: it takes the return value as the
     * length of the data it is handed. An implementation must write exactly that many bytes into
     * \p dest starting at its current size, and keep \p dest's size in step.
     *
     * @param device Device instance
     * @param dest Buffer to append into
     * @param length Maximum number of bytes to read
     * @param timeoutMs How long to block waiting for data
     * @return Bytes read, or negative on error
     */
    int (*read)(IHS_HIDDevice *device, IHS_Buffer *dest, size_t length, uint32_t timeoutMs);

    int (*sendFeatureReport)(IHS_HIDDevice *device, const uint8_t *data, size_t dataLen);

    /**
     * Fetch a feature report identified by \p reportNumber.
     *
     * @attention Same convention as `read`: returns the **number of bytes** written into \p dest,
     * negative on error. Returning 0 tells the host there was nothing to report, so a successful
     * fetch must return a positive count.
     *
     * @param device Device instance
     * @param reportNumber Report id requested by the host
     * @param reportNumberLen Length of \p reportNumber
     * @param dest Buffer to write into
     * @param length Maximum number of bytes to produce
     * @return Bytes written, or negative on error
     */
    int (*getFeatureReport)(IHS_HIDDevice *device, const uint8_t *reportNumber, size_t reportNumberLen,
                            IHS_Buffer *dest, size_t length);

    /**
     *
     * @param device HID device
     * @param out Buffer to write value to
     * @return 0 If succeed, -1 if anything wrong happened
     */
    int (*getVendorString)(IHS_HIDDevice *device, IHS_Buffer *out);

    /**
     *
     * @param device HID device
     * @param out Buffer to write value to
     * @return 0 If succeed, -1 if anything wrong happened
     */
    int (*getProductString)(IHS_HIDDevice *device, IHS_Buffer *out);

    /**
     *
     * @param device HID device
     * @param out Buffer to write value to
     * @return 0 If succeed, -1 if anything wrong happened
     */
    int (*getSerialNumberString)(IHS_HIDDevice *device, IHS_Buffer *out);

    int (*startInputReports)(IHS_HIDDevice *device, size_t length);

    int (*requestFullReport)(IHS_HIDDevice *device);

    int (*requestDisconnect)(IHS_HIDDevice *device, int method, const uint8_t *data, size_t dataLen);

    /**
     * Drain any pending input from the device. Called from the periodic HID poll task on the
     * timer thread. NULL for backends driven by external events (e.g. the SDL backend, which is
     * push-based via IHS_HIDHandleSDLEvent).
     *
     * Return values mirror Steam's CHIDDeviceReportGenerator::BCollectReports semantics:
     *   > 0  data was added to the report holder this tick
     *   = 0  no data available, device is healthy
     *   < 0  device is dead — the manager will close and remove it
     */
    int (*poll)(IHS_HIDDevice *device);

};

struct IHS_HIDProvider {
    const IHS_HIDProviderClass *cls;
    IHS_HIDManager *manager;
};

struct IHS_HIDProviderClass {
    IHS_HIDProvider *(*alloc)(const IHS_HIDProviderClass *cls);

    void (*free)(IHS_HIDProvider *provider);

    bool (*supportsDevice)(IHS_HIDProvider *provider, const char *path);

    IHS_HIDDevice *(*openDevice)(IHS_HIDProvider *provider, const char *path);

    bool (*hasChange)(IHS_HIDProvider *provider);

    IHS_Enumeration *(*enumerateDevices)(IHS_HIDProvider *provider);

    void (*deviceInfo)(IHS_HIDProvider *provider, IHS_Enumeration *enumeration, IHS_HIDDeviceInfo *info);
};

bool IHS_SessionHIDNotifyDeviceChange(IHS_Session *session);

bool IHS_SessionHIDSendReport(IHS_Session *session);

void IHS_SessionHIDAddProvider(IHS_Session *session, IHS_HIDProvider *provider);

IHS_Session *IHS_HIDProviderGetSession(IHS_HIDProvider *provider);

void IHS_HIDDeviceReportAddFull(IHS_HIDDevice *device, const uint8_t *current, size_t len);

void IHS_HIDDeviceReportAddDelta(IHS_HIDDevice *device, const uint8_t *previous, const uint8_t *current, size_t len);

void IHS_HIDDeviceLock(IHS_HIDDevice *device);

void IHS_HIDDeviceUnlock(IHS_HIDDevice *device);

IHS_Session *IHS_HIDDeviceGetSession(IHS_HIDDevice *device);

#define IHS_HIDDeviceLog(device, level, tag, ...) IHS_SessionLog(IHS_HIDDeviceGetSession(device), (level), (tag), __VA_ARGS__)