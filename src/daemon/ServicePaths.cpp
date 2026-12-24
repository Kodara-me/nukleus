#include "ServicePaths.h"

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#endif

namespace nukleus::paths
{
namespace fs = std::filesystem;

namespace
{
// Where applications keep the user's data.
files::Path userData()
{
#ifdef _WIN32
    PWSTR folder = nullptr;
    files::Path path;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &folder))) path = folder;
    CoTaskMemFree(folder);
    return path;
#else
    // The XDG specification ignores a relative path.
    if (const auto data = files::fromUtf8(environmentValue("XDG_DATA_HOME")); data.is_absolute()) return data;
    const auto home = files::fromUtf8(environmentValue("HOME"));
    return home.empty() ? files::Path() : home / ".local/share";
#endif
}

files::Path under(const files::Path &root, const char *name) { return root.empty() ? root : root / name; }

bool fail(std::string *error, std::string message)
{
    if (error) *error = std::move(message);
    return false;
}

// Moves a directory of an earlier version to its current place; true when there is none.
bool migrate(const files::Path &legacy, const files::Path &current, std::string *error)
{
    if (!files::exists(legacy)) return true;
    const auto from = files::toUtf8(legacy);
    const auto to = files::toUtf8(current);
    if (files::exists(current))
        return fail(error, "Both " + from + " and " + to + " exist; move them manually before starting Nukleus");
    std::error_code failure;
    if (files::makeDirectories(current.parent_path())) fs::rename(legacy, current, failure);
    return (!failure && files::exists(current)) || fail(error, "Could not migrate " + from + " to " + to);
}
} // namespace

files::Path dataRoot() { return under(userData(), "nukleus"); }
files::Path training() { return under(dataRoot(), "training"); }
files::Path trainerCache() { return under(dataRoot(), "trainer-cache"); }
files::Path models() { return under(dataRoot(), "models"); }

bool emptyTraining(std::string *error)
{
    const auto folder = training();
    if (folder.empty() || !files::exists(folder)) return true;
    bool emptied = true;
    std::error_code failure;
    for (auto entry = fs::directory_iterator(folder, failure); !failure && entry != fs::directory_iterator(); entry.increment(failure))
        if (!files::removeTree(entry->path())) emptied = fail(error, "Could not remove " + files::toUtf8(entry->path()));
    return !failure ? emptied : fail(error, "Could not read " + files::toUtf8(folder));
}

bool ensureModelDirectories(std::string *error)
{
    const auto data = userData();
    if (data.empty()) return fail(error, "Service data directory is unavailable");
    if (!migrate(data / "kira-service", dataRoot(), error) || !migrate(data / "kira-canvas/models", models(), error)) return false;
    for (const auto &path : {dataRoot(), models(), models() / "upscale", models() / "llm", models() / "companion"})
        if (!files::makeDirectories(path)) return fail(error, "Could not create " + files::toUtf8(path));
    return true;
}
} // namespace nukleus::paths
