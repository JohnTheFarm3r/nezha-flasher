#pragma once
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "usb_io.h"

// Without root, only the app itself can use a USB device, not the adb and fastboot programs it starts. The app moves
// their data between USB and a local socket instead: adb connects to a socket file in the app's private folder, and
// fastboot uses its own TCP protocol on a loopback port that is open only while fastboot runs.

enum class UsbKind { Adb, Fastboot };

class UsbDevice {
public:
    UsbDevice(std::string name, std::string serial, UsbKind kind, int fd, int in, int out, int packetSize);
    ~UsbDevice();

    const std::string name, serial;
    const UsbKind kind;
    UsbIo io;
    std::atomic<bool> leaving{false};  // told to restart into another mode; not used again

    // ADB only
    std::string Address() const { return "localfilesystem:" + socketPath_; }
    int64_t lastConnect = 0;  // when adb was last told to connect, seconds

private:
    void AdbAccept();
    void AdbSession(int client);

    std::string socketPath_;
    int listen_ = -1;
    std::atomic<bool> quit_{false};
    std::thread thread_;
};

namespace usb {

void Attach(const std::string& name, const std::string& serial, UsbKind kind, int fd, int in, int out, int packetSize);
void Detach(const std::string& name);  // returns when the device's descriptor is no longer used
std::vector<std::shared_ptr<UsbDevice>> Devices(UsbKind kind);
std::shared_ptr<UsbDevice> Find(UsbKind kind, const std::string& serial);

}  // namespace usb

// Loopback port that fastboot connects to for one phone. The phone may restart into fastbootd while fastboot runs:
// connections are refused until it is back.
class FastbootPort {
public:
    explicit FastbootPort(std::string serial);
    ~FastbootPort();
    int Port() const { return port_; }

private:
    void Accept();
    void Session(int client, UsbDevice& dev);

    std::string serial_;
    int listen_ = -1, port_ = 0;
    std::atomic<bool> quit_{false};
    std::thread thread_;
};
