#include <array>
#include <cctype>
#include <curl/curl.h>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <iostream>
#include <map>
#include <memory>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace {

constexpr char kApiUrl[] =
    "https://api.sunrisesunset.io/json?lat=37.3346&lng=-122.0090"
    "&timezone=America%2FLos_Angeles";
constexpr char kTimezone[] = "America/Los_Angeles";

const std::map<std::string, std::string> kWallpapers{
    {"dawn", "/home/v/Pictures/Wallpapers/_Tahoe/26-Tahoe-Beach-Dawn.png"},
    {"day", "/home/v/Pictures/Wallpapers/_Tahoe/26-Tahoe-Beach-Day.png"},
    {"dusk", "/home/v/Pictures/Wallpapers/_Tahoe/26-Tahoe-Beach-Dusk.png"},
    {"night", "/home/v/Pictures/Wallpapers/_Tahoe/26-Tahoe-Beach-Night.png"},
};

struct Display {
    std::string id;
    std::string image;
};

struct Period {
    std::string name;
    int start;
    int end;
};

std::string readCommand(const std::string& command) {
    FILE* pipe = popen(command.c_str(), "r");
    if (!pipe) {
        throw std::runtime_error("could not start command: " + command);
    }

    std::string output;
    std::array<char, 4096> buffer{};
    while (fgets(buffer.data(), buffer.size(), pipe)) {
        output += buffer.data();
    }

    const int status = pclose(pipe);
    if (status == -1 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        throw std::runtime_error("command failed: " + command);
    }
    return output;
}

size_t appendResponse(char* data, size_t size, size_t count, void* context) {
    const size_t bytes = size * count;
    static_cast<std::string*>(context)->append(data, bytes);
    return bytes;
}

std::string fetchURL(const char* url) {
    static const CURLcode initStatus = curl_global_init(CURL_GLOBAL_DEFAULT);
    if (initStatus != CURLE_OK) {
        throw std::runtime_error("could not initialize libcurl");
    }

    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(
        curl_easy_init(), curl_easy_cleanup);
    if (!curl) {
        throw std::runtime_error("could not create HTTP request");
    }

    std::string response;
    curl_easy_setopt(curl.get(), CURLOPT_URL, url);
    curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, 10L);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, appendResponse);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &response);

    const CURLcode result = curl_easy_perform(curl.get());
    if (result != CURLE_OK) {
        throw std::runtime_error(std::string("fetch solar times: ") +
                                 curl_easy_strerror(result));
    }

    long status = 0;
    curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status);
    if (status < 200 || status >= 300) {
        throw std::runtime_error("solar API returned HTTP " +
                                 std::to_string(status));
    }
    return response;
}

std::string jsonString(const std::string& json, const std::string& key) {
    const std::regex pattern("\"" + key + "\"\\s*:\\s*\"([^\"]+)\"");
    std::smatch match;
    if (!std::regex_search(json, match, pattern)) {
        throw std::runtime_error("API response is missing " + key);
    }
    return match[1].str();
}

int parseSolarTime(const std::string& value) {
    static const std::regex pattern(
        R"(^\s*(\d{1,2}):(\d{2})(?::(\d{2}))?\s*(AM|PM)\s*$)",
        std::regex::icase);
    std::smatch match;
    if (!std::regex_match(value, match, pattern)) {
        throw std::runtime_error("unsupported solar time: " + value);
    }

    int hour = std::stoi(match[1].str()) % 12;
    const int minute = std::stoi(match[2].str());
    const int second = match[3].matched ? std::stoi(match[3].str()) : 0;
    if (std::toupper(static_cast<unsigned char>(match[4].str()[0])) == 'P') {
        hour += 12;
    }
    return hour * 3600 + minute * 60 + second;
}

std::map<std::string, int> fetchSolarTimes() {
    const std::string response = fetchURL(kApiUrl);

    const std::regex statusPattern(
        R"json("status"\s*:\s*"([^"]+)")json");
    std::smatch statusMatch;
    if (std::regex_search(response, statusMatch, statusPattern) &&
        statusMatch[1].str() != "OK") {
        throw std::runtime_error("solar API status: " + statusMatch[1].str());
    }

    std::map<std::string, int> times;
    for (const char* event :
         {"first_light", "sunrise", "golden_hour", "sunset"}) {
        times[event] = parseSolarTime(jsonString(response, event));
    }
    return times;
}

std::string periodAt(const std::vector<Period>& periods, int now) {
    for (const Period& period : periods) {
        const bool inRange =
            period.start <= period.end
                ? period.start <= now && now < period.end
                : now >= period.start || now < period.end;
        if (inRange) {
            return period.name;
        }
    }
    return "night";
}

std::vector<Display> getDisplays() {
    const std::string output = readCommand("awww query");
    std::istringstream lines(output);
    std::vector<Display> displays;
    std::string line;

    while (std::getline(lines, line)) {
        std::istringstream words(line);
        std::vector<std::string> fields;
        for (std::string field; words >> field;) {
            fields.push_back(field);
        }
        if (fields.size() >= 3) {
            std::string id = fields[1];
            if (!id.empty() && id.back() == ':') {
                id.pop_back();
            }
            std::string image = fields.back();
            if (image.size() >= 2 && image.front() == '"' &&
                image.back() == '"') {
                image = image.substr(1, image.size() - 2);
            }
            displays.push_back({id, image});
        }
    }

    if (displays.empty()) {
        throw std::runtime_error("awww query returned no displays");
    }
    return displays;
}

void setWallpaper(const std::string& path) {
    const pid_t child = fork();
    if (child == -1) {
        throw std::runtime_error("could not start awww");
    }
    if (child == 0) {
        execlp("awww", "awww", "img", path.c_str(), nullptr);
        _exit(127);
    }

    int status = 0;
    if (waitpid(child, &status, 0) == -1 ||
        !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        throw std::runtime_error("awww img failed");
    }
}

void run() {
    const auto solar = fetchSolarTimes();
    const std::vector<Period> periods{
        {"dawn", solar.at("first_light"), solar.at("sunrise")},
        {"day", solar.at("sunrise"), solar.at("golden_hour")},
        {"dusk", solar.at("golden_hour"), solar.at("sunset")},
        {"night", solar.at("sunset"), solar.at("first_light")},
    };

    if (setenv("TZ", kTimezone, 1) != 0) {
        throw std::runtime_error("could not set timezone");
    }
    tzset();
    const std::time_t now = std::time(nullptr);
    std::tm localTime{};
    if (!localtime_r(&now, &localTime)) {
        throw std::runtime_error("could not read local time");
    }
    const int seconds =
        localTime.tm_hour * 3600 + localTime.tm_min * 60 + localTime.tm_sec;
    const std::string current = periodAt(periods, seconds);
    const std::string expected = kWallpapers.at(current);

    bool changed = false;
    for (const Display& display : getDisplays()) {
        if (display.image == expected) {
            std::cout << expected.substr(expected.find_last_of('/') + 1)
                      << " matches " << current << " for monitor "
                      << display.id << '\n';
        } else {
            std::cout << "Changing wallpaper to " << expected
                      << " from " << display.image << " on " << display.id
                      << '\n';
            changed = true;
        }
    }
    if (changed) {
        setWallpaper(expected);
    }
}

}  // namespace

int main() {
    try {
        run();
    } catch (const std::exception& error) {
        std::cerr << "dynamic wallpaper: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
