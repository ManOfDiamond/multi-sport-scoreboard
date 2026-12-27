#include "ArchiveManager.h"
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>

mutex ArchiveManager::archiveMutex;

namespace {
string toLower(string value) {
    transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
        return static_cast<char>(tolower(c));
    });
    return value;
}

bool tryParseInt(const string& text, int& outValue) {
    if (text.empty()) {
        return false;
    }
    try {
        size_t parsed = 0;
        int val = stoi(text, &parsed);
        if (parsed != text.size()) {
            return false;
        }
        outValue = val;
        return true;
    } catch (...) {
        return false;
    }
}
} // namespace

string ArchiveManager::escapeCSV(const string& value) {
    bool needsQuotes = value.find_first_of(",\"\n\r") != string::npos;
    if (!needsQuotes) {
        return value;
    }
    string escaped = "\"";
    for (char c : value) {
        if (c == '"') {
            escaped += "\"\"";
        } else {
            escaped += c;
        }
    }
    escaped += "\"";
    return escaped;
}

string ArchiveManager::escapeJson(const string& value) {
    ostringstream oss;
    for (unsigned char c : value) {
        switch (c) {
            case '"':  oss << "\\\""; break;
            case '\\': oss << "\\\\"; break;
            case '\b': oss << "\\b"; break;
            case '\f': oss << "\\f"; break;
            case '\n': oss << "\\n"; break;
            case '\r': oss << "\\r"; break;
            case '\t': oss << "\\t"; break;
            default:
                if (c < 0x20) {
                    oss << "\\u"
                        << hex << setw(4) << setfill('0')
                        << static_cast<int>(c) << dec;
                } else {
                    oss << static_cast<char>(c);
                }
                break;
        }
    }
    return oss.str();
}

vector<string> ArchiveManager::parseCSVRecord(const string& record) {
    vector<string> fields;
    string current;
    bool inQuotes = false;

    for (size_t i = 0; i < record.size(); ++i) {
        char c = record[i];
        if (inQuotes) {
            if (c == '"') {
                if (i + 1 < record.size() && record[i + 1] == '"') {
                    current.push_back('"');
                    ++i;
                } else {
                    inQuotes = false;
                }
            } else {
                current.push_back(c);
            }
        } else {
            if (c == '"') {
                inQuotes = true;
            } else if (c == ',') {
                fields.push_back(current);
                current.clear();
            } else {
                current.push_back(c);
            }
        }
    }
    fields.push_back(current);
    return fields;
}

vector<ArchivedMatch> ArchiveManager::loadMatchesLocked(const string& filePath) {
    vector<ArchivedMatch> matches;

    filesystem::path p(filePath);
    if (p.has_parent_path()) {
        error_code ec;
        if (!filesystem::exists(p.parent_path(), ec) || !filesystem::is_directory(p.parent_path(), ec)) {
            return matches;
        }
    }

    error_code ec;
    if (!filesystem::exists(p, ec) || filesystem::is_directory(p, ec)) {
        return matches;
    }

    ifstream file(filePath, ios::binary);
    if (!file.is_open()) {
        return matches;
    }

    string content((istreambuf_iterator<char>(file)), istreambuf_iterator<char>());
    file.close();

    if (content.empty()) {
        return matches;
    }

    // Split content into logical CSV records, respecting quoted newlines
    vector<string> records;
    string currentRecord;
    bool inQuotes = false;

    for (size_t i = 0; i < content.size(); ++i) {
        char c = content[i];
        if (c == '"') {
            inQuotes = !inQuotes;
            currentRecord.push_back(c);
        } else if (!inQuotes && (c == '\n' || c == '\r')) {
            if (c == '\r' && i + 1 < content.size() && content[i + 1] == '\n') {
                ++i;
            }
            if (!currentRecord.empty()) {
                records.push_back(currentRecord);
                currentRecord.clear();
            }
        } else {
            currentRecord.push_back(c);
        }
    }
    if (!currentRecord.empty()) {
        records.push_back(currentRecord);
    }

    int nextId = 1;
    for (const string& rec : records) {
        vector<string> fields = parseCSVRecord(rec);
        if (fields.size() < 5) {
            continue;
        }

        // Skip optional header row if present
        if (nextId == 1 && toLower(fields[0]) == "sport" && toLower(fields[2]) == "score1") {
            continue;
        }

        int s1 = 0;
        int s2 = 0;
        if (!tryParseInt(fields[2], s1) || !tryParseInt(fields[4], s2)) {
            continue;
        }

        ArchivedMatch match;
        match.id = nextId++;
        match.sport = fields[0];
        match.team1 = fields[1];
        match.score1 = s1;
        match.team2 = fields[3];
        match.score2 = s2;
        match.remark = (fields.size() > 5) ? fields[5] : "";
        matches.push_back(match);
    }

    return matches;
}

void ArchiveManager::writeCSV(const string& sport, const string& team1, int score1, const string& team2, int score2, const string& remark) {
    lock_guard<mutex> lock(archiveMutex);
    ofstream file("scores.csv", ios::app);
    if (file.is_open()) {
        file << escapeCSV(sport) << ","
             << escapeCSV(team1) << ","
             << score1 << ","
             << escapeCSV(team2) << ","
             << score2 << ","
             << escapeCSV(remark) << endl;
        file.close();
    } else {
        cerr << "Unable to open scores.csv for writing" << endl;
    }
}

vector<ArchivedMatch> ArchiveManager::getArchivedMatches(const string& sportFilter, const string& filePath) {
    lock_guard<mutex> lock(archiveMutex);
    vector<ArchivedMatch> allMatches = loadMatchesLocked(filePath);
    if (sportFilter.empty() || toLower(sportFilter) == "all") {
        return allMatches;
    }

    string target = toLower(sportFilter);
    vector<ArchivedMatch> filtered;
    for (const auto& match : allMatches) {
        if (toLower(match.sport) == target) {
            filtered.push_back(match);
        }
    }
    return filtered;
}

bool ArchiveManager::getArchivedMatchById(int id, ArchivedMatch& outMatch, const string& filePath) {
    if (id <= 0) {
        return false;
    }
    lock_guard<mutex> lock(archiveMutex);
    vector<ArchivedMatch> allMatches = loadMatchesLocked(filePath);
    for (const auto& match : allMatches) {
        if (match.id == id) {
            outMatch = match;
            return true;
        }
    }
    return false;
}

string ArchiveManager::matchToJson(const ArchivedMatch& match) {
    ostringstream oss;
    oss << "{"
        << "\"id\":" << match.id << ","
        << "\"sport\":\"" << escapeJson(match.sport) << "\","
        << "\"team1\":\"" << escapeJson(match.team1) << "\","
        << "\"score1\":" << match.score1 << ","
        << "\"team2\":\"" << escapeJson(match.team2) << "\","
        << "\"score2\":" << match.score2 << ","
        << "\"remark\":\"" << escapeJson(match.remark) << "\""
        << "}";
    return oss.str();
}

string ArchiveManager::matchesToJson(const vector<ArchivedMatch>& matches) {
    string json = "[";
    for (size_t i = 0; i < matches.size(); ++i) {
        if (i > 0) {
            json += ",";
        }
        json += matchToJson(matches[i]);
    }
    json += "]";
    return json;
}

string ArchiveManager::matchesToCSV(const vector<ArchivedMatch>& matches) {
    ostringstream oss;
    oss << "ID,Sport,Team 1,Score 1,Team 2,Score 2,Result\r\n";
    for (const auto& match : matches) {
        oss << match.id << ","
            << escapeCSV(match.sport) << ","
            << escapeCSV(match.team1) << ","
            << match.score1 << ","
            << escapeCSV(match.team2) << ","
            << match.score2 << ","
            << escapeCSV(match.remark) << "\r\n";
    }
    return oss.str();
}

string ArchiveManager::readHistory(const string& sportFilter) {
    return matchesToJson(getArchivedMatches(sportFilter));
}
