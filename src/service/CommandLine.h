#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace nukleus
{
// The options of a program: "--name value", "--name=value" or, without a value, "--name". "--" ends the options.
// -h and --help are always known.
class CommandLine
{
public:
    explicit CommandLine(std::string description) : m_description(std::move(description)) {}

    // An option without a valueName takes no value. The fallback is its value when it is not given.
    void addOption(std::string name, std::string description, std::string valueName = {}, std::string fallback = {});
    // Describes the arguments that are not options, for the help text only.
    void addPositional(std::string name, std::string description);

    // Reads the arguments after the program's name. Returns false, with errorText() set, on an invalid option.
    bool parse(const std::vector<std::string> &arguments);
    const std::string &errorText() const { return m_error; }

    bool isSet(std::string_view name) const;
    // The last value given.
    std::string value(std::string_view name) const;
    bool helpRequested() const { return m_help; }
    const std::vector<std::string> &positional() const { return m_positional; }
    std::string helpText(std::string_view program) const;

private:
    struct Option
    {
        std::string name;
        std::string description;
        std::string valueName;
        std::string value;
        bool isSet = false;
    };

    Option *find(std::string_view name);
    const Option *find(std::string_view name) const;

    std::string m_description;
    std::vector<Option> m_options;
    std::vector<std::pair<std::string, std::string>> m_positionalHelp;
    std::vector<std::string> m_positional;
    std::string m_error;
    bool m_help = false;
};

// The arguments after the program's name, in UTF-8 on every platform.
std::vector<std::string> programArguments(int argc, char *argv[]);
} // namespace nukleus
