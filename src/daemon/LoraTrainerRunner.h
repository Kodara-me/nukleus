#pragma once

#include "ChildProcess.h"
#include "ProcessTree.h"
#include "ToolOutput.h"

#include <nukleus/protocol/ModelOptions.h>
#include <nukleus/protocol/Progress.h>

#include <functional>
#include <map>
#include <memory>
#include <string>

namespace nukleus
{
struct LoraTrainerResult
{
    bool succeeded = false;
    bool canceled = false;
    int exitCode = -1;
    std::string command;       // The command line that ran.
    std::string standardError; // Its trailing error output.
};

// Runs kohya-ss/sd-scripts' sdxl_train_network.py with the Python of the virtual environment installed beside it,
// in a process tree of its own (ProcessTree) that is ended with the run. Reads the progress bar of the training
// steps.
class LoraTrainerRunner
{
public:
    struct Events
    {
        // Training steps only; the stages around them are the caller's.
        std::function<void(const Progress &)> progress;
        // Called once per run, after the trainer and every process it started have ended.
        std::function<void(const LoraTrainerResult &)> finished;
    };

    LoraTrainerRunner(boost::asio::io_context &context, files::Path trainerDirectory, Events events);

    const files::Path &directory() const { return m_directory; }
    files::Path scriptPath() const { return m_directory / "sdxl_train_network.py"; }
    files::Path pythonPath() const;
    // True when the directory holds the script and a Python that exits with code 0 on --version. Runs the Python
    // once and waits for it, so call it at startup only.
    bool isReady() const;
    // Starts the trainer: the script and then arguments, with environment added to the service's own. The progress
    // reports step counts out of totalSteps. Returns false when a run is in progress.
    bool run(const StringList &arguments, const files::Path &workingDirectory,
             const std::map<std::string, std::string> &environment, int totalSteps);
    // Stops the run's whole process tree; the result follows with canceled set.
    void cancel();
    bool isRunning() const { return m_process != nullptr; }
    std::string commandLine(const StringList &arguments) const;

private:
    StringList scriptArguments(const StringList &arguments) const;
    void readOutput(std::string_view bytes, bool standardError);
    void processLine(const std::string &line, bool standardError);
    void reportStep(int step);
    void processFinished(const ProcessExit &exit);
    void finish();

    boost::asio::io_context &m_context;
    files::Path m_directory;
    Events m_events;
    // Set while a run is in progress. The tree goes first: it kills whatever remains of the run.
    std::unique_ptr<ChildProcess> m_process;
    std::unique_ptr<ProcessTree> m_tree;
    LineReader m_outputLines;
    LineReader m_errorLines;
    std::string m_command;
    std::string m_standardError;
    ProcessExit m_exit;
    int m_totalSteps = 1;
    int m_lastStep = -1;
    bool m_canceled = false;
    bool m_attachFailed = false;
    bool m_processDone = false;
    bool m_treeEnded = false;
};
} // namespace nukleus
