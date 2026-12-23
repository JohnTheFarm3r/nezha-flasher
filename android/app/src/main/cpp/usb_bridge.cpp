#include "usb_bridge.h"

#include <arpa/inet.h>
#include <endian.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstring>

#include "diag.h"
#include "util.h"

namespace {

bool RecvAll(int s, void* data, size_t size) {
    auto* p = (char*)data;
    while (size > 0) {
        ssize_t n = TEMP_FAILURE_RETRY(recv(s, p, size, 0));
        if (n <= 0) return false;
        p += n;
        size -= (size_t)n;
    }
    return true;
}

bool SendAll(int s, const void* data, size_t size) {
    auto* p = (const char*)data;
    while (size > 0) {
        ssize_t n = TEMP_FAILURE_RETRY(send(s, p, size, MSG_NOSIGNAL));
        if (n <= 0) return false;
        p += n;
        size -= (size_t)n;
    }
    return true;
}

// Waits for a client, checking quit now and then. Returns -1 when quitting.
int AcceptOne(int listener, const std::atomic<bool>& quit) {
    while (!quit) {
        pollfd p{listener, POLLIN, 0};
        if (poll(&p, 1, 200) <= 0) continue;
        int c = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
        if (c >= 0) return c;
    }
    return -1;
}

bool PeerClosed(int s) {
    pollfd p{s, POLLRDHUP, 0};
    return poll(&p, 1, 0) > 0 && (p.revents & (POLLRDHUP | POLLHUP | POLLERR));
}

struct AdbMessage {
    uint32_t command, arg0, arg1, length, check, magic;
};
static_assert(sizeof(AdbMessage) == 24);
constexpr uint32_t kAdbMaxPayload = 1024 * 1024;

}  // namespace

// ---------- ADB ----------

UsbDevice::UsbDevice(std::string n, std::string s, UsbKind k, int fd, int in, int out, int packetSize)
    : name(std::move(n)), serial(std::move(s)), kind(k), io(fd, (uint8_t)in, (uint8_t)out, packetSize) {
    if (kind != UsbKind::Adb) return;
    static std::atomic<int> counter{0};
    socketPath_ = Narrow(AppDataDir()) + "/usb" + std::to_string(++counter);
    unlink(socketPath_.c_str());
    sockaddr_un a{};
    a.sun_family = AF_UNIX;
    strlcpy(a.sun_path, socketPath_.c_str(), sizeof(a.sun_path));
    listen_ = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (listen_ < 0 || bind(listen_, (sockaddr*)&a, sizeof(a)) != 0 || listen(listen_, 2) != 0)
        Diag(std::string("ADB socket failed: ") + strerror(errno));
    thread_ = std::thread([this] { AdbAccept(); });
}

UsbDevice::~UsbDevice() {
    quit_ = true;
    io.Close();
    if (thread_.joinable()) thread_.join();
    if (listen_ >= 0) close(listen_);
    if (!socketPath_.empty()) unlink(socketPath_.c_str());
}

void UsbDevice::AdbAccept() {
    for (;;) {
        int c = AcceptOne(listen_, quit_);
        if (c < 0) return;
        if (!io.Gone()) AdbSession(c);
        close(c);
    }
}

// Both directions carry the same messages: a 24 byte header, then its payload as a separate transfer on USB.
void UsbDevice::AdbSession(int client) {
    std::atomic<bool> done{false};
    auto stop = [&] { return done.load() || quit_.load(); };
    std::thread fromPhone([&] {
        size_t packet = (size_t)io.PacketSize();
        std::vector<char> head(packet), payload;
        int skipped = 0;
        while (!stop()) {
            int64_t n = io.Read(head.data(), packet, stop);
            if (n < 0) break;
            AdbMessage m;
            memcpy(&m, head.data(), sizeof(m));
            // Leftovers of an earlier connection are dropped until a header is found.
            if (n != sizeof(m) || m.magic != (m.command ^ 0xffffffffu) || m.length > kAdbMaxPayload) {
                if (n > 0 && skipped++ == 0) Diag("ADB: skipping data of an earlier connection");
                continue;
            }
            if (m.length > 0) {
                payload.resize((m.length + packet - 1) / packet * packet);
                if (io.Read(payload.data(), payload.size(), stop) != (int64_t)m.length) {
                    Diag("ADB: incomplete message from the phone");
                    break;
                }
            }
            if (!SendAll(client, &m, sizeof(m)) || (m.length > 0 && !SendAll(client, payload.data(), m.length))) break;
        }
        done = true;
        shutdown(client, SHUT_RDWR);
    });
    std::vector<char> payload;
    AdbMessage m;
    while (!stop() && RecvAll(client, &m, sizeof(m)) && m.length <= kAdbMaxPayload) {
        payload.resize(m.length);
        if (m.length > 0 && !RecvAll(client, payload.data(), m.length)) break;
        if (!io.Write(&m, sizeof(m)) || (m.length > 0 && !io.Write(payload.data(), m.length, true))) break;
    }
    done = true;
    shutdown(client, SHUT_RDWR);
    fromPhone.join();
}

// ---------- devices ----------

namespace usb {
namespace {
std::mutex g_mu;
std::vector<std::shared_ptr<UsbDevice>> g_devices;
std::string g_lastSerial;  // of the phone that was unplugged or restarted last
std::chrono::steady_clock::time_point g_lastGone;

// Right after a restart into sideload, the serial number sometimes cannot be read. The phone is then taken for the
// one that just restarted, if no other is connected.
std::string SerialFor(const std::string& reported) {
    if (!reported.empty()) return reported;
    std::lock_guard<std::mutex> l(g_mu);
    bool recent = std::chrono::steady_clock::now() - g_lastGone < std::chrono::minutes(5);
    if (g_devices.empty() && recent && !g_lastSerial.empty()) return g_lastSerial;
    return "no-serial";
}
}  // namespace

void Attach(const std::string& name, const std::string& reported, UsbKind kind, int fd, int in, int out, int packetSize) {
    std::string serial = SerialFor(reported);
    auto d = std::make_shared<UsbDevice>(name, serial, kind, fd, in, out, packetSize);
    Diag("USB attached: " + serial + (kind == UsbKind::Adb ? ", ADB" : ", fastboot") + (reported.empty() ? ", serial number not readable" : ""));
    std::lock_guard<std::mutex> l(g_mu);
    g_devices.push_back(d);
}

void Detach(const std::string& name) {
    std::shared_ptr<UsbDevice> d;
    {
        std::lock_guard<std::mutex> l(g_mu);
        for (auto it = g_devices.begin(); it != g_devices.end(); ++it)
            if ((*it)->name == name) {
                d = *it;
                g_devices.erase(it);
                g_lastSerial = d->serial;
                g_lastGone = std::chrono::steady_clock::now();
                break;
            }
    }
    if (!d) return;
    Diag("USB detached: " + d->serial);
    d->io.Close();
    while (d.use_count() > 1) usleep(5000);
}

std::vector<std::shared_ptr<UsbDevice>> Devices(UsbKind kind) {
    std::lock_guard<std::mutex> l(g_mu);
    std::vector<std::shared_ptr<UsbDevice>> out;
    for (auto& d : g_devices)
        if (d->kind == kind && !d->leaving && !d->io.Gone()) out.push_back(d);
    return out;
}

std::shared_ptr<UsbDevice> Find(UsbKind kind, const std::string& serial) {
    for (auto& d : Devices(kind))
        if (d->serial == serial) return d;
    return nullptr;
}

}  // namespace usb

// ---------- fastboot ----------

FastbootPort::FastbootPort(std::string serial) : serial_(std::move(serial)) {
    listen_ = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof(a);
    if (listen_ < 0 || bind(listen_, (sockaddr*)&a, sizeof(a)) != 0 || listen(listen_, 1) != 0 || getsockname(listen_, (sockaddr*)&a, &len) != 0)
        Diag(std::string("fastboot port failed: ") + strerror(errno));
    port_ = ntohs(a.sin_port);
    thread_ = std::thread([this] { Accept(); });
}

FastbootPort::~FastbootPort() {
    quit_ = true;
    thread_.join();
    if (listen_ >= 0) close(listen_);
}

void FastbootPort::Accept() {
    for (;;) {
        int c = AcceptOne(listen_, quit_);
        if (c < 0) return;
        timeval limit{5, 0};
        setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
        int one = 1;
        setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        char hello[4];
        // Closing without an answer makes fastboot wait and try again.
        if (auto d = usb::Find(UsbKind::Fastboot, serial_); d && RecvAll(c, hello, 4) && memcmp(hello, "FB", 2) == 0 && SendAll(c, "FB01", 4)) {
            timeval none{0, 0};
            setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &none, sizeof(none));
            Session(c, *d);
        }
        close(c);
    }
}

// fastboot over TCP is the USB protocol with an 8 byte big-endian length before every message.
void FastbootPort::Session(int client, UsbDevice& dev) {
    size_t packet = (size_t)dev.io.PacketSize();
    std::vector<char> buf(1 << 20);
    auto stop = [&] { return quit_.load() || PeerClosed(client); };
    auto readLength = [&](uint64_t& n) {
        uint64_t be;
        if (!RecvAll(client, &be, sizeof(be))) return false;
        n = be64toh(be);
        return true;
    };
    auto forward = [&](const char* data, size_t n) {
        uint64_t be = htobe64(n);
        return SendAll(client, &be, sizeof(be)) && SendAll(client, data, n);
    };
    for (;;) {
        uint64_t n = 0;
        if (!readLength(n) || n == 0 || n > 4096 || !RecvAll(client, buf.data(), n)) return;
        std::string cmd(buf.data(), n);
        bool fromPhone = StartsWith(cmd, "upload") || StartsWith(cmd, "fetch:");
        bool restarts = StartsWith(cmd, "reboot") || cmd == "continue" || cmd == "powerdown";
        if (!dev.io.Write(cmd.data(), cmd.size())) return;
        for (bool answered = false; !answered;) {
            int64_t got = dev.io.Read(buf.data(), packet, stop);
            if (got < 0) {
                if (restarts) dev.leaving = true;
                return;
            }
            if (got < 4) return;
            std::string head(buf.data(), 4);
            // Before the answer reaches fastboot, so it cannot connect again to a phone that is about to restart.
            if (restarts && head == "OKAY") dev.leaving = true;
            if (!forward(buf.data(), (size_t)got)) return;
            if (head == "OKAY" || head == "FAIL") answered = true;
            if (head != "DATA") continue;
            uint64_t left = strtoull(std::string(buf.data() + 4, (size_t)std::min<int64_t>(got - 4, 8)).c_str(), nullptr, 16);
            while (left > 0 && fromPhone) {
                size_t want = (size_t)std::min<uint64_t>(left, buf.size());
                int64_t r = dev.io.Read(buf.data(), (want + packet - 1) / packet * packet, stop);
                if (r <= 0 || (uint64_t)r > left || !forward(buf.data(), (size_t)r)) return;
                left -= (uint64_t)r;
            }
            while (left > 0) {
                uint64_t part = 0;
                if (!readLength(part) || part > left) return;
                left -= part;
                while (part > 0) {
                    size_t chunk = (size_t)std::min<uint64_t>(part, buf.size());
                    if (!RecvAll(client, buf.data(), chunk) || !dev.io.Write(buf.data(), chunk)) return;
                    part -= chunk;
                }
            }
        }
    }
}
