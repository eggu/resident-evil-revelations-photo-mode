#include "../src/frame_input.h"
#include <cstdio>
#include <cstdlib>

void check(bool value, const char *name) {
    std::puts(name);
    if (!value) std::exit(1);
}

int main() {
    using namespace photo;
    {
        KeySnapshot keys;
        unsigned reads = 0;
        bool state[256]{};
        const auto read = [&](int vk) { ++reads; return state[vk]; };
        state['W'] = true;
        check(keys.down('W', read) && reads == 1, "first ask reads the key");
        check(keys.down('W', read) && reads == 1, "second ask in the frame is cached");
        check(keys.down(0x100 | 'W', read) && reads == 1, "a Shift+ binding shares the base key's read");
        check(!keys.down(0x10, read) && reads == 2, "another key is read once");
        state['W'] = false;
        check(keys.down('W', read), "the frame keeps its first reading");
        keys.next_frame();
        check(!keys.down('W', read) && reads == 3, "the next frame reads again");
        for (unsigned i = 0; i < 5; ++i) keys.next_frame();
        state['W'] = true;
        check(keys.down('W', read) && reads == 4, "frames without asks still read fresh");
    }
    {
        PadPoll poll(2000);
        check(poll.due(false, 1000), "first poll always runs");
        check(!poll.due(false, 1016), "a missing pad is not asked again next frame");
        check(!poll.due(false, 2999), "nor before the interval");
        check(poll.due(false, 3000), "after the interval it is asked again");
        check(poll.due(true, 3016) && poll.due(true, 3032), "a connected pad is read every frame");
        check(!poll.due(false, 3048), "a pad that just went away waits for the interval");
        check(poll.due(false, 5032), "and is looked for again after it");
        PadPoll wrap(2000);
        check(wrap.due(false, 0xfffffc00u), "poll before the tick wrap");
        check(!wrap.due(false, 0x100u), "the interval spans the tick wrap");
        check(wrap.due(false, 0x500u), "and expires across it");
    }
}
