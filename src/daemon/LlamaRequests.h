#pragma once

#include <nukleus/protocol/ModelOptions.h>

#include <string>
#include <string_view>
#include <vector>

// How text.chat and prompt.enhance options become llama.cpp arguments and llama-server requests. The options are
// the job's, complete and already validated.
namespace nukleus
{
// Load arguments shared by both chat engines: model layers, KV cache, attention kernel and chat template.
StringList chatLaunchArguments(const Json &options);
// llama-server's vision projector, loaded with an LLM that has an MMPROJ companion; none for an empty path.
StringList visionArguments(const std::string &projectorPath);
// Arguments of a llama-completion run answering the single user message in promptPath.
StringList completionArguments(const std::string &modelPath, const std::string &promptPath, const Json &options);

// Body of an OpenAI-compatible llama-server chat completion, mirroring the completion engine's sampling. Images
// (PNG or JPEG bytes) go, in order, before the text of the last user message.
Json chatCompletionBody(const Json &options, const std::vector<std::string> &images);
// Body of a prompt.enhance turn on llama-server, mirroring completionArguments: top-k, min-p and the sampler order
// stay the GGUF's or llama.cpp's unless the options set them.
Json enhancementBody(const Json &options, const std::string &message);

// llama-completion formats a system prompt on its own before the user turn, and chat templates that require a user
// query (Qwen3.5 and similar) abort on it: the instructions open the single user message instead.
std::string withInstructions(const std::string &instructions, const std::string &input);
// llama-completion runs a single user turn, so a conversation is flattened into it as a transcript.
std::string chatTranscript(const Json &messages);

// The built-in chat template names of llama.cpp's --help. llama.cpp accepts any other string as a Jinja template
// source, so an unchecked typo would silently become the prompt format.
StringList parseBuiltInChatTemplates(std::string_view help);
// Removes reasoning blocks and cuts the reply at the first stop string.
std::string cleanChatReply(std::string_view reply, const Json &stops);
} // namespace nukleus
