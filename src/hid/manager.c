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

#include <stdlib.h>
#include <assert.h>
#include "manager.h"
#include "device.h"
#include "provider.h"
#include "session/channels/ch_control.h"
#include "protobuf/pb_utils.h"
#include "session/session_pri.h"

#define HID_POLL_INTERVAL_MS 8u

/** OnRemoteHIDMessage @ 0x228a64 case 6: ThreadSleep(2) between attempts, 50 attempts in total. */
#define FEATURE_REPORT_RETRY_INTERVAL_MS 2u
#define FEATURE_REPORT_MAX_ATTEMPTS 50
/** Not from the reference, where a refused report holds up everything behind it instead. */
#define FEATURE_REPORT_MAX_WAITING 32

/** One feature report the device refused, kept until it takes it or the attempts run out. */
typedef struct IHS_HIDFeatureReport {
    uint32_t deviceId;
    uint8_t *data;
    size_t dataLen;
    int attempts;
} IHS_HIDFeatureReport;

static uint64_t HIDPollTick(int runCount, void *context);

static uint64_t FeatureReportRetryTick(int runCount, void *context);

/**
 * @return True if one of the first `count` waiting reports is for this device
 */
static bool IsFeatureReportWaiting(IHS_HIDManager *manager, uint32_t deviceId, size_t count);

static void RemoveFeatureReport(IHS_HIDManager *manager, size_t index);

/**
 * @return The device's return value, or 0 if the device is gone — a closed device is not a failure
 *         worth retrying, so it ends the retry the same way success does.
 */
static int TrySendFeatureReport(IHS_HIDManager *manager, uint32_t deviceId, const uint8_t *data, size_t dataLen);

IHS_HIDManager *IHS_HIDManagerCreate() {
    IHS_HIDManager *manager = calloc(1, sizeof(IHS_HIDManager));
    IHS_ArrayListInit(&manager->providers, sizeof(IHS_HIDProvider *));
    IHS_ArrayListInit(&manager->devices, sizeof(IHS_HIDManagedDevice *));
    IHS_ArrayListInit(&manager->inputReports, sizeof(IHS_HIDDeviceReportMessage *));
    IHS_ArrayListInit(&manager->featureReports, sizeof(IHS_HIDFeatureReport));
    manager->devicesLock = IHS_MutexCreate();
    atomic_init(&manager->reportsPending, false);
    return manager;
}

void IHS_HIDManagerDestroy(IHS_HIDManager *manager) {
    if (manager->pollTimer != NULL) {
        IHS_TimerTaskStop(manager->pollTimer);
        manager->pollTimer = NULL;
    }
    if (manager->featureRetryTimer != NULL) {
        IHS_TimerTaskStop(manager->featureRetryTimer);
        manager->featureRetryTimer = NULL;
    }
    for (size_t i = 0, j = manager->featureReports.size; i < j; ++i) {
        free(((IHS_HIDFeatureReport *) IHS_ArrayListGet(&manager->featureReports, i))->data);
    }
    // Defensively close anything still open. Discovery deinit normally runs CloseAll, but
    // tests / abnormal teardown paths may skip that; the second CloseAll is a no-op once
    // every device is marked closed.
    IHS_HIDManagerCloseAll(manager);
    for (size_t i = 0, j = manager->providers.size; i < j; ++i) {
        IHS_HIDProvider *provider = *((IHS_HIDProvider **) IHS_ArrayListGet(&manager->providers, i));
        assert(provider->manager == manager);
        provider->manager = NULL;
    }
    // Every slot holds a managed device that's already been through ManagedDeviceClose
    // (so the inner IHS_HIDDevice is gone). Reclaim the outer struct + its lock + holder.
    for (size_t i = 0, j = manager->devices.size; i < j; ++i) {
        IHS_HIDManagedDevice *managed = *((IHS_HIDManagedDevice **) IHS_ArrayListGet(&manager->devices, i));
        assert(managed->closed);
        IHS_HIDReportHolderDeinit(&managed->reportHolder);
        IHS_MutexDestroy(managed->lock);
        free(managed);
    }
    IHS_ArrayListDeinit(&manager->devices);
    IHS_ArrayListDeinit(&manager->providers);
    IHS_ArrayListDeinit(&manager->inputReports);
    IHS_ArrayListDeinit(&manager->featureReports);
    IHS_MutexDestroy(manager->devicesLock);
    free(manager);
}

void IHS_HIDManagerCloseAll(IHS_HIDManager *manager) {
    // ManagedDeviceClose grabs per-device locks and re-enters the manager via
    // RemoveClosedDevice (which itself takes devicesLock). Snapshot under the list lock,
    // release it, then close each device — keeps the critical section tiny and avoids
    // lock-order entanglement with the per-device lock.
    size_t count;
    IHS_HIDManagedDevice **snapshot = IHS_HIDManagerSnapshotOpenDevices(manager, &count);
    for (size_t i = 0; i < count; ++i) {
        IHS_HIDManagedDeviceClose(snapshot[i]);
    }
    free(snapshot);
}

IHS_HIDManagedDevice *IHS_HIDManagerOpenDevice(IHS_HIDManager *manager, const char *path) {
    // Provider open callbacks can block on OS calls, so they run without devicesLock held;
    // only the list append at the end is locked.
    IHS_HIDDevice *device = NULL;
    for (size_t i = 0, j = manager->providers.size; i < j; ++i) {
        IHS_HIDProvider *provider = *((IHS_HIDProvider **) IHS_ArrayListGet(&manager->providers, i));
        if (!IHS_HIDProviderSupportsDevice(provider, path)) continue;
        device = IHS_HIDProviderOpenDevice(provider, path);
        if (device != NULL) break;
    }
    if (device == NULL) return NULL;
    IHS_HIDManagedDevice *managed = calloc(1, sizeof(IHS_HIDManagedDevice));
    managed->manager = manager;
    managed->device = device;
    managed->lock = IHS_MutexCreate();
    IHS_MutexLock(manager->devicesLock);
    managed->id = ++manager->lastDeviceId;
    IHS_HIDReportHolderInit(&managed->reportHolder, managed->id);
    IHS_ArrayListAppend(&manager->devices, &managed);
    IHS_MutexUnlock(manager->devicesLock);
    device->managed = managed;
    IHS_HIDManagedDeviceOpened(managed);
    return managed;
}

IHS_HIDManagedDevice *IHS_HIDManagerFindDeviceByID(IHS_HIDManager *manager, uint32_t id) {
    // IDs are assigned monotonically under devicesLock, so the list stays sorted — but
    // the closed flag means we can't use a plain binary search (a closed slot with the
    // right ID would match and we'd hand back a dead pointer). Linear scan from the end
    // finds recent devices fastest and naturally skips closed entries.
    IHS_MutexLock(manager->devicesLock);
    IHS_HIDManagedDevice *result = NULL;
    for (int i = (int) manager->devices.size - 1; i >= 0; --i) {
        IHS_HIDManagedDevice *managed = *((IHS_HIDManagedDevice **) IHS_ArrayListGet(&manager->devices, i));
        if (managed->closed) continue;
        if (managed->id == id) {
            result = managed;
            break;
        }
    }
    IHS_MutexUnlock(manager->devicesLock);
    return result;
}

IHS_HIDManagedDevice *IHS_HIDManagerFindDevice(IHS_HIDManager *manager, IHS_HIDDeviceComparator predicate,
                                               const void *value) {
    IHS_MutexLock(manager->devicesLock);
    IHS_HIDManagedDevice *result = NULL;
    for (size_t i = 0, j = manager->devices.size; i < j; ++i) {
        IHS_HIDManagedDevice *managed = *((IHS_HIDManagedDevice **) IHS_ArrayListGet(&manager->devices, i));
        if (managed->closed) continue;
        if (predicate(value, (const IHS_HIDDevice **) &managed->device) == 0) {
            result = managed;
            break;
        }
    }
    IHS_MutexUnlock(manager->devicesLock);
    return result;
}

IHS_HIDManagedDevice **IHS_HIDManagerSnapshotOpenDevices(IHS_HIDManager *manager, size_t *count) {
    IHS_MutexLock(manager->devicesLock);
    size_t total = manager->devices.size;
    IHS_HIDManagedDevice **out = total > 0 ? calloc(total, sizeof(IHS_HIDManagedDevice *)) : NULL;
    size_t n = 0;
    for (size_t i = 0; i < total; ++i) {
        IHS_HIDManagedDevice *managed = *((IHS_HIDManagedDevice **) IHS_ArrayListGet(&manager->devices, i));
        if (!managed->closed) out[n++] = managed;
    }
    IHS_MutexUnlock(manager->devicesLock);
    *count = n;
    return out;
}

bool IHS_HIDManagerNotifyDeviceClosed(IHS_HIDManager *manager, IHS_HIDManagedDevice *managed) {
    IHS_SessionChannel *channel = IHS_SessionChannelForType(manager->session, IHS_SessionChannelTypeControl);
    CHIDMessageFromRemote message = CHIDMESSAGE_FROM_REMOTE__INIT;
    CHIDMessageFromRemote__CloseDevice closeDevice = CHIDMESSAGE_FROM_REMOTE__CLOSE_DEVICE__INIT;
    PROTOBUF_C_SET_VALUE(closeDevice, device, managed->id);
    message.command_case = CHIDMESSAGE_FROM_REMOTE__COMMAND_CLOSE_DEVICE;
    message.close_device = &closeDevice;
    IHS_SessionLog(manager->session, IHS_LogLevelDebug, "HID", "Close device, id=%u", managed->id);
    return IHS_SessionChannelControlSendHIDMsg(channel, &message);
}

void IHS_HIDManagerRemoveClosedDevice(IHS_HIDManager *manager, IHS_HIDManagedDevice *managed) {
    // Deferred-free model: flip `closed` under the list lock so concurrent Find* callers
    // stop returning this slot, but leave the IHS_HIDManagedDevice * itself valid. Any
    // thread that already obtained the pointer before the flag flipped continues to see
    // live memory; the slot is reclaimed in IHS_HIDManagerDestroy. The inner IHS_HIDDevice
    // is freed by the caller (IHS_HIDManagedDeviceClose) right after this returns —
    // callers using `managed->device` racing against close is a separate, pre-existing
    // hazard that this change does not address.
    IHS_SessionLog(manager->session, IHS_LogLevelDebug, "HID", "MarkDeviceClosed, id=%u", managed->id);
    IHS_MutexLock(manager->devicesLock);
    managed->closed = true;
    IHS_MutexUnlock(manager->devicesLock);
}

void IHS_HIDManagerAddProvider(IHS_HIDManager *manager, IHS_HIDProvider *provider) {
    provider->manager = manager;
    IHS_ArrayListAppend(&manager->providers, &provider);
    if (manager->pollTimer == NULL && manager->session != NULL) {
        // Lazy-start the periodic poll task on the first provider so sessions that never
        // use HID pay no wakeup cost.
        manager->pollTimer = IHS_TimerTaskStart(manager->session->base.timers, HIDPollTick, NULL,
                                                HID_POLL_INTERVAL_MS, manager);
    }
}

void IHS_HIDManagerRemoveProvider(IHS_HIDManager *manager, IHS_HIDProvider *provider) {
    bool removed = IHS_ArrayListRemoveFirst(&manager->providers, &provider);
    provider->manager = NULL;
    assert(removed);
}

// Mirrors CHIDDeviceReportThread::Run (0x20c8d0) → RunHIDDeviceReportThread (0x21d4c8):
// every tick, poll each device that implements `poll`. If anything returned data, batch
// into one SendReport call. Devices whose poll returns negative are dead — close them.
//
// Snapshot the device list under devicesLock and iterate the snapshot, so concurrent
// Open/Close on the SDL event thread or session worker can't race with the poll walk
// and so the slow poll callback runs without devicesLock held.
void IHS_HIDManagerMarkReportsPending(IHS_HIDManager *manager) {
    atomic_store(&manager->reportsPending, true);
}

void IHS_HIDManagerSendFeatureReport(IHS_HIDManager *manager, uint32_t deviceId, const uint8_t *data,
                                     size_t dataLen) {
    // If one for this device waits already, this one goes behind it. Otherwise the device could take
    // the newer report now and the older one later.
    bool waiting = IsFeatureReportWaiting(manager, deviceId, manager->featureReports.size);
    // The reference sleeps *after* a failed attempt, never before the first one, so the common case
    // where the device takes the report costs nothing.
    if (!waiting && TrySendFeatureReport(manager, deviceId, data, dataLen) >= 0) {
        return;
    }
    IHS_HIDFeatureReport pending = {
            .deviceId = deviceId,
            .data = malloc(dataLen > 0 ? dataLen : 1),
            .dataLen = dataLen,
            .attempts = waiting ? 0 : 1,
    };
    if (pending.data == NULL) {
        return;
    }
    if (dataLen > 0) {
        memcpy(pending.data, data, dataLen);
    }
    if (manager->featureReports.size >= FEATURE_REPORT_MAX_WAITING) {
        IHS_SessionLog(manager->session, IHS_LogLevelDebug, "HID", "Too many refused feature reports, drop the oldest");
        RemoveFeatureReport(manager, 0);
    }
    IHS_ArrayListAppend(&manager->featureReports, &pending);
    if (manager->featureRetryTimer == NULL) {
        manager->featureRetryTimer = IHS_TimerTaskStart(manager->session->base.timers, FeatureReportRetryTick, NULL,
                                                        FEATURE_REPORT_RETRY_INTERVAL_MS, manager);
    }
}

static bool IsFeatureReportWaiting(IHS_HIDManager *manager, uint32_t deviceId, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        const IHS_HIDFeatureReport *pending = IHS_ArrayListGet(&manager->featureReports, i);
        if (pending->deviceId == deviceId) {
            return true;
        }
    }
    return false;
}

static void RemoveFeatureReport(IHS_HIDManager *manager, size_t index) {
    free(((IHS_HIDFeatureReport *) IHS_ArrayListGet(&manager->featureReports, index))->data);
    IHS_ArrayListRemove(&manager->featureReports, index);
}

static int TrySendFeatureReport(IHS_HIDManager *manager, uint32_t deviceId, const uint8_t *data, size_t dataLen) {
    IHS_HIDManagedDevice *managed = IHS_HIDManagerFindDeviceByID(manager, deviceId);
    if (managed == NULL) {
        return 0;
    }
    return IHS_HIDDeviceSendFeatureReport(managed->device, data, dataLen);
}

static uint64_t FeatureReportRetryTick(int runCount, void *context) {
    (void) runCount;
    IHS_HIDManager *manager = context;
    for (size_t i = 0; i < manager->featureReports.size;) {
        IHS_HIDFeatureReport *pending = IHS_ArrayListGet(&manager->featureReports, i);
        if (IsFeatureReportWaiting(manager, pending->deviceId, i)) {
            // An older one was refused in this run, so it's not this one's turn yet
            i += 1;
            continue;
        }
        int result = TrySendFeatureReport(manager, pending->deviceId, pending->data, pending->dataLen);
        pending->attempts += 1;
        if (result < 0 && pending->attempts < FEATURE_REPORT_MAX_ATTEMPTS) {
            i += 1;
            continue;
        }
        if (result < 0) {
            IHS_SessionLog(manager->session, IHS_LogLevelWarn, "HID",
                           "SendFeatureReport(id=%u) failed after %d attempts: %d", pending->deviceId,
                           pending->attempts, result);
        }
        RemoveFeatureReport(manager, i);
    }
    if (manager->featureReports.size == 0) {
        // Returning 0 ends the task; clear the handle first so the next failure starts a new one.
        manager->featureRetryTimer = NULL;
        return 0;
    }
    return FEATURE_REPORT_RETRY_INTERVAL_MS;
}

static uint64_t HIDPollTick(int runCount, void *context) {
    (void) runCount;
    IHS_HIDManager *manager = context;
    // If input streaming is disabled, skip the device drain entirely. Otherwise the holders
    // would accumulate raw reports that IHS_SessionHIDSendReport refuses to flush, growing
    // the per-device dataBuffer without bound. The timer keeps ticking so we resume
    // immediately when the server flips streamingInput back on.
    if (!IHS_SessionInputEnabled(manager->session)) {
        return HID_POLL_INTERVAL_MS;
    }
    size_t count;
    IHS_HIDManagedDevice **snapshot = IHS_HIDManagerSnapshotOpenDevices(manager, &count);
    bool anyData = false;
    for (size_t i = 0; i < count; ++i) {
        IHS_HIDManagedDevice *managed = snapshot[i];
        if (managed->device->cls->poll == NULL) continue;
        IHS_HIDDeviceLock(managed->device);
        int result = managed->device->cls->poll(managed->device);
        IHS_HIDDeviceUnlock(managed->device);
        if (result > 0) {
            anyData = true;
        } else if (result < 0) {
            IHS_SessionLog(manager->session, IHS_LogLevelInfo, "HID",
                           "Device id=%u poll failed (%d), closing", managed->id, result);
            IHS_HIDManagedDeviceClose(managed);
        }
    }
    free(snapshot);
    // Exchange after the drain so reports appended by poll() above are covered too. This tick is
    // the sole sender: input events only stash into the holders and set this flag, so however many
    // events arrived in the last 8 ms, they leave as one message — the shape Steam's
    // UpdateHIDDeviceReports @ 0x21db28 produces.
    if (atomic_exchange(&manager->reportsPending, false) || anyData) {
        IHS_SessionHIDSendReport(manager->session);
    }
    return HID_POLL_INTERVAL_MS;
}