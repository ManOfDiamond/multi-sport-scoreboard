#ifndef SCOREBOARDSERVER_H
#define SCOREBOARDSERVER_H

#include "httplib.h"
#include "Sport.h"
#include "Cricket.h"
#include "Football.h"
#include "Basketball.h"
#include "Badminton.h"
#include "ArchiveManager.h"
#include <memory>
#include <map>
#include <sstream>
#include <string>
#include <stack>
#include <mutex>
#include <atomic>
#include <condition_variable>
#include <cstdint>

using namespace std;

class ScoreboardServer {
    httplib::Server svr;
    unique_ptr<Sport> currentSport;
    stack<unique_ptr<Sport>> undoStack;
    stack<unique_ptr<Sport>> redoStack;
    mutex matchMutex;
    // Live updates: /events streams wait here until the match changes
    condition_variable stateChanged;
    uint64_t stateVersion = 0;
    atomic<int> listeners{0};
    // Absolute path to the public/ directory, resolved relative to the executable.
    string publicDir;
public:
    ScoreboardServer();
    void start();

private:
    void setupRoutes();
    string getParam(const string& body, const string& key);
    void sendError(httplib::Response& res, int status, const std::string& message);
    bool isValidSportFilter(const std::string& sport) const;
    bool parseMatchId(const std::string& rawId, int& outId) const;
    void recordAction(unique_ptr<Sport> previous);
    bool undoLastAction();
    bool redoLastAction();
    void clearHistory();
    string getStateJson() const;
    void publish();
};

#endif
