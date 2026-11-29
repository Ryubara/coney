// SPDX-License-Identifier: GPL-3.0-or-later
// The landed-hit counts the held-object wear reads (src/gamemodes/landed_hits.h, docs/research/objects.md#held-break):
// by handle, the hits since the last step, and none kept for a human who has gone. Nothing here comes from the game.
#include <array>

#include <catch2/catch_test_macros.hpp>

#include "gamemodes/landed_hits.h"

TEST_CASE("landed hits: a human's hits since the last step, none the first time he is seen", "[gamemodes][objects]") {
    // Expected: objects.md#held-break, Coney's own glue: the wear takes the hits landed since the last step
    coney::LandedHits hits;
    CHECK(hits.since(7.0, 3) == 0);
    CHECK(hits.since(7.0, 5) == 2);
    CHECK(hits.since(7.0, 5) == 0);
    CHECK(hits.since(8.0, 4) == 0);
    CHECK(hits.since(7.0, 6) == 1);
}

TEST_CASE("landed hits: a human who has gone leaves no count behind", "[gamemodes][objects]") {
    // Expected: objects.md#held-break, Coney's own glue: a gone human's count reaches no human seen later
    coney::LandedHits hits;
    CHECK(hits.since(7.0, 9) == 0);
    CHECK(hits.since(8.0, 2) == 0);
    const std::array<double, 1> present{8.0};
    hits.keepOnly(present);
    CHECK(hits.size() == 1);
    // Seen again (a new human with a count of his own), he starts afresh: no hits from the old count.
    CHECK(hits.since(7.0, 1) == 0);
    CHECK(hits.since(8.0, 3) == 1);
}
