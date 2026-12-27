#pragma once
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

enum class StepState { Pending, Running, Done, Failed, Skipped };

struct Step {
    std::string title, detail;
    StepState state = StepState::Pending;
    float progress = -1.0f;  // 0..1, negative when unknown
};

struct JobSnapshot {
    std::string title, activity, hint, error, resultNote;
    std::string prompt;  // set while the job waits for the user to check again or stop
    std::vector<std::string> choices;  // the buttons of a prompt that asks something else
    std::vector<Step> steps;
    std::vector<std::string> log;
    bool running = false, finished = false, success = false, cancellable = true;
    bool hintReplug = false;  // the hint asks to replug the cable, so the do-not-unplug warning is hidden
};

class Job {
public:
    explicit Job(std::string title);
    JobSnapshot Snapshot();

    int AddStep(const std::string& title, const std::string& detail = "");
    void Begin(int step, const std::string& detail = "");
    void Progress(int step, float p, const std::string& detail = "");
    void Done(int step, const std::string& detail = "");
    void Skip(int step, const std::string& detail = "");
    void FailStep(int step, const std::string& detail = "");  // this step did not work, the job goes on
    bool Fail(const std::string& message);  // marks the running step failed, returns false
    void Log(const std::string& line);
    // Replaces the last log line when it starts with prefix, so a progress counter updates in place.
    void LogUpdate(const std::string& line, const std::string& prefix);
    void Hint(const std::string& text, bool replug = false);  // short instruction shown while waiting for the user
    void SetCancellable(bool c);
    // Blocks the job until the user picks Check again (true) or Stop (false).
    bool AskRetry(const std::string& message);
    void Answer(bool retry);
    // Blocks the job until the user picks one of the choices. Returns its index, or -1 when the flasher closes.
    int AskChoice(const std::string& message, const std::vector<std::string>& choices);
    void Choose(int index);
    void Finish(bool ok, const std::string& note = "");

    std::atomic<bool> cancel{false};

private:
    std::mutex mu_;
    std::condition_variable cv_;
    int answer_ = 0;  // 1 check again, -1 stop; for choices the index plus one
    JobSnapshot s_;
};

using JobPtr = std::shared_ptr<Job>;
