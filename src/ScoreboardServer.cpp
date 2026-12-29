#include "ScoreboardServer.h"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <iostream>
#include <filesystem>
#include <vector>
#include <stdexcept>
#include <utility>

#if defined(_WIN32)
    #include <windows.h>
    #include <direct.h>
    #define PLATFORM_CHDIR _chdir
    #define PATH_SEP '\\'
#elif defined(__APPLE__)
    #include <unistd.h>
    #include <mach-o/dyld.h>
    #define PLATFORM_CHDIR chdir
    #define PATH_SEP '/'
#else
    #include <unistd.h>
    #define PLATFORM_CHDIR chdir
    #define PATH_SEP '/'
#endif

ScoreboardServer::ScoreboardServer() : currentSport(nullptr) {
    // Resolve the public/ directory relative to the executable's location so
    // static assets are found no matter which directory the server is
    // launched from. The executable sits next to the public/ directory in the
    // repository layout (main.exe / main at the root, public/ as its sibling).

    string executablePath;

    #if defined(_WIN32)
        vector<char> exePath(32768);
        DWORD length = GetModuleFileNameA(nullptr, exePath.data(), static_cast<DWORD>(exePath.size()));

        if (length == 0 || length >= exePath.size()) {
            throw runtime_error("Unable to determine executable path.");
        }

        executablePath = string(exePath.data(), length);

    #elif defined(__APPLE__)
        uint32_t size = 0;
        _NSGetExecutablePath(nullptr, &size);

        vector<char> exePath(size);

        if (_NSGetExecutablePath(exePath.data(), &size) != 0) {
            throw runtime_error("Unable to determine executable path.");
        }

        executablePath = string(exePath.data());

    #else
        vector<char> exePath(4096);
        ssize_t length = readlink("/proc/self/exe", exePath.data(), exePath.size());

        if (length <= 0 || static_cast<size_t>(length) >= exePath.size()) {
            throw runtime_error("Unable to determine executable path.");
        }

        executablePath = string(exePath.data(), length);
    #endif

    filesystem::path executableDir = filesystem::absolute(executablePath).parent_path();

    publicDir = (executableDir / "public").lexically_normal().string();

    // Change to the executable's directory so relative data files such as
    // scores.csv continue to work regardless of the launch directory.
    PLATFORM_CHDIR(executableDir.string().c_str());

    setupRoutes();
}

void ScoreboardServer::start() {
    cout << "Server started at http://localhost:8080" << endl;
    svr.listen("0.0.0.0", 8080);
}

bool ScoreboardServer::isValidSportFilter(const std::string& sport) const {
    if (sport.empty()) return true;
    std::string lower = sport;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return lower == "all" || lower == "cricket" || lower == "football" ||
           lower == "basketball" || lower == "badminton";
}

bool ScoreboardServer::parseMatchId(const std::string& rawId, int& outId) const {
    if (rawId.empty()) return false;
    for (unsigned char c : rawId) {
        if (!std::isdigit(c)) return false;
    }
    try {
        size_t parsed = 0;
        int val = std::stoi(rawId, &parsed);
        if (parsed != rawId.size() || val <= 0) {
            return false;
        }
        outId = val;
        return true;
    } catch (...) {
        return false;
    }
}

void ScoreboardServer::sendError(httplib::Response& res, int status, const std::string& message) {
    std::string escaped;
    escaped.reserve(message.size());
    for (char c : message) {
        if (c == '"' || c == '\\') escaped.push_back('\\');
        escaped.push_back(c);
    }
    res.status = status;
    res.set_content("{\"error\":\"" + escaped + "\"}", "application/json");
}

static const int MAX_LISTENERS = 32;

// Reads an optional whole-number parameter; false if present but not in [low, high]
static bool readInt(const httplib::Request& req, const char* key, int low, int high, int& value) {
    if (!req.has_param(key)) return true;
    string text = req.get_param_value(key);
    if (text.empty() || text.size() > 3 || text.find_first_not_of("0123456789") != string::npos) return false;
    value = stoi(text);
    return value >= low && value <= high;
}

void ScoreboardServer::publish() {
    {
        lock_guard<mutex> lock(matchMutex);
        ++stateVersion;
    }
    stateChanged.notify_all();
}

void ScoreboardServer::setupRoutes() {
    // Each open /events stream holds a worker thread, so allow the pool to grow
    svr.new_task_queue = [] { return new httplib::ThreadPool(8, MAX_LISTENERS + 32); };

    // Every successful change is pushed to all viewers
    svr.set_post_routing_handler([this](const httplib::Request& req, httplib::Response& res) {
        if (res.status < 400 && (req.method == "POST" || req.path == "/abandon")) publish();
    });

    svr.Get("/events", [this](const httplib::Request&, httplib::Response& res) {
        if (listeners.fetch_add(1) >= MAX_LISTENERS) {
            --listeners;
            sendError(res, 503, "Too many live viewers");
            return;
        }
        auto seen = make_shared<uint64_t>(UINT64_MAX);  // send the current state at once
        res.set_header("Cache-Control", "no-cache");
        res.set_chunked_content_provider("text/event-stream",
            [this, seen](size_t, httplib::DataSink& sink) {
                string message = ": ping\n\n";  // detects closed tabs
                {
                    unique_lock<mutex> lock(matchMutex);
                    stateChanged.wait_for(lock, std::chrono::seconds(1),
                                          [&] { return stateVersion != *seen; });
                    if (stateVersion != *seen) {
                        *seen = stateVersion;
                        message = "data: " + getStateJson() + "\n\n";
                    }
                }
                return sink.write(message.data(), message.size());
            },
            [this](bool) { --listeners; });
    });

    // Serve static files
    svr.set_mount_point("/", publicDir);

    // Serve index.html as root
    svr.Get("/", [this](const httplib::Request&, httplib::Response& res) {
        string indexPath = publicDir;
        indexPath += PATH_SEP;
        indexPath += "index.html";
        ifstream file(indexPath);
        if (file) {
            stringstream buffer;
            buffer << file.rdbuf();
            res.set_content(buffer.str(), "text/html");
        } else {
            res.set_content("<h1>Scoreboard Frontend Not Found</h1>", "text/html");
        }
    });

    svr.Get("/scores", [this](const httplib::Request&, httplib::Response& res) {
        lock_guard<mutex> lock(matchMutex);
        if (currentSport) {
            res.set_content(getStateJson(), "application/json");
        } else {
            res.set_content("{}", "application/json");
        }
    });

    svr.Get("/abandon", [this](const httplib::Request&, httplib::Response& res) {
        lock_guard<mutex> lock(matchMutex);
        if (currentSport && !currentSport->isAbandoned() && currentSport->getWinner().empty()) {
            currentSport->abandon();
            if (auto* c = currentSport->clock()) c->pause();
            if (!currentSport->isArchived()) {
                ArchiveManager::writeCSV(
                    currentSport->getName(),
                    currentSport->getTeamName(1), currentSport->getScore(1),
                    currentSport->getTeamName(2), currentSport->getScore(2),
                    "Abandoned"
                );
                currentSport->setArchived();
            }
            res.set_content("{\"status\":\"abandoned\"}", "application/json");
        } else {
            res.set_content("{\"status\":\"error\", \"message\":\"No active game or already ended\"}", "application/json");
        }
    });

    svr.Get("/history", [this](const httplib::Request& req, httplib::Response& res) {
        string sport = req.get_param_value("sport");
        if (!isValidSportFilter(sport)) {
            sendError(res, 400, "Invalid sport filter. Must be Cricket, Football, Basketball, Badminton, or All.");
            return;
        }
        res.set_content(ArchiveManager::readHistory(sport), "application/json; charset=utf-8");
    });

    svr.Get("/history/export", [this](const httplib::Request& req, httplib::Response& res) {
        string format = req.get_param_value("format");
        string sport = req.get_param_value("sport");
        std::transform(format.begin(), format.end(), format.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });

        if (format != "json" && format != "csv") {
            sendError(res, 400, "Invalid or missing format. Must be json or csv.");
            return;
        }
        if (!isValidSportFilter(sport)) {
            sendError(res, 400, "Invalid sport filter. Must be Cricket, Football, Basketball, Badminton, or All.");
            return;
        }

        vector<ArchivedMatch> matches = ArchiveManager::getArchivedMatches(sport);
        if (format == "json") {
            res.set_header("Content-Disposition", "attachment; filename=\"match_history.json\"");
            res.set_content(ArchiveManager::matchesToJson(matches), "application/json; charset=utf-8");
        } else {
            res.set_header("Content-Disposition", "attachment; filename=\"match_history.csv\"");
            res.set_content(ArchiveManager::matchesToCSV(matches), "text/csv; charset=utf-8");
        }
    });

    svr.Get(R"(/history/([^/]+)/export)", [this](const httplib::Request& req, httplib::Response& res) {
        int id = 0;
        if (!parseMatchId(req.matches[1], id)) {
            sendError(res, 400, "Invalid match ID.");
            return;
        }

        string format = req.get_param_value("format");
        std::transform(format.begin(), format.end(), format.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        if (format != "json" && format != "csv") {
            sendError(res, 400, "Invalid or missing format. Must be json or csv.");
            return;
        }

        ArchivedMatch match;
        if (!ArchiveManager::getArchivedMatchById(id, match)) {
            sendError(res, 404, "Match not found.");
            return;
        }

        string filename = "match_" + to_string(id) + "." + format;
        res.set_header("Content-Disposition", "attachment; filename=\"" + filename + "\"");
        if (format == "json") {
            res.set_content(ArchiveManager::matchToJson(match), "application/json; charset=utf-8");
        } else {
            res.set_content(ArchiveManager::matchesToCSV({match}), "text/csv; charset=utf-8");
        }
    });

    svr.Get(R"(/history/([^/]+))", [this](const httplib::Request& req, httplib::Response& res) {
        int id = 0;
        if (!parseMatchId(req.matches[1], id)) {
            sendError(res, 400, "Invalid match ID.");
            return;
        }

        ArchivedMatch match;
        if (!ArchiveManager::getArchivedMatchById(id, match)) {
            sendError(res, 404, "Match not found.");
            return;
        }

        res.set_content(ArchiveManager::matchToJson(match), "application/json; charset=utf-8");
    });

    svr.Post("/start", [this](const httplib::Request& req, httplib::Response& res) {
        // Using query parameters or body parameters via httplib helper
        string sport = req.get_param_value("sport");
        string t1 = req.get_param_value("team1");
        string t2 = req.get_param_value("team2");
        string tossWin = req.get_param_value("tossWin");
        string choice = req.get_param_value("choice");

        if (sport != "Cricket" && sport != "Football" && sport != "Basketball" && sport != "Badminton") {
            sendError(res, 400, "Invalid sport. Must be Cricket, Football, Basketball, or Badminton.");
            return;
        }
        if (t1.empty() || t2.empty()) {
            sendError(res, 400, "Missing required fields: team1 and team2.");
            return;
        }

        unique_ptr<Sport> timed;
        if (sport == "Football") timed = make_unique<Football>(t1, t2);
        else if (sport == "Basketball") timed = make_unique<Basketball>(t1, t2);

        if (timed) {
            ClockConfig setup = timed->clock()->getConfig();
            bool basketball = sport == "Basketball";
            bool valid = readInt(req, "periodMinutes", 1, 60, setup.minutes)
                      && readInt(req, "extraMinutes", basketball ? 1 : 0, 30, setup.extraMinutes);
            if (basketball) {
                valid = valid && readInt(req, "periods", 2, 4, setup.periods) && setup.periods != 3
                              && readInt(req, "shotSeconds", 14, 35, setup.shotSeconds);
            }
            if (!valid) {
                sendError(res, 400, "Invalid period setup.");
                return;
            }
            timed->clock()->configure(setup);
        }

        lock_guard<mutex> lock(matchMutex);
        if (currentSport) {
            // Archive previous game if not already archived
            if (!currentSport->isArchived()) {
                 string result = currentSport->getWinner().empty() ? "Interrupted" : currentSport->getResultDetail();
                 // For Cricket, we might want to store more info, but the CSV format is fixed.
                 // The 6th column is 'remark'. "Completed" was there. Now we put resultDetail.
                 ArchiveManager::writeCSV(
                     currentSport->getName(),
                     currentSport->getTeamName(1), currentSport->getScore(1),
                     currentSport->getTeamName(2), currentSport->getScore(2),
                     result
                 );
                 currentSport->setArchived();
            }
        }

        if (sport == "Cricket") {
            auto c = make_unique<Cricket>(t1, t2);
            c->setToss(tossWin, choice);
            currentSport = move(c);
        }
        else if (timed) currentSport = move(timed);
        else if (sport == "Badminton") currentSport = make_unique<Badminton>(t1, t2);

        clearHistory();
        res.set_content("{\"status\":\"started\",\"sport\":\"" + sport + "\"}", "application/json");
    });

    // Endpoint for Finish Innings (Next Phase)
    svr.Post("/nextphase", [this](const httplib::Request&, httplib::Response& res) {
        lock_guard<mutex> lock(matchMutex);

        if (!currentSport) {
            sendError(res, 404, "No active game");
            return;
        }
        if (currentSport->getName() != "Cricket" || !currentSport->getWinner().empty() || currentSport->isAbandoned()) {
            sendError(res, 409, "Cannot advance phase for the current game state");
            return;
        }

        // Preserve the current state so the phase change can be undone
        auto previous = currentSport->clone();

        currentSport->nextPhase();

        if (previous->getJson() != currentSport->getJson()) {
            recordAction(move(previous));
        }
        res.set_content("{\"status\":\"ok\"}", "application/json");
    });

    svr.Post("/update", [this](const httplib::Request& req, httplib::Response& res) {
        string team = req.get_param_value("team");
        string pts = req.get_param_value("points");
        if (team.empty() || pts.empty()) {
            sendError(res, 400, "Missing required fields: team and points.");
            return;
        }

        int points = 0;
        try {
            size_t parsedChars = 0;
            points = stoi(pts, &parsedChars);
            if (parsedChars != pts.size()) {
                sendError(res, 400, "Invalid points value: must be an integer.");
                return;
            }
        } catch (...) {
            sendError(res, 400, "Invalid points value: must be an integer.");
            return;
        }

        if (points < 0) {
            sendError(res, 400, "Invalid points value: score cannot be negative.");
            return;
        }

        lock_guard<mutex> lock(matchMutex);
        if (!currentSport) {
            sendError(res, 404, "No active game");
            return;
        }
        if (currentSport->isArchived() || currentSport->isAbandoned() || !currentSport->getWinner().empty()) {
            sendError(res, 409, "Cannot update score: game has already ended");
            return;
        }

        // Preserve the current state
        auto previous = currentSport->clone();

        // Perform the scoring operation
        currentSport->updateScore(team, points);

        // Save history only if the state changed
        if (previous->getJson() != currentSport->getJson()) {
            recordAction(move(previous));
        }
        if (!currentSport->getWinner().empty()) {
            if (auto* c = currentSport->clock()) c->pause();
        }
        // Real-time archiving if game ends
        if (!currentSport->getWinner().empty() && !currentSport->isArchived()) {
            ArchiveManager::writeCSV(
                currentSport->getName(),
                currentSport->getTeamName(1), currentSport->getScore(1),
                currentSport->getTeamName(2), currentSport->getScore(2),
                "Completed"
            );
            currentSport->setArchived();
        }

        res.set_content(getStateJson(), "application/json");
    });

    svr.Post("/undo", [this](const httplib::Request&, httplib::Response& res) {
        lock_guard<mutex> lock(matchMutex);

        if (!currentSport ||
            currentSport->isArchived() ||
            currentSport->isAbandoned() ||
            !undoLastAction()) {

            res.status = 409;
            res.set_content("{\"error\":\"Cannot undo\"}", "application/json");
            return;
        }

        res.set_content(getStateJson(), "application/json");
    });

    svr.Post("/redo", [this](const httplib::Request&, httplib::Response& res) {
        lock_guard<mutex> lock(matchMutex);

        if (!currentSport ||
            currentSport->isArchived() ||
            currentSport->isAbandoned() ||
            !redoLastAction()) {

            res.status = 409;
            res.set_content("{\"error\":\"Cannot redo\"}", "application/json");
            return;
        }

        res.set_content(getStateJson(), "application/json");
    });
        svr.Post("/clock", [this](const httplib::Request& req, httplib::Response& res) {
        string action = req.get_param_value("action");
        lock_guard<mutex> lock(matchMutex);

        if (!currentSport) {
            sendError(res, 404, "No active game");
            return;
        }
        MatchClock* c = currentSport->clock();
        if (!c || currentSport->isArchived() || currentSport->isAbandoned()
               || !currentSport->getWinner().empty()) {
            sendError(res, 409, "Clock is not available for the current game");
            return;
        }

        if (action == "start" || action == "resume") c->start();
        else if (action == "pause") c->pause();
        else if (action == "reset") c->reset();
        else if (action == "next") {
            if (!c->nextPeriod()) {
                sendError(res, 409, "Already in the last period");
                return;
            }
        }
        else {
            sendError(res, 400, "Invalid action. Use start, pause, resume, reset or next.");
            return;
        }

        res.set_content(getStateJson(), "application/json");
    });

    svr.Post("/shotclock", [this](const httplib::Request& req, httplib::Response& res) {
        string action = req.get_param_value("action");
        int seconds = 24;
        lock_guard<mutex> lock(matchMutex);

        MatchClock* c = currentSport ? currentSport->clock() : nullptr;
        if (!c || !c->hasShotClock() || currentSport->isArchived() || currentSport->isAbandoned()
               || !currentSport->getWinner().empty()) {
            sendError(res, 409, "Shot clock is not available for the current game");
            return;
        }
        seconds = c->getConfig().shotSeconds;
        if (!readInt(req, "seconds", 1, 35, seconds)) {
            sendError(res, 400, "Invalid seconds value.");
            return;
        }

        if (action == "start") {
            if (!c->startShot()) {
                sendError(res, 409, "Start the game clock first, and reset an expired shot clock");
                return;
            }
        }
        else if (action == "pause") c->pauseShot();
        else if (action == "reset") c->resetShot(seconds);
        else {
            sendError(res, 400, "Invalid action. Use start, pause or reset.");
            return;
        }

        res.set_content(getStateJson(), "application/json");
    });
}
string ScoreboardServer::getParam(const string& body, const string& key) {
    // Very basic parsing for url-encoded or JSON body
    // Assuming url-encoded: key=value&key2=value2
    size_t pos = body.find(key + "=");
    if (pos == string::npos) return "";
    pos += key.length() + 1;
    size_t end = body.find("&", pos);
    if (end == string::npos) end = body.length();
    string val = body.substr(pos, end - pos);
    // Decode URL encoding if necessary (simplified: replace + with space)
    for (auto& c : val) if(c == '+') c = ' ';
    return val;
}
void ScoreboardServer::recordAction(unique_ptr<Sport> previous) {
    undoStack.push(move(previous));
    while (!redoStack.empty()) {
        redoStack.pop();
    }
}

bool ScoreboardServer::undoLastAction() {
    if (!currentSport || undoStack.empty()) {
        return false;
    }
    if (auto* c = currentSport->clock()) *undoStack.top()->clock() = *c;
    redoStack.push(move(currentSport));
    currentSport = move(undoStack.top());
    undoStack.pop();
    return true;
}

bool ScoreboardServer::redoLastAction() {
    if (!currentSport || redoStack.empty()) {
        return false;
    }
    if (auto* c = currentSport->clock()) *redoStack.top()->clock() = *c;
    undoStack.push(move(currentSport));
    currentSport = move(redoStack.top());
    redoStack.pop();
    return true;
}

void ScoreboardServer::clearHistory() {
    while (!undoStack.empty()) {
        undoStack.pop();
    }
    while (!redoStack.empty()) {
        redoStack.pop();
    }
}
string ScoreboardServer::getStateJson() const {
    if (!currentSport) {
        return "{}";
    }

    string json = currentSport->getJson();

    bool active = !currentSport->isArchived()
               && !currentSport->isAbandoned();

    bool canUndo = active && !undoStack.empty();
    bool canRedo = active && !redoStack.empty();

    json.pop_back(); // Remove closing bracket }

    json += ",\"canUndo\":";
    json += canUndo ? "true" : "false";

    json += ",\"canRedo\":";
    json += canRedo ? "true" : "false";

    if (MatchClock* c = currentSport->clock()) {
        auto now = MatchClock::Steady::now();
        c->settle(now);
        const ClockConfig& setup = c->getConfig();
        auto number = [&](const char* key, long long value) {
            json += string(",\"") + key + "\":" + to_string(value);
        };
        auto flag = [&](const char* key, bool value) {
            json += string(",\"") + key + "\":" + (value ? "true" : "false");
        };
        number("period", c->getPeriod());
        number("periods", setup.periods);
        number("elapsedMs", c->elapsed(now).count());
        number("periodMs", c->periodLength().count());
        flag("running", c->isRunning(now));
        if (c->hasShotClock()) {
            number("shotSeconds", setup.shotSeconds);
            number("shotMs", c->shotRemaining(now).count());
            flag("shotRunning", c->isShotRunning(now));
        }
    }

    json += "}";

    return json;
}
