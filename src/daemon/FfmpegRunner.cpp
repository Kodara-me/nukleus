#include "FfmpegRunner.h"

#include "Log.h"

#include <nukleus/protocol/Text.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace nukleus
{
namespace
{
using namespace std::chrono_literals;
constexpr std::size_t ErrorTailBytes = 4096;
constexpr auto VersionTimeout = 5s;
constexpr auto TerminateGrace = 3s;

// The quality of the encoders without a compressionQuality: the value the fixed settings of earlier versions
// correspond to (WebP quality 90, MJPEG q:v 3, VP9 crf 24, H.264 crf 20).
constexpr int DefaultQuality = 90;

// Encoder arguments for the container an output file's extension names. quality (0-100, higher is better) maps
// linearly onto each encoder's own scale.
StringList encoderArguments(const std::string &output, int quality)
{
    const auto scaled = [](double value) { return std::to_string(std::lround(value)); };
    const auto container = files::suffix(output);
    if (container == "webp") return {"-c:v", "libwebp_anim", "-quality", std::to_string(quality), "-loop", "0"};
    if (container == "avi")
        return {"-c:v", "mjpeg", "-q:v", std::to_string(std::clamp(std::lround(31 - quality * 0.311), 2L, 31L))};
    if (container == "mp4")
        return {"-c:v", "libx264", "-crf", scaled(40 - quality * 0.22), "-pix_fmt", "yuv420p", "-movflags", "+faststart"};
    return {"-c:v", "libvpx-vp9", "-crf", scaled(63 - quality * 0.43), "-b:v", "0", "-pix_fmt", "yuv420p"};
}
} // namespace

FfmpegRunner::FfmpegRunner(boost::asio::io_context &context, std::string executable, FinishedHandler finished)
    : m_context(context), m_executable(std::move(executable)), m_finished(std::move(finished)), m_killTimer(context)
{
}

files::Path FfmpegRunner::program() const
{
    auto path = files::findExecutable(m_executable);
    return path.empty() ? files::fromUtf8(m_executable) : path;
}

bool FfmpegRunner::isAvailable() const
{
    const auto path = files::findExecutable(m_executable);
    if (path.empty()) return false;
    std::error_code error;
    const auto modified = std::filesystem::last_write_time(path, error);
    if (path == m_probedPath && modified == m_probedModified) return m_probedAvailable;
    const auto probe = runAndWait({path, {"-version"}}, VersionTimeout);
    m_probedPath = path;
    m_probedModified = modified;
    m_probedAvailable = probe && probe->exit.succeeded();
    if (!m_probedAvailable)
        logWarning("[Nukleus][ffmpeg] " + files::toUtf8(path) + " does not run; video post-processing is unavailable");
    return m_probedAvailable;
}

bool FfmpegRunner::run(const StringList &arguments, const std::string &outputPath)
{
    if (m_process) return false;
    m_result = {};
    m_result.arguments = arguments;
    m_result.outputPath = outputPath;
    logInfo("[Nukleus][ffmpeg] Command:\n" + commandLine(arguments));
    m_process = std::make_unique<ChildProcess>(m_context);
    m_process->start({program(), arguments},
        [this](std::string_view bytes, bool standardError) {
            if (standardError) m_result.standardError = text::tail(m_result.standardError.append(bytes), ErrorTailBytes);
        },
        [this](const ProcessExit &exit) { finish(exit); });
    return true;
}

void FfmpegRunner::cancel()
{
    if (!m_process) return;
    m_process->terminate();
    m_killTimer.start(TerminateGrace, [this] { if (m_process) m_process->kill(); });
}

void FfmpegRunner::finish(const ProcessExit &exit)
{
    m_killTimer.stop();
    m_result.succeeded = exit.succeeded();
    m_result.exitCode = exit.code;
    m_result.standardError = text::tail(m_result.standardError.append(exit.startError), ErrorTailBytes);
    logInfo("[Nukleus][ffmpeg] Finished with exit code " + std::to_string(exit.code));
    m_process.reset();
    // The handler may start the next run.
    const auto result = std::exchange(m_result, {});
    m_finished(result);
}

StringList FfmpegRunner::encodeArguments(const std::string &input, const std::string &output, int fps, bool loop,
                                         std::optional<int> quality)
{
    StringList arguments{"-hide_banner", "-nostdin", "-v", "error", "-y", "-i", input};
    const auto add = [&arguments](const StringList &values) { arguments.insert(arguments.end(), values.begin(), values.end()); };
    if (loop) {
        // The backward copy drops the first frame before reversing (so it does not end on it) and the last frame
        // after (so the turning frame is not repeated); concat then plays both copies in order.
        add({"-filter_complex",
             "[0:v]split[forward][source];"
             "[source]trim=start_frame=1,setpts=PTS-STARTPTS,reverse,trim=start_frame=1,setpts=PTS-STARTPTS[backward];"
             "[forward][backward]concat=n=2:v=1:a=0[loop]",
             "-map", "[loop]"});
    } else {
        add({"-map", "0:v:0"});
    }
    add({"-an", "-r", std::to_string(fps)});
    add(encoderArguments(output, quality.value_or(DefaultQuality)));
    arguments.push_back(output);
    return arguments;
}
} // namespace nukleus
