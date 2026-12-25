#ifndef FOOTBALL_H
#define FOOTBALL_H

#include "Sport.h"
#include <string>

class Football : public Sport {
    MatchClock matchClock;
public:
    Football(string t1, string t2) : Sport(t1, t2) {}
    unique_ptr<Sport> clone() const override;
    string getName() const override;
    void updateScore(string team, int points) override;
    string getJson() const override;

    //added
    MatchClock* clock() override { return &matchClock; }
    long long periodMs() const override {
        int minutes = matchClock.getPeriod() <= 2 ? 45 : 15;  // halves, then extra time
        return minutes * 60 * 1000LL;
    }
};
#endif
