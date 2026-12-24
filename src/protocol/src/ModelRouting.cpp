#include <nukleus/protocol/ModelRouting.h>
#include <nukleus/protocol/Text.h>

#include <algorithm>
#include <cmath>
#include <set>

namespace nukleus
{
namespace
{
constexpr std::size_t MaximumPrefixLength = 65536;

bool validIdentityViews(double views) { return views == 1 || views == 2 || views == 4; }

bool validAssignment(const ModelAssignment &assignment)
{
    return (!assignment.steps || (*assignment.steps >= 1 && *assignment.steps <= 200))
        && (!assignment.cfgScale || (std::isfinite(*assignment.cfgScale) && *assignment.cfgScale >= 0 && *assignment.cfgScale <= 100));
}

Json withAssignment(Json item, const ModelAssignment &assignment)
{
    item["modelId"] = assignment.modelId;
    if (assignment.steps) item["steps"] = *assignment.steps;
    if (assignment.cfgScale) item["cfgScale"] = *assignment.cfgScale;
    return item;
}

bool readAssignment(const Json &object, ModelAssignment &assignment)
{
    if (!json::member(object, "modelId").is_string()) return false;
    assignment.modelId = json::toString(json::member(object, "modelId"));
    if (json::has(object, "steps")) {
        if (!json::isNumberIn(json::member(object, "steps"), 1, 200, true)) return false;
        assignment.steps = json::toInt(json::member(object, "steps"));
    }
    if (json::has(object, "cfgScale")) {
        if (!json::isNumberIn(json::member(object, "cfgScale"), 0, 100)) return false;
        assignment.cfgScale = json::toDouble(json::member(object, "cfgScale"));
    }
    return true;
}

// The Fast tier of a preset saved by versions 1-3; a missing one leaves the assignment empty.
bool readFastTier(const Json &tiers, const std::string &presetId, ModelAssignment &assignment)
{
    if (!tiers.is_array()) return false;
    const auto fastId = presetId == "photorealism" ? std::string("photo-low") : presetId + "-low";
    for (const auto &tier : tiers) {
        if (!json::member(tier, "id").is_string()) return false;
        if (json::toString(json::member(tier, "id")) == fastId) return readAssignment(tier, assignment);
    }
    return true;
}

// Versions 1-3 and 6 store the editing qualities by their fixed IDs. Versions 1-3 marked at most one
// quality permanent, which becomes the default.
bool readEditingQualities(const Json &list, int version, std::vector<EditingQuality> &qualities)
{
    if (!list.is_array()) return false;
    bool permanent = false;
    for (const auto &item : list) {
        if (!json::member(item, "id").is_string()) return false;
        const auto quality = std::ranges::find(qualities, json::toString(json::member(item, "id")), &EditingQuality::id);
        if (quality == qualities.end()) {
            if (version == 6) return false;
            continue; // Earlier versions may hold retired custom entries.
        }
        if (!readAssignment(item, quality->model)) return false;
        if (version == 6) {
            if (!json::member(item, "default").is_boolean()) return false;
            quality->isDefault = json::toBool(json::member(item, "default"));
            // Prefixes are optional; earlier version-6 documents predate them.
            for (const auto *key : {"positivePrefix", "negativePrefix"})
                if (json::has(item, key) && !json::member(item, key).is_string()) return false;
            quality->positivePrefix = json::toString(json::member(item, "positivePrefix"));
            quality->negativePrefix = json::toString(json::member(item, "negativePrefix"));
        } else if (json::toBool(json::member(item, "permanent")) && !permanent) {
            permanent = true;
            for (auto &other : qualities) other.isDefault = &other == &*quality;
        }
    }
    return true;
}
} // namespace

const EditingQuality *ModelRouting::editingQuality(std::string_view id) const
{
    const auto found = std::ranges::find(editingQualities, id, &EditingQuality::id);
    return found == editingQualities.end() ? nullptr : &*found;
}

const EditingQuality *ModelRouting::defaultEditingQuality() const
{
    const auto found = std::ranges::find(editingQualities, true, &EditingQuality::isDefault);
    return found == editingQualities.end() ? nullptr : &*found;
}

ModelRouting starterModelRouting()
{
    return {{{"photorealism", "Photorealism", "Photoréalisme"}, {"illustration", "Illustration", "Illustration"}},
            {{"edit-low", "Fast", "Rapide"}, {"edit-medium", "Balanced", "Équilibré", {}, true}, {"edit-high", "Quality", "Qualité"}}};
}

bool validateModelRouting(const ModelRouting &routing, std::string *error)
{
    const auto fail = [error] {
        if (error)
            *error = "Generation needs 1–16 presets with unique IDs and English and French names of at most "
                     "256 characters. Steps must be 1–200, CFG 0–100 and prefixes at most 65536 characters. "
                     "Identity views must be 1, 2 or 4. Editing has the fixed Fast, Balanced and Quality qualities, "
                     "exactly one of them the default, with prefixes of at most 65536 characters.";
        return false;
    };
    const auto validLabel = [](const std::string &label) { return !text::isBlank(label) && text::length(label) <= 256; };
    const auto validPrefixes = [](const auto &item) {
        return text::length(item.positivePrefix) <= MaximumPrefixLength && text::length(item.negativePrefix) <= MaximumPrefixLength;
    };
    const auto fixed = starterModelRouting().editingQualities;
    if (routing.presets.empty() || routing.presets.size() > MaximumGenerationPresets
        || routing.editingQualities.size() != fixed.size()) return fail();
    for (std::size_t i = 0; i < fixed.size(); ++i) {
        const auto &quality = routing.editingQualities[i];
        if (quality.id != fixed[i].id || quality.name != fixed[i].name || quality.nameFr != fixed[i].nameFr
            || !validAssignment(quality.model) || !validPrefixes(quality)) return fail();
    }
    if (std::ranges::count(routing.editingQualities, true, &EditingQuality::isDefault) != 1) return fail();
    std::set<std::string_view> ids;
    for (const auto &preset : routing.presets)
        if (text::isBlank(preset.id) || text::length(preset.id) > 64 || !ids.insert(preset.id).second
            || !validLabel(preset.name) || !validLabel(preset.nameFr) || !validAssignment(preset.model)
            || !validPrefixes(preset) || !validIdentityViews(preset.identityViews)) return fail();
    return true;
}

Json modelRoutingToJson(const ModelRouting &routing)
{
    Json presets = Json::array();
    for (const auto &preset : routing.presets)
        presets.push_back(withAssignment({{"id", preset.id}, {"name", preset.name}, {"nameFr", preset.nameFr},
            {"positivePrefix", preset.positivePrefix}, {"negativePrefix", preset.negativePrefix},
            {"identityViews", preset.identityViews}}, preset.model));
    Json qualities = Json::array();
    for (const auto &quality : routing.editingQualities)
        qualities.push_back(withAssignment({{"id", quality.id}, {"name", quality.name}, {"nameFr", quality.nameFr},
            {"default", quality.isDefault}, {"positivePrefix", quality.positivePrefix},
            {"negativePrefix", quality.negativePrefix}}, quality.model));
    return {{"version", 6}, {"presets", std::move(presets)}, {"editingQualities", std::move(qualities)}};
}

std::optional<ModelRouting> modelRoutingFromJson(const Json &object, std::string *error)
{
    const auto fail = [error]() -> std::optional<ModelRouting> {
        if (error) *error = "Malformed model routing configuration";
        return std::nullopt;
    };
    const int version = json::toInt(json::member(object, "version"));
    if (version < 1 || version > 6 || !json::member(object, "presets").is_array()) return fail();
    ModelRouting routing;
    routing.editingQualities = starterModelRouting().editingQualities;
    if (version == 4 || version == 5) {
        // Versions 4 and 5 stored one editing assignment; every quality starts with it.
        ModelAssignment editing;
        if (!readAssignment(json::member(object, "editing"), editing)) return fail();
        for (auto &quality : routing.editingQualities) quality.model = editing;
    } else if (!readEditingQualities(json::member(object, "editingQualities"), version, routing.editingQualities)) {
        return fail();
    }
    std::set<std::string> ids;
    for (const auto &item : json::member(object, "presets")) {
        for (const auto *key : {"id", "name", "positivePrefix", "negativePrefix"})
            if (!json::member(item, key).is_string()) return fail();
        if (version > 1 && !json::member(item, "nameFr").is_string()) return fail();
        GenerationPreset preset{item["id"], item["name"], json::toString(json::member(item, "nameFr")),
                                item["positivePrefix"], item["negativePrefix"]};
        if (text::isBlank(preset.id) || !ids.insert(preset.id).second
            || text::length(preset.positivePrefix) > MaximumPrefixLength
            || text::length(preset.negativePrefix) > MaximumPrefixLength) return fail();
        // Versions 1-3 stored Fast/Balanced/Quality tiers; only the Fast tier carries over. Prompt flows
        // were removed: a promptFlow stored by earlier documents is ignored.
        if (version < 4 ? !readFastTier(json::member(item, "qualities"), preset.id, preset.model)
                        : !readAssignment(item, preset.model)) return fail();
        // Versions 1-4 predate identity views and load with a single view.
        if (version >= 5) {
            const auto views = json::toDouble(json::member(item, "identityViews"), -1);
            if (!validIdentityViews(views)) return fail();
            preset.identityViews = static_cast<int>(views);
        }
        routing.presets.push_back(std::move(preset));
    }
    if (version == 1) {
        auto fixed = starterModelRouting().presets;
        for (auto &preset : fixed) {
            const auto old = std::ranges::find(routing.presets, preset.id, &GenerationPreset::id);
            if (old == routing.presets.end()) continue;
            preset.positivePrefix = old->positivePrefix;
            preset.negativePrefix = old->negativePrefix;
            preset.model = old->model;
        }
        routing.presets = std::move(fixed);
    }
    if (!validateModelRouting(routing, error)) return std::nullopt;
    return routing;
}
} // namespace nukleus
