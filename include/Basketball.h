#ifndef BASKETBALL_H
#define BASKETBALL_H

#include "Sport.h"
#include <string>

class Basketball : public Sport {
    MatchClock matchClock;
public:
    Basketball(string t1, string t2) : Sport(t1, t2) {}
    unique_ptr<Sport> clone() const override;
    string getName() const override;
    void updateScore(string team, int points) override;
    string getJson() const override;
    //added
    MatchClock* clock() override { return &matchClock; }
    long long periodMs() const override {
        int minutes = matchClock.getPeriod() <= 4 ? 10 : 5;  // quarters, then overtime
        return minutes * 60 * 1000LL;
    }
};
#endif
