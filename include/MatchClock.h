#pragma once
#include <algorithm>
#include <chrono>

// Period setup chosen when the game starts
struct ClockConfig {
    int periods = 2;           // regulation periods
    int minutes = 45;          // length of each
    int extraMinutes = 15;     // extra time / overtime length, 0 = none
    int maxExtraPeriods = 2;   // -1 = unlimited (basketball overtime)
    int shotSeconds = 0;       // 0 = no shot clock
    bool stopsAtZero = false;  // basketball stops; football runs into stoppage time
};

// All methods take "now" so that tests do not need to sleep
class MatchClock {
public:
    using Steady = std::chrono::steady_clock;
    using Time = Steady::time_point;
    using Ms = std::chrono::milliseconds;

private:
    struct Timer {
        Ms banked{0};
        Time startedAt{};
        bool running = false;
        void start(Time now) { if (!running) { startedAt = now; running = true; } }
        Ms elapsed(Time now) const {
            return running ? banked + std::chrono::duration_cast<Ms>(now - startedAt) : banked;
        }
        void pause(Time now) { banked = elapsed(now); running = false; }
        void restart(Time now) { banked = Ms{0}; startedAt = now; }
    };

    ClockConfig config;
    Timer game, shot;
    int period = 1;

    Ms shotLength() const { return Ms{config.shotSeconds * 1000LL}; }
    // Time left on the shot clock is stored as time already used from a full one
    void setShotRemaining(int seconds, Time now) {
        shot.restart(now);
        shot.banked = shotLength() - Ms{seconds * 1000LL};
    }

public:
    MatchClock() = default;
    explicit MatchClock(const ClockConfig& c) : config(c) {}
    void configure(const ClockConfig& c) { config = c; game = Timer{}; shot = Timer{}; period = 1; }
    const ClockConfig& getConfig() const { return config; }

    int getPeriod() const { return period; }
    Ms periodLength() const {
        return Ms{(period <= config.periods ? config.minutes : config.extraMinutes) * 60000LL};
    }
    bool expired(Time now = Steady::now()) const {
        return config.stopsAtZero && game.elapsed(now) >= periodLength();
    }

    // Stop both clocks at the moment the period ran out
    void settle(Time now = Steady::now()) {
        if (!game.running || !expired(now)) return;
        Ms over = game.elapsed(now) - periodLength();
        Time end = now - over;
        game.pause(end);
        if (shot.running) shot.pause(std::max(end, shot.startedAt));
    }

    void start(Time now = Steady::now()) { settle(now); if (!expired(now)) game.start(now); }
    // Stopping the game clock also stops the shot clock
    void pause(Time now = Steady::now()) {
        settle(now);
        if (game.running) game.pause(now);
        if (shot.running) shot.pause(now);
    }
    void reset() { game = Timer{}; shot = Timer{}; }
    bool nextPeriod() {
        int extra = config.extraMinutes > 0 ? config.maxExtraPeriods : 0;
        if (extra >= 0 && period >= config.periods + extra) return false;
        ++period;
        reset();
        return true;
    }
    Ms elapsed(Time now = Steady::now()) const {
        return config.stopsAtZero ? std::min(game.elapsed(now), periodLength()) : game.elapsed(now);
    }
    bool isRunning(Time now = Steady::now()) const { return game.running && !expired(now); }

    bool hasShotClock() const { return config.shotSeconds > 0; }
    // The shot clock only starts while the game clock is running
    bool startShot(Time now = Steady::now()) {
        settle(now);
        if (!game.running || shotRemaining(now) <= Ms{0}) return false;
        shot.start(now);
        return true;
    }
    void pauseShot(Time now = Steady::now()) { settle(now); if (shot.running) shot.pause(now); }
    // Keeps running if it was running, as on a real shot clock
    void resetShot(int seconds, Time now = Steady::now()) {
        settle(now);
        setShotRemaining(std::min(seconds, config.shotSeconds), now);
    }
    Ms shotRemaining(Time now = Steady::now()) const {
        return std::max(Ms{0}, shotLength() - shot.elapsed(now));
    }
    bool isShotRunning(Time now = Steady::now()) const {
        return shot.running && !expired(now) && shotRemaining(now) > Ms{0};
    }
};
