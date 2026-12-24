// Stand-in for sd-cli, llama-completion and ffmpeg: it plays the tool its file name says. A test copies this
// executable under those names and tells it what to do in the directory NUKLEUS_FAKE_DIR:
//
//   <tool>.help   what --help prints (or -version, which prints nothing by default)
//   <tool>.json   what a run does, every member optional:
//     "print":  [text, ...]   chunks written to the standard output, flushed one by one
//     "error":  [text, ...]   the same for the error output, before the chunks of "print"
//     "exit":   N             exit code
//     "output": "none", "empty", "directory", or the bytes to write; by default, bytes of the type the output file's
//                             extension names
//     "child":  true          starts a child that records its process ID in <tool>.child and keeps running
//     "hold":   true          once everything is printed, waits until <tool>.release exists
//     "stubborn": true        ignores the polite stop request
//
// Every run appends its arguments to <tool>.calls, one JSON object per line, with the content of the small files
// they name. <tool>.pid holds the process ID of the last run.
#include "Files.h"

#include <nukleus/protocol/Json.h>
#include <nukleus/protocol/Text.h>

#include <chrono>
#include <csignal>
#include <cstdio>
#include <fstream>
#include <thread>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

using namespace nukleus;

namespace
{
constexpr std::size_t MaximumRecordedBytes = 4096;

int processId()
{
#ifdef _WIN32
    return _getpid();
#else
    return static_cast<int>(getpid());
#endif
}

void print(std::FILE *stream, const Json &chunks)
{
    for (const auto &chunk : json::array(chunks)) {
        const auto text = json::toString(chunk);
        std::fwrite(text.data(), 1, text.size(), stream);
        std::fflush(stream);
        // Long enough for the daemon to read each chunk on its own.
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
}

// The first bytes of a file of that type, enough for whoever checks its signature.
std::string sampleFor(const std::string &path)
{
    using namespace std::string_literals;
    const auto type = files::suffix(path);
    if (type == "webm") return "\x1a\x45\xdf\xa3 fake video"s;
    if (type == "avi") return "RIFF\0\0\0\0AVI fake video"s;
    if (type == "webp") return "RIFF\0\0\0\0WEBPfake video"s;
    if (type == "mp4") return "\0\0\0\x18"s "ftypmp42 fake video"s;
    return "\x89PNG\r\n\x1a\n fake image"s;
}

std::string outputPath(const std::string &tool, const std::vector<std::string> &arguments)
{
    if (tool == "ffmpeg") return arguments.empty() ? std::string() : arguments.back();
    for (std::size_t i = 0; i + 1 < arguments.size(); ++i)
        if (arguments[i] == "--output" || arguments[i] == "-o") return arguments[i + 1];
    return {};
}

void recordCall(const files::Path &path, const std::vector<std::string> &arguments)
{
    Json read = Json::object();
    for (const auto &argument : arguments)
        if (const auto file = files::fromUtf8(argument); file.is_absolute() && files::isFile(file))
            if (const auto bytes = files::read(file); bytes && bytes->size() <= MaximumRecordedBytes) read[argument] = *bytes;
    std::ofstream calls(path, std::ios::binary | std::ios::app);
    calls << json::dump({{"arguments", arguments}, {"files", read}}) << '\n';
}
} // namespace

int main(int argc, char *argv[])
{
    const std::vector<std::string> arguments(argv + 1, argv + argc);
    const auto tool = files::toUtf8(files::fromUtf8(argv[0]).stem());
    const auto directory = files::fromUtf8(environmentValue("NUKLEUS_FAKE_DIR"));
    const auto file = [&](const char *extension) { return directory / (tool + extension); };
    if (arguments == std::vector<std::string>{"--stay"}) {
        files::write(file(".child"), std::to_string(processId()));
        std::this_thread::sleep_for(std::chrono::minutes(2));
        return 0;
    }
    const auto plan = json::parse(files::read(file(".json")).value_or("{}")).value_or(Json::object());
    if (!arguments.empty() && (arguments[0] == "--help" || arguments[0] == "-version")) {
        std::fputs(files::read(file(".help")).value_or("").c_str(), stdout);
        return json::toInt(json::member(plan, "versionExit"));
    }
    if (json::toBool(json::member(plan, "stubborn"))) std::signal(SIGTERM, SIG_IGN);
    files::write(file(".pid"), std::to_string(processId()));
    recordCall(file(".calls"), arguments);
#ifndef _WIN32
    if (json::toBool(json::member(plan, "child")) && fork() == 0) {
        execl(argv[0], argv[0], "--stay", nullptr);
        _exit(127);
    }
#endif
    print(stderr, json::member(plan, "error"));
    print(stdout, json::member(plan, "print"));
    while (json::toBool(json::member(plan, "hold")) && !files::exists(file(".release")))
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const auto output = outputPath(tool, arguments);
    const auto content = json::toString(json::member(plan, "output"), "sample");
    if (output.empty() || content == "none") {}
    else if (content == "directory") files::makeDirectories(files::fromUtf8(output));
    else files::write(files::fromUtf8(output), content == "sample" ? sampleFor(output) : content == "empty" ? "" : content);
    return json::toInt(json::member(plan, "exit"));
}
