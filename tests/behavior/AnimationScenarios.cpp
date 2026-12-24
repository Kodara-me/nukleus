#include "Scene.h"

using namespace nukleus;
using namespace nukleus::test;

namespace
{
const std::string Png = pngHeader(8, 8);
const std::string Jpeg = jpegHeader(8, 8);
const Json Wan{{"modelId", "animation:wan.gguf"}, {"prompt", "she breathes"}, {"seed", 7}};

const std::string Help =
    "Generation Options:\n"
    "  --steps <int>                            number of sample steps (default: 20)\n"
    "  --high-noise-steps <int>                 (high noise) number of sample steps (default: -1 = auto)\n"
    "  --fps <int>                              fps (default: 24)\n"
    "  --type                                   weight type (examples: f32, f16, q4_0, q4_1, q5_0, q5_1, q8_0, q2_K, q3_K,\n"
    "                                           q4_K). If not specified, the default is the type of the weight file\n"
    "  --prediction                             prediction type override, one of [eps, v, edm_v, sd3_flow, flux_flow,\n"
    "                                           sefi_flow]\n"
    "  -s, --seed                               RNG seed (default: 42, use random seed for < 0)\n"
    "  --sampling-method                        sampling method, one of [euler, euler_a, heun, dpm2, dpm++2s_a, dpm++2m,\n"
    "                                           lms], default: euler for Flux/SD3/Wan, euler_a otherwise\n"
    "  --high-noise-sampling-method             (high noise) sampling method, one of [euler, euler_a, heun, dpm2, dpm++2s_a,\n"
    "                                           dpm++2m, lms], default: euler for Flux/SD3/Wan, euler_a otherwise\n"
    "  --scheduler                              denoiser sigma scheduler, one of [discrete, karras, exponential, ays, gits,\n"
    "                                           sgm_uniform, simple], alias: normal=discrete,\n"
    "                                           default: model-specific\n"
    "  --sigmas                                 custom sigma values for the sampler, comma-separated (e.g.,\n"
    "                                           \"14.61,7.8,3.5,0.0\") or preset: qwen-image-2.1-turbo.\n"
    "  --hires-sigmas                           custom sigma values for the highres fix second pass\n";

const Json TwoPasses{"loading diffusion model from model\nloading high noise diffusion model from model\n", "\r  |###   | 1/3 - 9.00MB/s\x1b[K\n",
    "sampling using euler method\nsampling(high noise) using euler method\ngenerate_video 480x832x41\n", "\r  |=====>     | 1/2 - 1.00s/it\x1b[K", "\r  |==========>| 2/2 - 1.00s/it\x1b[K\n",
    "sampling(high noise) completed, taking 2.00s\n", "\r  |=====>     | 1/2 - 1.00s/it\x1b[K", "\r  |==========>| 2/2 - 1.00s/it\x1b[K\n", "sampling completed, taking 2.00s\ngenerating latent video completed, taking 4.00s\n",
    "\r  |#####| 3/3 - 1.00s/it\x1b[K\n", "save result video to 'x'\n"};

Json with(Json object, const Json &changes)
{
    object.update(changes);
    return object;
}

Json parameters(const Json &values) { return with(Wan, {{"parameters", values}}); }

void prepare(TestDaemon &daemon, const Json &defaults = Json::object())
{
    for (const auto *path : {"animation/wan.gguf", "animation/bare.gguf", "animation/orphan.gguf", "animation/companions/wan.gguf/high.gguf", "animation/companions/wan.gguf/low.v1.safetensors", "animation/companions/wan.gguf/high.v1.safetensors",
                             "animation/companions/bare.gguf/hl.safetensors", "companion/vae.safetensors", "companion/t5.gguf"}) daemon.addModel(path);
    const Json ids{{"vaeModelId", "companion:vae.safetensors"}, {"textEncoderModelId", "companion:t5.gguf"}};
    daemon.describe("companion", {{"vae.safetensors", {{"recommendedOptions", {{"subtype", "vae"}}}}}, {"t5.gguf", {{"recommendedOptions", {{"subtype", "t5xxl"}}}}}});
    daemon.describe("animation", {
        {"wan.gguf", {{"companionFiles", {{"high-noise", "companions/wan.gguf/high.gguf"}, {"lora-low-noise", "companions/wan.gguf/low.v1.safetensors"}, {"lora-high-noise", "companions/wan.gguf/high.v1.safetensors"}}}, {"recommendedOptions", with(ids, defaults)}}},
        {"bare.gguf", {{"companionFiles", {{"lora-high-noise", "companions/bare.gguf/hl.safetensors"}}}, {"recommendedOptions", ids}}},
        {"orphan.gguf", {{"companionFiles", {{"high-noise", "companions/orphan.gguf/gone.gguf"}}}, {"recommendedOptions", with(ids, {{"vaeModelId", "companion:gone"}})}}}});
    files::write(daemon.tools() / "sd-cli.help", Help);
    daemon.plan("sd-cli", {{"print", TwoPasses}});
}
} // namespace

SCENARIO(animations_check_every_option, "sd-cli", "ffmpeg")
{
    prepare(scene.daemon);
    scene.start();
    scene.daemon.plan("sd-cli", {{"print", {"generate_video 480x832x41\n"}}});
    std::vector<std::pair<std::string, Json>> values{
        {"width", 480}, {"width", 488}, {"width", 48}, {"height", 832}, {"height", 4112}, {"videoFrames", 1}, {"videoFrames", 41}, {"videoFrames", 0}, {"fps", 16}, {"fps", 121}, {"container", "webp"}, {"container", "avi"}, {"container", "mkv"}, {"compressionQuality", 80}, {"compressionQuality", 101},
        {"steps", 4}, {"steps", 0}, {"highNoiseSteps", -1}, {"highNoiseSteps", 0}, {"highNoiseSteps", 3}, {"cfgScale", 3.5}, {"cfgScale", "3"}, {"highNoiseCfgScale", 1}, {"imgCfgScale", 1.25}, {"highNoiseImgCfgScale", 2}, {"guidance", 3.5}, {"highNoiseGuidance", 100}, {"sampler", "euler"}, {"sampler", "nope"}, {"sampler", 3}, {"sampler", "a b"},
        {"highNoiseSampler", "dpm++2m"}, {"scheduler", "simple"}, {"scheduler", "normal"}, {"sigmas", "14.61,7.8,3.5,0.0"}, {"sigmas", "qwen-image-2.1-turbo"}, {"sigmas", "other"}, {"sigmas", "1"}, {"sigmas", "1,,2"}, {"eta", 0.1}, {"highNoiseEta", 11}, {"flowShift", 5}, {"moeBoundary", 0.875}, {"strength", 1}, {"strength", 1.5},
        {"slgScale", 0}, {"highNoiseSlgScale", 2.5}, {"skipLayers", {7, 8, 9}}, {"skipLayers", Json::array()}, {"skipLayers", {1.5}}, {"highNoiseSkipLayers", {256}}, {"skipLayerStart", 0.01}, {"skipLayerEnd", 0.2}, {"highNoiseSkipLayerStart", 0}, {"highNoiseSkipLayerEnd", 1}, {"extraSampleArgs", "a=1,b=x"}, {"extraSampleArgs", "a"}, {"extraSampleArgs", "a=/etc"},
        {"rng", "cpu"}, {"rng", "x"}, {"samplerRng", "cuda"}, {"prediction", "sd3_flow"}, {"loraWeights", {{"lowNoise", 0.5}, {"highNoise", 0}}}, {"loraWeights", {{"lowNoise", 11}}}, {"loraWeights", {{"other", 1}}}, {"loraWeights", 3}, {"loraApplyMode", "auto"}, {"cacheMode", "easycache"}, {"cacheOption", "threshold=0.2"}, {"scmMask", "1,0,1"}, {"scmMask", "2"},
        {"scmPolicy", "static"}, {"offloadToCpu", true}, {"offloadToCpu", false}, {"offloadToCpu", 1}, {"mmap", true}, {"eagerLoad", true}, {"disablePrefetch", true}, {"disableSegmentedCompute", true}, {"flashAttention", "on"}, {"flashAttention", ""}, {"convDirect", "vae"}, {"autoFit", "off"}, {"batchedCfg", "on"}, {"maxVram", -1}, {"maxVram", 7.5}, {"maxVram", "auto"},
        {"maxVram", 2000}, {"backend", "vulkan0"}, {"paramsBackend", "cpu"}, {"splitMode", "layer"}, {"splitMode", "a/b"}, {"threads", -1}, {"conditioningCacheSize", 2}, {"weightType", "q8_0"}, {"weightType", "q9"}, {"vaeFormat", "wan"}, {"linearScale", 1}, {"attnScale", 0.5}, {"vaeTiling", true}, {"temporalTiling", true}, {"vaeTileSize", "32x32"},
        {"vaeTileSize", "32x"}, {"vaeRelativeTileSize", "0.5"}, {"vaeTileOverlap", 0.5}, {"extraTilingArgs", "x=1"}, {"unknown", 1}, {"vaeModelId", "x"}, {"pingPong", 1}};
    int number = 0;
    for (const auto &[key, value] : values) scene.job("image.animate", "o" + std::to_string(++number), parameters({{key, value}}), {Png});
    scene.toolRuns("sd-cli");
}

SCENARIO(animations_check_the_request, "sd-cli")
{
    prepare(scene.daemon, {{"steps", 6}, {"highNoiseSteps", 2}, {"cfgScale", 1}, {"fps", 16}, {"loraWeights", {{"highNoise", 0.25}}}, {"width", 480}});
    scene.start();
    scene.job("image.animate", "first", Wan, {Png});
    scene.job("image.animate", "end-image", with(Wan, {{"hasEndImage", true}, {"negativePrompt", "blur"}}), {Jpeg, Png});
    scene.job("image.animate", "overrides", parameters({{"steps", 8}, {"loraWeights", {{"lowNoise", 2}}}}), {Png});
    scene.job("image.animate", "bare", with(Wan, {{"modelId", "animation:bare.gguf"}, {"seed", -1}}), {Png});
    scene.job("image.animate", "bad-image", Wan, {"GIF89a"});
    scene.job("image.animate", "bad-end-image", with(Wan, {{"hasEndImage", true}}), {Png, "x"});
    scene.variations("image.animate", Wan, {{"modelId", "animation:orphan.gguf"}, {"modelId", "animation:none.gguf"}, {"modelId", 3}, {"modelId", nullptr}, {"modelId", "image-generation:x"}, {"prompt", ""}, {"prompt", 3}, {"prompt", "<lora:x:1>"}, {"negativePrompt", 3},
        {"negativePrompt", "<LoRA:x"}, {"negativePrompt", ""}, {"seed", -2}, {"seed", 1.5}, {"seed", 2147483647}, {"hasEndImage", 1}, {"parameters", 3}, {"parameters", {{"pingPong", true}}}, {"parameters", {{"container", "mp4"}}}, {"parameters", {{"sampler", "x"}}}, {"extra", 1}, {"width", 480}}, {Png});
    scene.toolRuns("sd-cli");
    scene.submit("image.animate", "waiting", Wan, "upload-required");
    for (const auto *id : {"animation:wan.gguf", "companion:vae.safetensors", "companion:t5.gguf"}) scene.ask({{"type", "models.delete"}, {"id", id}}, "models.delete.completed");
    scene.job("image.animate", "second", Wan);
}

SCENARIO(animations_without_listed_names, "sd-cli")
{
    prepare(scene.daemon);
    files::write(scene.daemon.tools() / "sd-cli.help", "  --steps <int>   number of sample steps (default: 11)\n  --fps <int>  fps (default: 12)\n");
    scene.start();
    scene.job("image.animate", "sampler", parameters({{"sampler", "euler"}}), {Png});
    scene.job("image.animate", "defaults", Wan, {Png});
    files::write(scene.daemon.tools() / "sd-cli.help", Help);
    scene.job("image.animate", "sampler-later", parameters({{"sampler", "euler"}}), {Png});
    scene.toolRuns("sd-cli");
}

SCENARIO(animations_report_failures, "sd-cli")
{
    prepare(scene.daemon);
    scene.start();
    for (const auto &plan : std::vector<Json>{{{"exit", 3}, {"error", {"fatal: could not load\n"}}, {"output", "none"}}, {{"output", "none"}}, {{"output", "empty"}}, {{"output", "directory"}}, {{"output", "not a video"}}, {{"output", "RIFF0000AVI x"}}}) {
        scene.daemon.plan("sd-cli", plan);
        scene.job("image.animate", "webm", Wan, {Png});
        scene.job("image.animate", "avi-frame", parameters({{"container", "avi"}, {"videoFrames", 1}}), {Png});
    }
    scene.temporaryFiles();
}

SCENARIO(animations_are_encoded, "sd-cli", "ffmpeg")
{
    prepare(scene.daemon);
    scene.start();
    const std::vector<Json> requests{{{"pingPong", true}}, {{"pingPong", true}, {"container", "webp"}, {"fps", 10}, {"compressionQuality", 60}}, {{"pingPong", true}, {"container", "avi"}, {"compressionQuality", 0}}, {{"container", "mp4"}},
        {{"container", "mp4"}, {"pingPong", true}, {"compressionQuality", 100}}, {{"container", "mp4"}, {"compressionQuality", 37}}, {{"pingPong", false}}};
    int number = 0;
    for (const auto &request : requests) scene.job("image.animate", "encoded-" + std::to_string(++number), parameters(request), {Png});
    for (const int frames : {1, 2, 3}) {
        scene.daemon.plan("sd-cli", {{"print", {"generate_video 480x832x" + std::to_string(frames) + "\n"}}});
        scene.job("image.animate", "frames-" + std::to_string(frames), parameters({{"pingPong", true}, {"videoFrames", 9}}), {Png});
        scene.job("image.animate", "mp4-frames-" + std::to_string(frames), parameters({{"pingPong", true}, {"container", "mp4"}}), {Png});
    }
    scene.daemon.plan("sd-cli", Json::object());
    scene.job("image.animate", "unknown-frames", parameters({{"pingPong", true}}), {Png});
    scene.toolRuns("sd-cli");
    scene.toolRuns("ffmpeg");
    for (const auto &plan : std::vector<Json>{{{"exit", 1}, {"error", {"encoder failed\n"}}, {"output", "none"}}, {{"output", "none"}}, {{"output", "empty"}}}) {
        scene.daemon.plan("ffmpeg", plan);
        scene.job("image.animate", "loop-failure", parameters({{"pingPong", true}}), {Png});
        scene.job("image.animate", "mp4-failure", parameters({{"container", "mp4"}}), {Png});
    }
    for (const auto &plan : std::vector<Json>{{{"exit", 3}, {"output", "none"}}, {{"output", "none"}}, {{"output", "x"}}}) {
        scene.daemon.plan("sd-cli", plan);
        scene.job("image.animate", "tool-failure", parameters({{"container", "mp4"}}), {Png});
    }
    prepare(scene.daemon);
    scene.daemon.plan("ffmpeg", {{"hold", true}});
    files::remove(scene.daemon.tools() / "ffmpeg.calls");
    auto leaving = scene.other();
    leaving->send({{"type", "submit"}, {"operation", "image.animate"}, {"jobId", "leaving"}, {"options", parameters({{"pingPong", true}})}});
    leaving->waitFor("upload-required");
    leaving->sendBinary(Png);
    scene.note("ffmpeg runs", eventually([&] { return !scene.daemon.records("ffmpeg.calls").empty(); }));
    const auto encoder = scene.daemon.toolProcess("ffmpeg");
    leaving->drop();
    scene.require("ffmpeg is gone", eventually([&] { return !processExists(encoder); }));
    scene.daemon.plan("ffmpeg", Json::object());
    scene.job("image.animate", "next", Wan, {Png});
    scene.temporaryFiles();
}
