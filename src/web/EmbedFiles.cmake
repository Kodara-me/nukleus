# Writes the interface's files as C++ arrays: cmake -DSOURCE_DIR=... -DOUTPUT=... -P EmbedFiles.cmake
set(arrays "")
foreach(entry "index.html:Index" "app.css:Style" "app.js:Script")
    string(REPLACE ":" ";" entry "${entry}")
    list(GET entry 0 file)
    list(GET entry 1 name)
    file(READ "${SOURCE_DIR}/${file}" bytes HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${bytes}")
    string(REGEX REPLACE "((0x[0-9a-f][0-9a-f],)(0x[0-9a-f][0-9a-f],)(0x[0-9a-f][0-9a-f],)(0x[0-9a-f][0-9a-f],))" "\\1\n" bytes "${bytes}")
    string(APPEND arrays "constexpr unsigned char ${name}[] = {\n${bytes}};\n")
endforeach()
file(WRITE "${OUTPUT}" "// Generated from src/web/ui by EmbedFiles.cmake.
#include \"StaticFiles.h\"

#include <map>

namespace nukleus::web
{
namespace
{
${arrays}
template<std::size_t Size>
std::string_view text(const unsigned char (&bytes)[Size])
{
    return {reinterpret_cast<const char *>(bytes), Size};
}
} // namespace

const StaticFile *staticFile(std::string_view path)
{
    static const std::map<std::string_view, StaticFile> files{
        {\"/\", {text(Index), \"text/html; charset=utf-8\"}},
        {\"/index.html\", {text(Index), \"text/html; charset=utf-8\"}},
        {\"/app.css\", {text(Style), \"text/css; charset=utf-8\"}},
        {\"/app.js\", {text(Script), \"text/javascript; charset=utf-8\"}}};
    const auto found = files.find(path);
    return found == files.end() ? nullptr : &found->second;
}
} // namespace nukleus::web
")
