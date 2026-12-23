#include "proc.h"

#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <csignal>
#include <unistd.h>

#include <algorithm>
#include <cstring>
#include <ctime>
#include <mutex>
#include <thread>

#include "diag.h"
#include "platform_tools.h"
#include "usb_bridge.h"
#include "util.h"

namespace {

using OnLine = std::function<void(const std::string&)>;

std::string ReplaceAll(std::string s, const std::string& from, const std::string& to) {
    for (size_t p = 0; !from.empty() && (p = s.find(from, p)) != std::string::npos; p += to.size()) s.replace(p, from.size(), to);
    return s;
}

std::vector<std::string> Environment() {
    std::string dir = Narrow(AppDataDir());
    std::string tmp = dir + "/tmp";
    EnsureDir(Widen(tmp));
    // HOME holds the key the phone remembers this device by. The adb server listens on a file only this app can reach.
    // Without the port limit, adb would list this device itself while its wireless debugging is on.
    return {"HOME=" + dir, "TMPDIR=" + tmp, "ADB_SERVER_SOCKET=localfilesystem:" + dir + "/adb", "ADB_LIBUSB=0", "ADB_LOCAL_TRANSPORT_MAX_PORT=0", "PATH=/system/bin"};
}

// Runs a program. giveUp is asked twice a second and ends the program when it returns true.
ProcessResult Run(const std::string& exe, const std::vector<std::string>& args, const OnLine& onLine, const std::wstring& stdoutFile,
                  const std::function<void(uint64_t)>& onBytes, const std::function<bool()>& giveUp = nullptr) {
    ProcessResult res;
    bool toFile = !stdoutFile.empty();
    int err[2], out[2] = {-1, -1};
    if (pipe2(err, O_CLOEXEC) != 0) return res;
    if (toFile && pipe2(out, O_CLOEXEC) != 0) {
        close(err[0]);
        close(err[1]);
        return res;
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&actions, toFile ? out[1] : err[1], 1);
    posix_spawn_file_actions_adddup2(&actions, err[1], 2);
    posix_spawnattr_t attr;
    posix_spawnattr_init(&attr);
    sigset_t none, defaults;
    sigemptyset(&none);
    sigemptyset(&defaults);
    for (int s : {SIGPIPE, SIGCHLD, SIGHUP, SIGINT, SIGQUIT, SIGTERM}) sigaddset(&defaults, s);
    posix_spawnattr_setsigmask(&attr, &none);
    posix_spawnattr_setsigdefault(&attr, &defaults);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);

    std::vector<char*> argv = {(char*)exe.c_str()}, envp;
    for (auto& a : args) argv.push_back((char*)a.c_str());
    argv.push_back(nullptr);
    auto env = Environment();
    for (auto& e : env) envp.push_back(e.data());
    envp.push_back(nullptr);
    pid_t pid = -1;
    int rc = posix_spawn(&pid, exe.c_str(), &actions, &attr, argv.data(), envp.data());
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attr);
    close(err[1]);
    if (toFile) close(out[1]);
    if (rc != 0) {
        close(err[0]);
        if (toFile) close(out[0]);
        res.output = "Could not start " + exe + ": " + strerror(rc);
        return res;
    }
    res.started = true;

    std::thread fileThread;
    if (toFile)
        fileThread = std::thread([&] {
            int f = open(Narrow(stdoutFile).c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
            std::vector<char> buf(1 << 20);
            uint64_t total = 0;
            ssize_t n;
            while ((n = TEMP_FAILURE_RETRY(read(out[0], buf.data(), buf.size()))) > 0) {
                for (ssize_t w = 0; f >= 0 && w < n;) {
                    ssize_t r = TEMP_FAILURE_RETRY(write(f, buf.data() + w, (size_t)(n - w)));
                    if (r <= 0) {  // full: the caller sees the size is wrong
                        close(f);
                        f = -1;
                    } else {
                        w += r;
                    }
                }
                total += (uint64_t)n;
                if (onBytes) onBytes(total);
            }
            if (f >= 0) close(f);
        });

    std::string cur;
    auto flush = [&] {
        if (!cur.empty() && onLine) onLine(cur);
        cur.clear();
    };
    char buf[4096];
    for (;;) {
        pollfd p{err[0], POLLIN, 0};
        int ready = poll(&p, 1, 500);
        if (ready == 0) {
            if (giveUp && giveUp()) {
                kill(pid, SIGKILL);
                break;
            }
            continue;
        }
        ssize_t n = TEMP_FAILURE_RETRY(read(err[0], buf, sizeof(buf)));
        if (n <= 0) break;
        res.output.append(buf, (size_t)n);
        for (ssize_t i = 0; i < n; i++) {
            if (buf[i] == '\n' || buf[i] == '\r') flush();
            else cur += buf[i];
        }
    }
    flush();
    if (fileThread.joinable()) fileThread.join();
    int status = 0;
    TEMP_FAILURE_RETRY(waitpid(pid, &status, 0));
    res.exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    close(err[0]);
    if (toFile) close(out[0]);
    return res;
}

int64_t Now() {
    timespec t;
    clock_gettime(CLOCK_BOOTTIME, &t);
    return t.tv_sec;
}

// ---------- adb ----------

ProcessResult Adb(const std::string& exe, std::vector<std::string> args, const OnLine& onLine, const std::wstring& stdoutFile,
                  const std::function<void(uint64_t)>& onBytes) {
    if (!args.empty() && args[0] == "devices") {
        auto devs = usb::Devices(UsbKind::Adb);
        if (devs.empty()) {
            ProcessResult none;
            none.started = true;
            none.exitCode = 0;
            return none;
        }
        auto r = Run(exe, args, nullptr, L"", nullptr);
        for (auto& d : devs) {
            // adb is told about each phone once, and again when it has lost it. Connecting waits until the phone
            // allows USB debugging, so it runs on its own.
            if (r.output.find(d->Address()) == std::string::npos && Now() - d->lastConnect > 12) {
                d->lastConnect = Now();
                std::thread([exe, address = d->Address()] {
                    auto c = Run(exe, {"connect", address}, nullptr, L"", nullptr);
                    Diag("adb connect: " + Trim(ReplaceAll(c.output, address, "phone")));
                }).detach();
            }
            r.output = ReplaceAll(r.output, d->Address(), d->serial);
        }
        // Phones that were unplugged stay in adb's list as offline until they are removed.
        for (auto& line : SplitLines(r.output)) {
            auto end = line.find_first_of(" \t");
            if (!StartsWith(line, "localfilesystem:") || end == std::string::npos) continue;
            Run(exe, {"disconnect", line.substr(0, end)}, nullptr, L"", nullptr);
        }
        return r;
    }
    std::string address, serial;
    if (args.size() > 1 && args[0] == "-s") {
        serial = args[1];
        auto d = usb::Find(UsbKind::Adb, serial);
        if (!d) {
            ProcessResult gone;
            gone.started = true;
            gone.exitCode = 1;
            gone.output = "error: device '" + serial + "' not found\n";
            if (onLine) onLine(Trim(gone.output));
            return gone;
        }
        args[1] = address = d->Address();
    }
    OnLine shown;
    if (onLine) shown = [&](const std::string& l) { onLine(ReplaceAll(l, address, serial)); };
    auto r = Run(exe, args, shown, stdoutFile, onBytes);
    r.output = ReplaceAll(r.output, address, serial);
    return r;
}

// ---------- fastboot ----------

ProcessResult Fastboot(const std::string& exe, std::vector<std::string> args, const OnLine& onLine) {
    static std::mutex mu;  // a phone answers one fastboot at a time
    std::lock_guard<std::mutex> lock(mu);
    if (!args.empty() && args[0] == "devices") {
        ProcessResult r;
        r.started = true;
        r.exitCode = 0;
        for (auto& d : usb::Devices(UsbKind::Fastboot)) r.output += d->serial + "\tfastboot\n";
        return r;
    }
    if (args.size() < 2 || args[0] != "-s") return Run(exe, args, onLine, L"", nullptr);
    std::string serial = args[1];
    FastbootPort port(serial);
    std::string address = "tcp:127.0.0.1:" + std::to_string(port.Port());
    args[1] = address;
    OnLine shown;
    if (onLine) shown = [&](const std::string& l) { onLine(ReplaceAll(l, address, serial)); };
    // fastboot waits forever for a phone that is gone. That is wanted during an update, which restarts the phone itself.
    bool update = std::find(args.begin(), args.end(), "update") != args.end();
    bool query = args.size() > 2 && args[2] == "getvar";
    int64_t seen = Now();
    auto giveUp = [&] {
        if (update) return false;
        if (usb::Find(UsbKind::Fastboot, serial)) seen = Now();
        return Now() - seen >= (query ? 3 : 20);
    };
    auto r = Run(exe, args, shown, L"", nullptr, giveUp);
    r.output = ReplaceAll(r.output, address, serial);
    return r;
}

}  // namespace

ProcessResult RunProcess(const std::wstring& exe, const std::vector<std::string>& args, const OnLine& onLine, const std::wstring& stdoutFile,
                         const std::function<void(uint64_t)>& onBytes) {
    std::string path = Narrow(exe);
    bool fastboot = path.find("libfastboot") != std::string::npos;
    return fastboot ? Fastboot(path, args, onLine) : Adb(path, args, onLine, stdoutFile, onBytes);
}
