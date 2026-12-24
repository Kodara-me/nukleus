#pragma once

#include <nukleus/protocol/Json.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nukleus
{
// A model with its saved Steps/CFG snapshot, assigned to a preset or to editing.
struct ModelAssignment
{
    std::string modelId = {};
    std::optional<int> steps = {};
    std::optional<double> cfgScale = {};
    bool operator==(const ModelAssignment &) const = default;
};

struct GenerationPreset
{
    std::string id;
    std::string name;
    std::string nameFr;
    std::string positivePrefix = {};
    std::string negativePrefix = {};
    ModelAssignment model = {};
    // Number of identity portraits (1, 2 or 4) a client requests with this preset.
    int identityViews = 1;
    bool operator==(const GenerationPreset &) const = default;
};

// One of the fixed Fast/Balanced/Quality editing tiers. Exactly one is the default,
// used when a client does not let the user choose a tier.
struct EditingQuality
{
    std::string id;
    std::string name;
    std::string nameFr;
    ModelAssignment model = {};
    bool isDefault = false;
    // Composed first onto the edit instruction and negative prompt sent to sd-cli.
    std::string positivePrefix = {};
    std::string negativePrefix = {};
    bool operator==(const EditingQuality &) const = default;
};

struct ModelRouting
{
    std::vector<GenerationPreset> presets;
    std::vector<EditingQuality> editingQualities;
    const EditingQuality *editingQuality(std::string_view id) const;
    const EditingQuality *defaultEditingQuality() const;
    bool operator==(const ModelRouting &) const = default;
};

// Generation keeps between one and this many presets.
constexpr std::size_t MaximumGenerationPresets = 16;

ModelRouting starterModelRouting();
bool validateModelRouting(const ModelRouting &routing, std::string *error = nullptr);
Json modelRoutingToJson(const ModelRouting &routing);
// Reads versions 1 to 6 of the document.
std::optional<ModelRouting> modelRoutingFromJson(const Json &object, std::string *error = nullptr);
} // namespace nukleus
