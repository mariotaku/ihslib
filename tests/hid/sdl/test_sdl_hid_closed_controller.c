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
 * The application closes a controller while the host still uses it, as it does when the controller is unplugged. SDL
 * frees the memory of a controller when it's closed for the last time, and here nobody can read that memory afterwards.
 */

#include <SDL2/SDL.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#include "ihslib.h"
#include "ihslib/hid.h"
#include "ihslib/hid/sdl.h"

#include "hid/device.h"
#include "hid/manager.h"
#include "hid/provider.h"
#include "ihs_enumeration.h"

#include "test_session.h"

#if IHS_HID_SDL_TARGET_ATLEAST(2, 0, 7)

/** Before every allocation, which has pages of its own */
typedef struct Header {
    size_t mapped, size;
    uint64_t magic;
} Header;

#define HEADER_SIZE 64
#define HEADER_MAGIC 0x6b9d1f0c5a3e7721ull

static void *GuardMalloc(size_t size) {
    size_t mapped = (HEADER_SIZE + size + 4095) & ~(size_t) 4095;
    Header *header = mmap(NULL, mapped, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(header != MAP_FAILED);
    *header = (Header) {mapped, size, HEADER_MAGIC};
    return (uint8_t *) header + HEADER_SIZE;
}

/** NULL if SDL allocated it before the guard was there */
static Header *GuardHeader(void *memory) {
    if (((uintptr_t) memory & 4095) != HEADER_SIZE) return NULL;
    Header *header = (Header *) ((uint8_t *) memory - HEADER_SIZE);
    return header->magic == HEADER_MAGIC ? header : NULL;
}

static void GuardFree(void *memory) {
    if (memory == NULL) return;
    Header *header = GuardHeader(memory);
    if (header == NULL) {
        free(memory);
        return;
    }
    // The addresses are never used again, so reading them crashes
    assert(mmap(header, header->mapped, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == header);
}

static void *GuardCalloc(size_t count, size_t size) {
    return GuardMalloc(count * size);
}

static void *GuardRealloc(void *memory, size_t size) {
    Header *header = memory != NULL ? GuardHeader(memory) : NULL;
    if (memory != NULL && header == NULL) return realloc(memory, size);
    void *copy = GuardMalloc(size);
    if (memory != NULL) {
        memcpy(copy, memory, header->size < size ? header->size : size);
        GuardFree(memory);
    }
    return copy;
}

static SDL_GameController *controllers[2];
static SDL_JoystickID ids[2];

static int ListCount(void *context) {
    (void) context;
    return 2;
}

static int ListIndex(SDL_JoystickID id, void *context) {
    (void) context;
    return id == ids[0] ? 0 : id == ids[1] ? 1 : -1;
}

static SDL_GameController *ListController(int index, void *context) {
    (void) context;
    return controllers[index];
}

static SDL_JoystickID ListInstanceId(int index, void *context) {
    (void) context;
    return ids[index];
}

static const IHS_HIDProviderSDLDeviceList DeviceList = {
        .count = ListCount,
        .index = ListIndex,
        .controller = ListController,
        .instanceId = ListInstanceId,
};

static void Plug(int i) {
    int index = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER, 6, 16, 0);
    controllers[i] = SDL_GameControllerOpen(index);
    assert(controllers[i] != NULL);
    ids[i] = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(controllers[i]));
}

static IHS_HIDManagedDevice *Open(IHS_Session *session, SDL_JoystickID id) {
    char path[32];
    snprintf(path, sizeof(path), "sdl://%d", (int) id);
    return IHS_HIDManagerOpenDevice(session->hidManager, path);
}

/** What the host does with a device. Its answers must not depend on whether the application closed the controller. */
static void Use(IHS_HIDManagedDevice *managed, IHS_Buffer *answers) {
    static const uint8_t reports[][1] = {{0x04}, {0x07}, {0x0c}, {0x0e}, {0x0f}, {0x10}};
    static const uint8_t rumble[21] = {0x01, 0xff, 0xff, 0xff, 0xff, 0x88, 0x13};
    static const uint8_t light[21] = {0x05, 0xff};
    static const uint8_t sensors[21] = {0x09, 0x01};
    static const uint8_t player[21] = {0x0b, 0x01};
    IHS_HIDDevice *device = managed->device;
    for (size_t i = 0; i < sizeof(reports) / sizeof(reports[0]); i++) {
        IHS_Buffer answer = IHS_BUFFER_INIT(64, 256);
        int length = IHS_HIDDeviceGetFeatureReport(device, reports[i], 1, &answer, 65);
        IHS_BufferAppendMem(answers, (const uint8_t *) &length, sizeof(length));
        IHS_BufferAppendMem(answers, IHS_BufferPointer(&answer), answer.size);
        IHS_BufferClear(&answer, true);
    }
    IHS_Buffer serial = IHS_BUFFER_INIT(64, 256);
    IHS_HIDDeviceGetSerialNumberString(device, &serial);
    IHS_BufferClear(&serial, true);
    IHS_HIDDeviceWrite(device, rumble, sizeof(rumble));
    IHS_HIDDeviceWrite(device, light, sizeof(light));
    IHS_HIDDeviceWrite(device, sensors, sizeof(sensors));
    IHS_HIDDeviceWrite(device, player, sizeof(player));
    IHS_Buffer state = IHS_BUFFER_INIT(64, 256);
    // The first one may have something to tell, the second one asks whether the controller is attached
    IHS_HIDDeviceRead(device, &state, 48, 0);
    int length = IHS_HIDDeviceRead(device, &state, 48, 0);
    IHS_BufferAppendMem(answers, (const uint8_t *) &length, sizeof(length));
    IHS_BufferClear(&state, true);
}

static void UseExpecting(IHS_HIDManagedDevice *managed, const IHS_Buffer *expected) {
    IHS_Buffer answers = IHS_BUFFER_INIT(1024, 4096);
    Use(managed, &answers);
    assert(answers.size == expected->size);
    assert(memcmp(IHS_BufferPointer(&answers), IHS_BufferPointer(expected), expected->size) == 0);
    IHS_BufferClear(&answers, true);
}

static void Unplugged(IHS_Session *session, SDL_JoystickID id) {
    SDL_Event event = {.cdevice = {.type = SDL_CONTROLLERDEVICEREMOVED, .which = id}};
    assert(IHS_HIDHandleSDLEvent(session, &event));
}

/** @param closeFirst Whether the application closes the controller before it passes on the event */
static void test_close_while_used(IHS_Session *session, bool closeFirst) {
    Plug(0);
    SDL_JoystickID id = ids[0];
    IHS_HIDManagedDevice *managed = Open(session, id);
    assert(managed != NULL);
    IHS_Buffer answers = IHS_BUFFER_INIT(1024, 4096);
    Use(managed, &answers);
    // The session's thread is just about to answer the host
    assert(IHS_HIDManagerFindDeviceByID(session->hidManager, managed->id) == managed);
    if (closeFirst) {
        SDL_GameControllerClose(controllers[0]);
        UseExpecting(managed, &answers);
        Unplugged(session, id);
    } else {
        Unplugged(session, id);
        SDL_GameControllerClose(controllers[0]);
    }
    UseExpecting(managed, &answers);
    // Now it's done, and nobody has the controller open any more
    IHS_HIDManagerReleaseDevice(session->hidManager, managed);
    assert(SDL_GameControllerFromInstanceID(id) == NULL);
    assert(Open(session, id) == NULL);
    IHS_BufferClear(&answers, true);
}

/** Closing the device leaves the application's controller open. */
static void test_application_keeps_it(IHS_Session *session) {
    Plug(0);
    IHS_HIDManagedDevice *managed = Open(session, ids[0]);
    assert(managed != NULL);
    IHS_HIDManagedDeviceClose(managed);
    assert(SDL_GameControllerFromInstanceID(ids[0]) == controllers[0]);
    SDL_GameControllerClose(controllers[0]);
    assert(SDL_GameControllerFromInstanceID(ids[0]) == NULL);
}

/** The devices are listed after the application closed one, but before it removed that from its list. */
static void test_list_with_closed(IHS_HIDProvider *provider) {
    Plug(0);
    Plug(1);
    SDL_GameControllerClose(controllers[0]);
    IHS_Enumeration *enumeration = IHS_HIDProviderEnumerateDevices(provider);
    IHS_HIDDeviceInfo closed = {NULL}, open = {NULL};
    IHS_HIDProviderDeviceInfo(provider, enumeration, &closed);
    assert(closed.path == NULL);
    IHS_EnumerationNext(enumeration);
    IHS_HIDProviderDeviceInfo(provider, enumeration, &open);
    char path[32];
    snprintf(path, sizeof(path), "sdl://%d", (int) ids[1]);
    assert(strcmp(open.path, path) == 0);
    IHS_EnumerationFree(enumeration);
    SDL_GameControllerClose(controllers[1]);
}

#endif

int main(void) {
#if IHS_HID_SDL_TARGET_ATLEAST(2, 0, 7)
    SDL_SetMemoryFunctions(GuardMalloc, GuardCalloc, GuardRealloc, GuardFree);
    IHS_Init();
    SDL_Init(SDL_INIT_GAMECONTROLLER);
    IHS_HIDProvider *provider = IHS_HIDProviderSDLCreateUnmanaged(&DeviceList, NULL);
    IHS_Session *session = IHS_TestSessionCreate();
    IHS_SessionHIDAddProvider(session, provider);

    test_close_while_used(session, true);
    test_close_while_used(session, false);
    test_application_keeps_it(session);
    test_list_with_closed(provider);

    // SDL closes everything when it quits, and the session may come to it only afterwards
    Plug(0);
    IHS_HIDManagedDevice *managed = Open(session, ids[0]);
    assert(managed != NULL);
    SDL_Quit();
    IHS_HIDManagedDeviceClose(managed);
    IHS_SessionDestroy(session);
    IHS_HIDProviderSDLDestroy(provider);
    IHS_Quit();
    // The leak check can't see the pages from GuardMalloc, where SDL keeps the pointer to its last error
    SDL_TLSCleanup();
#endif
    return 0;
}
