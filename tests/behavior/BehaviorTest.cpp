#include "Scene.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>

using namespace nukleus;
using namespace nukleus::test;

namespace
{
// The daemons mostly wait: more of them than there are processors would only make the timeouts tight.
constexpr unsigned MaximumParallelScenes = 8;

std::string readable(const Json &transcript)
{
    std::string text = "[\n";
    for (std::size_t i = 0; i < transcript.size(); ++i) text += json::dump(transcript[i]) + (i + 1 < transcript.size() ? ",\n" : "\n");
    return text + "]\n";
}

// The first steps that differ, or an empty text.
std::string difference(const Json &expected, const Json &actual)
{
    std::string text;
    int shown = 0;
    for (std::size_t i = 0; i < std::max(expected.size(), actual.size()) && shown < 6; ++i) {
        const auto was = i < expected.size() ? json::dump(expected[i]) : "nothing";
        const auto is = i < actual.size() ? json::dump(actual[i]) : "nothing";
        if (was == is) continue;
        ++shown;
        std::size_t at = 0;
        while (at < std::min(was.size(), is.size()) && was[at] == is[at]) ++at;
        const auto from = at > 160 ? at - 160 : 0;
        text += "  step " + std::to_string(i) + "\n    0.6.0: " + was.substr(from, 420) + "\n    now:   " + is.substr(from, 420) + "\n";
    }
    return text;
}
} // namespace

// nukleus-behavior-test [--record DIRECTORY] [scenario...]
int main(int argc, char *argv[])
{
    std::vector<std::string> names(argv + 1, argv + argc);
    const bool record = names.size() >= 2 && names[0] == "--record";
    const auto directory = files::fromUtf8(record ? names[1] : NUKLEUS_PROTOCOL_RECORDS);
    if (record) names.erase(names.begin(), names.begin() + 2);
    std::vector<Scenario> selected;
    for (const auto &scenario : scenarios())
        if (names.empty() || std::ranges::find(names, scenario.name) != names.end()) selected.push_back(scenario);
    if (selected.empty()) { std::puts("no such scenario"); return 2; }

    std::atomic<std::size_t> next = 0;
    std::atomic<int> failures = 0;
    std::mutex output;
    const auto work = [&] {
        for (std::size_t index; (index = next++) < selected.size();) {
            const auto &scenario = selected[index];
            const auto path = directory / (scenario.name + ".json");
            const auto started = std::chrono::steady_clock::now();
            std::string failure;
            Json transcript;
            try {
                Scene scene(scenario.tools);
                try {
                    scenario.play(scene);
                } catch (const std::exception &error) {
                    failure = std::string("  ") + error.what() + "\n  log:\n" + scene.daemon.log();
                }
                transcript = scene.transcript();
                if (!record) failure += scene.broken();
                if (!scene.daemon.stop()) failure += "  the daemon did not stop\n";
                failure += scene.daemon.sanitizerReports();
            } catch (const std::exception &error) {
                failure = std::string("  ") + error.what();
            }
            if (record) files::write(path, readable(transcript));
            else if (const auto expected = json::parse(files::read(path).value_or(""))) failure += difference(*expected, transcript);
            else failure += "  no transcript of 0.6.0 in " + files::toUtf8(path);
            const auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started);
            const std::lock_guard lock(output);
            std::printf("%s %s (%lld ms)\n%s", failure.empty() ? "PASS" : "FAIL", scenario.name.c_str(),
                        static_cast<long long>(duration.count()), failure.c_str());
            std::fflush(stdout);
            if (!failure.empty()) ++failures;
        }
    };
    std::vector<std::thread> workers;
    for (unsigned i = 0; i < std::clamp(std::thread::hardware_concurrency(), 1U, MaximumParallelScenes); ++i) workers.emplace_back(work);
    for (auto &worker : workers) worker.join();
    std::printf("%zu scenarios, %d failed\n", selected.size(), failures.load());
    return failures ? 1 : 0;
}
