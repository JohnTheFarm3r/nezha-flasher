#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

// Bulk transfers on a USB device that Android opened for the app. Reads and writes may run at the same time.
class UsbIo {
public:
    UsbIo(int fd, uint8_t in, uint8_t out, int packetSize);
    ~UsbIo();

    // zeroPacket ends a transfer that fills its last packet with an empty one, as ADB devices expect.
    bool Write(const void* data, size_t size, bool zeroPacket = false);

    // Reads up to size bytes, a multiple of the packet size, and stops at the first short packet.
    // Returns the bytes read, or -1 when the device is gone or stop returned true.
    int64_t Read(void* data, size_t size, const std::function<bool()>& stop);

    void Close();  // cancels everything; later calls fail
    bool Gone() const { return gone_; }
    int PacketSize() const { return packet_; }

private:
    struct Request;
    bool Submit(Request& r);
    void Reap();
    void ClearHalt(uint8_t endpoint);
    void Discard(Request& r);
    void Wait(Request& r, const std::function<bool()>& stop);

    int fd_, wake_;
    uint8_t in_, out_;
    int packet_;
    std::atomic<bool> gone_{false}, quit_{false};
    std::atomic<int> pending_{0};
    std::mutex mu_;
    std::condition_variable cv_;
    std::thread reaper_;
};
