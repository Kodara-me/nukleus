#pragma once

#include "ChildProcess.h"
#include "Timer.h"

#include <nukleus/protocol/ModelOptions.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace nukleus
{
struct FfmpegResult
{
    bool succeeded = false;
    int exitCode = -1;
    StringList arguments;
    std::string standardError; // Its trailing 4096 bytes.
    std::string outputPath;
};

// ffmpeg, the optional runtime tool that post-processes video jobs (ping-pong loops, MP4 encoding): found on
// PATH or named by NUKLEUS_FFMPEG, and run one at a time with an argument list, never through a shell.
class FfmpegRunner
{
public:
    using FinishedHandler = std::function<void(const FfmpegResult &)>;

    FfmpegRunner(boost::asio::io_context &context, std::string executable, FinishedHandler finished);

    // The executable resolves and answers -version; the answer is kept until the resolved file changes.
    bool isAvailable() const;
    bool isRunning() const { return m_process != nullptr; }
    std::string commandLine(const StringList &arguments) const { return quotedCommandLine(program(), arguments); }
    // Starts ffmpeg, and reports the result once it exits, from the event loop; false when one is running.
    bool run(const StringList &arguments, const std::string &outputPath);
    // Stops the running ffmpeg; the result then reports a failure.
    void cancel();

    // Arguments that encode input into output (in the container its extension names, at fps: WebM as VP9, animated
    // WebP, AVI as MJPEG, MP4 as H.264 in yuv420p with its index first). With loop, the output plays input
    // forward then backward, without repeating the last frame or ending on the first: 2N - 2 frames from N.
    // quality (0-100, higher is better) is the request's compressionQuality, mapped onto the encoder's scale;
    // without it, every encoder uses the equivalent of 90.
    static StringList encodeArguments(const std::string &input, const std::string &output, int fps, bool loop,
                                      std::optional<int> quality = std::nullopt);

private:
    // The resolved executable, or its name as given when it does not resolve.
    files::Path program() const;
    void finish(const ProcessExit &exit);

    boost::asio::io_context &m_context;
    std::string m_executable;
    FinishedHandler m_finished;
    std::unique_ptr<ChildProcess> m_process; // Set while a run is in progress.
    Timer m_killTimer;
    FfmpegResult m_result;
    mutable files::Path m_probedPath;
    mutable std::filesystem::file_time_type m_probedModified;
    mutable bool m_probedAvailable = false;
};
} // namespace nukleus
