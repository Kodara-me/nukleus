#pragma once

#include <string>
#include <utility>
#include <vector>

namespace nukleus
{
// An image.generate or image.edit job's sd-cli run.
struct GenerationRequest
{
    std::string prompt;
    std::string negativePrompt;
    std::string sampler;
    std::string scheduler;
    int width = 1024;
    int height = 1024;
    int steps = 28;
    double cfgScale = 7.0;
    int clipSkip = -1;
    int seed = -1;
    std::vector<std::string> referenceImagePaths;
    std::string baseImagePath;
    std::string maskImagePath;
    double baseImageStrength = 0.55;
    std::string controlNetPath;
    std::string controlImagePath;
    double controlStrength = 0.9;
    std::string loraDirectory; // --lora-model-dir, set when loras is not empty.
    std::vector<std::pair<std::string, double>> loras; // LoRA file name without extension and weight, in request order.
    std::string outputPath;
    std::string modelPath;
    std::string vaePath;
    std::string llmPath;
    std::string llmVisionPath;
    bool diffusionModel = false;
};
} // namespace nukleus
