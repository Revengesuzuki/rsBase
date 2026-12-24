// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once
// A serial port at 9600 baud, 8 data bits, no parity, 1 stop bit and no flow control, which is what DGT boards use. A
// USB board shows up as a serial port: COM3 on Windows, /dev/ttyUSB0 or /dev/ttyACM0 on Linux, /dev/cu.usbserial-* on
// macOS.
#include <cstdint>
#include <string>
#include <vector>

namespace rs::serial {

struct PortInfo {
    std::string name;     // what open() takes: "COM3", "/dev/ttyUSB0"
    std::string device;   // the system's name for it ("\Device\VCP0", "usb"), shown to the user and used to recognize
                          // USB adapters
    bool usb = false;     // probably a USB adapter; false for built-in, Bluetooth and modem ports
};

// The serial ports that exist now, USB ones first
std::vector<PortInfo> list_ports();

// Is this a port name the app may open? "COM1".."COM256" on Windows, a /dev/tty* or /dev/cu.* path elsewhere
bool valid_port_name(const std::string& name);

class Port {
public:
    Port() = default;
    ~Port();
    Port(const Port&) = delete;
    Port& operator=(const Port&) = delete;

    bool open(const std::string& name, std::string& error);
    void close();
    bool is_open() const;
    // Waits up to timeout_ms for data. Returns the number of bytes read, 0 on timeout, or -1 when the port failed
    // (unplugged).
    int read(uint8_t* buf, int size, int timeout_ms);
    bool write(const uint8_t* data, int size);
    const std::string& name() const { return name_; }

private:
    std::string name_;
#ifdef _WIN32
    void* handle_ = nullptr;
#else
    int fd_ = -1;
#endif
};

} // namespace rs::serial
