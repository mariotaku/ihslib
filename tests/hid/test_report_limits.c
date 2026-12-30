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
#include <assert.h>
#include <string.h>
#include "hid/report.h"

/** The host chooses reportLength, so the space a delta reserves may not be there: the full state goes instead */
static void TestDeltaFallsBackToFull(void) {
    uint8_t previous[48] = {0}, current[48] = {0x40};

    IHS_HIDReportHolder holder;
    IHS_HIDReportHolderInit(&holder, 3);
    IHS_HIDReportHolderSetReportLength(&holder, 100000);
    IHS_HIDReportHolderAddDelta(&holder, previous, current, 48);

    IHS_HIDDeviceReportMessage *report = IHS_HIDReportHolderGetMessage(&holder);
    assert(report != NULL);
    assert(report->n_reports == 1);
    assert(report->reports[0]->has_full_report);
    assert(!report->reports[0]->has_delta_report);
    assert(report->reports[0]->full_report.len == 48);
    assert(memcmp(report->reports[0]->full_report.data, current, 48) == 0);

    IHS_HIDReportHolderDeinit(&holder);
}

/** A dropped report was never sent, so the same state added again must not be taken for a duplicate */
static void TestDroppedReportNotSuppressed(void) {
    static uint8_t states[3][4096];
    states[1][0] = 1;
    states[2][0] = 2;

    IHS_HIDReportHolder holder;
    IHS_HIDReportHolderInit(&holder, 3);
    IHS_HIDReportHolderSetReportLength(&holder, 4096);
    // Two reports fill the buffer, the third doesn't fit
    for (int i = 0; i < 3; i++) {
        IHS_HIDReportHolderAddFull(&holder, states[i], 4096);
    }
    assert(IHS_HIDReportHolderGetMessage(&holder)->n_reports == 2);
    IHS_HIDReportHolderResetMessage(&holder);

    IHS_HIDReportHolderAddFull(&holder, states[2], 4096);
    assert(IHS_HIDReportHolderGetMessage(&holder) != NULL);
    assert(IHS_HIDReportHolderGetMessage(&holder)->n_reports == 1);

    IHS_HIDReportHolderDeinit(&holder);
}

/** The host never got the dropped state, so the next change can't be sent as a delta from it */
static void TestFullReportAfterDroppedDelta(void) {
    static uint8_t states[4][4096];
    for (int i = 0; i < 4; i++) {
        states[i][0] = i;
    }

    IHS_HIDReportHolder holder;
    IHS_HIDReportHolderInit(&holder, 3);
    IHS_HIDReportHolderSetReportLength(&holder, 4096);
    // Two reports fill the buffer, the change after them doesn't fit
    IHS_HIDReportHolderAddFull(&holder, states[0], 4096);
    IHS_HIDReportHolderAddFull(&holder, states[1], 4096);
    IHS_HIDReportHolderAddDelta(&holder, states[1], states[2], 4096);
    assert(IHS_HIDReportHolderGetMessage(&holder)->n_reports == 2);
    IHS_HIDReportHolderResetMessage(&holder);

    IHS_HIDReportHolderAddDelta(&holder, states[2], states[3], 4096);
    IHS_HIDDeviceReportMessage *report = IHS_HIDReportHolderGetMessage(&holder);
    assert(report != NULL);
    assert(report->n_reports == 1);
    assert(report->reports[0]->has_full_report);
    assert(memcmp(report->reports[0]->full_report.data, states[3], 4096) == 0);
    IHS_HIDReportHolderResetMessage(&holder);

    // The host is up to date again, so changes go out as deltas
    IHS_HIDReportHolderAddDelta(&holder, states[3], states[0], 4096);
    report = IHS_HIDReportHolderGetMessage(&holder);
    assert(report->n_reports == 1);
    assert(report->reports[0]->has_delta_report);

    IHS_HIDReportHolderDeinit(&holder);
}

int main() {
    TestDeltaFallsBackToFull();
    TestDroppedReportNotSuppressed();
    TestFullReportAfterDroppedDelta();
    return 0;
}
