#include "ModelCommands.h"

#include "LocalFileServer.h"
#include "ModelList.h"
#include "ServiceConnection.h"
#include "Url.h"

#include <nukleus/protocol/Text.h>

#include <algorithm>
#include <array>
#include <istream>
#include <ostream>
#include <utility>

namespace nukleus::cli
{
namespace
{
constexpr auto ConnectionPatience = std::chrono::seconds(10);
constexpr std::size_t MaximumNameLength = 256;

using OptionNames = std::pair<std::string_view, std::string_view>;
// Files of an animation model, and the options that give their URL.
constexpr std::array<OptionNames, 3> AnimationFiles{{
    {"high-noise", "high-noise"}, {"lora-low-noise", "lora-low-noise"}, {"lora-high-noise", "lora-high-noise"}}};
// Installed companions an animation model uses, and the options that give their ID.
constexpr std::array<OptionNames, 2> AnimationCompanions{{
    {"vaeModelId", "vae-model"}, {"textEncoderModelId", "text-encoder-model"}}};
// Files of an image model.
constexpr std::array<OptionNames, 4> ImageFiles{{
    {"clip-l", "clip-l"}, {"clip-g", "clip-g"}, {"llm", "text-encoder"}, {"mmproj", "mmproj"}}};

template<typename Options>
bool anySet(const CommandLine &options, const Options &names)
{
    return std::any_of(names.begin(), names.end(), [&](const OptionNames &name) { return options.isSet(name.second); });
}

std::string argumentOf(const CommandLine &options)
{
    return options.positional().size() > 1 ? options.positional()[1] : std::string();
}

std::string categoryOf(const CommandLine &options)
{
    if (options.positional().front() != "attach") return options.value("category");
    const auto id = argumentOf(options);
    return id.substr(0, id.find(':'));
}

// What is wrong with the command, or an empty text.
std::string misuse(const CommandLine &options)
{
    if (options.positional().empty()) return "A command is required: list, add, attach, or delete. Use --help for usage.";
    const auto &command = options.positional().front();
    const auto count = options.positional().size();
    const bool add = command == "add";
    const bool attach = command == "attach";
    if (command != "list" && !add && !attach && command != "delete") return "Unknown command: " + command + ". Use --help for usage.";
    if (command == "list" && count != 1) return "list does not accept an argument.";
    if (add && count != 2) return "add requires <url> and --category <category>.";
    if (add && options.value("category").empty()) return "add requires --category <category>.";
    if (add && text::isBlank(options.value("display-name"))) return "add requires --display-name <name>.";
    const auto category = categoryOf(options);
    const bool image = category == "image-generation";
    const bool animation = category == "animation";
    if (attach && (count != 2 || (!image && !animation))) return "attach requires an opaque image-generation or animation model ID.";
    if (const auto type = options.value("model-type"); type != "checkpoint" && type != "diffusion")
        return "--model-type must be checkpoint or diffusion.";
    if ((options.isSet("clip-l") || options.isSet("clip-g") || options.isSet("text-encoder") || options.isSet("model-type"))
        && !((add || attach) && image))
        return "CLIP files and model type require an image model add or attach command.";
    const bool animationOptions = anySet(options, AnimationFiles) || anySet(options, AnimationCompanions);
    if (animationOptions && !((add || attach) && animation))
        return "High-noise, LoRA and companion ID options require an animation model add or attach command.";
    if (add && animation && (options.value("vae-model").empty() || options.value("text-encoder-model").empty()))
        return "Animation models require --vae-model <id> and --text-encoder-model <id>.";
    if ((options.isSet("mmproj") && !((add || attach) && image)) || (options.isSet("vae") && !image))
        return "Use one optional companion URL matching the model category.";
    if (attach && animation && !animationOptions && !options.isSet("display-name"))
        return "attach requires a file, companion ID or --display-name option.";
    if (command == "delete" && count != 2) return "delete requires <id>.";
    return {};
}

std::string sizeText(double bytes)
{
    const auto oneDecimal = [](double value) {
        std::array<char, 64> buffer{};
        std::snprintf(buffer.data(), buffer.size(), "%.1f", value);
        return std::string(buffer.data());
    };
    if (bytes < 1024) return text::number(bytes, true) + " bytes";
    if (bytes < 1024 * 1024) return oneDecimal(bytes / 1024) + " KiB";
    return oneDecimal(bytes / (1024 * 1024)) + " MiB";
}

using Row = std::array<std::string, 5>;

Row modelRow(const std::string &category, const Json &model)
{
    Json files = json::object(json::member(model, "companionFiles"));
    if (const auto name = json::toString(json::member(model, "companionFileName")); !name.empty())
        files[json::toString(json::member(model, "companionRole"))] = name;
    std::vector<std::string> names;
    for (const auto &[role, name] : files.items()) names.push_back(role + ":" + json::toString(name));
    for (const auto &role : json::array(json::member(model, "missingFiles"))) names.push_back("missing:" + json::toString(role));
    return {category, modelId(model), modelLabel(model), names.empty() ? "-" : text::join(names, ", "),
            sizeText(json::toDouble(json::member(model, "bytes")))};
}

void printModels(const Json &list, std::ostream &output)
{
    std::vector<Row> rows{{"Category", "ID", "Name", "Companion", "Size"}};
    for (const std::string category : {"image-generation", "animation", "upscaler", "llm-chat", "companion"}) {
        const auto &models = modelsOf(list, category);
        if (models.empty()) rows.push_back({category, "(none)", "-", "-", "-"});
        for (const auto &model : models) rows.push_back(modelRow(category, model));
    }
    std::array<std::size_t, 5> widths{};
    for (const auto &row : rows)
        for (std::size_t column = 0; column < row.size(); ++column) widths[column] = std::max(widths[column], text::length(row[column]));
    const auto print = [&](const Row &row) {
        for (std::size_t column = 0; column < row.size(); ++column) {
            const std::string padding(widths[column] - text::length(row[column]), ' ');
            const bool last = column + 1 == row.size();
            output << (last ? padding + row[column] + "\n" : row[column] + padding + "  ");
        }
    };
    print(rows.front());
    Row rule;
    for (std::size_t column = 0; column < rule.size(); ++column) rule[column].assign(widths[column], '-');
    print(rule);
    for (auto row = rows.begin() + 1; row != rows.end(); ++row) print(*row);
}

// Asks on the console. Anything but "y" or "yes" is a no.
bool confirmed(const std::string &id, const Console &console)
{
    console.output << "Delete " << id << "? This cannot be undone. [y/N] " << std::flush;
    std::string answer;
    std::getline(console.input, answer);
    answer = text::trimmed(answer);
    return text::equalsIgnoringCase(answer, "y") || text::equalsIgnoringCase(answer, "yes");
}

// One command, from the connection to its outcome.
class Session
{
public:
    Session(const CommandLine &options, const Console &console)
        : m_options(options), m_console(console), m_command(options.positional().front()), m_argument(argumentOf(options)),
          m_category(categoryOf(options)), m_localFiles(m_context), m_patience(m_context),
          m_connection(m_context, {[this](const Json &message) { received(message); }, {},
                                   [this](bool opened, const std::string &error) { closed(opened, error); }})
    {
    }

    int run(std::uint16_t port)
    {
        m_patience.start(ConnectionPatience, [this] { finish(Failed, "The local Nukleus is unavailable."); });
        m_connection.open("127.0.0.1", port, {});
        m_context.run();
        return m_exitCode;
    }

private:
    void finish(int code, const std::string &message = {})
    {
        if (m_finished) return;
        m_finished = true;
        m_exitCode = code;
        if (!message.empty()) m_console.errors << message << '\n';
        m_console.output.flush();
        m_context.stop();
    }

    void closed(bool opened, const std::string &error)
    {
        finish(Failed, opened ? "Service connection was closed" : "Could not connect to Nukleus: " + error);
    }

    void received(const Json &message)
    {
        const auto type = json::toString(json::member(message, "type"));
        if (type == "authenticated") authenticated();
        else if (type == "models.list.result") listed(message);
        else if (type == "models.delete.completed") {
            if (m_command == "delete" && json::toString(json::member(message, "id")) == m_argument) finish(Succeeded);
        } else if (type == "error") failed(message);
        else if (!m_installId.empty() && json::toString(json::member(message, "installId")) == m_installId) installing(type, message);
    }

    void authenticated()
    {
        m_patience.stop();
        if (m_command == "delete") m_connection.send({{"type", "models.delete"}, {"id", m_argument}});
        else if (m_command == "list" || needsCatalogue()) m_connection.send({{"type", "models.list"}});
        else install({});
    }

    void failed(const Json &message)
    {
        // Another client's work, or an operation this command did not ask for.
        const auto installId = json::toString(json::member(message, "installId"));
        const auto id = json::toString(json::member(message, "id"));
        if (!installId.empty() && installId != m_installId) return;
        if (installId.empty() && !id.empty() && id != m_argument) return;
        finish(Failed, json::toString(json::member(message, "message")));
    }

    void listed(const Json &list)
    {
        if (m_command == "list") {
            printModels(list, m_console.output);
            finish(Succeeded);
            return;
        }
        if (!needsCatalogue() || !m_installId.empty()) return;
        for (const auto &model : modelsOf(list, m_category))
            if (modelId(model) == m_argument) {
                install(json::object(json::member(model, "recommendedOptions")));
                return;
            }
        finish(Failed, "The requested model is not installed.");
    }

    // Changing one companion of an installed animation model keeps the other: it needs the catalogue first.
    bool needsCatalogue() const { return m_command == "attach" && m_category == "animation" && anySet(m_options, AnimationCompanions); }

    // The address the daemon downloads from: a local file is served by this program.
    std::optional<std::string> source(const std::string &address)
    {
        const auto url = Url::parse(address);
        return url && url->isLocalFile() ? m_localFiles.add(url->localPath()) : address;
    }

    // Installs a model, or with "attach" changes the one named by the argument.
    void install(Json recommendedOptions)
    {
        if (const auto message = installRequest(std::move(recommendedOptions))) {
            m_connection.send(*message);
            return;
        }
        finish(Failed, "Could not start model installation.");
    }

    std::optional<Json> installRequest(Json recommendedOptions)
    {
        const bool attach = m_command == "attach";
        const bool image = m_category == "image-generation";
        const bool animation = m_category == "animation";
        m_installId = files::randomHex(32);
        Json message{{"type", "models.install"}, {"installId", m_installId}, {"category", m_category}, {"url", ""}};
        if (attach) message["id"] = m_argument;
        else if (const auto url = source(m_argument)) message["url"] = *url;
        else return std::nullopt;
        if (m_options.isSet("display-name")) {
            const auto name = m_options.value("display-name");
            if (text::isBlank(name) || text::length(name) > MaximumNameLength) return std::nullopt;
            message["displayName"] = text::trimmed(name);
        }
        if (const auto vae = m_options.value("vae"); !vae.empty()) {
            const auto url = source(vae);
            if (!url) return std::nullopt;
            message["companionUrl"] = *url;
        }
        Json companions = Json::object();
        const auto addFiles = [&](const auto &names) {
            for (const auto &[role, option] : names) {
                if (!m_options.isSet(option)) continue;
                const auto url = source(m_options.value(option));
                if (!url || url->empty()) return false;
                companions[std::string(role)] = *url;
            }
            return true;
        };
        if ((image && !addFiles(ImageFiles)) || (animation && !addFiles(AnimationFiles))) return std::nullopt;
        if (!companions.empty()) message["companionUrls"] = std::move(companions);
        if (m_category == "companion") recommendedOptions = {{"subtype", m_options.value("companion-type")}};
        for (const auto &[key, option] : AnimationCompanions)
            if (m_options.isSet(option)) recommendedOptions[std::string(key)] = m_options.value(option);
        if (!recommendedOptions.empty()) message["recommendedOptions"] = std::move(recommendedOptions);
        if (attach) message["modelType"] = m_options.isSet("model-type") ? m_options.value("model-type") : "";
        else if (animation) message["modelType"] = "diffusion";
        else if (const auto type = m_options.value("model-type"); type != "checkpoint") message["modelType"] = type;
        if (m_options.isSet("mmproj-model")) message["mmprojModelId"] = m_options.value("mmproj-model");
        return message;
    }

    void installing(const std::string &type, const Json &message)
    {
        auto &output = m_console.output;
        if (type == "models.install.progress") {
            const auto state = json::toString(json::member(message, "state"));
            if (state == "queued" || state == "verifying" || !json::has(message, "totalBytes")) return;
            output << "Downloading " << text::number(json::toDouble(json::member(message, "bytesDownloaded")), true) << " / "
                   << text::number(json::toDouble(json::member(message, "totalBytes")), true) << " bytes\r" << std::flush;
        } else if (type == "models.install.completed") {
            const auto url = Url::parse(m_argument);
            if (m_command == "attach") output << "\nUpdated " << m_argument << '\n';
            else output << "\nInstalled " << (url ? url->fileName() : std::string()) << '\n';
            finish(Succeeded);
        } else if (type == "models.install.canceled") {
            finish(Failed, "Model installation canceled.");
        }
    }

    const CommandLine &m_options;
    const Console &m_console;
    std::string m_command;
    std::string m_argument;
    std::string m_category;
    std::string m_installId;
    bool m_finished = false;
    int m_exitCode = Failed;
    boost::asio::io_context m_context;
    LocalFileServer m_localFiles;
    Timer m_patience;
    ServiceConnection m_connection;
};
} // namespace

CommandLine commandLine()
{
    CommandLine options("Manage models installed by the local Nukleus service.");
    options.addOption("category", "Model category for add.", "category");
    options.addOption("companion-type", "Companion subtype: vae, mmproj, t5xxl, controlnet or lora.", "type", "vae");
    options.addOption("mmproj-model", "Installed MMPROJ companion ID for an LLM model; empty clears.", "id");
    options.addOption("display-name", "Required display name for add; optional rename for attach.", "name");
    options.addOption("mmproj", "Optional mmproj URL for image add/attach.", "url");
    options.addOption("vae", "Optional VAE URL for an Image-generation add/attach.", "url");
    options.addOption("clip-l", "Optional CLIP-L URL for image add/attach.", "url");
    options.addOption("text-encoder", "Optional LLM text encoder URL for image add/attach.", "url");
    options.addOption("clip-g", "Optional CLIP-G URL for image add/attach.", "url");
    options.addOption("model-type", "Model contents: checkpoint or diffusion (standalone UNet).", "type", "checkpoint");
    options.addOption("high-noise", "Optional high-noise diffusion model URL for animation add/attach.", "url");
    options.addOption("lora-low-noise", "Optional low-noise stage LoRA URL for animation add/attach.", "url");
    options.addOption("lora-high-noise", "Optional high-noise stage LoRA URL for animation add/attach.", "url");
    options.addOption("vae-model", "Installed VAE companion ID of an animation model (required for add).", "id");
    options.addOption("text-encoder-model", "Installed T5-XXL companion ID of an animation model (required for add).", "id");
    options.addOption("yes", "Confirm deletion without prompting.");
    options.addPositional("command", "list, add, attach, or delete.");
    options.addPositional("[url-or-id]", "URL for add or opaque ID for attach/delete.");
    return options;
}

int run(const CommandLine &options, std::uint16_t port, const Console &console)
{
    if (const auto error = misuse(options); !error.empty()) {
        console.errors << error << '\n';
        return InvalidUsage;
    }
    if (options.positional().front() == "delete" && !options.isSet("yes")) {
        if (!console.interactive) {
            console.errors << "delete requires --yes when standard input is not interactive.\n";
            return InvalidUsage;
        }
        if (!confirmed(argumentOf(options), console)) return Succeeded;
    }
    return Session(options, console).run(port);
}
} // namespace nukleus::cli
