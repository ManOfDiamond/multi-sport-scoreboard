#ifndef FOOTBALL_H
#define FOOTBALL_H

#include "Sport.h"
#include <string>

class Football : public Sport {
    MatchClock matchClock{ClockConfig{2, 45, 15, 2, 0, false}};
public:
    Football(string t1, string t2) : Sport(t1, t2) {}
    unique_ptr<Sport> clone() const override;
    string getName() const override;
    void updateScore(string team, int points) override;
    string getJson() const override;

    MatchClock* clock() override { return &matchClock; }
};
#endif
