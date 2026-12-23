#include "usb_io.h"

#include <linux/usbdevice_fs.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <deque>
#include <memory>

#include "diag.h"

// Larger buffers can fail on hosts that need contiguous memory for each transfer.
static constexpr size_t kChunk = 16 * 1024;
static constexpr size_t kInFlight = 32;

struct UsbIo::Request {
    bool done = false, submitted = false, discarded = false;
    usbdevfs_urb urb{};
};

UsbIo::UsbIo(int fd, uint8_t in, uint8_t out, int packetSize) : fd_(fd), wake_(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)), in_(in), out_(out), packet_(packetSize) {
    reaper_ = std::thread([this] { Reap(); });
}

UsbIo::~UsbIo() {
    Close();
    // Every caller waits for its own requests, so none are pending once they returned.
    while (pending_ > 0) usleep(1000);
    quit_ = true;
    uint64_t one = 1;
    write(wake_, &one, sizeof(one));
    reaper_.join();
    close(wake_);
}

void UsbIo::Close() {
    gone_ = true;
    std::lock_guard<std::mutex> l(mu_);
    cv_.notify_all();
}

void UsbIo::ClearHalt(uint8_t endpoint) {
    unsigned int ep = endpoint;
    ioctl(fd_, USBDEVFS_CLEAR_HALT, &ep);
}

bool UsbIo::Submit(Request& r) {
    if (gone_) return false;
    r.urb.type = USBDEVFS_URB_TYPE_BULK;
    r.urb.usercontext = &r;
    std::lock_guard<std::mutex> l(mu_);
    if (TEMP_FAILURE_RETRY(ioctl(fd_, USBDEVFS_SUBMITURB, &r.urb)) != 0) {
        Diag(std::string("USB: transfer refused, ") + strerror(errno));
        if (errno == ENODEV || errno == ESHUTDOWN) gone_ = true;
        return false;
    }
    r.submitted = true;
    pending_++;
    return true;
}

// The only thread that collects finished transfers, whichever thread started them.
void UsbIo::Reap() {
    while (!quit_) {
        pollfd p[2] = {{fd_, POLLOUT, 0}, {wake_, POLLIN, 0}};
        // Once the device is gone its descriptor always reports an error; the rest is collected without waiting for it.
        poll(p, 2, pending_ > 0 && gone_ ? 5 : 1000);
        if (quit_) break;
        bool any = false;
        for (;;) {
            usbdevfs_urb* urb = nullptr;
            if (ioctl(fd_, USBDEVFS_REAPURBNDELAY, &urb) != 0) {
                if (errno == ENODEV) gone_ = true;
                break;
            }
            any = true;
            std::lock_guard<std::mutex> l(mu_);
            ((Request*)urb->usercontext)->done = true;
            pending_--;
            cv_.notify_all();
        }
        if ((p[0].revents & (POLLERR | POLLHUP)) && !any) {
            gone_ = true;
            cv_.notify_all();
            usleep(20000);
        }
    }
}

void UsbIo::Discard(Request& r) {
    if (!r.submitted || r.done || r.discarded) return;
    r.discarded = true;
    ioctl(fd_, USBDEVFS_DISCARDURB, &r.urb);
}

// Returns once the kernel no longer uses the request's memory.
void UsbIo::Wait(Request& r, const std::function<bool()>& stop) {
    if (!r.submitted) return;
    std::unique_lock<std::mutex> l(mu_);
    while (!r.done) {
        if (gone_ || (stop && stop())) Discard(r);
        cv_.wait_for(l, std::chrono::milliseconds(100));
    }
}

bool UsbIo::Write(const void* data, size_t size, bool zeroPacket) {
    std::deque<std::unique_ptr<Request>> queue;
    size_t pos = 0;
    bool zero = zeroPacket && size > 0 && size % packet_ == 0;
    bool ok = true;
    auto finishFirst = [&] {
        Request& r = *queue.front();
        Wait(r, nullptr);
        if (r.urb.status != 0 || r.urb.actual_length != r.urb.buffer_length) {
            if (ok && !gone_) Diag("USB: write failed, status " + std::to_string(r.urb.status));
            if (r.urb.status == -EPIPE) ClearHalt(out_);
            ok = false;
        }
        queue.pop_front();
    };
    while (ok && (pos < size || zero)) {
        auto r = std::make_unique<Request>();
        size_t n = std::min(kChunk, size - pos);
        if (pos == size) zero = false;
        r->urb.endpoint = out_;
        r->urb.buffer = (char*)data + pos;
        r->urb.buffer_length = (int)n;
        if (!Submit(*r)) {
            ok = false;
            break;
        }
        pos += n;
        queue.push_back(std::move(r));
        if (queue.size() >= kInFlight) finishFirst();
    }
    if (!ok)
        for (auto& r : queue) {
            std::lock_guard<std::mutex> l(mu_);
            Discard(*r);
        }
    while (!queue.empty()) finishFirst();
    return ok;
}

int64_t UsbIo::Read(void* data, size_t size, const std::function<bool()>& stop) {
    size_t total = 0;
    while (total < size) {
        Request r;
        size_t n = std::min(kChunk, size - total);
        r.urb.endpoint = in_;
        r.urb.buffer = (char*)data + total;
        r.urb.buffer_length = (int)n;
        if (!Submit(r)) return -1;
        Wait(r, stop);
        if (r.urb.status == -EPIPE) ClearHalt(in_);
        // A cancelled transfer that had already received its data still counts.
        if (r.urb.status != 0 || (r.discarded && r.urb.actual_length == 0)) return -1;
        total += r.urb.actual_length;
        if ((size_t)r.urb.actual_length < n) break;
    }
    return (int64_t)total;
}
