#include "ais.h"

#include <cctype>
#include <cstdlib>
#include <iterator>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <locale>
#include <set>
#include <sstream>
#include <vector>
#if __has_include(<jsoncpp/json/json.h>)
    #include <jsoncpp/json/json.h>
#else
    #include <json/json.h>
#endif

namespace ais {

int effectiveAuthors(int actualAuthors) {
    if (actualAuthors <= 5) return actualAuthors;
    if (actualAuthors <= 15) return actualAuthors * 2;
    return 100;
}

std::string normalizeJournal(const std::string& name) {
    std::string out;
    for (unsigned char c : name) {
        if (c == '&') out += "AND";
        else if (c >= 0x80 || std::isalnum(c)) out += static_cast<char>(std::toupper(c));
    }
    return out;
}

static std::string trimField(const std::string& text) {
    const std::string blanks = " \t\r\n\"";
    const size_t first = text.find_first_not_of(blanks);
    if (first == std::string::npos) return "";
    return text.substr(first, text.find_last_not_of(blanks) - first + 1);
}

static bool parseValue(std::string text, double& value) {
    for (char& c : text) {
        if (c == ',') c = '.'; // spreadsheets in a Romanian locale write 5,3
    }
    std::istringstream in(text);
    in.imbue(std::locale::classic());
    return (in >> value) && in.eof() && value >= 0;
}

static bool parseYear(const std::string& text, int& year) {
    if (text.size() != 4) return false;
    for (unsigned char c : text) {
        if (!std::isdigit(c)) return false;
    }
    year = std::stoi(text);
    return true;
}

bool loadYearTable(const std::string& fileName, YearTable& table, std::string& error) {
    std::ifstream file(fileName, std::ios::binary);
    if (!file) {
        error = "cannot open " + fileName;
        return false;
    }

    std::string line;
    int lineNumber = 0;
    bool sawContent = false;
    while (std::getline(file, line)) {
        ++lineNumber;
        if (lineNumber == 1 && line.compare(0, 3, "\xEF\xBB\xBF") == 0) line.erase(0, 3);
        if (trimField(line).empty() || trimField(line)[0] == '#') continue;

        // Semicolon or tab files can have a decimal comma, and titles can contain commas,
        // so a comma only separates the columns when nothing else does.
        const std::string separators = line.find_first_of(";\t") != std::string::npos ? ";\t" : ",";
        const size_t valueStart = line.find_last_of(separators);
        const size_t yearStart = (valueStart == std::string::npos || valueStart == 0)
            ? std::string::npos : line.find_last_of(separators, valueStart - 1);
        const std::string where = fileName + " line " + std::to_string(lineNumber);
        if (yearStart == std::string::npos) {
            error = where + " should be journal, year, value";
            return false;
        }

        const std::string journal = normalizeJournal(trimField(line.substr(0, yearStart)));
        const std::string yearText = trimField(line.substr(yearStart + 1, valueStart - yearStart - 1));
        const std::string valueText = trimField(line.substr(valueStart + 1));
        int year = 0;
        double value = 0;
        if (!parseYear(yearText, year) || !parseValue(valueText, value)) {
            if (!sawContent) { // a header row
                sawContent = true;
                continue;
            }
            error = where + " has an invalid year or value: \"" + yearText + "\", \"" + valueText + "\"";
            return false;
        }
        sawContent = true;
        if (journal.empty()) {
            error = where + " has no journal name";
            return false;
        }
        const auto key = std::make_pair(journal, year);
        const auto existing = table.find(key);
        if (existing != table.end() && existing->second != value) {
            error = where + " gives a second, different value for the same journal and year";
            return false;
        }
        table[key] = value;
    }
    if (table.empty()) {
        error = fileName + " contains no journals";
        return false;
    }
    return true;
}

namespace {

struct JournalTotal {
    int articles = 0;
    int fromJif = 0;
    int fromRif = 0;
    int otherYear = 0;
    double score = 0;
    std::map<int, int> yearsWithoutValue;
};

struct JifMatch {
    double jif = 0;
    bool estimated = false;
    int yearsAway = -1; // -1: nothing found
};

// Keeps the journal's value closest to the year if it beats the current match; on a tie
// between two years, the earlier one.
void considerNearest(const YearTable& table, const std::string& name, int year, double factor, bool estimated, JifMatch& match) {
    const std::string journal = normalizeJournal(name);
    const auto consider = [&](YearTable::const_iterator it) {
        const int away = std::abs(it->first.second - year);
        if (match.yearsAway < 0 || away < match.yearsAway) {
            match.jif = it->second * factor;
            match.estimated = estimated;
            match.yearsAway = away;
        }
    };
    const auto after = table.lower_bound(std::make_pair(journal, year));
    if (after != table.begin() && std::prev(after)->first.first == journal) consider(std::prev(after));
    if (after != table.end() && after->first.first == journal) consider(after);
}

// The closest year wins. For the same year, a real JIF beats one derived from the RIF.
JifMatch findJif(const std::string& shortTitle, const std::string& fullTitle, int year,
                 const YearTable& jifTable, const YearTable& rifTable) {
    JifMatch match;
    considerNearest(jifTable, shortTitle, year, 1.0, false, match);
    considerNearest(jifTable, fullTitle, year, 1.0, false, match);
    considerNearest(rifTable, shortTitle, year, jifPerRelativeImpact, true, match);
    considerNearest(rifTable, fullTitle, year, jifPerRelativeImpact, true, match);
    return match;
}

} // namespace

int run(const std::string& authorQuery, const std::string& jifFileName, const std::string& rifFileName,
        const InspireAccess& inspire) {
    YearTable jifTable, rifTable;
    std::string error;
    if (!jifFileName.empty() && !loadYearTable(jifFileName, jifTable, error)) {
        std::cerr << "Could not read the JIF table: " << error << std::endl;
        return EXIT_FAILURE;
    }
    if (!rifFileName.empty() && !loadYearTable(rifFileName, rifTable, error)) {
        std::cerr << "Could not read the RIF table: " << error << std::endl;
        return EXIT_FAILURE;
    }
    std::cout << "Table entries: " << jifTable.size() << " JIF, " << rifTable.size() << " RIF" << std::endl;

    std::map<std::string, JournalTotal> journals;
    std::map<std::string, std::string> fullTitles;
    std::set<long long> seenIds;
    std::vector<std::string> noAuthorCount;
    std::vector<std::string> noYear;
    size_t expectedTotal = 0;

    for (unsigned int page = 1;; ++page) {
        const std::string path = "/api/literature?sort=mostrecent&size=250&page=" + std::to_string(page)
            + "&fields=titles,document_type,publication_info,author_count&q=find%20a%20" + authorQuery + "%20and%20tc%20p";
        std::string body;
        if (!inspire.fetch(path, body, error)) {
            std::cerr << "INSPIRE request for page " << page << " failed: " << error << std::endl;
            return EXIT_FAILURE;
        }

        Json::Value root;
        Json::CharReaderBuilder builder;
        std::string parseErrors;
        std::istringstream bodyStream(body);
        if (!Json::parseFromStream(builder, bodyStream, &root, &parseErrors) || !root.isObject()
            || !root["hits"].isObject() || !root["hits"]["hits"].isArray() || !root["hits"]["total"].isIntegral()) {
            std::cerr << "INSPIRE returned an unexpected response on page " << page << "." << std::endl;
            return EXIT_FAILURE;
        }
        expectedTotal = static_cast<size_t>(root["hits"]["total"].asLargestUInt());
        const Json::Value& hits = root["hits"]["hits"];
        if (hits.empty()) break;

        for (const Json::Value& item : hits) {
            if (!item.isObject() || !item["id"].isConvertibleTo(Json::stringValue)) continue;
            const long long id = std::atoll(item["id"].asString().c_str());
            if (!seenIds.insert(id).second) continue; // results can shift between pages

            const Json::Value& meta = item["metadata"];
            if (!meta.isObject()) continue;

            // The same articles as the NIPNE upload: journal articles only.
            if (!meta["document_type"].isArray() || meta["document_type"].empty()
                || meta["document_type"][0] != "article") continue;
            if (!meta["publication_info"].isArray() || meta["publication_info"].empty()) continue;
            const Json::Value& pubInfo = meta["publication_info"][0];
            const Json::Value& journalTitle = pubInfo["journal_title"];
            if (!journalTitle.isString() || journalTitle.asString().empty()) continue;
            const std::string shortTitle = journalTitle.asString();
            const std::string link = "https://inspirehep.net/literature/" + std::to_string(id);

            JournalTotal& total = journals[shortTitle];
            ++total.articles;
            if (fullTitles.find(shortTitle) == fullTitles.end()) {
                fullTitles[shortTitle] = inspire.fullJournalName(shortTitle);
            }

            // Guessing here would be badly wrong: one author instead of 3000 is worth 100x.
            if (!meta["author_count"].isIntegral() || meta["author_count"].asInt() < 1) {
                noAuthorCount.push_back(link);
                continue;
            }
            if (!pubInfo["year"].isIntegral()) {
                noYear.push_back(link);
                continue;
            }

            const int year = pubInfo["year"].asInt();
            const JifMatch match = findJif(shortTitle, fullTitles[shortTitle], year, jifTable, rifTable);
            if (match.yearsAway < 0) {
                ++total.yearsWithoutValue[year];
                continue;
            }
            ++(match.estimated ? total.fromRif : total.fromJif);
            if (match.yearsAway > 0) ++total.otherYear;
            total.score += match.jif / effectiveAuthors(meta["author_count"].asInt());
        }
        if (seenIds.size() >= expectedTotal) break;
    }

    if (seenIds.size() != expectedTotal) {
        std::cerr << "INSPIRE reported " << expectedTotal << " records but returned " << seenIds.size() << "." << std::endl;
        return EXIT_FAILURE;
    }
    if (journals.empty()) {
        std::cerr << "No journal articles found for this author." << std::endl;
        return EXIT_FAILURE;
    }

    double sum = 0;
    int articles = 0, fromJif = 0, fromRif = 0, otherYear = 0, withoutValue = 0;
    std::cout << std::fixed << std::setprecision(4);
    std::cout << "\n" << std::setw(9) << "Articles" << std::setw(9) << "JIF" << std::setw(9) << "RIF*" << std::setw(9) << "Other yr" << std::setw(12) << "AIS" << "  Journal\n";
    for (const auto& [name, total] : journals) {
        articles += total.articles;
        fromJif += total.fromJif;
        fromRif += total.fromRif;
        otherYear += total.otherYear;
        sum += total.score;
        for (const auto& [year, count] : total.yearsWithoutValue) withoutValue += count;
        if (total.fromJif + total.fromRif > 0) {
            std::cout << std::setw(9) << total.articles << std::setw(9) << total.fromJif << std::setw(9) << total.fromRif
                      << std::setw(9) << total.otherYear << std::setw(12) << total.score << "  " << name << "\n";
        }
    }

    if (withoutValue > 0) {
        std::cout << "\nNOT COUNTED, no JIF or RIF for any year (" << withoutValue << " articles):\n";
        for (const auto& [name, total] : journals) {
            if (total.yearsWithoutValue.empty()) continue;
            std::cout << "  " << name;
            const std::string& fullName = fullTitles[name];
            if (!fullName.empty() && normalizeJournal(fullName) != normalizeJournal(name)) std::cout << " (" << fullName << ")";
            std::cout << ":";
            for (const auto& [year, count] : total.yearsWithoutValue) std::cout << " " << year << " x" << count;
            std::cout << "\n";
        }
    }
    const auto printLinks = [](const char* heading, const std::vector<std::string>& links) {
        if (links.empty()) return;
        std::cout << "\nNOT COUNTED, " << heading << " (" << links.size() << " articles):\n";
        for (const std::string& link : links) std::cout << "  " << link << "\n";
    };
    printLinks("INSPIRE gives no author count", noAuthorCount);
    printLinks("INSPIRE gives no publication year", noYear);

    const bool complete = withoutValue == 0 && noAuthorCount.empty() && noYear.empty();
    std::cout << "\nArticles: " << articles << " of " << seenIds.size() << " INSPIRE records\n";
    std::cout << "Scored with a table JIF: " << fromJif << "\n";
    std::cout << "Scored with RIF * " << std::setprecision(1) << jifPerRelativeImpact << " (RIF* column): " << fromRif << "\n";
    std::cout << "Scored with the value of the nearest year (Other yr column): " << otherYear << "\n";
    std::cout << (complete ? "TOTAL AIS: " : "INCOMPLETE AIS, some articles are not counted: ")
              << std::setprecision(4) << sum << std::endl;
    return complete ? EXIT_SUCCESS : EXIT_FAILURE;
}

} // namespace ais
