#include "job.h"

Job::Job(std::string title) {
    s_.title = std::move(title);
    s_.running = true;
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
    s_.hint.clear();
}

void Job::Skip(int i, const std::string& detail) {
    std::lock_guard<std::mutex> l(mu_);
    s_.steps[i].state = StepState::Skipped;
    if (!detail.empty()) s_.steps[i].detail = detail;
}

bool Job::Fail(const std::string& message) {
    std::lock_guard<std::mutex> l(mu_);
    for (auto& st : s_.steps)
        if (st.state == StepState::Running) st.state = StepState::Failed;
    s_.error = message;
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
    if (s_.log.size() > 4000) s_.log.erase(s_.log.begin(), s_.log.begin() + 1000);
}

void Job::Hint(const std::string& text) {
    std::lock_guard<std::mutex> l(mu_);
    s_.hint = text;
}

void Job::SetCancellable(bool c) {
    std::lock_guard<std::mutex> l(mu_);
    s_.cancellable = c;
}

void Job::Finish(bool ok, const std::string& note) {
    std::lock_guard<std::mutex> l(mu_);
    s_.running = false;
    s_.finished = true;
    s_.success = ok;
    s_.resultNote = note;
    s_.hint.clear();
}
