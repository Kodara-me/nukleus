#include "Check.h"

#include "ChildProcess.h"
#include "CommandLine.h"
#include "Files.h"
#include "Log.h"
#include "ModelCatalog.h"

#include <nukleus/protocol/ModelRouting.h>
#include <nukleus/protocol/Text.h>

using namespace nukleus;

namespace
{
CommandLine sampleOptions()
{
    CommandLine options("Sample");
    options.addOption("port", "Port.", "port", "1");
    options.addOption("yes", "Confirm.");
    return options;
}

// Writes messages of about a kilobyte until the file is renamed and a new one started.
bool writeUntilRotated(LogFile &log, const std::string &tag)
{
    for (int i = 0; i < 20000; ++i) {
        std::error_code error;
        const auto before = std::filesystem::file_size(log.path(), error);
        if (!log.write(LogLevel::Info, tag + std::string(1000, 'x'))) return false;
        if (!error && std::filesystem::file_size(log.path(), error) < before) return true;
    }
    return false;
}
} // namespace

TEST(command_line_reads_values_and_flags)
{
    auto options = sampleOptions();
    CHECK_EQUAL(options.value("port"), "1");
    CHECK(options.parse({"list", "--port", "2", "--yes", "--port=3", "--", "--yes"}));
    CHECK_EQUAL(options.value("port"), "3");
    CHECK(options.isSet("yes"));
    CHECK(options.positional() == (std::vector<std::string>{"list", "--yes"}));
}

TEST(command_line_names_the_mistake)
{
    const auto error = [](const std::vector<std::string> &arguments) {
        auto options = sampleOptions();
        return options.parse(arguments) ? std::string() : options.errorText();
    };
    CHECK_EQUAL(error({"--prt", "2"}), "Unknown option 'prt'.");
    CHECK_EQUAL(error({"-p"}), "Unknown option 'p'.");
    CHECK_EQUAL(error({"--port"}), "Missing value after '--port'.");
    CHECK_EQUAL(error({"--yes=1"}), "Unexpected value after '--yes'.");
}

TEST(hard_links_never_replace_a_file)
{
    const files::TemporaryDirectory directory;
    CHECK(files::write(directory.file("staged.part"), "staged"));
    CHECK(files::write(directory.file("taken.gguf"), "installed"));
    bool taken = true;
    CHECK(files::hardLinkNoReplace(directory.file("staged.part"), directory.file("model.gguf"), &taken) && !taken);
    CHECK(files::read(directory.file("model.gguf")) == "staged");
    CHECK(!files::hardLinkNoReplace(directory.file("staged.part"), directory.file("taken.gguf"), &taken) && taken);
    CHECK(files::read(directory.file("taken.gguf")) == "installed");
    CHECK(!files::hardLinkNoReplace(directory.file("missing.part"), directory.file("other.gguf"), &taken) && !taken);
}

TEST(log_lines_have_a_time_and_a_level)
{
    const files::TemporaryDirectory directory;
    LogFile log(directory.file("nukleusd.log"));
    CHECK(log.write(LogLevel::Info, "listening"));
    CHECK(log.write(LogLevel::Warning, "Command:\nsd-cli --steps 20"));
    CHECK(log.write(LogLevel::Error, "could not listen"));
    const auto lines = text::split(files::read(log.path()).value_or(""), '\n');
    CHECK_EQUAL(lines.size(), 5U);
    // 2026-01-31T12:00:00.000 INFO listening
    CHECK(lines[0].size() > 24 && lines[0][10] == 'T' && lines[0][19] == '.' && lines[0].substr(23) == " INFO listening");
    CHECK(lines[1].ends_with(" WARN Command:") && lines[2] == "sd-cli --steps 20");
    CHECK(lines[3].ends_with(" ERROR could not listen"));
}

TEST(log_file_keeps_one_earlier_file)
{
    const files::TemporaryDirectory directory;
    const auto path = directory.file("nukleusd.log");
    LogFile log(path);
    CHECK(writeUntilRotated(log, "first "));
    CHECK(writeUntilRotated(log, "second "));
    const auto earlier = files::read(directory.file("nukleusd.log.1")).value_or("");
    CHECK(earlier.size() > LogFile::DefaultMaxBytes);
    CHECK(earlier.find(" INFO second ") != std::string::npos && earlier.find("first ") == std::string::npos);
    CHECK(files::read(path) == "");
    CHECK(!files::exists(directory.file("nukleusd.log.2")));
}

TEST(log_file_that_cannot_be_written_is_reported)
{
    const files::TemporaryDirectory directory;
    CHECK(files::makeDirectories(directory.file("nukleusd.log")));
    LogFile log(directory.file("nukleusd.log"));
    CHECK(!log.write(LogLevel::Info, "lost"));
    CHECK(!log.lastError().empty());
}

TEST(routing_labels_follow_the_language)
{
    const auto routing = starterModelRouting();
    CHECK_EQUAL(routing.presets.at(0).name, "Photorealism");
    CHECK_EQUAL(routing.presets.at(0).nameFr, "Photoréalisme");
}

int main() { return nukleus::test::runUnitTests(); }
