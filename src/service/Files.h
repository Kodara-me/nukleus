#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

// File access with UTF-8 names and no exceptions: a failure is a false or empty result.
namespace nukleus::files
{
using Path = std::filesystem::path;

Path fromUtf8(std::string_view name);
// With forward slashes on every platform.
std::string toUtf8(const Path &path);
Path absolute(const Path &path);

// The part after the last dot, lower case: "gguf" for "model.Q8.GGUF".
std::string suffix(std::string_view fileName);
// The name up to its last dot: "model.Q8" for "model.Q8.gguf".
std::string baseName(std::string_view fileName);

bool exists(const Path &path);
bool isFile(const Path &path);
bool isReadableFile(const Path &path);
bool makeDirectories(const Path &path);
bool remove(const Path &path);
bool removeTree(const Path &path);

std::optional<std::string> read(const Path &path);
bool write(const Path &path, std::string_view bytes);
// Replaces the file in one step: readers see the earlier content or the new one, never a part of it.
bool writeAtomically(const Path &path, std::string_view bytes);
// Publishes source under a second name without copying it. Never replaces an existing file.
bool hardLinkNoReplace(const Path &source, const Path &destination, bool *alreadyExists);

// The executable name stands for: itself when absolute, otherwise the first match on PATH. Empty when none.
Path findExecutable(std::string_view name);

// Lower-case hexadecimal digits from the system's random source.
std::string randomHex(std::size_t digits);

// A private directory under the system's temporary directory, removed with its content.
class TemporaryDirectory
{
public:
    TemporaryDirectory();
    ~TemporaryDirectory();
    TemporaryDirectory(const TemporaryDirectory &) = delete;
    TemporaryDirectory &operator=(const TemporaryDirectory &) = delete;

    bool isValid() const { return !m_path.empty(); }
    const Path &path() const { return m_path; }
    Path file(std::string_view name) const { return m_path / fromUtf8(name); }

private:
    Path m_path;
};
} // namespace nukleus::files

namespace nukleus
{
// An environment variable, or the fallback when it is not set.
std::string environmentValue(const char *name, std::string_view fallback = {});
} // namespace nukleus
