#ifndef ARCHIVEMANAGER_H
#define ARCHIVEMANAGER_H

#include <mutex>
#include <string>
#include <vector>

using namespace std;

struct ArchivedMatch {
    int id;
    string sport;
    string team1;
    int score1;
    string team2;
    int score2;
    string remark;
};

class ArchiveManager {
public:
    static void writeCSV(const string& sport, const string& team1, int score1, const string& team2, int score2, const string& remark = "");
    static string readHistory(const string& sportFilter = "");

    static vector<ArchivedMatch> getArchivedMatches(const string& sportFilter = "", const string& filePath = "scores.csv");
    static bool getArchivedMatchById(int id, ArchivedMatch& outMatch, const string& filePath = "scores.csv");

    static string matchToJson(const ArchivedMatch& match);
    static string matchesToJson(const vector<ArchivedMatch>& matches);
    static string matchesToCSV(const vector<ArchivedMatch>& matches);

    static string escapeCSV(const string& value);
    static string escapeJson(const string& value);

private:
    static mutex archiveMutex;
    static vector<ArchivedMatch> loadMatchesLocked(const string& filePath);
    static vector<string> parseCSVRecord(const string& record);
};

#endif
