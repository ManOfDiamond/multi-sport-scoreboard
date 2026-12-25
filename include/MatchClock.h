#pragma once
#include <chrono>

class MatchClock {
    using Steady = std::chrono::steady_clock;
    using Ms = std::chrono::milliseconds;
    Ms banked{0};
    Steady::time_point startedAt{};
    bool running = false;
    int period = 1;
public:
    void start() { if (!running) { startedAt = Steady::now(); running = true; } }
    void pause() { if (running) { banked = elapsed(); running = false; } }
    void reset() { banked = Ms{0}; running = false; }
    void nextPeriod() { reset(); ++period; }
    Ms elapsed() const {
        return running ? banked + std::chrono::duration_cast<Ms>(Steady::now() - startedAt) : banked;
    }
    bool isRunning() const { return running; }
    int getPeriod() const { return period; }
};