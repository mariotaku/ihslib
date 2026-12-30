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
 * The host's clock can be days ahead of ours or behind it, and wraps around every 65536 seconds. Whatever the
 * difference is, it must be found from the host's answers, to within half a round trip.
 */

#include <assert.h>
#include <stddef.h>
#include <stdlib.h>

#include "session/host_clock.h"
#include "session/packet.h"

#define MS(ms) IHS_SESSION_PACKET_TIMESTAMP_FROM_MILLIS(ms)
#define SECONDS(s) ((uint32_t) (s) * 65536u)

static IHS_SessionHostClock clock;

/** We send at `now`, and the host's answer takes `there` and `back` ticks. */
static void Answer(uint32_t now, uint32_t difference, uint32_t there, uint32_t back) {
    IHS_SessionHostClockAnswered(&clock, now, now + there + difference, now + there + back);
}

/** How far the offset is from the real difference, in ticks. */
static int Error(uint32_t difference) {
    uint32_t offset;
    assert(IHS_SessionHostClockGetOffset(&clock, &offset));
    return abs((int32_t) (offset - difference));
}

static void TestDifference(uint32_t difference) {
    IHS_SessionHostClockInit(&clock);
    uint32_t offset;
    assert(!IHS_SessionHostClockGetOffset(&clock, &offset));

    // The first answer is enough
    uint32_t now = SECONDS(100);
    Answer(now, difference, MS(5), MS(5));
    assert(Error(difference) <= 1);

    // Slow answers say little about the clock, so they don't change it
    for (int i = 0; i < 100; i++) {
        Answer(now += MS(10), difference, MS(5), MS(300));
    }
    assert(Error(difference) <= 1);

    // Answers that vary a bit stay within half of that
    for (int i = 0; i < 1000; i++) {
        Answer(now += MS(10), difference, MS(5), MS(5) + MS(i % 2));
        assert(Error(difference) <= (int) MS(1));
    }
}

/** The first answer often comes late, as the host is still busy. A better one replaces it at once. */
static void TestBetterAnswer(void) {
    const uint32_t difference = SECONDS(5000);
    IHS_SessionHostClockInit(&clock);
    Answer(SECONDS(1), difference, MS(2), MS(400));
    assert(Error(difference) > (int) MS(190));
    Answer(SECONDS(2), difference, MS(2), MS(2));
    assert(Error(difference) <= 1);
}

/** The network can become slower for good. Then no answer is as fast as before, but clocks still drift apart. */
static void TestSlowerNetwork(void) {
    uint32_t difference = SECONDS(5000), now = SECONDS(1);
    IHS_SessionHostClockInit(&clock);
    Answer(now, difference, MS(1), MS(1));
    difference += MS(8);
    for (int i = 0; i < 200; i++) {
        Answer(now += MS(100), difference, MS(20), MS(20));
    }
    assert(Error(difference) <= (int) MS(1));
}

/** An answer to a packet from the future, or one that takes no time, isn't a negative round trip. */
static void TestNoTime(void) {
    IHS_SessionHostClockInit(&clock);
    IHS_SessionHostClockAnswered(&clock, SECONDS(10) + 5, SECONDS(20), SECONDS(10));
    assert(Error(SECONDS(10)) <= 5);
    IHS_SessionHostClockAnswered(&clock, SECONDS(11), SECONDS(21), SECONDS(11));
    assert(Error(SECONDS(10)) <= 5);
}

int main(void) {
    const uint32_t differences[] = {
            0, SECONDS(1000), -SECONDS(1000),
            // Where the difference turns negative as a signed number: 9.1 hours
            SECONDS(32768), SECONDS(32768) - MS(1), SECONDS(32768) + MS(1),
            // Around no difference, from both sides
            MS(1), (uint32_t) -MS(1),
    };
    for (size_t i = 0; i < sizeof(differences) / sizeof(differences[0]); i++) {
        TestDifference(differences[i]);
    }
    TestBetterAnswer();
    TestSlowerNetwork();
    TestNoTime();
    return 0;
}
