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

#include "report.h"

#include <memory.h>
#include <stdbool.h>
#include <stdlib.h>

#include "crc32.h"

#include "protobuf/pb_utils.h"

static int ComputeDelta(const uint8_t *previous, const uint8_t *current, size_t inputLen, size_t reportLen,
                        uint8_t *delta);

static void AppendFull(IHS_HIDReportHolder *holder, const uint8_t *current, size_t len);

/**
 * Mask length of a delta report: one bit per byte of the report, rounded up.
 */
static inline size_t DeltaMaskSize(size_t reportLen) {
    return (reportLen + 7) >> 3;
}

void IHS_HIDReportHolderInit(IHS_HIDReportHolder *holder, uint32_t deviceId) {
    chidmessage_from_remote__device_input_reports__device_input_report__init(&holder->report);
    PROTOBUF_C_SET_VALUE(holder->report, device, deviceId);
    IHS_BufferInit(&holder->dataBuffer, 256, 8192);
    IHS_ArrayListInit(&holder->reportItems, sizeof(CHIDDeviceInputReport));
    IHS_ArrayListInit(&holder->reportPointers, sizeof(CHIDDeviceInputReport *));
    IHS_ArrayListInit(&holder->reportOffsets, sizeof(size_t));
    // Bound in GetMessage, not here: reportPointers.data moves on every growth.
    holder->report.reports = NULL;
    holder->reportLength = 0;
    holder->lastSent = NULL;
    holder->lastSentLen = 0;
    holder->pendingCurrent = NULL;
    holder->pendingCurrentLen = 0;
    holder->bufferCapacity = 0;
    holder->fullReportPending = false;
}

void IHS_HIDReportHolderDeinit(IHS_HIDReportHolder *holder) {
    holder->report.reports = NULL;
    IHS_ArrayListDeinit(&holder->reportOffsets);
    IHS_ArrayListDeinit(&holder->reportPointers);
    IHS_ArrayListDeinit(&holder->reportItems);
    IHS_BufferClear(&holder->dataBuffer, true);
    free(holder->lastSent);
    free(holder->pendingCurrent);
}

// Capture `current` as the pending state for the next send. Allocates the two scratch
// buffers lazily and grows them on demand.
static void Stash(IHS_HIDReportHolder *holder, const uint8_t *current, size_t len) {
    if (len > holder->bufferCapacity) {
        holder->lastSent = realloc(holder->lastSent, len);
        holder->pendingCurrent = realloc(holder->pendingCurrent, len);
        holder->bufferCapacity = len;
    }
    memcpy(holder->pendingCurrent, current, len);
    holder->pendingCurrentLen = len;
}

// Length of the state the host will have once everything added so far is sent. 0 if there is none.
static size_t NewestLen(const IHS_HIDReportHolder *holder) {
    return holder->pendingCurrentLen > 0 ? holder->pendingCurrentLen : holder->lastSentLen;
}

// True when `current` is byte-identical to that state, so a full report carrying it would tell the
// host nothing new. Comparing with the last flushed state instead would drop the release of a button
// that was pressed within the same poll tick.
static bool SameAsNewest(const IHS_HIDReportHolder *holder, const uint8_t *current, size_t len) {
    const uint8_t *newest = holder->pendingCurrentLen > 0 ? holder->pendingCurrent : holder->lastSent;
    return newest != NULL && NewestLen(holder) == len && memcmp(newest, current, len) == 0;
}

void IHS_HIDReportHolderSetReportLength(IHS_HIDReportHolder *holder, size_t reportLen) {
    holder->reportLength = reportLen;
}

void IHS_HIDReportHolderRequestFullReport(IHS_HIDReportHolder *holder) {
    holder->fullReportPending = true;
}

void IHS_HIDReportHolderAddFull(IHS_HIDReportHolder *holder, const uint8_t *current, size_t len) {
    assert(holder->reportLength >= len);
    // A full report is self-contained, so one that repeats the newest state is pure noise and
    // dropping it breaks no chain — this is the memcmp(buf, lastBuffer) drop in SendBuffer @
    // 0x2454ec. A pending full-report request outranks it: the host explicitly asked for the current
    // state, so silence is not an acceptable answer even when nothing changed.
    if (!holder->fullReportPending && SameAsNewest(holder, current, len)) {
        return;
    }
    Stash(holder, current, len);
    AppendFull(holder, current, len);
}

static void AppendFull(IHS_HIDReportHolder *holder, const uint8_t *current, size_t len) {
    size_t offset = holder->dataBuffer.size;
    uint8_t *data = IHS_BufferPointerForAppend(&holder->dataBuffer, len);
    if (data == NULL) {
        // Dropped: forget it, or dedup would suppress the same state next time and a button could stay stuck
        holder->pendingCurrentLen = 0;
        holder->lastSentLen = 0;
        // The caller moves on from this state, but the host never got it: a delta can't follow
        holder->fullReportPending = true;
        return;
    }
    memcpy(data, current, len);
    holder->dataBuffer.size += len;
    CHIDDeviceInputReport *item = IHS_ArrayListAppend(&holder->reportItems, NULL);

    chiddevice_input_report__init(item);
    item->has_full_report = true;
    // Bound in GetMessage; dataBuffer may still move before then.
    item->full_report.data = NULL;
    item->full_report.len = len;

    IHS_ArrayListAppend(&holder->reportOffsets, &offset);
    IHS_ArrayListAppend(&holder->reportPointers, &item);
    holder->report.n_reports = holder->reportItems.size;
    // The request is served only once a full report is genuinely on its way out.
    holder->fullReportPending = false;
}

void IHS_HIDReportHolderAddDelta(IHS_HIDReportHolder *holder, const uint8_t *previous, const uint8_t *current,
                                 size_t len) {
    // Never drop a delta, not even one landing back on the last flushed state. Deltas are a chain:
    // the host applies each to the state the previous one left it in. A press and release inside one
    // poll tick ends on the flushed state, so the old dedup swallowed the release and left the host
    // holding the button — and because every caller advances its own `previous` whether or not we
    // sent (sdl_hid_event.c:87, :123, :141, :164), every later delta was then anchored to a state
    // the host was never in. Steam's dedup is safe only because its delta is anchored to lastBuffer
    // rather than to a caller-held previous.
    // Nothing is lost by not deduping here: those same call sites only add a delta when the bytes
    // actually changed.
    size_t newestLen = NewestLen(holder);
    Stash(holder, current, len);
    // A latched full-report request cannot be answered with a delta. Steam keeps the flag set until
    // a full report actually goes out rather than treating one delta as having served it.
    // A length change also rules out a delta: the bitmask is indexed by byte position, so it only
    // means anything if both states are the same length. EncodeDelta @ 0x2457ec returns false in
    // that case and the caller falls back to a full report.
    if (holder->fullReportPending || len > holder->reportLength ||
        (newestLen != 0 && newestLen != len)) {
        AppendFull(holder, current, len);
        return;
    }
    // Worst case a delta is the mask plus every byte of the report changed, which is longer than
    // the report itself — reserve for that, not for reportLength.
    size_t offset = holder->dataBuffer.size;
    uint8_t *data = IHS_BufferPointerForAppend(&holder->dataBuffer, DeltaMaskSize(holder->reportLength) + len);
    if (data == NULL) {
        // The host chooses reportLength; send the whole state instead
        AppendFull(holder, current, len);
        return;
    }
    int deltaLen = ComputeDelta(previous, current, len, holder->reportLength, data);
    // Steam takes the delta only when it actually saves space (SendBuffer @ 0x2454ec); the +8
    // accounts for the CRC and size fields a delta report carries but a full one does not.
    if ((size_t) deltaLen + 8 >= len) {
        AppendFull(holder, current, len);
        return;
    }
    holder->dataBuffer.size += deltaLen;
    // Send the data and CRC
    uint32_t crc = IHS_CRC32(current, len);
    CHIDDeviceInputReport *item = IHS_ArrayListAppend(&holder->reportItems, NULL);

    chiddevice_input_report__init(item);
    item->has_delta_report = true;
    // Bound in GetMessage; dataBuffer may still move before then.
    item->delta_report.data = NULL;
    item->delta_report.len = deltaLen;
    PROTOBUF_C_P_SET_VALUE(item, delta_report_crc, crc);
    PROTOBUF_C_P_SET_VALUE(item, delta_report_size, len);

    IHS_ArrayListAppend(&holder->reportOffsets, &offset);
    IHS_ArrayListAppend(&holder->reportPointers, &item);
    holder->report.n_reports = holder->reportItems.size;
}

IHS_HIDDeviceReportMessage *IHS_HIDReportHolderGetMessage(IHS_HIDReportHolder *holder) {
    if (holder->reportItems.size == 0) {
        return NULL;
    }
    // Every pointer taken at Add time is stale by now. reportItems, reportPointers and dataBuffer
    // all reallocate as reports accumulate, and since the poll tick batches a whole 8 ms window
    // (see IHS_HIDManager's HID_POLL_INTERVAL_MS) a sensor-enabled pad clears the first growth
    // routinely. Bind once here, when the three containers have stopped moving.
    for (size_t i = 0; i < holder->reportItems.size; i++) {
        CHIDDeviceInputReport *item = IHS_ArrayListGet(&holder->reportItems, i);
        size_t offset = *(size_t *) IHS_ArrayListGet(&holder->reportOffsets, i);
        uint8_t *data = IHS_BufferPointerAt(&holder->dataBuffer, offset);
        if (item->has_full_report) {
            item->full_report.data = data;
        } else {
            item->delta_report.data = data;
        }
        *(CHIDDeviceInputReport **) IHS_ArrayListGet(&holder->reportPointers, i) = item;
    }
    holder->report.reports = holder->reportPointers.data;
    return &holder->report;
}

void IHS_HIDReportHolderResetMessage(IHS_HIDReportHolder *holder) {
    holder->report.n_reports = 0;
    IHS_BufferClear(&holder->dataBuffer, false);
    IHS_ArrayListClear(&holder->reportItems);
    IHS_ArrayListClear(&holder->reportPointers);
    IHS_ArrayListClear(&holder->reportOffsets);
    // Promote the most recent pending state to lastSent so the next dedup check
    // compares against what just went out on the wire.
    if (holder->pendingCurrentLen > 0) {
        uint8_t *swap = holder->lastSent;
        holder->lastSent = holder->pendingCurrent;
        holder->lastSentLen = holder->pendingCurrentLen;
        holder->pendingCurrent = swap;
        holder->pendingCurrentLen = 0;
    }
}

static int ComputeDelta(const uint8_t *previous, const uint8_t *current, size_t inputLen, size_t reportLen,
                        uint8_t *delta) {
    int size = (int) (reportLen + 7) >> 3;
    memset(delta, 0, size);
    for (size_t i = 0; i < inputLen; ++i) {
        if (previous[i] == current[i]) {
            continue;
        }
        delta[i >> 3] |= 1 << (i % 8);
        delta[size] = current[i];
        size++;
    }
    return size;
}