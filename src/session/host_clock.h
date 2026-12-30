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

/**
 * @file
 * The host's packets carry its own time since it started, so its clock can be days ahead of ours or behind it. This
 * learns the difference, from the host's answers that contain the time of our packet they are for. Mirrors
 * CStreamConnection::ProcessTimestamp @ 0x25e83c.
 */

#pragma once

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

/** All times are in IHS_SessionPacketTimestamp() units, and wrap around. */
typedef struct IHS_SessionHostClock {
    /** The host's clock minus ours. Written on the thread that receives packets, read on the data channels' threads. */
    _Atomic(uint32_t) offset;
    atomic_bool known;
    /** Shortest round trip lately, and when it was measured. Only for the thread that receives packets. */
    uint32_t minRoundTrip;
    uint32_t minMeasuredAt;
} IHS_SessionHostClock;

void IHS_SessionHostClockInit(IHS_SessionHostClock *clock);

/**
 * Take an answer of the host into account.
 * @param echoed Time of our packet that it answers, moved on by the time the host waited. In our clock
 * @param hostTime When the host sent the answer, in the host's clock
 * @param now When the answer arrived, in our clock
 */
void IHS_SessionHostClockAnswered(IHS_SessionHostClock *clock, uint32_t echoed, uint32_t hostTime, uint32_t now);

/**
 * @param offset Receives what to subtract from the host's time to get ours. Off by half a round trip at most.
 * Untouched if it's not known
 * @return false if the host hasn't answered yet
 */
bool IHS_SessionHostClockGetOffset(IHS_SessionHostClock *clock, uint32_t *offset);
