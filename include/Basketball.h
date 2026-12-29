#ifndef BASKETBALL_H
#define BASKETBALL_H

#include "Sport.h"
#include <string>

class Basketball : public Sport {
    MatchClock matchClock{ClockConfig{4, 10, 5, -1, 24, true}};
public:
    Basketball(string t1, string t2) : Sport(t1, t2) {}
    unique_ptr<Sport> clone() const override;
    string getName() const override;
    void updateScore(string team, int points) override;
    string getJson() const override;
    MatchClock* clock() override { return &matchClock; }
};
#endif
