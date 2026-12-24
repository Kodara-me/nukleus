#include "ToolOutput.h"

#include <nukleus/protocol/Text.h>

#include <charconv>

namespace nukleus
{
namespace
{
bool isDigit(char c) { return c >= '0' && c <= '9'; }
bool isWord(char c) { return isDigit(c) || c == '_' || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }

// Reads a text from left to right.
class Scanner
{
public:
    explicit Scanner(std::string_view text) : m_text(text) {}

    void skipSpaces()
    {
        while (!m_text.empty() && (m_text.front() == ' ' || m_text.front() == '\t')) m_text.remove_prefix(1);
    }
    bool take(std::string_view expected)
    {
        if (!m_text.starts_with(expected)) return false;
        m_text.remove_prefix(expected.size());
        return true;
    }
    bool skipPast(char c)
    {
        const auto position = m_text.find(c);
        if (position == std::string_view::npos) return false;
        m_text.remove_prefix(position + 1);
        return true;
    }
    std::optional<int> takeNumber()
    {
        int value = 0;
        if (m_text.empty() || !isDigit(m_text.front())) return std::nullopt;
        const auto [end, error] = std::from_chars(m_text.data(), m_text.data() + m_text.size(), value);
        m_text.remove_prefix(static_cast<std::size_t>(end - m_text.data()));
        return error == std::errc() ? std::optional(value) : std::nullopt;
    }
    bool atWordEnd() const { return m_text.empty() || !isWord(m_text.front()); }
    std::string_view rest() const { return m_text; }

private:
    std::string_view m_text;
};

std::optional<std::pair<int, int>> findCounter(std::string_view text, bool mustBeFollowed)
{
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (!isDigit(text[i]) || (i > 0 && isWord(text[i - 1]))) continue;
        Scanner scanner(text.substr(i));
        const auto completed = scanner.takeNumber();
        scanner.skipSpaces();
        if (!completed || !scanner.take("/")) continue;
        scanner.skipSpaces();
        const auto total = scanner.takeNumber();
        if (!total || !scanner.atWordEnd()) continue;
        if (mustBeFollowed) {
            if (!scanner.take(" ") && !scanner.take("\t")) continue;
            scanner.skipSpaces();
            if (!scanner.take("-")) continue;
        }
        return std::pair(*completed, *total);
    }
    return std::nullopt;
}
} // namespace

std::optional<std::pair<int, int>> findStepCounter(std::string_view line) { return findCounter(line, false); }
std::optional<std::pair<int, int>> findCompleteStepCounter(std::string_view text) { return findCounter(text, true); }

std::optional<int> findVideoFrames(std::string_view text)
{
    constexpr std::string_view Marker = "generate_video ";
    for (auto position = text.find(Marker); position != std::string_view::npos; position = text.find(Marker, position + 1)) {
        Scanner scanner(text.substr(position + Marker.size()));
        if (!scanner.takeNumber() || !scanner.take("x") || !scanner.takeNumber() || !scanner.take("x")) continue;
        if (const auto frames = scanner.takeNumber()) return frames;
    }
    return std::nullopt;
}

bool mentionsLatentDecoding(std::string_view line)
{
    constexpr std::string_view Marker = "decoding ";
    const auto text = text::folded(line);
    for (auto position = text.find(Marker); position != std::string::npos; position = text.find(Marker, position + 1)) {
        if (position > 0 && isWord(text[position - 1])) continue;
        Scanner scanner(std::string_view(text).substr(position + Marker.size()));
        if (!scanner.takeNumber() || !scanner.take(" latent")) continue;
        scanner.take("s");
        if (scanner.atWordEnd()) return true;
    }
    return false;
}

std::optional<int> findTrainingStep(std::string_view line)
{
    Scanner scanner(line);
    scanner.skipSpaces();
    if (!scanner.take("steps:")) return std::nullopt;
    scanner.skipSpaces();
    if (!scanner.takeNumber() || !scanner.take("%|") || !scanner.skipPast('|')) return std::nullopt;
    scanner.skipSpaces();
    const auto step = scanner.takeNumber();
    return step && scanner.take("/") && scanner.takeNumber() ? step : std::nullopt;
}

void LineReader::append(std::string_view bytes, const std::function<void(const std::string &)> &line,
                        const std::function<void(const std::string &)> &partial)
{
    m_pending += bytes;
    std::size_t start = 0;
    for (auto end = m_pending.find_first_of("\r\n"); end != std::string::npos; end = m_pending.find_first_of("\r\n", start)) {
        if (end > start) line(m_pending.substr(start, end - start));
        start = end + 1;
    }
    m_pending.erase(0, start);
    if (!m_pending.empty()) partial(m_pending);
}
} // namespace nukleus
