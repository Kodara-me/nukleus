#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

// Reads the text external tools print.
namespace nukleus
{
// The first "n/N" of a line, as separate words: completed steps and total.
std::optional<std::pair<int, int>> findStepCounter(std::string_view line);
// The same in a line that has not ended yet: only a counter followed by " -" is complete.
std::optional<std::pair<int, int>> findCompleteStepCounter(std::string_view text);
// The number of frames in sd-cli's "generate_video WxHxT" line.
std::optional<int> findVideoFrames(std::string_view text);
// sd-cli's "decoding 1 latents" line.
bool mentionsLatentDecoding(std::string_view line);
// tqdm's bar of the trainer's steps: "steps:   8%|▊         | 120/1500 [01:23<15:00, ...".
std::optional<int> findTrainingStep(std::string_view line);

// Splits the output of a tool into lines. A carriage return ends a line too: progress bars are redrawn in place.
class LineReader
{
public:
    // Calls line for each complete, nonempty line, then partial with the text that has not ended yet, if any.
    void append(std::string_view bytes, const std::function<void(const std::string &)> &line,
                const std::function<void(const std::string &)> &partial);
    // The text that never ended.
    std::string takeRest() { return std::exchange(m_pending, {}); }
    void clear() { m_pending.clear(); }

private:
    std::string m_pending;
};
} // namespace nukleus
