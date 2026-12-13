#include "utils/scoreboard.h"

#include <bit>
#include <cassert>
#include <optional>

int main()
{
    ScoreboardState<64> board;
    std::array<std::optional<uint32_t>, 64> down{};
    uint64_t mask = 0;
    int posts = 0;
    auto poll = [&](int maxClients, bool ready = true, bool succeeds = true) {
        mask = 0;
        board.Poll(maxClients, ready, [&](int slot) { return down.at(slot); },
            [&](int slot) { mask |= uint64_t{1} << slot; },
            [&](int count) {
                assert(count > 0);
                assert(count == std::popcount(mask));
                ++posts;
                return succeeds;
            });
    };

    for (int slot : {0, 31, 32, 63}) down[slot] = 100 + slot;
    constexpr uint64_t all = 1 | (uint64_t{3} << 31) | (uint64_t{1} << 63);
    poll(-1);
    assert(mask == 0 && posts == 0);
    poll(100, false);
    assert(mask == 0 && posts == 0 && board.presses == 4);
    poll(64, true, false);
    assert(mask == all && posts == 1 && board.presses == 4);
    poll(64);
    assert(mask == all && posts == 2 && board.presses == 4);
    poll(64);
    assert(mask == 0 && posts == 2);

    down[63] = 999;
    poll(64);
    assert(mask == (uint64_t{1} << 63) && board.presses == 5);
    down[0].reset();
    poll(64);
    assert(mask == 0);
    down[0] = 100;
    poll(64);
    assert(mask == 1 && board.presses == 6);

    board.Reset();
    poll(64);
    assert(mask == all && board.presses == 10);
}
