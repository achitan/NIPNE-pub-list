#include <iostream>
#include <stdio.h>
#include <cstdlib>
#include <string>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <map>
#include <vector>
#include <future>
#include <mutex>
#include <atomic>
#include <chrono>
#include <ctime>
#include <set>
#include <thread>
#include <curl/curl.h>
#if __has_include(<jsoncpp/json/json.h>)
    #include <jsoncpp/json/json.h>
#else
    #include <json/json.h>
#endif
#include <boost/program_options.hpp>
#include <boost/algorithm/string.hpp>
#include <cctype>
#include <csignal>
#include <filesystem>
#include <random>
#include "ais.h"
#ifdef _WIN32
    #define WIN32_LEAN_AND_MEAN
    #define NOMINMAX
    #include <windows.h>
    #include <direct.h>
#else
    #include <stdlib.h>
    #include <termios.h>
    #include <unistd.h>
#endif

static std::string stringPage;
static std::map<long, std::vector<std::string>> publicationMap;
static std::map<std::string, std::string> journalsMap;
static std::vector<std::string> publicationsOnNIPNE;
static std::vector<std::string> articlesOnNIPNE;
static std::vector<std::string> idsOnNIPNE;
static std::vector<std::string> yearsOnNIPNE;
static std::map<std::string, std::string> journalIdCache; // NIPNE tag -> id_revista
static std::map<std::string, float> SRImap;
static std::string authorNameOnRecords;
static std::string sessionCookieFile;
static std::string lastListingHtml; // raw NIPNE listing, kept for the pre-delete backup
static bool journalLookupFailed = false;
static std::string yr;

// Overridable at compile time so the failure tests can target a local fake server.
#ifndef NIPNE_BASE_URL
#define NIPNE_BASE_URL "https://dbpub.nipne.ro"
#endif
#ifndef INSPIRE_BASE_URL
#define INSPIRE_BASE_URL "https://inspirehep.net"
#endif

// Thread-safe callback: writes to the std::string* passed via CURLOPT_WRITEDATA
static size_t writeToString(void* contents, size_t size, size_t nmemb, void* userp) {
    size_t realsize = size * nmemb;
    if (userp) {
        static_cast<std::string*>(userp)->append(static_cast<char*>(contents), realsize);
    }
    return realsize;
}

// Single-threaded callback for functions that write to global stringPage
static size_t getString(void* contents, size_t size, size_t nmemb, void* userp) {
    size_t realsize = size * nmemb;
    stringPage.append(static_cast<char*>(contents), realsize);
    return realsize;
}

struct HttpResult {
    CURLcode code = CURLE_FAILED_INIT;
    long status = 0;
    std::string body;
    bool ok() const { return code == CURLE_OK && status == 200; }
};

struct HttpOptions {
    const std::string* postFields = nullptr;
    bool useNipneSession = false;
    std::string referer;
    // True when sending the request twice can't create a second record. A timed-out
    // upload may still have been stored, so uploads only retry when it was never received.
    bool safeToRepeat = true;
};

static bool shouldRetry(const HttpResult& r, bool safeToRepeat) {
    if (r.code == CURLE_COULDNT_RESOLVE_HOST || r.code == CURLE_COULDNT_CONNECT) return true;
    if (r.code == CURLE_OK) {
        if (r.status == 429 || r.status == 503) return true;
        return safeToRepeat && r.status >= 500;
    }
    return safeToRepeat;
}

static HttpResult httpRequest(const std::string& url, const HttpOptions& opts = HttpOptions()) {
    const int maxAttempts = 4;
    HttpResult r;
    for (int attempt = 1; attempt <= maxAttempts; ++attempt) {
        r = HttpResult();
        CURL* curl = curl_easy_init();
        if (!curl) return r;
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeToString);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &r.body);
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L); // required: requests run on worker threads
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 30L);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 180L);
        if (opts.postFields) curl_easy_setopt(curl, CURLOPT_POSTFIELDS, opts.postFields->c_str());
        if (!opts.referer.empty()) curl_easy_setopt(curl, CURLOPT_REFERER, opts.referer.c_str());
        if (opts.useNipneSession) curl_easy_setopt(curl, CURLOPT_COOKIEFILE, sessionCookieFile.c_str());
        else curl_easy_setopt(curl, CURLOPT_USERAGENT, "Mozilla/5.0 (compatible; NIPNE-Updater/1.0)");

        r.code = curl_easy_perform(curl);
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &r.status);
        curl_easy_cleanup(curl);

        if (r.ok() || attempt == maxAttempts || !shouldRetry(r, opts.safeToRepeat)) break;
        // INSPIRE counts blocked requests against its 5 s rate-limit window.
        int waitSeconds = (r.code == CURLE_OK && r.status == 429) ? 6 : 2 * attempt;
        std::this_thread::sleep_for(std::chrono::seconds(waitSeconds));
    }
    return r;
}

static std::string describe(const HttpResult& r) {
    if (r.code != CURLE_OK) return curl_easy_strerror(r.code);
    return "HTTP " + std::to_string(r.status);
}

std::string urlEncode(CURL* curl, const std::string& value) {
    char* encoded = curl_easy_escape(curl, value.c_str(), static_cast<int>(value.length()));
    std::string result(encoded ? encoded : "");
    if (encoded) curl_free(encoded);
    return result;
}

void replacePart(std::string& in, std::string replacee, std::string replacer) {
    while (in.find(replacee) != std::string::npos) {
        in.replace(in.find(replacee), replacee.size(), replacer);
    }
}

std::string sanitizeTitleForNipne(std::string title) {
    replacePart(title, "\"", "");
    replacePart(title, "'", "");
    replacePart(title, "$", "");
    replacePart(title, "\\sqrt{s}", "sqrt(s)");
    replacePart(title, "\\sqrt", "sqrt");
    replacePart(title, "\\", "");
    replacePart(title, "{", "");
    replacePart(title, "}", "");
    return title;
}

// Turns the -a value ("surname, name") into the form shown on records ("Name Surname").
// All-lowercase input gets capitals; anything else is kept as typed, to preserve names like McDonald.
std::string authorNameForRecords(std::string name) {
    replacePart(name, "\"", "");
    replacePart(name, "'", "");

    const size_t comma = name.find(',');
    if (comma != std::string::npos) {
        name = boost::algorithm::trim_copy(name.substr(comma + 1)) + " " + boost::algorithm::trim_copy(name.substr(0, comma));
    }
    boost::algorithm::trim(name);

    const bool hasCapitals = std::any_of(name.begin(), name.end(),
        [](unsigned char c) { return std::isupper(c) != 0; });
    if (!hasCapitals) {
        bool startOfWord = true;
        for (char& c : name) {
            const unsigned char u = static_cast<unsigned char>(c);
            if (startOfWord && u < 128) c = static_cast<char>(std::toupper(u));
            startOfWord = (c == ' ' || c == '-');
        }
    }
    return name;
}

bool parseJsonString(const std::string& rawJson, Json::Value& root) {
    Json::CharReaderBuilder builder;
    std::string errs;
    std::istringstream iss(rawJson);
    return Json::parseFromStream(builder, iss, &root, &errs);
}

bool getInspirePublications(std::string author);
void readSRI(std::string file);
bool login(std::string uname = "fake", std::string pass = "fake");
bool getListOfPublications();
bool placePublication(const std::vector<std::string>& pub, const std::string& idRevista);
bool deletePublicationById(const std::string& id);
void deletePublicationByTitle(const std::string& targetTitle);
std::vector<std::string> deleteAllPublications(const std::vector<std::string>& targetIds, unsigned int numThreads = 8);
std::vector<size_t> uploadAllPublications(const std::vector<std::vector<std::string>>& targetPubs,
    const std::vector<std::string>& resolvedIds, unsigned int numThreads = 8);
std::string getFullJournalName(const std::string& shortTitle);
std::string getNipneJournalId(std::string& tag, bool* failed = nullptr);
void testJournalMappings();

struct RunFlags {
    bool dryRun = false;
    bool allowEmpty = false;
    bool allowShrink = false;
};
static int runUpdate(const std::string& author, const std::string& uname, const std::string& pass, const RunFlags& flags);

// Password and session cookie handling.
static std::string sessionDir;
static volatile std::sig_atomic_t echoDisabled = 0;
#ifdef _WIN32
static HANDLE consoleInput = INVALID_HANDLE_VALUE;
static DWORD savedConsoleMode = 0;
#else
static termios savedTerminal;
#endif

static void restoreEcho() {
    if (!echoDisabled) return;
#ifdef _WIN32
    SetConsoleMode(consoleInput, savedConsoleMode);
#else
    tcsetattr(STDIN_FILENO, TCSANOW, &savedTerminal);
#endif
    echoDisabled = 0;
}

static void removeSessionFiles() {
    if (!sessionCookieFile.empty()) std::remove(sessionCookieFile.c_str());
    if (!sessionDir.empty()) {
#ifdef _WIN32
        _rmdir(sessionDir.c_str());
#else
        rmdir(sessionDir.c_str());
#endif
    }
}

// Ctrl-C must not leave the terminal silent or the session cookie on disk.
static void handleInterrupt(int) {
    restoreEcho();
    removeSessionFiles();
    std::_Exit(130);
}

// Removes the cookie however the run ends, short of a forced kill.
struct SessionFilesGuard {
    ~SessionFilesGuard() { removeSessionFiles(); }
};

// The folder is unique to this run and private to the user: mkdtemp creates it with mode
// 0700, and on Windows the temp folder is already inside the user's own profile. Using the
// temp folder also keeps the cookie off AFS on lxplus, where unix file modes don't apply.
static bool createSessionDir() {
    std::error_code ec;
    const std::filesystem::path base = std::filesystem::temp_directory_path(ec);
    if (ec) return false;

    std::filesystem::path dir;
#ifdef _WIN32
    std::random_device rd;
    for (int attempt = 0; attempt < 10 && dir.empty(); ++attempt) {
        std::filesystem::path candidate = base / ("nipne-session-" + std::to_string(rd()) + std::to_string(rd()));
        if (std::filesystem::create_directory(candidate, ec) && !ec) dir = candidate;
    }
    if (dir.empty()) return false;
#else
    std::string pattern = (base / "nipne-session-XXXXXX").string();
    std::vector<char> buffer(pattern.begin(), pattern.end());
    buffer.push_back('\0');
    if (!mkdtemp(buffer.data())) return false;
    dir = buffer.data();
#endif
    sessionDir = dir.string();
    sessionCookieFile = (dir / "session-cookie.txt").string();
    return true;
}

static std::string environmentValue(const char* name) {
    std::string value;
#ifdef _WIN32
    char* buffer = nullptr;
    size_t length = 0;
    if (_dupenv_s(&buffer, &length, name) == 0 && buffer) {
        value = buffer;
        free(buffer);
    }
#else
    const char* found = std::getenv(name);
    if (found) value = found;
#endif
    return value;
}

// Prompts without echo at a terminal. Piped input is read as it is, without a prompt.
static bool readPasswordLine(std::string& password) {
    bool atTerminal = false;
#ifdef _WIN32
    consoleInput = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    if (GetConsoleMode(consoleInput, &mode)) {
        atTerminal = true;
        savedConsoleMode = mode;
        echoDisabled = 1;
        SetConsoleMode(consoleInput, mode & ~static_cast<DWORD>(ENABLE_ECHO_INPUT));
    }
#else
    if (isatty(STDIN_FILENO) && tcgetattr(STDIN_FILENO, &savedTerminal) == 0) {
        atTerminal = true;
        termios silent = savedTerminal;
        silent.c_lflag &= ~static_cast<tcflag_t>(ECHO);
        echoDisabled = 1;
        tcsetattr(STDIN_FILENO, TCSANOW, &silent);
    }
#endif
    if (atTerminal) std::cerr << "NIPNE password: " << std::flush;
    const bool gotLine = static_cast<bool>(std::getline(std::cin, password));
    restoreEcho();
    if (atTerminal) std::cerr << std::endl;
    if (!password.empty() && password.back() == '\r') password.pop_back();
    return gotLine;
}

static bool obtainPassword(std::string& password) {
    password = environmentValue("NIPNE_PASSWORD");
    if (password.empty() && !readPasswordLine(password)) password.clear();
    if (password.empty()) {
        std::cerr << "No NIPNE password given." << std::endl;
        return false;
    }
    return true;
}

namespace po = boost::program_options;

static int runAis(const std::string& author, const std::string& jifFile, const std::string& rifFile) {
    ais::InspireAccess inspire;
    inspire.fetch = [](const std::string& pathAndQuery, std::string& body, std::string& error) {
        HttpResult r = httpRequest(INSPIRE_BASE_URL + pathAndQuery);
        if (!r.ok()) {
            error = describe(r);
            return false;
        }
        body = std::move(r.body);
        return true;
    };
    inspire.fullJournalName = [](const std::string& shortTitle) { return getFullJournalName(shortTitle); };

    curl_global_init(CURL_GLOBAL_ALL);
    int rc = EXIT_FAILURE;
    try {
        rc = ais::run(author, jifFile, rifFile, inspire);
        if (journalLookupFailed) rc = EXIT_FAILURE;
    }
    catch (const std::exception& e) {
        std::cerr << "Stopped by an unexpected error: " << e.what() << std::endl;
    }
    curl_global_cleanup();
    return rc;
}

int main(int argc, char* argv[]) {
    static std::string author;
    static std::string uname = "";
    static std::string pass = "";
    static std::string SRIfileName = "";
    bool testrun = false;
    bool aisMode = false;
    RunFlags flags;

    po::options_description desc("Allowed options");
    desc.add_options()
        ("help", "produce help message")
        ("author,a", po::value<std::string>(), "author name")
        ("username,u", po::value<std::string>(), "username for NIPNE login")
        ("srifile,s", po::value<std::string>(), "SRI file name")
        ("year,y", po::value<std::string>(&yr), "choose the publication year (optional)")
        ("test,t", po::bool_switch(&testrun), "only check the command line, then exit")
        ("dry-run", po::bool_switch(&flags.dryRun), "run every check and print the plan, without deleting or uploading")
        ("allow-empty", po::bool_switch(&flags.allowEmpty), "accept an empty NIPNE listing (first run, or recovery after a wipe)")
        ("allow-shrink", po::bool_switch(&flags.allowShrink), "proceed even if far fewer articles will be uploaded than deleted")
        ("ais", po::bool_switch(&aisMode), "print the author's AIS score (needs --jif-file or --rif-file); never contacts NIPNE")
        ("jif-file,j", po::value<std::string>(), "journal,year,JIF table used by --ais")
        ("rif-file,r", po::value<std::string>(), "journal,year,RIF table: JIF = RIF * 3.7 when the JIF table has no value")
        ;
    po::variables_map vm;
    try {
        po::store(po::parse_command_line(argc, argv, desc), vm);
        po::notify(vm);
    }
    catch (const po::error& e) {
        std::cerr << e.what() << "\nRun with --help to see the options." << std::endl;
        return EXIT_FAILURE;
    }

    if (vm.count("help")) {
        std::cout << desc << std::endl;
        return EXIT_FAILURE;
    }
    // Checked first: without --ais this command line would go on to update NIPNE.
    if ((vm.count("jif-file") || vm.count("rif-file")) && !aisMode) {
        std::cerr << "--jif-file and --rif-file only work together with --ais." << std::endl;
        return EXIT_FAILURE;
    }
    if (aisMode && !vm.count("jif-file") && !vm.count("rif-file")) {
        std::cerr << "--ais needs a table: add --jif-file <file> or --rif-file <file>." << std::endl;
        return EXIT_FAILURE;
    }
    if (aisMode && vm.count("year")) {
        std::cerr << "--year is not supported with --ais: the score covers all years." << std::endl;
        return EXIT_FAILURE;
    }
    if (vm.count("author")) {
        std::cout << "Author: " << vm["author"].as<std::string>() << std::endl;
        author = vm["author"].as<std::string>();
        authorNameOnRecords = authorNameForRecords(author);
        std::cout << "Author name on records: " << authorNameOnRecords << std::endl;
        while (author.find(" ") != std::string::npos)
            author.replace(author.find(" "), 1, "%20");
    }
    else {
        std::cout << "Author not set!" << std::endl;
        return EXIT_FAILURE;
    }
    if (testrun) {
        std::cout << "Author query is: " << author << std::endl;
        std::cout << "TEST RUN SUCCESSFUL!" << std::endl;
        return EXIT_SUCCESS;
    }
    if (aisMode) {
        const auto fileOption = [&vm](const char* name) {
            return vm.count(name) ? vm[name].as<std::string>() : std::string();
        };
        return runAis(author, fileOption("jif-file"), fileOption("rif-file"));
    }
    if (vm.count("srifile")) {
        std::cout << "File containing SRI: " << vm["srifile"].as<std::string>() << std::endl;
        SRIfileName = vm["srifile"].as<std::string>();
    }
    if (vm.count("username")) {
        std::cout << "Username for NIPNE login: " << vm["username"].as<std::string>() << std::endl;
        uname = vm["username"].as<std::string>();
    }
    else {
        std::cout << "Username not set!" << std::endl;
        return EXIT_FAILURE;
    }

    std::signal(SIGINT, handleInterrupt);
    std::signal(SIGTERM, handleInterrupt);

    if (!obtainPassword(pass)) {
        return EXIT_FAILURE;
    }
    if (!createSessionDir()) {
        std::cerr << "Could not create a private temporary folder for the session cookie." << std::endl;
        return EXIT_FAILURE;
    }
    SessionFilesGuard sessionFilesGuard;

    curl_global_init(CURL_GLOBAL_ALL);

    if (!SRIfileName.empty()) {
        readSRI(SRIfileName);
    }

    int rc = EXIT_FAILURE;
    try {
        rc = runUpdate(author, uname, pass, flags);
    }
    catch (const std::exception& e) {
        std::cerr << "Stopped by an unexpected error: " << e.what() << std::endl;
    }

    curl_global_cleanup();
    return rc;
}

static std::string timestampNow() {
    std::time_t now = std::time(nullptr);
    std::tm tmNow{};
#ifdef _WIN32
    localtime_s(&tmNow, &now);
#else
    localtime_r(&now, &tmNow);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y%m%d-%H%M%S", &tmNow);
    return buf;
}

static std::string tsvField(std::string value) {
    replacePart(value, "\t", " ");
    replacePart(value, "\r", " ");
    replacePart(value, "\n", " ");
    return value;
}

// Writes the given publications; returns false if the file could not be fully written.
static bool writePublicationsTsv(const std::string& fileName, const std::vector<std::vector<std::string>>& pubs,
    const std::vector<std::string>& resolvedIds, const std::vector<size_t>& indices) {
    std::ofstream out(fileName, std::ios::binary);
    out << "title\tyear\treference\tjournal\tid_revista\tnr_autori\tnr_citari\tdoi\n";
    for (size_t i : indices) {
        const auto& p = pubs[i];
        out << tsvField(p.at(0)) << '\t' << p.at(8) << '\t' << tsvField(p.at(7)) << '\t' << tsvField(p.at(9)) << '\t'
            << resolvedIds[i] << '\t' << p.at(6) << '\t' << p.at(2) << '\t' << p.at(1) << '\n';
    }
    out.close();
    return !out.fail();
}

static bool abortRun(const std::string& why) {
    std::cerr << "\nABORTED, nothing was changed on NIPNE: " << why << std::endl;
    return false;
}

// Resolves every journal before anything is deleted, so a lookup failure can't strand a half-finished run.
static bool prepareUploads(std::vector<std::vector<std::string>>& targetPubs, std::vector<std::string>& resolvedIds) {
    std::map<std::string, size_t> unmatched;
    std::set<std::string> matched;

    for (auto& kv : publicationMap) {
        auto pub = kv.second;
        if (!yr.empty() && pub.at(8) != yr) continue;
        bool failed = false;
        std::string idRev = getNipneJournalId(pub.at(9), &failed);
        if (failed) return abortRun("could not look up journal \"" + pub.at(9) + "\" on NIPNE.");
        if (idRev.empty()) unmatched[pub.at(9)]++;
        else matched.insert(pub.at(9));
        targetPubs.push_back(pub);
        resolvedIds.push_back(idRev);
    }

    if (!unmatched.empty() && matched.empty()) {
        return abortRun("NIPNE recognised none of the journals, which suggests a lost session rather than unknown journals.");
    }
    for (const auto& kv : unmatched) {
        std::cout << "WARNING: journal not found on NIPNE, " << kv.second << " article(s) will use tip_revista=2: "
            << kv.first << std::endl;
    }
    return true;
}

static std::vector<std::string> selectDeleteTargets(bool& someHaveNoId) {
    std::vector<std::string> targetIds;
    someHaveNoId = false;
    for (size_t i = 0; i < idsOnNIPNE.size(); ++i) {
        if (!yr.empty() && yearsOnNIPNE[i] != yr) continue;
        if (idsOnNIPNE[i].empty()) {
            someHaveNoId = true;
            std::cerr << "No delete link for: " << publicationsOnNIPNE[i] << std::endl;
            continue;
        }
        targetIds.push_back(idsOnNIPNE[i]);
    }
    return targetIds;
}

static int runUpdate(const std::string& author, const std::string& uname, const std::string& pass, const RunFlags& flags) {
    // 1. Fetch all published articles for the author from INSPIRE-HEP
    if (!getInspirePublications(author)) {
        abortRun("the INSPIRE fetch failed or was incomplete.");
        return EXIT_FAILURE;
    }

    // 2. Log into NIPNE database
    if (!login(uname, pass)) {
        abortRun("the NIPNE login failed.");
        return EXIT_FAILURE;
    }

    // 3. Scrape existing NIPNE publications (to get their internal IDs for deletion)
    if (!getListOfPublications()) {
        abortRun("the NIPNE publication list could not be read reliably.");
        return EXIT_FAILURE;
    }
    if (idsOnNIPNE.empty() && !flags.allowEmpty) {
        abortRun("NIPNE listed 0 publications, so uploading could duplicate everything if the listing is wrong. "
            "If the database really is empty, re-run with --allow-empty.");
        return EXIT_FAILURE;
    }

    // 4. Work out and check the whole plan while nothing has been changed yet
    bool someHaveNoId = false;
    const std::vector<std::string> targetIds = selectDeleteTargets(someHaveNoId);
    if (someHaveNoId) {
        abortRun("some publications have no delete link, so re-uploading them would create duplicates.");
        return EXIT_FAILURE;
    }

    std::vector<std::vector<std::string>> targetPubs;
    std::vector<std::string> resolvedIds;
    if (!prepareUploads(targetPubs, resolvedIds)) return EXIT_FAILURE;

    const std::string scope = yr.empty() ? "" : (" for year " + yr);
    std::cout << "Plan" << scope << ": delete " << targetIds.size() << ", upload " << targetPubs.size() << "." << std::endl;

    if (targetPubs.empty() && !targetIds.empty()) {
        abortRun("this would delete " + std::to_string(targetIds.size()) + " publications and upload none.");
        return EXIT_FAILURE;
    }
    if (targetPubs.size() * 10 < targetIds.size() * 9 && !flags.allowShrink) {
        abortRun("this would delete " + std::to_string(targetIds.size()) + " publications but upload only "
            + std::to_string(targetPubs.size()) + ". Entries added by hand would be lost. "
            "To accept that, re-run with --allow-shrink.");
        return EXIT_FAILURE;
    }

    if (flags.dryRun) {
        std::cout << "Dry run: all checks passed, nothing was changed on NIPNE." << std::endl;
        return EXIT_SUCCESS;
    }
    if (targetIds.empty() && targetPubs.empty()) {
        std::cout << "Nothing to do" << scope << "." << std::endl;
        return EXIT_SUCCESS;
    }

    // 5. Keep a copy of what is about to be replaced
    const std::string stamp = timestampNow();
    const std::string backupFile = "nipne-backup-" + stamp + ".html";
    {
        std::ofstream backup(backupFile, std::ios::binary);
        backup << lastListingHtml;
        backup.close();
        if (backup.fail()) {
            abortRun("could not write the backup file " + backupFile + ".");
            return EXIT_FAILURE;
        }
    }
    std::vector<size_t> allIndices(targetPubs.size());
    for (size_t i = 0; i < allIndices.size(); ++i) allIndices[i] = i;
    const std::string planFile = "nipne-upload-plan-" + stamp + ".tsv";
    if (!writePublicationsTsv(planFile, targetPubs, resolvedIds, allIndices)) {
        abortRun("could not write the plan file " + planFile + ".");
        return EXIT_FAILURE;
    }
    std::cout << "Saved " << backupFile << " and " << planFile << std::endl;

    // 6. Delete. Any failure stops here: uploading now would leave a stale copy next to the new one.
    const size_t countBefore = idsOnNIPNE.size();
    const std::vector<std::string> failedDeletes = deleteAllPublications(targetIds, 8);
    if (!failedDeletes.empty()) {
        std::cerr << "\nFAILED: could not delete " << failedDeletes.size() << " publication(s), IDs:";
        for (const auto& id : failedDeletes) std::cerr << ' ' << id;
        std::cerr << "\nNothing was uploaded. The other " << (targetIds.size() - failedDeletes.size())
            << " are deleted, so re-run this command to finish. Backup: "
            << backupFile << std::endl;
        return EXIT_FAILURE;
    }

    // 7. Re-upload publications from INSPIRE
    const std::vector<size_t> failedUploads = uploadAllPublications(targetPubs, resolvedIds, 8);
    int rc = EXIT_SUCCESS;
    if (!failedUploads.empty()) {
        const std::string failedFile = "nipne-failed-uploads-" + stamp + ".tsv";
        std::cerr << "\nFAILED: " << failedUploads.size() << " upload(s) did not succeed:" << std::endl;
        for (size_t i : failedUploads) std::cerr << "  " << targetPubs[i].at(0) << std::endl;
        if (writePublicationsTsv(failedFile, targetPubs, resolvedIds, failedUploads)) {
            std::cerr << "Listed in " << failedFile << ". ";
        }
        std::cerr << "Re-run this command to replace everything again." << std::endl;
        rc = EXIT_FAILURE;
    }

    // 8. Confirm the database ended up with the expected number of records
    const size_t expected = countBefore - targetIds.size() + (targetPubs.size() - failedUploads.size());
    if (!getListOfPublications()) {
        std::cerr << "FAILED: could not re-read the NIPNE list to confirm the result." << std::endl;
        rc = EXIT_FAILURE;
    }
    else if (idsOnNIPNE.size() != expected) {
        std::cerr << "FAILED: NIPNE now lists " << idsOnNIPNE.size() << " publications, expected " << expected << "." << std::endl;
        rc = EXIT_FAILURE;
    }
    else {
        std::cout << "Confirmed: NIPNE lists the expected " << expected << " publications." << std::endl;
    }
    return rc;
}

std::string getFullJournalName(const std::string& shortTitle) {
    if (shortTitle.empty()) return "";

    static const std::map<std::string, std::string> overrides = {
        { "JHEP", "JOURNAL OF HIGH ENERGY PHYSICS" },
        { "Nucl.Instrum.Meth.A", "NUCLEAR INSTRUMENTS AND METHODS IN PHYSICS RESEARCH SECTION A-ACCELERATORS SPECTROMETERS DETECTORS AND ASSOCIATED EQUIPMENT" },
        { "PTEP", "PTEP" }
    };

    auto ovIt = overrides.find(shortTitle);
    if (ovIt != overrides.end()) {
        journalsMap[shortTitle] = ovIt->second;
        return ovIt->second;
    }

    auto it = journalsMap.find(shortTitle);
    if (it != journalsMap.end()) {
        return it->second;
    }

    CURL* curl = curl_easy_init();
    if (!curl) {
        journalLookupFailed = true;
        return shortTitle;
    }

    std::string query = "short_title:\"" + shortTitle + "\"";
    std::string url = INSPIRE_BASE_URL "/api/journals?size=1&q=" + urlEncode(curl, query);
    curl_easy_cleanup(curl);

    HttpResult r = httpRequest(url);
    Json::Value root;
    if (!r.ok() || !parseJsonString(r.body, root)) {
        // Not cached and not ignored: a wrong name here would silently change tip_revista.
        std::cerr << "INSPIRE journal lookup failed for " << shortTitle << " (" << describe(r) << ")" << std::endl;
        journalLookupFailed = true;
        return shortTitle;
    }

    std::string fullTitle = shortTitle;

    const Json::Value& hits = root["hits"]["hits"];
    if (hits.isArray() && !hits.empty()) {
        const Json::Value& meta = hits[0]["metadata"];
        if (meta.isMember("journal_title") && meta["journal_title"].isMember("title") && meta["journal_title"]["title"].isString()) {
            fullTitle = meta["journal_title"]["title"].asString();
            std::transform(fullTitle.begin(), fullTitle.end(), fullTitle.begin(), ::toupper);
        }
    }

    journalsMap[shortTitle] = fullTitle;
    return fullTitle;
}

bool getInspirePublications(std::string author) {
    unsigned int page = 1;
    int noArticles = 0;
    int duplicateArts = 0;
    std::set<long> seenIds; // every record returned, including those filtered out below
    size_t expectedTotal = 0;

    std::cout << "Probing INSPIRE-HEP DB for author: " << author << "..." << std::endl;

    while (true) {
        std::string queryLine = INSPIRE_BASE_URL "/api/literature?sort=mostrecent&size=250&page="
            + std::to_string(page)
            + "&fields=titles,dois,citation_count,citation_count_without_self_citations,document_type,collaborations,publication_info,author_count"
            + "&q=find%20a%20" + author + "%20and%20tc%20p";

        HttpResult r = httpRequest(queryLine);
        if (!r.ok()) {
            std::cerr << "INSPIRE request for page " << page << " failed: " << describe(r) << std::endl;
            return false;
        }

        Json::Value root;
        if (!parseJsonString(r.body, root) || !root.isObject() || !root["hits"].isObject()
            || !root["hits"]["hits"].isArray() || !root["hits"]["total"].isIntegral()) {
            std::cerr << "INSPIRE returned an unexpected response on page " << page << "." << std::endl;
            return false;
        }

        expectedTotal = static_cast<size_t>(root["hits"]["total"].asLargestUInt());
        const Json::Value& myArts = root["hits"]["hits"];
        if (myArts.empty()) {
            break;
        }

        std::cout << "Fetched page " << page << " (" << myArts.size() << " records)..." << std::endl;

        for (const auto& item : myArts) {
            long ID = 0;
            if (item.isMember("id")) {
                if (item["id"].isString()) {
                    ID = std::stol(item["id"].asString());
                }
                else if (item["id"].isIntegral()) {
                    ID = static_cast<long>(item["id"].asLargestInt());
                }
            }
            seenIds.insert(ID);

            if (!item.isMember("metadata") || !item["metadata"].isObject()) continue;
            const Json::Value& meta = item["metadata"];

            std::string pub_year = "";
            std::string j_short = "";
            std::string j_volume = "";
            std::string j_issue = "";
            std::string page_start = "";

            if (meta.isMember("publication_info") && meta["publication_info"].isArray() && !meta["publication_info"].empty()) {
                const Json::Value& pubInfo = meta["publication_info"][0];
                if (pubInfo.isMember("year") && pubInfo["year"].isIntegral())
                    pub_year = std::to_string(pubInfo["year"].asInt());
                if (pubInfo.isMember("journal_title") && pubInfo["journal_title"].isString())
                    j_short = pubInfo["journal_title"].asString();
                if (pubInfo.isMember("journal_volume") && pubInfo["journal_volume"].isString())
                    j_volume = pubInfo["journal_volume"].asString();
                if (pubInfo.isMember("journal_issue") && pubInfo["journal_issue"].isString())
                    j_issue = pubInfo["journal_issue"].asString();
                if (pubInfo.isMember("page_start") && pubInfo["page_start"].isString())
                    page_start = pubInfo["page_start"].asString();
                else if (pubInfo.isMember("artid") && pubInfo["artid"].isString())
                    page_start = pubInfo["artid"].asString();
            }

            if (j_short.empty()) continue;

            std::string doc_type = "";
            if (meta.isMember("document_type") && meta["document_type"].isArray() && !meta["document_type"].empty()) {
                if (meta["document_type"][0].isString())
                    doc_type = meta["document_type"][0].asString();
            }
            if (doc_type != "article") continue;

            std::string title = "";
            if (meta.isMember("titles") && meta["titles"].isArray() && !meta["titles"].empty()) {
                if (meta["titles"][0].isMember("title") && meta["titles"][0]["title"].isString())
                    title = meta["titles"][0]["title"].asString();
            }
            replacePart(title, "\"", "");
            replacePart(title, "'", "");

            std::string dois = "";
            if (meta.isMember("dois") && meta["dois"].isArray() && !meta["dois"].empty()) {
                if (meta["dois"][0].isMember("value") && meta["dois"][0]["value"].isString())
                    dois = meta["dois"][0]["value"].asString();
            }

            std::string cit_no_self = "0";
            if (meta.isMember("citation_count_without_self_citations") && meta["citation_count_without_self_citations"].isIntegral()) {
                cit_no_self = std::to_string(meta["citation_count_without_self_citations"].asInt());
            }

            std::string href = "https://inspirehep.net/api/literature/" + std::to_string(ID);

            // Any listed collaboration counts: combined papers often name another one first.
            bool isAtlasPaper = false;
            if (meta.isMember("collaborations") && meta["collaborations"].isArray()) {
                for (const auto& collaboration : meta["collaborations"]) {
                    if (collaboration.isObject() && collaboration["value"].isString()
                        && collaboration["value"].asString().find("ATLAS") != std::string::npos) {
                        isAtlasPaper = true;
                    }
                }
            }

            size_t numAuthors = 1;
            if (meta.isMember("author_count") && meta["author_count"].isIntegral()) {
                numAuthors = meta["author_count"].asUInt();
            }

            const std::string authorsStr = authorNameOnRecords
                + (isAtlasPaper ? ",..., ATLAS Collaboration" : " et al.");
            std::string no_auths = std::to_string(numAuthors);

            std::string j_full = getFullJournalName(j_short);

            std::string ref_art = j_short + " " + j_volume + " (" + pub_year + ") ";
            if (!j_issue.empty()) {
                ref_art += j_issue + ", ";
            }
            ref_art += page_start;

            if (publicationMap.find(ID) == publicationMap.end()) {
                noArticles++;
            }
            else {
                duplicateArts++;
            }

            publicationMap[ID] = {
                title,       // 0
                dois,        // 1
                cit_no_self, // 2
                href,        // 3
                doc_type,    // 4
                authorsStr,  // 5
                no_auths,    // 6
                ref_art,     // 7
                pub_year,    // 8
                j_full       // 9
            };
        }
        if (seenIds.size() >= expectedTotal) {
            break;
        }
        page++;
    }

    if (seenIds.size() != expectedTotal) {
        std::cerr << "INSPIRE reported " << expectedTotal << " records but returned " << seenIds.size() << "." << std::endl;
        return false;
    }
    if (journalLookupFailed) {
        return false;
    }
    std::cout << "FINISHED PROBING INSPIREHEP DB. FOUND " << publicationMap.size() << " UNIQUE ARTICLES!" << std::endl;
    return true;
}

void readSRI(std::string file) {
    std::ifstream SRIfile(file, std::ios::in);
    std::string line;

    while (std::getline(SRIfile, line)) {
        for (auto& character : line)
            character = std::toupper(character);
        std::size_t idx = line.rfind('\t');
        if (idx == std::string::npos) continue;
        std::string sriStr = line.substr(idx + 1, line.length() - idx);
        if (sriStr.find(',') != std::string::npos) {
            sriStr.replace(sriStr.find(','), 1, ".");
        }
        idx = line.find('\t');
        std::string journalStr = line.substr(0, idx);
        SRImap[journalStr] = std::atof(sriStr.c_str());
    }
    SRIfile.close();
}

bool login(std::string uname, std::string pass) {
    bool loggedIn = false;
    CURL* curl = curl_easy_init();
    if (!curl) return false;

    std::string loginPage = NIPNE_BASE_URL "/login.php";
    std::string postData = "utilizator=" + urlEncode(curl, uname) +
        "&parola=" + urlEncode(curl, pass);

    stringPage.clear();
    curl_easy_setopt(curl, CURLOPT_URL, loginPage.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, postData.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, getString);
    curl_easy_setopt(curl, CURLOPT_COOKIEFILE, "");
    curl_easy_setopt(curl, CURLOPT_COOKIEJAR, sessionCookieFile.c_str());
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_REFERER, NIPNE_BASE_URL "/index.php");
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 15L);

    CURLcode res = curl_easy_perform(curl);
    if (res != CURLE_OK) {
        std::cerr << "login failed: " << curl_easy_strerror(res) << std::endl;
    }
    else {
        if (stringPage.find("logout.php") != std::string::npos) {
            std::cout << "Login SUCCESSFUL (session active)!" << std::endl;
            loggedIn = true;
        }
        else {
            std::cerr << "Login failed: NIPNE did not accept the username and password." << std::endl;
        }
    }
    curl_easy_cleanup(curl);
    stringPage.clear();
    return loggedIn;
}

bool getListOfPublications() {
    stringPage.clear();
    publicationsOnNIPNE.clear();
    articlesOnNIPNE.clear();
    idsOnNIPNE.clear();
    yearsOnNIPNE.clear();

    HttpOptions listOpts;
    listOpts.useNipneSession = true;
    HttpResult listResult = httpRequest(NIPNE_BASE_URL "/vizualizare_lucrari.php", listOpts);
    if (!listResult.ok()) {
        std::cerr << "Could not fetch the NIPNE list: " << describe(listResult) << std::endl;
        return false;
    }
    stringPage = listResult.body;
    lastListingHtml = stringPage;

    unsigned long pubNo = 1;
    size_t pubLoc = 0;
    const std::string delPrefix = "stergere_lucrare.php?id=";

    while (stringPage.find(std::to_string(pubNo) + "&nbsp;<i>", pubLoc) != std::string::npos) {
        pubLoc = stringPage.find(std::to_string(pubNo) + "&nbsp;<i>", pubLoc);
        pubLoc = stringPage.find("<i>", pubLoc) + 3;

        std::string title = stringPage.substr(pubLoc, stringPage.find("</i>", pubLoc) - pubLoc);

        // Nothing past the next entry belongs to this one.
        const size_t entryEnd = stringPage.find(std::to_string(pubNo + 1) + "&nbsp;<i>", pubLoc);

        std::string artRef = "";
        size_t codeTag = stringPage.find("<code>", pubLoc);
        if (codeTag != std::string::npos && codeTag < entryEnd) {
            size_t codeStart = codeTag + 6;
            artRef = stringPage.substr(codeStart, stringPage.find("&nbsp;", codeStart) - codeStart);
        }

        // Extract 4-digit year from "(YYYY)" in artRef
        std::string itemYear = "";
        size_t openParen = artRef.find('(');
        if (openParen != std::string::npos && openParen + 5 < artRef.size() && artRef[openParen + 5] == ')') {
            itemYear = artRef.substr(openParen + 1, 4);
        }

        std::string pubId = "";
        size_t delLoc = stringPage.find(delPrefix, pubLoc);
        if (delLoc != std::string::npos && delLoc < entryEnd) {
            delLoc += delPrefix.length();
            pubId = stringPage.substr(delLoc, stringPage.find('"', delLoc) - delLoc);
        }

        publicationsOnNIPNE.push_back(title);
        articlesOnNIPNE.push_back(artRef);
        idsOnNIPNE.push_back(pubId);
        yearsOnNIPNE.push_back(itemYear);
        pubNo++;
    }
    std::cout << "Found " << idsOnNIPNE.size() << " publications currently on NIPNE." << std::endl;

    // Every delete link on the page must belong to a parsed entry. Otherwise parsing stopped
    // early, and the entries it missed would survive next to their re-uploaded copies.
    std::set<std::string> linkedIds;
    for (size_t pos = stringPage.find(delPrefix); pos != std::string::npos; pos = stringPage.find(delPrefix, pos + 1)) {
        size_t idStart = pos + delPrefix.length();
        linkedIds.insert(stringPage.substr(idStart, stringPage.find('"', idStart) - idStart));
    }
    stringPage.clear();
    for (const auto& id : idsOnNIPNE) {
        linkedIds.erase(id);
    }
    if (!linkedIds.empty()) {
        std::cerr << "The NIPNE page has " << linkedIds.size() << " delete link(s) outside the parsed entries." << std::endl;
        return false;
    }
    return true;
}

std::string getNipneJournalId(std::string& tag, bool* failed) {
    if (tag.empty()) return "";

    auto it = journalIdCache.find(tag);
    if (it != journalIdCache.end()) {
        return it->second;
    }

    CURL* curl = curl_easy_init();
    if (!curl) return "";

    bool lookupFailed = false;
    auto queryGetId = [&](const std::string& candidateTag) -> std::string {
        std::string getidUrl = NIPNE_BASE_URL "/autoc/getid.php?q=" + urlEncode(curl, candidateTag);
        HttpOptions getOpts;
        getOpts.useNipneSession = true;
        HttpResult r = httpRequest(getidUrl, getOpts);
        if (!r.ok()) {
            std::cerr << "NIPNE journal lookup failed for " << candidateTag << ": " << describe(r) << std::endl;
            lookupFailed = true;
            return "";
        }
        const std::string& responseBuffer = r.body;

        size_t valPos = responseBuffer.find("value=\"");
        if (valPos != std::string::npos) {
            valPos += 7;
            return responseBuffer.substr(valPos, responseBuffer.find('"', valPos) - valPos);
        }
        return "";
        };

    std::string idRevista = queryGetId(tag);
    if (idRevista.empty() && tag.rfind("THE ", 0) == 0) {
        std::string strippedTag = tag.substr(4);
        idRevista = queryGetId(strippedTag);
        if (!idRevista.empty()) {
            tag = strippedTag;
        }
    }

    curl_easy_cleanup(curl);
    if (lookupFailed) {
        // A network failure is not "journal unknown": don't cache it or treat it as a real answer.
        if (failed) *failed = true;
        return "";
    }
    journalIdCache[tag] = idRevista;
    return idRevista;
}

bool deletePublicationById(const std::string& id) {
    if (id.empty()) return false;
    CURL* curl = curl_easy_init();
    if (!curl) return false;

    std::string delUrl = NIPNE_BASE_URL "/stergere_lucrare.php";
    std::string postFields = "id=" + urlEncode(curl, id) +
        "&submit=" + urlEncode(curl, "delete this record !");
    curl_easy_cleanup(curl);

    HttpOptions opts;
    opts.postFields = &postFields;
    opts.useNipneSession = true;
    opts.referer = NIPNE_BASE_URL "/stergere_lucrare.php?id=" + id;
    // Repeating a delete can't create a record. If the first attempt did land, the retry
    // reports failure and the run stops before uploading, which is the safe direction.
    opts.safeToRepeat = true;

    HttpResult r = httpRequest(delUrl, opts);
    return (r.code == CURLE_OK && r.body.find("successfully deleted!") != std::string::npos);
}

void deletePublicationByTitle(const std::string& targetTitle) {
    for (size_t i = 0; i < publicationsOnNIPNE.size(); ++i) {
        if (publicationsOnNIPNE[i].find(targetTitle) != std::string::npos) {
            std::cout << "Deleting \"" << publicationsOnNIPNE[i] << "\" (ID: " << idsOnNIPNE[i] << ")..." << std::endl;
            deletePublicationById(idsOnNIPNE[i]);
            return;
        }
    }
    std::cout << "Article \"" << targetTitle << "\" not found on NIPNE." << std::endl;
}

bool placePublication(const std::vector<std::string>& pub, const std::string& idRevista) {
    std::string lucrare = sanitizeTitleForNipne(pub.at(0));
    std::string autori = pub.at(5);
    std::string nr_autori = pub.at(6);
    std::string afiliere = "da";
    std::string principal = "nu";
    std::string revista = pub.at(7);
    std::string an = pub.at(8);
    std::string tag = pub.at(9);
    std::string citari = "";
    std::string nr_citari = pub.at(2);
    std::string submit = "record !";
    std::string tip_revista = idRevista.empty() ? "2" : "1";

    CURL* curl = curl_easy_init();
    if (!curl) return false;

    std::string extraField = idRevista.empty() ? "" : ("&id_revista=" + urlEncode(curl, idRevista));

    std::string postFields =
        "lucrare=" + urlEncode(curl, lucrare) +
        "&autori=" + urlEncode(curl, autori) +
        "&nr_autori=" + urlEncode(curl, nr_autori) +
        "&afiliere=" + urlEncode(curl, afiliere) +
        "&principal=" + urlEncode(curl, principal) +
        "&revista=" + urlEncode(curl, revista) +
        "&tip_revista=" + urlEncode(curl, tip_revista) +
        "&tag=" + urlEncode(curl, tag) +
        extraField +
        "&an=" + urlEncode(curl, an) +
        "&citari=" + urlEncode(curl, citari) +
        "&nr_citari=" + urlEncode(curl, nr_citari) +
        "&submit=" + urlEncode(curl, submit);

    curl_easy_cleanup(curl);

    HttpOptions opts;
    opts.postFields = &postFields;
    opts.useNipneSession = true;
    opts.referer = NIPNE_BASE_URL "/adauga_lucrare.php";
    opts.safeToRepeat = false;

    HttpResult r = httpRequest(NIPNE_BASE_URL "/inregistrare_lucrare.php", opts);
    return (r.code == CURLE_OK && r.body.find("Inregistrarea a fost efectuata cu succes") != std::string::npos);
}

std::vector<std::string> deleteAllPublications(const std::vector<std::string>& targetIds, unsigned int numThreads) {
    std::vector<std::string> failedIds;
    if (targetIds.empty()) {
        std::cout << "No publications to delete on NIPNE"
            << (yr.empty() ? "." : (" for year " + yr + ".")) << std::endl;
        return failedIds;
    }

    std::cout << "Deleting " << targetIds.size() << " publications from NIPNE using "
        << numThreads << " threads..." << std::endl;

    std::atomic<size_t> idx{ 0 };
    std::atomic<size_t> deletedCount{ 0 };
    std::vector<char> succeeded(targetIds.size(), 0); // each worker writes only its own slots

    auto worker = [&]() {
        while (true) {
            size_t current = idx.fetch_add(1);
            if (current >= targetIds.size()) break;
            if (deletePublicationById(targetIds[current])) {
                succeeded[current] = 1;
                size_t done = ++deletedCount;
                std::cout << "Deleted " << done << " / " << targetIds.size() << "\r" << std::flush;
            }
        }
        };

    std::vector<std::future<void>> futures;
    for (unsigned int t = 0; t < numThreads; ++t) {
        futures.push_back(std::async(std::launch::async, worker));
    }
    for (auto& f : futures) f.get();

    std::cout << "\nFinished deleting " << deletedCount << " / " << targetIds.size() << " publications." << std::endl;

    for (size_t i = 0; i < targetIds.size(); ++i) {
        if (!succeeded[i]) failedIds.push_back(targetIds[i]);
    }
    return failedIds;
}

std::vector<size_t> uploadAllPublications(const std::vector<std::vector<std::string>>& targetPubs,
    const std::vector<std::string>& resolvedIds, unsigned int numThreads) {
    std::vector<size_t> failedIndices;
    if (targetPubs.empty()) {
        std::cout << "No INSPIRE publications to upload"
            << (yr.empty() ? "." : (" for year " + yr + ".")) << std::endl;
        return failedIndices;
    }

    std::cout << "Uploading " << targetPubs.size() << " publications to NIPNE using "
        << numThreads << " threads..." << std::endl;

    std::atomic<size_t> idx{ 0 };
    std::atomic<size_t> uploadedCount{ 0 };
    std::vector<char> succeeded(targetPubs.size(), 0); // each worker writes only its own slots

    auto worker = [&]() {
        while (true) {
            size_t current = idx.fetch_add(1);
            if (current >= targetPubs.size()) break;
            if (placePublication(targetPubs[current], resolvedIds[current])) {
                succeeded[current] = 1;
                size_t done = ++uploadedCount;
                std::cout << "Uploaded " << done << " / " << targetPubs.size() << "\r" << std::flush;
            }
        }
        };

    std::vector<std::future<void>> futures;
    for (unsigned int t = 0; t < numThreads; ++t) {
        futures.push_back(std::async(std::launch::async, worker));
    }
    for (auto& f : futures) f.get();

    std::cout << "\nFinished uploading " << uploadedCount << " / " << targetPubs.size() << " publications." << std::endl;

    for (size_t i = 0; i < targetPubs.size(); ++i) {
        if (!succeeded[i]) failedIndices.push_back(i);
    }
    return failedIndices;
}

void testJournalMappings() {
    std::vector<std::string> testJournals = {
        "Phys.Rev.D",
        "Phys.Rev.Lett.",
        "Phys.Rev.C",
        "JHEP",
        "Eur.Phys.J.C",
        "Phys.Lett.B",
        "Nucl.Phys.B",
        "JINST",
        "Comput.Phys.Commun.",
        "Nucl.Instrum.Meth.A",
        "Chin.Phys.C",
        "PTEP"
    };

    std::cout << "\n--- Testing INSPIRE -> NIPNE Journal Mapping ---\n";
    for (const auto& shortTitle : testJournals) {
        std::string fullTitle = getFullJournalName(shortTitle);
        std::string nipneTag = fullTitle;
        std::string idRevista = getNipneJournalId(nipneTag);

        std::cout << "Short: " << shortTitle
            << " | INSPIRE Full: " << fullTitle
            << " | NIPNE Tag: " << nipneTag
            << " | id_revista: " << (idRevista.empty() ? "NOT FOUND!" : idRevista)
            << std::endl;
    }
    std::cout << "------------------------------------------------\n";
}