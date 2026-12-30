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
#include <assert.h>
#include "device.h"
#include "manager.h"

// The holder drops reports that duplicate the last flushed state, so only wake the poll tick when
// something actually landed.
static void MarkPendingIfAny(IHS_HIDDevice *device) {
    if (IHS_HIDReportHolderGetMessage(&device->managed->reportHolder) != NULL) {
        IHS_HIDManagerMarkReportsPending(device->managed->manager);
    }
}

// Input may arrive on another thread meanwhile, so this needs the lock. The provider is called without
// it, as for every other request.
static void LatchFullReport(IHS_HIDDevice *device) {
    IHS_HIDDeviceLock(device);
    IHS_HIDReportHolderRequestFullReport(&device->managed->reportHolder);
    IHS_HIDDeviceUnlock(device);
}

IHS_HIDDevice *IHS_HIDDeviceCreate(const IHS_HIDDeviceClass *cls) {
    IHS_HIDDevice *device = cls->alloc(cls);
    assert(device->cls == cls);
    return device;
}

void IHS_HIDManagedDeviceOpened(IHS_HIDManagedDevice *managed) {
    assert(managed->manager != NULL);
    IHS_HIDDevice *device = managed->device;
    if (device->cls->opened != NULL) {
        device->cls->opened(device);
    }
}

void IHS_HIDManagedDeviceClose(IHS_HIDManagedDevice *managed) {
    assert(managed != NULL);
    assert(managed->manager != NULL);
    if (!IHS_HIDManagerMarkDeviceClosed(managed->manager, managed)) {
        // The host and the app can close it at the same time
        return;
    }
    IHS_HIDManagerNotifyDeviceClosed(managed->manager, managed);
    IHS_HIDManagerReleaseDevice(managed->manager, managed);
}

int IHS_HIDDeviceWrite(IHS_HIDDevice *device, const uint8_t *data, size_t dataLen) {
    assert(device->cls->write != NULL);
    return device->cls->write(device, data, dataLen);
}

int IHS_HIDDeviceRead(IHS_HIDDevice *device, IHS_Buffer *dest, size_t length, uint32_t timeoutMs) {
    assert(device->cls->read != NULL);
    return device->cls->read(device, dest, length, timeoutMs);
}

int IHS_HIDDeviceSendFeatureReport(IHS_HIDDevice *device, const uint8_t *data, size_t dataLen) {
    return device->cls->sendFeatureReport(device, data, dataLen);
}

int IHS_HIDDeviceGetFeatureReport(IHS_HIDDevice *device, const uint8_t *reportNumber, size_t reportNumberLen,
                                  IHS_Buffer *dest, size_t length) {
    return device->cls->getFeatureReport(device, reportNumber, reportNumberLen, dest, length);
}

int IHS_HIDDeviceGetVendorString(IHS_HIDDevice *device, IHS_Buffer *out) {
    return device->cls->getVendorString(device, out);
}

int IHS_HIDDeviceGetProductString(IHS_HIDDevice *device, IHS_Buffer *out) {
    return device->cls->getProductString(device, out);
}

int IHS_HIDDeviceGetSerialNumberString(IHS_HIDDevice *device, IHS_Buffer *out) {
    return device->cls->getSerialNumberString(device, out);
}

int IHS_HIDDeviceStartInputReports(IHS_HIDDevice *device, size_t length) {
    assert(device->managed != NULL);
    // The host has no baseline to apply deltas against until it has seen one complete state, so a
    // freshly started report stream must open with a full report.
    LatchFullReport(device);
    return device->cls->startInputReports(device, length);
}

int IHS_HIDDeviceRequestFullReport(IHS_HIDDevice *device) {
    assert(device->managed != NULL);
    // Latch the request rather than relying on the provider to append one right now: Steam's
    // RequestFullReport @ 0x20c840 only sets the flag, and it stays set until a full report is
    // genuinely emitted. Appending eagerly lets the identical-state dedup swallow the report and
    // leaves the host waiting forever.
    LatchFullReport(device);
    return device->cls->requestFullReport(device);
}

int IHS_HIDDeviceRequestDisconnect(IHS_HIDDevice *device, int method, const uint8_t *data, size_t dataLen) {
    return device->cls->requestDisconnect(device, method, data, dataLen);
}

void IHS_HIDDeviceReportAddFull(IHS_HIDDevice *device, const uint8_t *current, size_t len) {
    IHS_HIDReportHolderAddFull(&device->managed->reportHolder, current, len);
    MarkPendingIfAny(device);
}

void IHS_HIDDeviceReportAddDelta(IHS_HIDDevice *device, const uint8_t *previous, const uint8_t *current, size_t len) {
    IHS_HIDReportHolderAddDelta(&device->managed->reportHolder, previous, current, len);
    MarkPendingIfAny(device);
}

void IHS_HIDDeviceLock(IHS_HIDDevice *device) {
    assert(device->managed != NULL);
    IHS_MutexLock(device->managed->lock);
}

void IHS_HIDDeviceUnlock(IHS_HIDDevice *device) {
    assert(device->managed != NULL);
    IHS_MutexUnlock(device->managed->lock);
}

IHS_Session *IHS_HIDDeviceGetSession(IHS_HIDDevice *device) {
    return device->managed->manager->session;
}