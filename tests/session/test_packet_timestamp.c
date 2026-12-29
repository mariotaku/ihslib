#include <assert.h>

#include "session/packet.h"

int main(void) {
    // Parts of a second must count, even where long is 32 bits wide.
    assert(IHS_SessionPacketTimestampFromTime(0, 0) == 0);
    assert(IHS_SessionPacketTimestampFromTime(0, 500000000) == 32768);
    assert(IHS_SessionPacketTimestampFromTime(0, 999999999) == 65535);
    assert(IHS_SessionPacketTimestampFromTime(1, 250000000) == 65536 + 16384);

    // Steady steps, also when the uptime makes the timestamp wrap around.
    const int32_t starts[] = {0, 40000, 65535, 2000000000};
    for (int i = 0; i < 4; ++i) {
        uint32_t last = IHS_SessionPacketTimestampFromTime(starts[i], 0);
        for (int ms = 10; ms <= 2000; ms += 10) {
            uint32_t now = IHS_SessionPacketTimestampFromTime(starts[i] + ms / 1000, ms % 1000 * 1000000);
            assert(now - last >= 655 && now - last <= 656);
            last = now;
        }
    }
    return 0;
}
