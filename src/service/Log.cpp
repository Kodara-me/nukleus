#include "Log.h"

#include "Files.h"

#include <cerrno>
#include <chrono>
#include <ctime>
#include <mutex>
#include <system_error>

namespace nukleus
{
namespace
{
std::mutex logMutex;
std::unique_ptr<LogFile> activeFile;

std::string timestamp()
{
    const auto now = std::chrono::system_clock::now();
    const auto seconds = std::chrono::system_clock::to_time_t(now);
    const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &seconds);
#else
    localtime_r(&seconds, &local);
#endif
    char date[32];
    std::strftime(date, sizeof(date), "%Y-%m-%dT%H:%M:%S", &local);
    char text[48];
    std::snprintf(text, sizeof(text), "%s.%03d", date, static_cast<int>(milliseconds));
    return text;
}

void writeLine(std::FILE *stream, std::string_view message)
{
    std::fprintf(stream, "%.*s\n", static_cast<int>(message.size()), message.data());
    std::fflush(stream);
}
} // namespace

LogFile::LogFile(std::filesystem::path path, std::uintmax_t maxBytes) : m_path(std::move(path)), m_maxBytes(maxBytes) {}

std::string_view LogFile::levelName(LogLevel level)
{
    switch (level) {
    case LogLevel::Debug: return "DEBUG";
    case LogLevel::Info: return "INFO";
    case LogLevel::Warning: return "WARN";
    case LogLevel::Error: return "ERROR";
    case LogLevel::Fatal: return "FATAL";
    }
    return "INFO";
}

bool LogFile::fail(std::string_view action)
{
    m_error = std::string(action) + ": " + std::generic_category().message(errno);
    return false;
}

bool LogFile::open()
{
    if (m_file) return true;
    // In binary mode: the lines end with a plain newline on every platform.
#ifdef _WIN32
    m_file.reset(_wfopen(m_path.c_str(), L"ab"));
#else
    m_file.reset(std::fopen(m_path.c_str(), "abe"));
#endif
    if (!m_file) return fail("could not open the file");
    std::error_code error;
    m_size = std::filesystem::file_size(m_path, error);
    if (error) m_size = 0;
    return true;
}

bool LogFile::rotate()
{
    m_file.reset();
    auto previous = m_path;
    previous += ".1";
    std::error_code error;
    std::filesystem::rename(m_path, previous, error);
    if (error) {
        m_error = "could not rename " + files::toUtf8(m_path) + ": " + error.message();
        return false;
    }
    return open();
}

bool LogFile::write(LogLevel level, std::string_view message)
{
    if (!open()) return false;
    std::string line = timestamp();
    line.append(" ").append(levelName(level)).append(" ").append(message).append("\n");
    if (std::fwrite(line.data(), 1, line.size(), m_file.get()) != line.size() || std::fflush(m_file.get()) != 0)
        return fail("could not write to the file");
    m_size += line.size();
    return m_size <= m_maxBytes || rotate();
}

bool installLogFileFromEnvironment(std::string *error)
{
    const auto name = environmentValue("NUKLEUS_LOG_FILE");
    if (name.empty()) return true;
    const auto path = files::absolute(files::fromUtf8(name));
    files::makeDirectories(path.parent_path());
    auto file = std::make_unique<LogFile>(path);
    if (!file->open()) {
        if (error) *error = "Could not open the log file " + files::toUtf8(path) + ": " + file->lastError();
        return false;
    }
    const std::lock_guard lock(logMutex);
    activeFile = std::move(file);
    return true;
}

bool logFileActive()
{
    const std::lock_guard lock(logMutex);
    return activeFile != nullptr;
}

void uninstallLogFile()
{
    const std::lock_guard lock(logMutex);
    activeFile.reset();
}

void log(LogLevel level, std::string_view message)
{
    const std::lock_guard lock(logMutex);
    // When the file cannot be written, the message must not be lost.
    if (!activeFile || !activeFile->write(level, message)) writeLine(stderr, message);
}

void report(LogLevel level, std::string_view message)
{
    if (logFileActive()) log(level, message);
    else writeLine(level == LogLevel::Info ? stdout : stderr, message);
}
} // namespace nukleus
