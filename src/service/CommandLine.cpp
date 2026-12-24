#include "CommandLine.h"

#include <algorithm>
#include <utility>

#ifdef _WIN32
#include "Files.h"

#include <windows.h>
#include <shellapi.h>
#endif

namespace nukleus
{
void CommandLine::addOption(std::string name, std::string description, std::string valueName, std::string fallback)
{
    m_options.push_back({std::move(name), std::move(description), std::move(valueName), std::move(fallback)});
}

void CommandLine::addPositional(std::string name, std::string description)
{
    m_positionalHelp.emplace_back(std::move(name), std::move(description));
}

const CommandLine::Option *CommandLine::find(std::string_view name) const
{
    const auto found = std::ranges::find(m_options, name, &Option::name);
    return found == m_options.end() ? nullptr : &*found;
}

CommandLine::Option *CommandLine::find(std::string_view name)
{
    return const_cast<Option *>(std::as_const(*this).find(name));
}

bool CommandLine::parse(const std::vector<std::string> &arguments)
{
    const auto fail = [this](std::string message) {
        m_error = std::move(message);
        return false;
    };
    for (auto argument = arguments.begin(); argument != arguments.end(); ++argument) {
        if (*argument == "--") {
            m_positional.insert(m_positional.end(), argument + 1, arguments.end());
            break;
        }
        if (*argument == "-h" || *argument == "--help") { m_help = true; continue; }
        if (argument->size() < 2 || argument->front() != '-') { m_positional.push_back(*argument); continue; }
        const std::string_view text(*argument);
        const auto equals = text.find('=');
        const bool hasValue = equals != std::string_view::npos;
        const auto written = std::string(text.substr(0, equals));
        auto *option = text.starts_with("--") ? find(std::string_view(written).substr(2)) : nullptr;
        if (!option) return fail("Unknown option '" + written.substr(written.starts_with("--") ? 2 : 1) + "'.");
        option->isSet = true;
        if (option->valueName.empty()) {
            if (hasValue) return fail("Unexpected value after '" + written + "'.");
        } else if (hasValue) {
            option->value = text.substr(equals + 1);
        } else if (argument + 1 == arguments.end()) {
            return fail("Missing value after '" + written + "'.");
        } else {
            option->value = *++argument;
        }
    }
    return true;
}

bool CommandLine::isSet(std::string_view name) const
{
    const auto *option = find(name);
    return option && option->isSet;
}

std::string CommandLine::value(std::string_view name) const
{
    const auto *option = find(name);
    return option ? option->value : std::string();
}

std::string CommandLine::helpText(std::string_view program) const
{
    std::vector<std::pair<std::string, std::string>> lines{{"-h, --help", "Displays this help."}};
    for (const auto &option : m_options)
        lines.emplace_back("--" + option.name + (option.valueName.empty() ? "" : " <" + option.valueName + ">"), option.description);
    std::size_t width = 0;
    for (const auto *list : {&std::as_const(lines), &m_positionalHelp})
        for (const auto &line : *list) width = std::max(width, line.first.size());
    const auto format = [width](const auto &list) {
        std::string text;
        for (const auto &[name, description] : list) text += "  " + name + std::string(width - name.size() + 2, ' ') + description + "\n";
        return text;
    };
    std::string text = "Usage: " + std::string(program) + " [options]";
    for (const auto &[name, description] : m_positionalHelp) text += " " + name;
    text += "\n" + m_description + "\n\nOptions:\n" + format(lines);
    if (!m_positionalHelp.empty()) text += "\nArguments:\n" + format(m_positionalHelp);
    return text;
}

std::vector<std::string> programArguments([[maybe_unused]] int argc, [[maybe_unused]] char *argv[])
{
#ifdef _WIN32
    int count = 0;
    std::vector<std::string> arguments;
    LPWSTR *list = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!list) return arguments;
    for (int i = 1; i < count; ++i) {
        const std::u8string text = std::filesystem::path(list[i]).u8string();
        arguments.emplace_back(text.begin(), text.end());
    }
    LocalFree(list);
    return arguments;
#else
    return {argv + std::min(argc, 1), argv + argc};
#endif
}
} // namespace nukleus
