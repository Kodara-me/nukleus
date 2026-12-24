#pragma once

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace nukleus
{
enum class LogLevel { Debug, Info, Warning, Error, Fatal };

// Appends messages to a file, one line each starting with an ISO timestamp and the level. When the file grows
// past maxBytes it is renamed to "<path>.1", replacing an earlier one, and a new file is started.
class LogFile
{
public:
    static constexpr std::uintmax_t DefaultMaxBytes = 10ULL * 1024 * 1024;

    explicit LogFile(std::filesystem::path path, std::uintmax_t maxBytes = DefaultMaxBytes);

    // Returns false, with lastError() set, when the file cannot be written.
    bool write(LogLevel level, std::string_view message);
    // Opens the file, so that an unusable path is reported before the first message.
    bool open();
    const std::string &lastError() const { return m_error; }
    const std::filesystem::path &path() const { return m_path; }

    // The level as written in the file: DEBUG, INFO, WARN, ERROR or FATAL.
    static std::string_view levelName(LogLevel level);

private:
    struct Close
    {
        void operator()(std::FILE *file) const { std::fclose(file); }
    };

    bool rotate();
    bool fail(std::string_view action);

    std::filesystem::path m_path;
    std::uintmax_t m_maxBytes;
    std::uintmax_t m_size = 0;
    std::unique_ptr<std::FILE, Close> m_file;
    std::string m_error;
};

// Sends every message to the file named by NUKLEUS_LOG_FILE, on every platform; the directory is created when
// missing. Does nothing and returns true when the variable is unset or empty. On failure it returns false with
// a message and leaves the messages on stderr.
bool installLogFileFromEnvironment(std::string *error);
// True once messages go to the log file.
bool logFileActive();
// Closes the log file: messages go to stderr again.
void uninstallLogFile();

// A line of the log: in the log file when it is active, otherwise on stderr. Safe from any thread.
void log(LogLevel level, std::string_view message);
inline void logInfo(std::string_view message) { log(LogLevel::Info, message); }
inline void logWarning(std::string_view message) { log(LogLevel::Warning, message); }
inline void logError(std::string_view message) { log(LogLevel::Error, message); }

// A message of the program's own: in the log file when it is active, otherwise on stdout (information) or
// stderr (anything else).
void report(LogLevel level, std::string_view message);
} // namespace nukleus
