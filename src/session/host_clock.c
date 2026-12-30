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

#include "host_clock.h"
#include "packet.h"

/** An answer is used if its round trip isn't longer than the shortest one plus this. MAX_RTT_VARIANCE @ 0x25e83c. */
#define ROUND_TRIP_TOLERANCE IHS_SESSION_PACKET_TIMESTAMP_FROM_MILLIS(1)

/** The shortest round trip counts 1 ms longer every 250 ms, in case the network became slower for good. */
#define ROUND_TRIP_AGING 250

/** Share of a new answer in the offset. The reference takes the average over 10 seconds instead. */
#define SMOOTHING 8

void IHS_SessionHostClockInit(IHS_SessionHostClock *clock) {
    atomic_init(&clock->offset, 0);
    atomic_init(&clock->known, false);
    clock->minRoundTrip = 0;
    clock->minMeasuredAt = 0;
}

void IHS_SessionHostClockAnswered(IHS_SessionHostClock *clock, uint32_t echoed, uint32_t hostTime, uint32_t now) {
    int32_t elapsed = (int32_t) (now - echoed);
    uint32_t roundTrip = elapsed > 0 ? (uint32_t) elapsed : 0;
    // The way there and back are taken as equally long. The shorter the round trip is, the less that can be wrong
    uint32_t offset = hostTime - (echoed + roundTrip / 2);
    if (!atomic_load(&clock->known)) {
        clock->minRoundTrip = roundTrip;
        clock->minMeasuredAt = now;
        atomic_store(&clock->offset, offset);
        atomic_store(&clock->known, true);
        return;
    }
    uint32_t shortest = clock->minRoundTrip + (now - clock->minMeasuredAt) / ROUND_TRIP_AGING;
    if (roundTrip > shortest + ROUND_TRIP_TOLERANCE) {
        return;
    }
    // Much better than all before, so don't mix it with them
    bool replace = roundTrip + ROUND_TRIP_TOLERANCE < clock->minRoundTrip;
    if (roundTrip <= shortest) {
        clock->minRoundTrip = roundTrip;
        clock->minMeasuredAt = now;
    }
    // The difference between two offsets is small, even where the offset itself wraps around
    uint32_t current = atomic_load(&clock->offset);
    int32_t change = (int32_t) (offset - current);
    atomic_store(&clock->offset, current + (uint32_t) (replace ? change : change / SMOOTHING));
}

bool IHS_SessionHostClockGetOffset(IHS_SessionHostClock *clock, uint32_t *offset) {
    if (!atomic_load(&clock->known)) {
        return false;
    }
    *offset = atomic_load(&clock->offset);
    return true;
}
