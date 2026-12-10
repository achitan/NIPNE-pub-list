// Author score (AIS) for position applications: the sum over an author's journal
// articles of JIF / effective number of authors, using the JIF of the article's
// publication year. Reads INSPIRE only and never contacts the NIPNE database.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <utility>

namespace ais {

// What the score needs from the program's HTTP code.
struct InspireAccess {
    // Fetches an INSPIRE path such as "/api/literature?...". False, with error set, on failure.
    std::function<bool(const std::string& pathAndQuery, std::string& body, std::string& error)> fetch;
    // Full journal title for an INSPIRE short title, or "" if it can't be found.
    std::function<std::string(const std::string& shortTitle)> fullJournalName;
};

// #A <= 5: #A; #A <= 15: 2 * #A; #A > 15: 100. Requires actualAuthors >= 1.
int effectiveAuthors(int actualAuthors);

// Upper-case letters and digits only, so "Phys. Rev. D" and "PHYS.REV.D" compare equal.
std::string normalizeJournal(const std::string& name);

// Used when the table has no JIF for a journal and year: JIF = RIF * this factor.
// If neither table has that year, the journal's nearest year is used instead.
constexpr double jifPerRelativeImpact = 3.7;

// (normalized journal, year) -> value
using YearTable = std::map<std::pair<std::string, int>, double>;

// Reads "journal,year,value" lines; the separator can be a comma, semicolon or tab.
bool loadYearTable(const std::string& fileName, YearTable& table, std::string& error);

// Prints the per-journal breakdown and the total. Returns the process exit code:
// EXIT_SUCCESS only if every article was scored.
// Either file name may be empty, but not both.
int run(const std::string& authorQuery, const std::string& jifFileName, const std::string& rifFileName,
        const InspireAccess& inspire);

} // namespace ais
