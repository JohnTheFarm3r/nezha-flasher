#include "job.h"

#include "diag.h"

Job::Job(std::string title) {
    s_.title = std::move(title);
    s_.running = true;
    Diag("=== Job: " + s_.title);
}

JobSnapshot Job::Snapshot() {
    std::lock_guard<std::mutex> l(mu_);
    return s_;
}

int Job::AddStep(const std::string& title, const std::string& detail) {
    std::lock_guard<std::mutex> l(mu_);
    s_.steps.push_back({title, detail});
    return (int)s_.steps.size() - 1;
}

void Job::Begin(int i, const std::string& detail) {
    std::lock_guard<std::mutex> l(mu_);
    s_.steps[i].state = StepState::Running;
    s_.steps[i].progress = -1.0f;
    if (!detail.empty()) s_.steps[i].detail = detail;
    Diag("Step started: " + s_.steps[i].title + (detail.empty() ? "" : " (" + detail + ")"));
    s_.activity = s_.steps[i].title;
    s_.hint.clear();
}

void Job::Progress(int i, float p, const std::string& detail) {
    std::lock_guard<std::mutex> l(mu_);
    s_.steps[i].progress = p;
    if (!detail.empty()) s_.steps[i].detail = detail;
}

void Job::Done(int i, const std::string& detail) {
    std::lock_guard<std::mutex> l(mu_);
    s_.steps[i].state = StepState::Done;
    s_.steps[i].progress = 1.0f;
    if (!detail.empty()) s_.steps[i].detail = detail;
    Diag("Step done: " + s_.steps[i].title + (detail.empty() ? "" : " (" + detail + ")"));
    s_.hint.clear();
}

void Job::Skip(int i, const std::string& detail) {
    std::lock_guard<std::mutex> l(mu_);
    s_.steps[i].state = StepState::Skipped;
    if (!detail.empty()) s_.steps[i].detail = detail;
    Diag("Step skipped: " + s_.steps[i].title + (detail.empty() ? "" : " (" + detail + ")"));
}

void Job::FailStep(int i, const std::string& detail) {
    std::lock_guard<std::mutex> l(mu_);
    s_.steps[i].state = StepState::Failed;
    if (!detail.empty()) s_.steps[i].detail = detail;
    Diag("Step failed: " + s_.steps[i].title + (detail.empty() ? "" : " (" + detail + ")"));
    s_.hint.clear();
}

bool Job::Fail(const std::string& message) {
    std::lock_guard<std::mutex> l(mu_);
    for (auto& st : s_.steps)
        if (st.state == StepState::Running) st.state = StepState::Failed;
    s_.error = message;
    for (auto& st : s_.steps)
        if (st.state == StepState::Failed) Diag("Step failed: " + st.title);
    Diag("Job failed: " + message);
    s_.log.push_back("Error: " + message);
    s_.running = false;
    s_.finished = true;
    s_.success = false;
    s_.hint.clear();
    return false;
}

void Job::Log(const std::string& line) {
    std::lock_guard<std::mutex> l(mu_);
    s_.log.push_back(line);
    Diag("  " + line);
    if (s_.log.size() > 4000) s_.log.erase(s_.log.begin(), s_.log.begin() + 1000);
}

void Job::LogUpdate(const std::string& line, const std::string& prefix) {
    std::lock_guard<std::mutex> l(mu_);
    if (!s_.log.empty() && s_.log.back().rfind(prefix, 0) == 0) s_.log.back() = line;
    else s_.log.push_back(line);
}

void Job::Hint(const std::string& text, bool replug) {
    std::lock_guard<std::mutex> l(mu_);
    s_.hint = text;
    s_.hintReplug = replug;
    if (!text.empty()) Diag("Shown to user: " + text);
}

void Job::SetCancellable(bool c) {
    std::lock_guard<std::mutex> l(mu_);
    s_.cancellable = c;
}

bool Job::AskRetry(const std::string& message) {
    std::unique_lock<std::mutex> l(mu_);
    s_.prompt = message;  // a hint still applies and stays shown above it
    answer_ = 0;
    Diag("Asked user: " + message);
    cv_.wait(l, [&] { return answer_ != 0; });
    s_.prompt.clear();
    bool retry = answer_ > 0;
    Diag(retry ? "User pressed Check again" : "User pressed Stop");
    return retry;
}

void Job::Answer(bool retry) {
    {
        std::lock_guard<std::mutex> l(mu_);
        if (s_.prompt.empty()) return;
        answer_ = retry ? 1 : -1;
    }
    cv_.notify_all();
}

int Job::AskChoice(const std::string& message, const std::vector<std::string>& choices) {
    std::unique_lock<std::mutex> l(mu_);
    s_.prompt = message;
    s_.choices = choices;
    answer_ = 0;
    Diag("Asked user: " + message);
    cv_.wait(l, [&] { return answer_ != 0; });
    s_.prompt.clear();
    s_.choices.clear();
    int index = answer_ > 0 ? answer_ - 1 : -1;
    Diag(index >= 0 && index < (int)choices.size() ? "User pressed " + choices[index] : std::string("No answer, the flasher is closing"));
    return index;
}

void Job::Choose(int index) {
    {
        std::lock_guard<std::mutex> l(mu_);
        if (s_.choices.empty()) return;
        answer_ = index + 1;
    }
    cv_.notify_all();
}

void Job::Finish(bool ok, const std::string& note) {
    std::lock_guard<std::mutex> l(mu_);
    s_.running = false;
    s_.finished = true;
    s_.success = ok;
    s_.resultNote = note;
    Diag(std::string("Job finished: ") + (ok ? "success" : "stopped") + (note.empty() ? "" : " (" + note + ")"));
    s_.hint.clear();
}
