#include <catch2/catch_test_macros.hpp>
#include "MatchClock.h"

using Ms = MatchClock::Ms;
static MatchClock::Time at(int seconds) { return MatchClock::Time{} + std::chrono::seconds(seconds); }
static const ClockConfig BASKETBALL{4, 10, 5, -1, 24, true};

TEST_CASE("Chosen period lengths apply to regulation and extra time") {
    MatchClock clock(ClockConfig{2, 30, 10, 2, 0, false});
    REQUIRE(clock.periodLength() == Ms{30 * 60000});
    REQUIRE(clock.nextPeriod());
    REQUIRE(clock.nextPeriod());
    REQUIRE(clock.periodLength() == Ms{10 * 60000});
    REQUIRE(clock.nextPeriod());
    REQUIRE_FALSE(clock.nextPeriod());
}

TEST_CASE("No extra time stops after regulation") {
    MatchClock clock(ClockConfig{2, 45, 0, 2, 0, false});
    REQUIRE(clock.nextPeriod());
    REQUIRE_FALSE(clock.nextPeriod());
}

TEST_CASE("Shot clock runs, pauses and resets") {
    MatchClock clock(BASKETBALL);
    clock.start(at(0));
    clock.startShot(at(0));
    REQUIRE(clock.shotRemaining(at(5)) == Ms{19000});
    clock.pauseShot(at(5));
    REQUIRE(clock.shotRemaining(at(50)) == Ms{19000});
    clock.resetShot(14, at(50));
    REQUIRE(clock.shotRemaining(at(60)) == Ms{14000});
    clock.startShot(at(60));
    clock.resetShot(24, at(65));
    REQUIRE(clock.isShotRunning(at(66)));
    REQUIRE(clock.shotRemaining(at(66)) == Ms{23000});
    REQUIRE(clock.shotRemaining(at(200)) == Ms{0});
    REQUIRE_FALSE(clock.isShotRunning(at(200)));
}

TEST_CASE("Pausing the game clock pauses the shot clock") {
    MatchClock clock(BASKETBALL);
    clock.start(at(0));
    clock.startShot(at(0));
    clock.pause(at(4));
    REQUIRE_FALSE(clock.isShotRunning(at(9)));
    REQUIRE(clock.shotRemaining(at(9)) == Ms{20000});
}

TEST_CASE("Both clocks stop when the period ends") {
    MatchClock clock(BASKETBALL);
    clock.start(at(0));
    clock.startShot(at(590));
    clock.settle(at(700));
    REQUIRE_FALSE(clock.isRunning(at(700)));
    REQUIRE(clock.elapsed(at(700)) == Ms{600000});
    REQUIRE(clock.shotRemaining(at(700)) == Ms{14000});
}

TEST_CASE("Shot clock cannot start while the game clock is paused") {
    MatchClock clock(BASKETBALL);
    REQUIRE_FALSE(clock.startShot(at(0)));
    clock.start(at(1));
    REQUIRE(clock.startShot(at(1)));
    clock.pause(at(3));
    REQUIRE_FALSE(clock.startShot(at(4)));
    REQUIRE_FALSE(clock.isShotRunning(at(5)));
    REQUIRE(clock.shotRemaining(at(5)) == Ms{22000});
}
