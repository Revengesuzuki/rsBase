// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "serial.hpp"
#include <algorithm>
#include <cctype>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace rs::serial {

namespace {

#ifdef _WIN32
bool contains_nocase(const std::string& s, const char* part) {
    std::string a = s, b = part;
    for (char& c : a) c = char(std::tolower(static_cast<unsigned char>(c)));
    for (char& c : b) c = char(std::tolower(static_cast<unsigned char>(c)));
    return a.find(b) != std::string::npos;
}

#endif

void usb_first(std::vector<PortInfo>& ports) {
    std::stable_sort(ports.begin(), ports.end(), [](const PortInfo& a, const PortInfo& b) { return a.usb && !b.usb; });
}

} // namespace

bool valid_port_name(const std::string& name) {
#ifdef _WIN32
    if (name.size() < 4 || name.size() > 6 || name.compare(0, 3, "COM") != 0) return false;
    for (size_t i = 3; i < name.size(); ++i)
        if (!std::isdigit(static_cast<unsigned char>(name[i]))) return false;
    const int n = std::stoi(name.substr(3));
    return n >= 1 && n <= 256;
#else
    if (name.size() > 128 || name.compare(0, 5, "/dev/") != 0 || name.find("..") != std::string::npos) return false;
    const std::string rest = name.substr(5);
    if (rest.compare(0, 3, "tty") != 0 && rest.compare(0, 3, "cu.") != 0 && rest.compare(0, 4, "pts/") != 0) return false;
    for (char c : rest)
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '_' && c != '-' && c != '/') return false;
    return true;
#endif
}

#ifdef _WIN32

std::vector<PortInfo> list_ports() {
    std::vector<PortInfo> ports;
    char target[1024];
    for (int i = 1; i <= 256; ++i) {
        const std::string name = "COM" + std::to_string(i);
        if (QueryDosDeviceA(name.c_str(), target, sizeof(target)) == 0) continue;
        PortInfo p;
        p.name = name;
        p.device = target;   // the first of several names separated by NUL
        // drivers of USB serial adapters: FTDI (VCP), Silicon Labs, CDC-ACM (USBSER), Prolific and CH34x; built-in
        // ports (\Device\Serial0) and Bluetooth are not listed here
        p.usb = contains_nocase(p.device, "vcp") || contains_nocase(p.device, "usbser") || contains_nocase(p.device, "slabser")
             || contains_nocase(p.device, "silabser") || contains_nocase(p.device, "prolific") || contains_nocase(p.device, "ch341")
             || contains_nocase(p.device, "usb");
        ports.push_back(p);
    }
    usb_first(ports);
    return ports;
}

Port::~Port() { close(); }

bool Port::is_open() const { return handle_ != nullptr; }

bool Port::open(const std::string& name, std::string& error) {
    close();
    if (!valid_port_name(name)) { error = "not a serial port name"; return false; }
    const std::string path = "\\\\.\\" + name;
    HANDLE h = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD e = GetLastError();
        error = e == ERROR_FILE_NOT_FOUND ? "port not found"
              : e == ERROR_ACCESS_DENIED  ? "port is in use by another program"
              : "cannot open the port (error " + std::to_string(e) + ")";
        return false;
    }
    DCB dcb{};
    dcb.DCBlength = sizeof(dcb);
    if (!GetCommState(h, &dcb)) { CloseHandle(h); error = "not a serial port"; return false; }
    dcb.BaudRate = CBR_9600;
    dcb.ByteSize = 8;
    dcb.Parity = NOPARITY;
    dcb.StopBits = ONESTOPBIT;
    dcb.fBinary = TRUE;
    dcb.fParity = FALSE;
    dcb.fOutxCtsFlow = FALSE;
    dcb.fOutxDsrFlow = FALSE;
    dcb.fDtrControl = DTR_CONTROL_ENABLE;
    dcb.fDsrSensitivity = FALSE;
    dcb.fOutX = FALSE;
    dcb.fInX = FALSE;
    dcb.fRtsControl = RTS_CONTROL_ENABLE;
    dcb.fAbortOnError = FALSE;
    if (!SetCommState(h, &dcb)) { CloseHandle(h); error = "cannot set 9600 baud on the port"; return false; }
    PurgeComm(h, PURGE_RXCLEAR | PURGE_TXCLEAR);
    handle_ = h;
    name_ = name;
    return true;
}

void Port::close() {
    if (handle_) CloseHandle(static_cast<HANDLE>(handle_));
    handle_ = nullptr;
    name_.clear();
}

int Port::read(uint8_t* buf, int size, int timeout_ms) {
    if (!handle_) return -1;
    COMMTIMEOUTS t{};
    // return as soon as a byte arrives, and wait at most timeout_ms for the first one
    t.ReadIntervalTimeout = MAXDWORD;
    t.ReadTotalTimeoutMultiplier = MAXDWORD;
    t.ReadTotalTimeoutConstant = DWORD(std::max(1, timeout_ms));
    t.WriteTotalTimeoutConstant = 1000;
    HANDLE h = static_cast<HANDLE>(handle_);
    if (!SetCommTimeouts(h, &t)) return -1;
    DWORD got = 0;
    if (!ReadFile(h, buf, DWORD(size), &got, nullptr)) return -1;
    return int(got);
}

bool Port::write(const uint8_t* data, int size) {
    if (!handle_) return false;
    DWORD done = 0;
    return WriteFile(static_cast<HANDLE>(handle_), data, DWORD(size), &done, nullptr) && int(done) == size;
}

#else

std::vector<PortInfo> list_ports() {
    std::vector<PortInfo> ports;
    if (DIR* d = opendir("/dev")) {
        while (dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            const bool linux_usb = n.rfind("ttyUSB", 0) == 0 || n.rfind("ttyACM", 0) == 0;
            const bool mac_usb = n.rfind("cu.usbserial", 0) == 0 || n.rfind("cu.usbmodem", 0) == 0
                              || n.rfind("cu.SLAB", 0) == 0 || n.rfind("cu.wchusbserial", 0) == 0;
            if (!linux_usb && !mac_usb) continue;
            PortInfo p;
            p.name = "/dev/" + n;
            p.device = "usb";
            p.usb = true;
            ports.push_back(p);
        }
        closedir(d);
    }
    std::sort(ports.begin(), ports.end(), [](const PortInfo& a, const PortInfo& b) { return a.name < b.name; });
    usb_first(ports);
    return ports;
}

Port::~Port() { close(); }

bool Port::is_open() const { return fd_ >= 0; }

bool Port::open(const std::string& name, std::string& error) {
    close();
    if (!valid_port_name(name)) { error = "not a serial port name"; return false; }
    const int fd = ::open(name.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        error = errno == ENOENT ? "port not found"
              : errno == EACCES ? "no permission for the port (on Linux: add yourself to the dialout group)"
              : errno == EBUSY  ? "port is in use by another program"
              : "cannot open the port (errno " + std::to_string(errno) + ")";
        return false;
    }
    termios tio{};
    if (tcgetattr(fd, &tio) != 0) { ::close(fd); error = "not a serial port"; return false; }
#ifdef TIOCEXCL
    ioctl(fd, TIOCEXCL);   // keeps other programs away from the board
#endif
    cfmakeraw(&tio);
    cfsetispeed(&tio, B9600);
    cfsetospeed(&tio, B9600);
    tio.c_cflag |= CLOCAL | CREAD;
    tio.c_cflag &= ~(CSTOPB | PARENB | CSIZE);
    tio.c_cflag |= CS8;
#ifdef CRTSCTS
    tio.c_cflag &= ~CRTSCTS;
#endif
    tio.c_cc[VMIN] = 0;
    tio.c_cc[VTIME] = 0;
    if (tcsetattr(fd, TCSANOW, &tio) != 0) { ::close(fd); error = "cannot set 9600 baud on the port"; return false; }
    tcflush(fd, TCIOFLUSH);
    fd_ = fd;
    name_ = name;
    return true;
}

void Port::close() {
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
    name_.clear();
}

int Port::read(uint8_t* buf, int size, int timeout_ms) {
    if (fd_ < 0) return -1;
    pollfd p{fd_, POLLIN, 0};
    const int r = poll(&p, 1, std::max(0, timeout_ms));
    if (r < 0) return errno == EINTR ? 0 : -1;
    if (r == 0) return 0;
    if (!(p.revents & POLLIN)) return -1;   // hang-up or error: the board was unplugged
    const ssize_t n = ::read(fd_, buf, size_t(size));
    if (n > 0) return int(n);
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return 0;
    return -1;
}

bool Port::write(const uint8_t* data, int size) {
    if (fd_ < 0) return false;
    int done = 0;
    while (done < size) {
        pollfd p{fd_, POLLOUT, 0};
        if (poll(&p, 1, 1000) <= 0 || !(p.revents & POLLOUT)) return false;
        const ssize_t n = ::write(fd_, data + done, size_t(size - done));
        if (n < 0) { if (errno == EAGAIN || errno == EINTR) continue; return false; }
        done += int(n);
    }
    return true;
}

#endif

} // namespace rs::serial
