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
 * What the SDL provider answers when the host reads a controller or asks for a feature report. The host takes the return
 * value as the length of the data, and believes what the data says.
 */

#include <SDL2/SDL.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "ihslib/hid.h"
#include "ihslib/hid/sdl.h"

#include "hid/device.h"
#include "hid/manager.h"
#include "hid/sdl/src/sdl_hid_common.h"

#include "ihs_thread.h"
#include "test_session.h"

static IHS_Session *session;
static SDL_GameController *controller;
static SDL_JoystickID controllerId;

static int ListCount(void *context) {
    (void) context;
    return 1;
}

static int ListIndex(SDL_JoystickID id, void *context) {
    (void) context;
    return id == controllerId ? 0 : -1;
}

static SDL_GameController *ListController(int index, void *context) {
    (void) context;
    return index == 0 ? controller : NULL;
}

static SDL_JoystickID ListInstanceId(int index, void *context) {
    (void) index;
    (void) context;
    return controllerId;
}

static const IHS_HIDProviderSDLDeviceList DeviceList = {
        .count = ListCount,
        .index = ListIndex,
        .controller = ListController,
        .instanceId = ListInstanceId,
};

static IHS_HIDManagedDevice *Open(void) {
    char path[32];
    snprintf(path, sizeof(path), "sdl://%d", (int) controllerId);
    IHS_HIDManagedDevice *managed = IHS_HIDManagerOpenDevice(session->hidManager, path);
    assert(managed != NULL);
    return managed;
}

static void Press(bool pressed) {
    SDL_Event event = {.cbutton = {
            .type = pressed ? SDL_CONTROLLERBUTTONDOWN : SDL_CONTROLLERBUTTONUP,
            .which = controllerId,
            .button = SDL_CONTROLLER_BUTTON_A,
            .state = pressed ? SDL_PRESSED : SDL_RELEASED,
    }};
    assert(IHS_HIDHandleSDLEvent(session, &event));
}

/** Read and check the length. Returns whether the data says that A is pressed. */
static bool ReadExpecting(IHS_HIDManagedDevice *managed, size_t length, int expected) {
    IHS_Buffer data = IHS_BUFFER_INIT(64, 256);
    int result = IHS_HIDDeviceRead(managed->device, &data, length, 0);
    assert(result == expected);
    assert(data.size == (size_t) (expected > 0 ? expected : 0));
    IHS_HIDStateSDL state = {0};
    if (expected > 0) {
        memcpy(&state, IHS_BufferPointer(&data), expected);
    }
    IHS_BufferClear(&data, true);
    IHS_HIDStateSDL pressed = {0};
    IHS_HIDReportSDLSetButton(&pressed, SDL_CONTROLLER_BUTTON_A, true);
    return state.buttons == pressed.buttons;
}

static void TestRead(void) {
    IHS_HIDManagedDevice *managed = Open();

    // The first read has the whole state, the next one nothing new
    assert(!ReadExpecting(managed, 64, 48));
    ReadExpecting(managed, 64, 0);

    // A held button is read as held, once, and never followed by data that says it was released
    Press(true);
    assert(ReadExpecting(managed, 64, 48));
    ReadExpecting(managed, 64, 0);
    ReadExpecting(managed, 64, 0);
    Press(false);
    assert(!ReadExpecting(managed, 64, 48));
    ReadExpecting(managed, 64, 0);

    // Never more than asked for
    Press(true);
    assert(ReadExpecting(managed, 30, 30));
    Press(false);
    ReadExpecting(managed, 64, 48);

    // The host has seen this change in a report, so there is nothing left to read
    IHS_HIDReportHolderSetReportLength(&managed->reportHolder, 64);
    IHS_HIDDeviceStartInputReports(managed->device, 64);
    ReadExpecting(managed, 64, 0);
    Press(true);
    ReadExpecting(managed, 64, 0);

    IHS_HIDManagedDeviceClose(managed);
}

static void InputThread(void *context) {
    (void) context;
    for (int i = 0; i < 50; i++) {
        Press(true);
        Press(false);
        usleep(10);
    }
}

/** The host turns the motion sensors on, and reads in the state that they are. */
static void TestSensors(void) {
    IHS_HIDManagedDevice *managed = Open();
    const IHS_HIDStateSDL *state = &((IHS_HIDDeviceSDL *) managed->device)->states.current;
    uint8_t sensors[9] = {0x08, 0x01};
    assert(IHS_HIDDeviceWrite(managed->device, sensors, sizeof(sensors)) == 0);
    assert(state->flags == (IHS_HID_STATE_SDL_GYRO | IHS_HID_STATE_SDL_ACCEL));
    sensors[1] = 0;
    assert(IHS_HIDDeviceWrite(managed->device, sensors, sizeof(sensors)) == 0);
    assert(state->flags == 0);
    IHS_HIDManagedDeviceClose(managed);
}

/** Input arrives on another thread than the host's commands. ThreadSanitizer reports it if they clash. */
static void TestCommandsDuringInput(void) {
    IHS_HIDManagedDevice *managed = Open();
    IHS_HIDReportHolderSetReportLength(&managed->reportHolder, 64);
    IHS_HIDDeviceStartInputReports(managed->device, 64);
    IHS_Thread *input = IHS_ThreadCreate(InputThread, "input", NULL);
    for (int i = 0; i < 50; i++) {
        const uint8_t reportVersion[9] = {0x09, 0x02};
        assert(IHS_HIDDeviceWrite(managed->device, reportVersion, sizeof(reportVersion)) == 0);
        IHS_HIDDeviceRequestFullReport(managed->device);
        IHS_Buffer data = IHS_BUFFER_INIT(64, 256);
        IHS_HIDDeviceRead(managed->device, &data, 64, 0);
        IHS_BufferClear(&data, true);
        usleep(10);
    }
    IHS_ThreadJoin(input);
    IHS_HIDManagedDeviceClose(managed);
}

/** Ask for a report and check that it's the number, then `payload`, then zeros up to 21 bytes. */
static void FeatureExpecting(IHS_HIDManagedDevice *managed, uint8_t number, const uint8_t *payload, size_t payloadLen) {
    uint8_t expected[21] = {number};
    memcpy(&expected[1], payload, payloadLen);
    IHS_Buffer data = IHS_BUFFER_INIT(64, 256);
    assert(IHS_HIDDeviceGetFeatureReport(managed->device, &number, 1, &data, 64) == 21);
    assert(data.size == 21);
    assert(memcmp(IHS_BufferPointer(&data), expected, 21) == 0);
    IHS_BufferClear(&data, true);
}

/** What the controller is and has. This one has no light or motion sensors, and rumble if SDL says so or is too old. */
static void TestAttributes(void) {
    IHS_HIDManagedDevice *managed = Open();
    SDL_Joystick *joystick = SDL_GameControllerGetJoystick(controller);
    const SDL_JoystickGUID guid = SDL_JoystickGetGUID(joystick);
    assert(guid.data[14] != 'x' && guid.data[14] != 'h');
    uint8_t attributes[20] = {1, 0};
#if IHS_HID_SDL_TARGET_ATLEAST(2, 0, 14)
    attributes[2] = 43; // Type: virtual
#else
    attributes[2] = 30; // Type: unknown
#endif
    attributes[6] = 0x0f; // Doesn't use XInput
    attributes[11] = 1; // Style: gamepad
    attributes[15] = 0xff; // Everything from the diamond to the guide button, 16 buttons with the last one as misc1
    attributes[16] = 0x03;
    attributes[17] = 0x90;
#if IHS_HID_SDL_TARGET_ATLEAST(2, 0, 18)
    if (SDL_GameControllerHasRumble(controller))
#endif
    {
        attributes[16] |= 0x40;
    }
    attributes[19] = guid.data[15];
    FeatureExpecting(managed, 0x04, attributes, sizeof(attributes));
    IHS_HIDManagedDeviceClose(managed);
}

static void TestFeatureReports(void) {
    IHS_HIDManagedDevice *managed = Open();

    const uint8_t power = (uint8_t) SDL_JoystickCurrentPowerLevel(SDL_GameControllerGetJoystick(controller));
    FeatureExpecting(managed, 0x02, &power, 1);
    // Steam asks for these when it opens a controller, and later for the battery. A virtual one has neither firmware nor
    // battery, and counts as connected with a cable.
    const uint8_t firmware[2] = {0, 0}, battery[3] = {0, 0, 100}, connection[4] = {1, 0, 0, 0};
    FeatureExpecting(managed, 0x0c, firmware, sizeof(firmware));
    FeatureExpecting(managed, 0x0f, battery, sizeof(battery));
    FeatureExpecting(managed, 0x10, connection, sizeof(connection));
    // A virtual controller has no serial number
    FeatureExpecting(managed, 0x07, (const uint8_t *) "", 0);

    // Reports that ihslib doesn't know. The number must not come back, or the zeros behind it would be taken for the
    // controller's answer.
    const uint8_t unknown[] = {0x00, 0x0b, 0x7f};
    for (size_t i = 0; i < sizeof(unknown); i++) {
        IHS_Buffer data = IHS_BUFFER_INIT(64, 256);
        assert(IHS_HIDDeviceGetFeatureReport(managed->device, &unknown[i], 1, &data, 64) == 1);
        assert(data.size == 1);
        assert(IHS_BufferPointer(&data)[0] == 0);
        IHS_BufferClear(&data, true);
    }

    // Never more than asked for
    const uint8_t caps = 0x04;
    IHS_Buffer data = IHS_BUFFER_INIT(64, 256);
    assert(IHS_HIDDeviceGetFeatureReport(managed->device, &caps, 1, &data, 8) == 8);
    assert(data.size == 8);
    IHS_BufferClear(&data, true);

    IHS_HIDManagedDeviceClose(managed);
}

static void TestDetached(int index) {
    IHS_HIDManagedDevice *managed = Open();
    ReadExpecting(managed, 64, 48);
    ReadExpecting(managed, 64, 0);
    assert(SDL_JoystickDetachVirtual(index) == 0);
    ReadExpecting(managed, 64, -1);
    IHS_HIDManagedDeviceClose(managed);
}

int main(void) {
    IHS_Init();
    SDL_Init(SDL_INIT_GAMECONTROLLER);
    int index = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER, 6, 16, 0);
    assert(index >= 0);
    controller = SDL_GameControllerOpen(index);
    assert(controller != NULL);
    controllerId = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(controller));

    session = IHS_TestSessionCreate();
    IHS_HIDProvider *provider = IHS_HIDProviderSDLCreateUnmanaged(&DeviceList, NULL);
    IHS_SessionHIDAddProvider(session, provider);

    TestRead();
    TestCommandsDuringInput();
    TestSensors();
    TestAttributes();
    TestFeatureReports();
    TestDetached(index);

    IHS_SessionDestroy(session);
    IHS_HIDProviderSDLDestroy(provider);
    SDL_GameControllerClose(controller);
    SDL_Quit();
    IHS_Quit();
    return 0;
}
