#include "Scene.h"

using namespace nukleus;
using namespace nukleus::test;

namespace
{
const Json Base{{"modelId", "image-generation:model.gguf"}, {"prompt", "test"}};
const Json Steps{{"width", 1024}, {"height", 1024}, {"steps", 28}, {"cfgScale", 7}, {"sampler", ""}, {"scheduler", ""}};

Json with(Json object, const Json &changes)
{
    object.update(changes);
    return object;
}

void writeModels(TestDaemon &daemon)
{
    for (const auto *path : {"model.gguf", "edit.safetensors", "generate.gguf", "shared.gguf", "broken.gguf", "companions/edit.safetensors/llm.gguf", "companions/edit.safetensors/vae.safetensors",
                             "companions/edit.safetensors/mmproj.gguf", "companions/model.gguf/vae with space.safetensors", "llm/encoder.gguf", "llm/chat.gguf", "upscale/up.pth",
                             "companion/vae.safetensors", "companion/mm.gguf", "companion/canny.pth", "companion/style.v2.safetensors", "companion/ink.gguf"})
        daemon.addModel(path);
    daemon.describe("", {
        {"model.gguf", {{"companionFileName", "companions/model.gguf/vae with space.safetensors"}, {"recommendedOptions", {{"steps", 99}, {"cfgScale", 9.5}}},
                        {"styles", {{{"id", "ink"}, {"name", "Ink"}, {"positivePrefix", "ink drawing"}, {"negativePrefix", "photo"}}}}}},
        {"edit.safetensors", {{"modelType", "diffusion"}, {"recommendedOptions", with(Steps, {{"canGenerate", false}})},
                              {"companionFiles", {{"llm", "companions/edit.safetensors/llm.gguf"}, {"vae", "companions/edit.safetensors/vae.safetensors"}, {"mmproj", "companions/edit.safetensors/mmproj.gguf"}}}}},
        {"generate.gguf", {{"recommendedOptions", with(Steps, {{"canEdit", false}})}}},
        {"shared.gguf", {{"modelType", "diffusion"}, {"recommendedOptions", with(Steps, {{"vaeModelId", "companion:vae.safetensors"}, {"textEncoderModelId", "llm-chat:encoder.gguf"}})}}},
        {"broken.gguf", {{"recommendedOptions", with(Steps, {{"vaeModelId", "companion:gone.safetensors"}})}}}});
    daemon.describe("llm", {{"encoder.gguf", {{"mmprojModelId", "companion:mm.gguf"}, {"recommendedOptions", {{"canBeTextEncoder", true}}}}}});
    daemon.describe("companion", {{"vae.safetensors", {{"recommendedOptions", {{"subtype", "vae"}}}}}, {"mm.gguf", {{"recommendedOptions", {{"subtype", "mmproj"}}}}},
                                  {"canny.pth", {{"recommendedOptions", {{"subtype", "controlnet"}}}}}, {"style.v2.safetensors", {{"recommendedOptions", {{"subtype", "lora"}}}}},
                                  {"ink.gguf", {{"recommendedOptions", {{"subtype", "lora"}}}}}});
}

const std::string Png = pngHeader(1024, 1024);
const std::string Jpeg = jpegHeader(1024, 1024);
} // namespace

SCENARIO(images_are_generated, "sd-cli")
{
    writeModels(scene.daemon);
    scene.start();
    scene.job("image.generate", "defaults", Base);
    scene.job("image.generate", "full", with(Base, {{"negativePrompt", "blur"}, {"width", 896}, {"height", 1152}, {"steps", 37}, {"cfgScale", 5.75}, {"seed", 12345}, {"sampler", "euler_a"},
                                                    {"scheduler", "karras"}, {"clipSkip", 2}, {"hasInput", false}, {"baseImageStrength", 0.55}}));
    for (const auto *model : {"image-generation:generate.gguf", "image-generation:shared.gguf", "image-generation:edit.safetensors", "image-generation:broken.gguf", "image-generation:none.gguf",
                              "llm-chat:chat.gguf", "upscaler:up.pth", ""})
        scene.job("image.generate", std::string("with ") + model, with(Base, {{"modelId", model}}));
    scene.toolRuns("sd-cli");
    std::vector<std::pair<std::string, Json>> changes{{"prompt", 42}, {"prompt", " "}, {"prompt", nullptr}, {"prompt", "x <lora:y:1>"}, {"prompt", "x <LORA:y"}, {"prompt", "Ünï \"quote\" 'x'\nline"}, {"negativePrompt", false},
        {"negativePrompt", "<lora:a:1>"}, {"width", 64.5}, {"width", 64.0}, {"width", "1024"}, {"width", 63}, {"width", 65}, {"height", 0}, {"height", 4096}, {"height", 4097}, {"steps", 0}, {"steps", 200}, {"steps", 201}, {"steps", 28.5},
        {"cfgScale", 0}, {"cfgScale", -0.1}, {"cfgScale", 1.0}, {"cfgScale", 3.14159}, {"cfgScale", 100.1}, {"cfgScale", "7"}, {"cfgScale", nullptr}, {"seed", -1}, {"seed", -2}, {"seed", 2147483647}, {"seed", 2147483648.0}, {"seed", 1.5}, {"seed", true},
        {"clipSkip", 0}, {"clipSkip", -1}, {"clipSkip", 13}, {"clipSkip", -2}, {"clipSkip", 1.5}, {"clipSkip", "2"}, {"sampler", "unknown"}, {"sampler", true}, {"sampler", "dpm++2m"}, {"scheduler", "unknown"}, {"scheduler", nullptr},
        {"scheduler", "sgm_uniform"}, {"hasInput", "true"}, {"baseImageStrength", -0.1}, {"baseImageStrength", 1.1}, {"baseImageStrength", "0.5"}, {"unknown", 1}, {"scale", 2}, {"hasMask", true}, {"hasMask", false}, {"hasMask", 1},
        {"inputCount", 0}, {"inputCount", 9}, {"inputCount", 1.5}, {"styleId", "ink"}, {"styleId", "none"}, {"styleId", ""}, {"styleId", 3}, {"controlStrength", 1}, {"controlNetModelId", ""}, {"controlNetModelId", "companion:none"},
        {"controlNetModelId", "companion:vae.safetensors"}, {"loras", Json::array()}, {"loras", 3}, {"loras", {{{"modelId", "companion:ink.gguf"}}}}, {"loras", {{{"modelId", "companion:ink.gguf"}, {"weight", 0.75}}, {{"modelId", "companion:style.v2.safetensors"}, {"weight", -2}}}},
        {"loras", {{{"modelId", "companion:ink.gguf"}}, {{"modelId", "companion:ink.gguf"}}}}, {"loras", {{{"modelId", "companion:vae.safetensors"}}}}, {"loras", {{{"modelId", "companion:ink.gguf"}, {"weight", 11}}}},
        {"loras", {{{"modelId", "companion:ink.gguf"}, {"x", 1}}}}, {"loras", {3}}, {"qualityId", "edit-low"}, {"presetId", ""}, {"presetId", 3}};
    scene.variations("image.generate", with(Base, {{"seed", 5}}), changes);
    scene.toolRuns("sd-cli");
}

SCENARIO(images_are_uploaded, "sd-cli")
{
    writeModels(scene.daemon);
    scene.start();
    const auto input = with(Base, {{"hasInput", true}, {"seed", 1}});
    const auto masked = with(input, {{"hasMask", true}, {"baseImageStrength", 0.25}});
    const auto control = with(Base, {{"controlNetModelId", "companion:canny.pth"}, {"seed", 1}});
    const auto references = with(Base, {{"inputCount", 2}, {"seed", 1}});
    const std::string other = pngHeader(512, 1024);
    scene.job("image.generate", "input", input, {Png});
    scene.job("image.generate", "input-any-bytes", input, {"not an image"});
    scene.job("image.generate", "input-empty", input, {""});
    scene.job("image.generate", "input-too-large", input, {std::string(20 * 1024 * 1024 + 1, 'x')});
    scene.job("image.generate", "masked", masked, {Png, Jpeg});
    scene.job("image.generate", "mask-size", masked, {Png, other});
    scene.job("image.generate", "mask-type", masked, {Png, "GIF89a"});
    scene.job("image.generate", "mask-source", masked, {"GIF89a", Png});
    scene.job("image.generate", "mask-truncated", masked, {Png, Png.substr(0, 20)});
    scene.job("image.generate", "control", control, {Png});
    scene.job("image.generate", "control-size", control, {other});
    scene.job("image.generate", "control-type", control, {"x"});
    scene.job("image.generate", "control-strength", with(control, {{"controlStrength", 0.5}, {"width", 512}}), {other});
    scene.job("image.generate", "control-input", with(control, {{"hasInput", true}}), {Jpeg, Png});
    scene.job("image.generate", "control-mask", with(masked, {{"controlNetModelId", "companion:canny.pth"}, {"loras", {{{"modelId", "companion:ink.gguf"}}}}}), {Png, Png, Jpeg});
    scene.job("image.generate", "control-references", with(control, {{"inputCount", 1}}), {Png});
    scene.job("image.generate", "references", references, {Png, "anything"});
    scene.job("image.generate", "references-input", with(references, {{"hasInput", true}}));
    scene.job("image.generate", "references-mask", with(references, {{"hasMask", true}}));
    scene.job("image.generate", "references-generate-only", with(references, {{"modelId", "image-generation:generate.gguf"}}));
    scene.toolRuns("sd-cli");
    const auto edit = with(input, {{"modelId", "image-generation:edit.safetensors"}});
    scene.job("image.edit", "edit", edit, {Png});
    scene.job("image.edit", "edit-three", with(edit, {{"inputCount", 3}}), {Png, Jpeg, "x"});
    scene.job("image.edit", "edit-without-input", with(edit, {{"hasInput", false}}), {Png});
    for (const auto &[key, value] : std::vector<std::pair<std::string, Json>>{{"hasMask", true}, {"hasMask", false}, {"loras", {{{"modelId", "companion:ink.gguf"}}}}, {"controlNetModelId", "companion:canny.pth"}, {"controlStrength", 1},
             {"styleId", "ink"}, {"styleId", ""}, {"presetId", "photorealism"}, {"qualityId", "edit-low"}, {"qualityId", ""}, {"qualityId", 3}, {"inputCount", 9}, {"modelId", "image-generation:generate.gguf"}, {"steps", 0}})
        scene.job("image.edit", "edit " + key + json::dump(value), with(edit, {{key, value}}), {Png});
    scene.job("image.upscale", "upscale", {{"modelId", "upscaler:up.pth"}}, {Png});
    scene.job("image.upscale", "upscale-anything", {{"modelId", "upscaler:up.pth"}, {"prompt", 3}, {"extra", true}}, {"x"});
    scene.job("image.upscale", "upscale-scale", {{"modelId", "upscaler:up.pth"}, {"scale", 2}}, {Png});
    scene.job("image.upscale", "upscale-model", {{"modelId", "image-generation:model.gguf"}}, {Png});
    scene.job("image.upscale", "upscale-style", {{"modelId", "upscaler:up.pth"}, {"styleId", "ink"}}, {Png});
    scene.job("image.upscale", "upscale-mask", {{"modelId", "upscaler:up.pth"}, {"hasMask", true}}, {Png});
    scene.job("image.upscale", "upscale-count", {{"modelId", "upscaler:up.pth"}, {"inputCount", 2}}, {Png});
    scene.toolRuns("sd-cli");
    // One upload at a time; its model is in use, and it is forgotten when its client leaves.
    scene.submit("image.generate", "waiting", input, "upload-required");
    scene.job("image.generate", "waiting", Base);
    scene.job("image.generate", "second", Base);
    scene.job("image.edit", "third", edit);
    scene.ask({{"type", "models.delete"}, {"id", "image-generation:model.gguf"}}, "models.delete.completed");
    scene.start();
    scene.job("image.generate", "waiting", Base);
    scene.temporaryFiles();
}

SCENARIO(presets_and_qualities_route_images, "sd-cli")
{
    writeModels(scene.daemon);
    scene.start();
    scene.job("image.generate", "unassigned", {{"presetId", "photorealism"}, {"prompt", "a"}});
    scene.job("image.edit", "unassigned-edit", {{"qualityId", "edit-low"}, {"prompt", "a"}}, {Png});
    auto routing = scene.ask({{"type", "model-routing.get"}}, "model-routing.get.completed")["routing"];
    routing["presets"][0].update({{"modelId", "image-generation:shared.gguf"}, {"positivePrefix", "a photo of"}, {"negativePrefix", "drawing"}, {"steps", 9}, {"cfgScale", 2.5}});
    routing["editingQualities"][0].update({{"modelId", "image-generation:edit.safetensors"}, {"positivePrefix", "edit:"}, {"negativePrefix", "bad"}, {"steps", 4}, {"cfgScale", 1}});
    scene.ask({{"type", "model-routing.configure"}, {"routing", routing}}, "model-routing.configure.completed");
    const Json preset{{"presetId", "photorealism"}, {"prompt", "  a cat "}, {"seed", 3}};
    const Json quality{{"qualityId", "edit-low"}, {"prompt", "red"}, {"seed", 3}};
    scene.job("image.generate", "preset", preset);
    scene.job("image.generate", "preset-steps", with(preset, {{"steps", 30}, {"negativePrompt", " dog "}}));
    scene.job("image.generate", "preset-same-model", with(preset, {{"modelId", "image-generation:shared.gguf"}}));
    scene.job("image.generate", "preset-other-model", with(preset, {{"modelId", "image-generation:model.gguf"}}));
    scene.job("image.generate", "preset-style", with(preset, {{"styleId", "ink"}}));
    scene.job("image.generate", "preset-empty-style", with(preset, {{"styleId", ""}}));
    scene.job("image.generate", "preset-unknown", with(preset, {{"presetId", "none"}}));
    scene.job("image.generate", "preset-model-type", with(preset, {{"modelId", 3}}));
    scene.job("image.generate", "preset-reference", with(preset, {{"inputCount", 1}}), {Png});
    scene.job("image.edit", "quality", quality, {Png});
    scene.job("image.edit", "quality-steps", with(quality, {{"cfgScale", 6}, {"negativePrompt", "x"}}), {Png});
    scene.job("image.edit", "quality-unknown", with(quality, {{"qualityId", "none"}}), {Png});
    scene.job("image.edit", "quality-unassigned", with(quality, {{"qualityId", "edit-high"}}), {Png});
    scene.job("image.edit", "quality-model", with(quality, {{"modelId", "image-generation:model.gguf"}}), {Png});
    scene.job("image.generate", "quality-generate", with(quality, {{"modelId", "image-generation:model.gguf"}}));
    scene.toolRuns("sd-cli");
    scene.daemon.addModel("model-routing.json", "broken");
    scene.job("image.generate", "broken", preset);
    scene.job("image.edit", "broken-edit", quality, {Png});
}

SCENARIO(image_progress_and_failures, "sd-cli")
{
    writeModels(scene.daemon);
    scene.start();
    scene.daemon.plan("sd-cli", {{"error", {"warning one\n"}}, {"print", {"loading model from 'x'\n", "\r  |###   | 1/3 - 9.00MB/s\x1b[K", "\r  |######| 3/3 - 9.00MB/s\x1b[K\n", "loading tensors completed\n",
        "sampling using Euler method\n", "\r  |==>  | 1/4 - 1.00s/it\x1b[K", "\r  |====>  | 2/4 - 1.00s/it\x1b[K", "\r  |======>| 4/4 - 2.50it/s\x1b[K\n", "sampling completed, taking 4.00s\n", "decoding 1 latents\n",
        "decode_first_stage completed\n", "save result image to 'x'\n", "last line without end"}}});
    scene.job("image.generate", "progress", with(Base, {{"steps", 4}}));
    scene.job("image.edit", "progress-edit", with(Base, {{"steps", 4}}), {Png});
    scene.daemon.plan("sd-cli", {{"print", {"\r  |==>  | 1/4 - 1.00s/it\x1b[K", "\r  |======>| 4/4 - 2.50it/s\x1b[K\n", "upscaled\n"}}});
    scene.job("image.upscale", "progress-upscale", {{"modelId", "upscaler:up.pth"}}, {Png});
    scene.daemon.plan("sd-cli", {{"exit", 3}, {"error", {"fatal: no memory\n"}}, {"output", "none"}});
    scene.job("image.generate", "failure", with(Base, {{"prompt", "with 'quotes' and space"}}));
    scene.job("image.upscale", "failure-upscale", {{"modelId", "upscaler:up.pth"}}, {Png});
    scene.daemon.plan("sd-cli", {{"exit", 1}});
    scene.job("image.generate", "failure-with-file", Base);
    scene.daemon.plan("sd-cli", {{"exit", 1}, {"error", {std::string(9000, 'e') + "end"}}});
    scene.job("image.generate", "failure-long", Base);
    for (const auto *output : {"none", "empty", "directory"}) {
        scene.daemon.plan("sd-cli", {{"output", output}});
        scene.job("image.generate", std::string("output-") + output, Base);
        scene.job("image.upscale", std::string("output-upscale-") + output, {{"modelId", "upscaler:up.pth"}}, {Png});
    }
    scene.temporaryFiles();
}
