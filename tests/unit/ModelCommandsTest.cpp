#include "Check.h"
#include "ModelCommands.h"
#include "TestDaemon.h"

#include <nukleus/protocol/Text.h>

#include <sstream>

// The commands of nukleusctl (R8) against a real nukleusd with fake tools.
using namespace nukleus;
using namespace nukleus::test;

namespace
{
struct Outcome
{
    int exitCode;
    std::string output;
    std::string errors;
};

Outcome runCommand(std::uint16_t port, const std::vector<std::string> &arguments, const std::string &answer = {}, bool interactive = false)
{
    auto options = cli::commandLine();
    if (!options.parse(arguments)) return {-1, {}, options.errorText()};
    std::istringstream input(answer);
    std::ostringstream output, errors;
    const int code = cli::run(options, port, {input, output, errors, interactive});
    return {code, output.str(), errors.str()};
}

bool contains(const std::string &text, std::string_view part) { return text.find(part) != std::string::npos; }
} // namespace

TEST(misuse_is_refused_before_any_connection)
{
    const std::string url = "https://example.test/model.gguf";
    const std::vector<std::vector<std::string>> refused{
        {"bogus"}, {"list", "extra"}, {"add"}, {"add", url}, {"add", url, "--category", "upscaler"},
        {"add", url, "--category", "upscaler", "--display-name", " "}, {"attach"}, {"attach", "upscaler:x"}, {"delete"},
        {"delete", "upscaler:x"}, {"attach", "animation:wan.gguf"}, {"attach", "animation:wan.gguf", "--vae", url},
        {"attach", "image-generation:x", "--high-noise", url}, {"attach", "image-generation:x", "--model-type", "other"},
        {"add", url, "--category", "animation", "--display-name", "Wan", "--vae-model", "companion:vae"},
        {"add", url, "--category", "llm-chat", "--display-name", "Chat", "--mmproj", url}};
    for (const auto &arguments : refused) {
        const auto outcome = runCommand(1, arguments);
        CHECK_EQUAL(text::join(arguments, " ") + " " + std::to_string(outcome.exitCode), text::join(arguments, " ") + " 2");
        CHECK(!outcome.errors.empty() && outcome.output.empty());
    }
}

TEST(unavailable_service_is_a_failure)
{
    const auto outcome = runCommand(freePort(), {"list"});
    CHECK_EQUAL(outcome.exitCode, 1);
    CHECK(contains(outcome.errors, "Could not connect to Nukleus"));
}

TEST(models_are_added_listed_changed_and_deleted)
{
    const HttpFixture http;
    TestDaemon daemon;
    daemon.start();
    const auto run = [&](const std::vector<std::string> &arguments) { return runCommand(daemon.port(), arguments); };
    CHECK(contains(run({"list"}).output, "upscaler          (none)"));
    CHECK(run({"add", http.url("vae.safetensors"), "--category", "companion", "--display-name", "VAE"}).output.ends_with("\nInstalled vae.safetensors\n"));
    CHECK_EQUAL(run({"add", http.url("t5.gguf"), "--category", "companion", "--companion-type", "t5xxl", "--display-name", "T5"}).exitCode, 0);
    CHECK_EQUAL(run({"add", http.url("other.safetensors"), "--category", "companion", "--display-name", "Other"}).exitCode, 0);
    CHECK_EQUAL(run({"add", http.url("wan.gguf"), "--category", "animation", "--display-name", "Wan", "--vae-model", "companion:vae.safetensors",
                     "--text-encoder-model", "companion:t5.gguf"}).exitCode, 0);
    // Changing one shared companion keeps the other.
    CHECK(run({"attach", "animation:wan.gguf", "--vae-model", "companion:other.safetensors"}).output.ends_with("\nUpdated animation:wan.gguf\n"));
    CHECK_EQUAL(run({"delete", "companion:vae.safetensors", "--yes"}).exitCode, 0);
    CHECK_EQUAL(run({"delete", "companion:t5.gguf", "--yes"}).exitCode, 1);
    CHECK_EQUAL(run({"attach", "animation:missing.gguf", "--vae-model", "companion:t5.gguf"}).errors, "The requested model is not installed.\n");
    CHECK_EQUAL(run({"add", http.url("missing"), "--category", "upscaler", "--display-name", "None"}).exitCode, 1);
    CHECK(contains(run({"list"}).output, "animation:wan.gguf"));
}

TEST(local_files_are_handed_to_the_daemon)
{
    TestDaemon daemon;
    daemon.start();
    const std::string content(3'000'000, 'w');
    const auto file = daemon.root() / files::fromUtf8("été 100%.gguf");
    CHECK(files::write(file, content));
    const auto url = "file://" + files::toUtf8(daemon.root()) + "/été 100%25.gguf";
    CHECK_EQUAL(runCommand(daemon.port(), {"add", url, "--category", "llm-chat", "--display-name", "Local"}).exitCode, 0);
    CHECK(files::read(daemon.models() / "llm" / file.filename()) == content);
    CHECK_EQUAL(runCommand(daemon.port(), {"add", url + "x", "--category", "llm-chat", "--display-name", "Local"}).errors, "Could not start model installation.\n");
}

TEST(deletion_asks_first)
{
    TestDaemon daemon;
    daemon.addModel("upscale/x4.gguf");
    daemon.start();
    CHECK_EQUAL(runCommand(daemon.port(), {"delete", "upscaler:x4.gguf"}, "n\n", true).exitCode, 0);
    CHECK(files::exists(daemon.models() / "upscale/x4.gguf"));
    const auto outcome = runCommand(daemon.port(), {"delete", "upscaler:x4.gguf"}, "YES\n", true);
    CHECK_EQUAL(outcome.exitCode, 0);
    CHECK_EQUAL(outcome.output, "Delete upscaler:x4.gguf? This cannot be undone. [y/N] ");
    CHECK(!files::exists(daemon.models() / "upscale/x4.gguf"));
}

int main() { return runUnitTests(); }
