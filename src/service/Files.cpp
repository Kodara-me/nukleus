#include "Files.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <random>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace nukleus::files
{
namespace fs = std::filesystem;

namespace
{
struct CloseFile
{
    void operator()(std::FILE *file) const { std::fclose(file); }
};
using File = std::unique_ptr<std::FILE, CloseFile>;

enum class Mode { Read, Truncate, CreateNew };

File open(const Path &path, Mode mode)
{
#ifdef _WIN32
    return File(_wfopen(path.c_str(), mode == Mode::Read ? L"rb" : mode == Mode::Truncate ? L"wb" : L"wbx"));
#else
    const int flags = mode == Mode::Read ? O_RDONLY : O_WRONLY | O_CREAT | (mode == Mode::Truncate ? O_TRUNC : O_EXCL);
    const int descriptor = ::open(path.c_str(), flags | O_CLOEXEC, 0666);
    if (descriptor < 0) return {};
    File file(::fdopen(descriptor, mode == Mode::Read ? "rb" : "wb"));
    if (!file) ::close(descriptor);
    return file;
#endif
}

bool writeAll(std::FILE *file, std::string_view bytes)
{
    return std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size() && std::fflush(file) == 0;
}

bool flushToDisk(std::FILE *file)
{
#ifdef _WIN32
    return ::_commit(::_fileno(file)) == 0;
#else
    // A file system without synchronization is not a failure.
    return ::fsync(::fileno(file)) == 0 || errno == EINVAL || errno == ENOTSUP;
#endif
}

bool replace(const Path &source, const Path &destination)
{
#ifdef _WIN32
    return ::MoveFileExW(source.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    return std::rename(source.c_str(), destination.c_str()) == 0;
#endif
}

bool isExecutable(const Path &path)
{
    if (!isFile(path)) return false;
#ifdef _WIN32
    return true;
#else
    return ::access(path.c_str(), X_OK) == 0;
#endif
}

// The names to look for: on Windows, an executable may be named without its extension.
std::vector<Path> executableNames(const Path &name)
{
#ifdef _WIN32
    if (name.has_extension()) return {name};
    std::vector<Path> names;
    for (const auto *extension : {L".exe", L".com", L".bat", L".cmd"}) names.push_back(Path(name) += extension);
    return names;
#else
    return {name};
#endif
}
} // namespace

Path fromUtf8(std::string_view name) { return Path(std::u8string(name.begin(), name.end())); }

std::string toUtf8(const Path &path)
{
    const auto text = path.generic_u8string();
    return {text.begin(), text.end()};
}

Path absolute(const Path &path)
{
    std::error_code error;
    auto result = fs::absolute(path, error).lexically_normal();
    // "/a/b/" and "/a/b" name the same directory: keep the second form.
    if (!result.has_filename() && result.has_relative_path()) result = result.parent_path();
    return error ? path : result;
}

std::string suffix(std::string_view fileName)
{
    const auto dot = fileName.rfind('.');
    if (dot == std::string_view::npos) return {};
    std::string result(fileName.substr(dot + 1));
    std::ranges::transform(result, result.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? char(c + ('a' - 'A')) : c; });
    return result;
}

std::string baseName(std::string_view fileName) { return std::string(fileName.substr(0, fileName.rfind('.'))); }

bool exists(const Path &path)
{
    std::error_code error;
    return fs::exists(path, error);
}

bool isFile(const Path &path)
{
    std::error_code error;
    return fs::is_regular_file(path, error);
}

bool isReadableFile(const Path &path) { return isFile(path) && open(path, Mode::Read) != nullptr; }

bool makeDirectories(const Path &path)
{
    std::error_code error;
    fs::create_directories(path, error);
    return !path.empty() && fs::is_directory(path, error);
}

bool remove(const Path &path)
{
    std::error_code error;
    return fs::remove(path, error);
}

bool removeTree(const Path &path)
{
    std::error_code error;
    fs::remove_all(path, error);
    return !error;
}

std::optional<std::string> read(const Path &path)
{
    if (!isFile(path)) return std::nullopt;
    const auto file = open(path, Mode::Read);
    if (!file) return std::nullopt;
    std::string bytes;
    std::error_code error;
    const auto size = fs::file_size(path, error);
    if (!error) bytes.reserve(static_cast<std::size_t>(size));
    char buffer[65536];
    while (const auto count = std::fread(buffer, 1, sizeof(buffer), file.get())) bytes.append(buffer, count);
    if (std::ferror(file.get())) return std::nullopt;
    return bytes;
}

bool write(const Path &path, std::string_view bytes)
{
    const auto file = open(path, Mode::Truncate);
    return file && writeAll(file.get(), bytes);
}

bool writeAtomically(const Path &path, std::string_view bytes)
{
    std::error_code error;
    // A link keeps pointing to the file it names.
    const auto target = fs::is_symlink(path, error) ? fs::weakly_canonical(path, error) : path;
    const bool replacing = files::exists(target);
#ifndef _WIN32
    if (replacing && ::access(target.c_str(), W_OK) != 0) return false;
#endif
    auto temporary = target;
    temporary += "." + randomHex(12);
    auto file = open(temporary, Mode::CreateNew);
    if (!file) return false;
    bool written = writeAll(file.get(), bytes) && flushToDisk(file.get());
    file.reset();
    if (written && replacing) {
        const auto permissions = fs::status(target, error).permissions();
        if (!error) fs::permissions(temporary, permissions, error);
    }
    written = written && replace(temporary, target);
    if (!written) files::remove(temporary);
    return written;
}

bool hardLinkNoReplace(const Path &source, const Path &destination, bool *alreadyExists)
{
    *alreadyExists = false;
#ifdef _WIN32
    if (::CreateHardLinkW(destination.c_str(), source.c_str(), nullptr)) return true;
    const DWORD code = ::GetLastError();
    *alreadyExists = code == ERROR_ALREADY_EXISTS || code == ERROR_FILE_EXISTS;
#else
    if (::link(source.c_str(), destination.c_str()) == 0) return true;
    *alreadyExists = errno == EEXIST;
#endif
    return false;
}

Path findExecutable(std::string_view name)
{
    if (name.empty()) return {};
    const auto names = executableNames(fromUtf8(name));
    if (names.front().is_absolute()) {
        const auto found = std::ranges::find_if(names, isExecutable);
        return found == names.end() ? Path() : *found;
    }
#ifdef _WIN32
    constexpr char Separator = ';';
#else
    constexpr char Separator = ':';
#endif
    const auto searched = environmentValue("PATH");
    std::string_view rest = searched;
    while (!rest.empty()) {
        const auto end = rest.find(Separator);
        const auto directory = rest.substr(0, end);
        if (!directory.empty())
            for (const auto &candidate : names)
                if (const auto path = files::absolute(fromUtf8(directory) / candidate); isExecutable(path)) return path;
        if (end == std::string_view::npos) break;
        rest.remove_prefix(end + 1);
    }
    return {};
}

std::string randomHex(std::size_t digits)
{
    static constexpr char Digits[] = "0123456789abcdef";
    std::random_device source;
    std::string result;
    result.reserve(digits + 8);
    while (result.size() < digits)
        for (auto value = source(), i = 0U; i < 8; ++i, value >>= 4) result += Digits[value & 0xF];
    result.resize(digits);
    return result;
}

TemporaryDirectory::TemporaryDirectory()
{
    std::error_code error;
    const auto parent = fs::temp_directory_path(error);
    if (error) return;
    for (int attempt = 0; attempt < 16; ++attempt) {
        const auto candidate = parent / ("nukleus-" + randomHex(12));
#ifdef _WIN32
        if (!fs::create_directory(candidate, error)) continue;
#else
        // Private from its creation, whatever the process's file mode mask.
        if (::mkdir(candidate.c_str(), 0700) != 0) continue;
#endif
        m_path = candidate;
        return;
    }
}

TemporaryDirectory::~TemporaryDirectory()
{
    if (isValid()) removeTree(m_path);
}
} // namespace nukleus::files

namespace nukleus
{
std::string environmentValue(const char *name, std::string_view fallback)
{
#ifdef _WIN32
    const auto *value = ::_wgetenv(files::fromUtf8(name).c_str());
    if (!value) return std::string(fallback);
    const auto text = files::Path(value).u8string();
    return {text.begin(), text.end()};
#else
    const char *value = std::getenv(name);
    return value ? value : std::string(fallback);
#endif
}
} // namespace nukleus
