// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Juan Sánchez Jurado
#include "picobridge.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

#include "i18n.h"
#include "tinyelf_program.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace vcs {

namespace {

#ifdef _WIN32
class WindowsSerial : public SerialLink {
 public:
  explicit WindowsSerial(HANDLE handle) : handle_(handle) {}
  ~WindowsSerial() override { CloseHandle(handle_); }
  bool write(const uint8_t* bytes, size_t count) override {
    while (count > 0) {
      DWORD written = 0;
      if (!WriteFile(handle_, bytes, (DWORD)count, &written, nullptr) || written == 0) return false;
      bytes += written, count -= written;
    }
    return true;
  }
  int read(uint8_t* bytes, size_t capacity, int timeoutMs) override {
    COMMTIMEOUTS timeouts = {};
    timeouts.ReadIntervalTimeout = MAXDWORD;  // with the two below: return as soon as bytes arrive
    timeouts.ReadTotalTimeoutMultiplier = MAXDWORD;
    timeouts.ReadTotalTimeoutConstant = (DWORD)std::max(1, timeoutMs);
    timeouts.WriteTotalTimeoutConstant = 2000;
    SetCommTimeouts(handle_, &timeouts);
    DWORD got = 0;
    if (!ReadFile(handle_, bytes, (DWORD)capacity, &got, nullptr)) return -1;
    return (int)got;
  }

 private:
  HANDLE handle_;
};
#else
class PosixSerial : public SerialLink {
 public:
  explicit PosixSerial(int descriptor) : descriptor_(descriptor) {}
  ~PosixSerial() override { close(descriptor_); }
  bool write(const uint8_t* bytes, size_t count) override {
    while (count > 0) {
      ssize_t written = ::write(descriptor_, bytes, count);
      if (written < 0 && errno == EINTR) continue;
      if (written < 0 && errno == EAGAIN) {
        pollfd waitFor = {descriptor_, POLLOUT, 0};
        if (poll(&waitFor, 1, 2000) <= 0) return false;
        continue;
      }
      if (written <= 0) return false;
      bytes += written, count -= (size_t)written;
    }
    return true;
  }
  int read(uint8_t* bytes, size_t capacity, int timeoutMs) override {
    pollfd waitFor = {descriptor_, POLLIN, 0};
    int ready = poll(&waitFor, 1, timeoutMs);
    if (ready == 0) return 0;
    if (ready < 0) return errno == EINTR ? 0 : -1;
    if (waitFor.revents & (POLLERR | POLLHUP | POLLNVAL)) return -1;
    ssize_t got = ::read(descriptor_, bytes, capacity);
    if (got < 0) return errno == EAGAIN || errno == EINTR ? 0 : -1;
    return got == 0 ? -1 : (int)got;
  }

 private:
  int descriptor_;
};
#endif

bool fail(std::string* error, const std::string& message) {
  if (error) *error = message;
  return false;
}

std::string hex(int value, int digits) {
  char text[8];
  snprintf(text, sizeof text, "%0*X", digits, value);
  return text;
}

}  // namespace

std::vector<std::string> serialPortCandidates() {
  std::vector<std::string> ports;
#ifdef _WIN32
  for (int number = 1; number <= 64; number++) {
    std::string name = "COM" + std::to_string(number);
    char target[256];
    if (QueryDosDeviceA(name.c_str(), target, sizeof target)) ports.push_back(name);
  }
#else
#ifdef __APPLE__
  const char* prefix = "cu.usbmodem";
#else
  const char* prefix = "ttyACM";
#endif
  std::error_code error;
  for (auto& entry : fs::directory_iterator("/dev", error)) {
    std::string name = entry.path().filename().string();
    if (name.rfind(prefix, 0) == 0) ports.push_back(entry.path().string());
  }
  std::sort(ports.begin(), ports.end());
#endif
  return ports;
}

std::unique_ptr<SerialLink> openSerialPort(const std::string& path, std::string* error) {
#ifdef _WIN32
  HANDLE handle = CreateFileA(("\\\\.\\" + path).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
  if (handle == INVALID_HANDLE_VALUE) {
    if (error) *error = F("cannot open {0} (error {1})", {path, std::to_string(GetLastError())});
    return nullptr;
  }
  DCB settings = {};
  settings.DCBlength = sizeof settings;
  GetCommState(handle, &settings);
  settings.BaudRate = 115200, settings.ByteSize = 8, settings.Parity = NOPARITY, settings.StopBits = ONESTOPBIT;
  settings.fBinary = TRUE, settings.fDtrControl = DTR_CONTROL_ENABLE, settings.fRtsControl = RTS_CONTROL_ENABLE;
  settings.fOutxCtsFlow = FALSE, settings.fOutxDsrFlow = FALSE, settings.fOutX = FALSE, settings.fInX = FALSE;
  SetCommState(handle, &settings);
  PurgeComm(handle, PURGE_RXCLEAR | PURGE_TXCLEAR);
  return std::make_unique<WindowsSerial>(handle);
#else
  int descriptor = open(path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
  if (descriptor < 0) {
    if (error) *error = F("cannot open {0} ({1})", {path, std::strerror(errno)});
    return nullptr;
  }
  termios settings = {};
  tcgetattr(descriptor, &settings);
  cfmakeraw(&settings);
  cfsetispeed(&settings, B115200);
  cfsetospeed(&settings, B115200);
  settings.c_cflag |= CLOCAL | CREAD;
  settings.c_cflag &= ~(tcflag_t)CRTSCTS;
  settings.c_cc[VMIN] = 0, settings.c_cc[VTIME] = 0;
  tcsetattr(descriptor, TCSANOW, &settings);
  int lines = TIOCM_DTR | TIOCM_RTS;
  ioctl(descriptor, TIOCMBIS, &lines);
  tcflush(descriptor, TCIOFLUSH);
  return std::make_unique<PosixSerial>(descriptor);
#endif
}

bool PicoBridge::sendLine(const std::string& line) {
  std::string text = line + "\n";
  return link_.write((const uint8_t*)text.data(), text.size());
}

bool PicoBridge::readLine(std::string* line, int timeoutMs) {
  auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
  for (;;) {
    auto newline = std::find(pending_.begin(), pending_.end(), (uint8_t)'\n');
    if (newline != pending_.end()) {
      line->assign(pending_.begin(), newline);
      if (!line->empty() && line->back() == '\r') line->pop_back();
      pending_.erase(pending_.begin(), newline + 1);
      return true;
    }
    int left = (int)std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
    if (left <= 0) return false;
    uint8_t buffer[512];
    int got = link_.read(buffer, sizeof buffer, left);
    if (got < 0) return false;
    pending_.insert(pending_.end(), buffer, buffer + got);
  }
}

// `timeoutMs` without a byte arriving (not for the whole count: a 32 KB read takes a while)
bool PicoBridge::readExactly(uint8_t* bytes, size_t count, int timeoutMs) {
  size_t have = std::min(count, pending_.size());
  std::copy(pending_.begin(), pending_.begin() + (long)have, bytes);
  pending_.erase(pending_.begin(), pending_.begin() + (long)have);
  while (have < count) {
    int got = link_.read(bytes + have, count - have, timeoutMs);
    if (got <= 0) return false;
    have += (size_t)got;
  }
  return true;
}

bool PicoBridge::ping(int timeoutMs) {
  pending_.clear();
  // an empty line first ends anything half-typed before (it answers "ERR unknown command")
  if (!sendLine("") || !sendLine("PING")) return false;
  auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
  std::string line;
  for (;;) {
    int left = (int)std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
    if (left <= 0 || !readLine(&line, left)) return false;
    if (line == "OK PicoBridge") return true;
  }
}

bool PicoBridge::scan(std::vector<int>* addresses, std::string* error) {
  addresses->clear();
  if (!sendLine("SCAN")) return fail(error, T("the PicoBridge does not answer"));
  std::string line;
  while (readLine(&line, 3000)) {
    if (line.rfind("ACK ", 0) == 0) addresses->push_back((int)std::strtol(line.c_str() + 4, nullptr, 16));
    else if (line == "OK") return true;
    else if (line.rfind("ERR", 0) == 0) return fail(error, line);
  }
  if (error) *error = T("the PicoBridge does not answer");
  return false;
}

bool PicoBridge::read(int address, int memoryAddress, int count, std::vector<uint8_t>* bytes, std::string* error) {
  if (!sendLine("READ " + hex(address, 2) + " " + hex(memoryAddress, 4) + " " + std::to_string(count)))
    return fail(error, T("the PicoBridge does not answer"));
  std::string line;
  if (!readLine(&line, 3000)) return fail(error, T("the PicoBridge does not answer"));
  if (line != "OK " + std::to_string(count)) return fail(error, line);
  bytes->resize((size_t)count);
  if (!readExactly(bytes->data(), (size_t)count, 3000)) return fail(error, T("the PicoBridge stopped in the middle of a read"));
  return true;
}

bool PicoBridge::write(int address, int memoryAddress, const uint8_t* bytes, int count, std::string* error) {
  if (!sendLine("WRITE " + hex(address, 2) + " " + hex(memoryAddress, 4) + " " + std::to_string(count)) || !link_.write(bytes, (size_t)count))
    return fail(error, T("the PicoBridge does not answer"));
  std::string line;
  if (!readLine(&line, 3000)) return fail(error, T("the PicoBridge does not answer"));
  if (line != "OK") return fail(error, line);
  return true;
}

SaveKeyPlan planSaveKey(const std::vector<uint8_t>& current, const std::string& fileName, const std::vector<uint8_t>& data, bool mayFormat,
                        std::vector<uint8_t>* after, std::vector<int>* pages, std::string* error) {
  TinyElfDrive drive;
  SaveKeyPlan plan = SaveKeyPlan::Update;
  if (tinyElfDrive(current, &drive)) {
    *after = current;
    if (!tinyElfSaveFile(*after, fileName, data, error)) return SaveKeyPlan::Error;
  } else {
    if (!mayFormat) return SaveKeyPlan::NotFormatted;
    *after = tinyElfSaveKeyImage({{fileName, data}}, error);
    if (after->empty()) return SaveKeyPlan::Error;
    plan = SaveKeyPlan::Format;
  }
  pages->clear();
  for (size_t offset = 0; offset < after->size(); offset += kSaveKeyPage) {
    size_t end = offset + kSaveKeyPage;
    bool same = end <= current.size() && std::equal(after->begin() + (long)offset, after->begin() + (long)end, current.begin() + (long)offset);
    if (!same) pages->push_back((int)offset);
  }
  return plan;
}

SaveKeyWriter::~SaveKeyWriter() { wait(); }

void SaveKeyWriter::log(const std::string& line) {
  std::lock_guard<std::mutex> lock(mutex_);
  log_.push_back(line);
}

std::vector<std::string> SaveKeyWriter::takeLog() {
  std::lock_guard<std::mutex> lock(mutex_);
  std::vector<std::string> lines;
  lines.swap(log_);
  return lines;
}

bool SaveKeyWriter::takeFormatQuestion() {
  std::lock_guard<std::mutex> lock(mutex_);
  bool asked = formatQuestion_;
  formatQuestion_ = false;
  return asked;
}

void SaveKeyWriter::send(const std::string& programPath, const std::string& backupPath, bool mayFormat) {
  if (busy_) return;
  wait();
  programPath_ = programPath, backupPath_ = backupPath, mayFormat_ = mayFormat;
  busy_ = true;
  thread_ = std::thread([this] {
    job();
    busy_ = false;
  });
}

std::unique_ptr<SerialLink> SaveKeyWriter::findBridge() {
  if (testLink_) return std::move(testLink_);
  auto ports = serialPortCandidates();
  std::string failures;
  for (auto& port : ports) {
    std::string error;
    auto link = openSerialPort(port, &error);
    if (!link) {
      failures += (failures.empty() ? "" : "; ") + error;
      continue;
    }
    PicoBridge bridge(*link);
    if (bridge.ping()) {
      log(F("SaveKey: PicoBridge on {0}.", {port}));
      return link;
    }
  }
  if (ports.empty()) log(T("SaveKey: no PicoBridge found: no USB serial port. Plug the Pico in (with the PicoBridge firmware) and try again."));
  else log(F("SaveKey: no PicoBridge found (none of the {0} USB serial ports answered PING).", {std::to_string(ports.size())}));
  if (!failures.empty()) log("SaveKey: " + failures);
  return nullptr;
}

void SaveKeyWriter::job() {
  std::vector<uint8_t> program;
  {
    std::ifstream in(programPath_, std::ios::binary);
    if (!in) {
      log(F("SaveKey: cannot read {0}.", {programPath_}));
      return;
    }
    program.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  }
  auto link = findBridge();
  if (!link) return;
  PicoBridge bridge(*link);
  std::string error;
  std::vector<int> addresses;
  if (!bridge.scan(&addresses, &error)) {
    log(F("SaveKey: {0}.", {error}));
    return;
  }
  if (std::find(addresses.begin(), addresses.end(), kSaveKeyAddress) == addresses.end()) {
    log(T("SaveKey: the PicoBridge sees no SaveKey (nothing answers at I2C address $50). Check the wiring: SDA to GP4, SCL to GP5, 3.3 V and GND."));
    return;
  }
  // its size: what a TinyELF drive says it has, otherwise the 32 KB of a plain SaveKey
  std::vector<uint8_t> header;
  if (!bridge.read(kSaveKeyAddress, 0, 64, &header, &error)) {
    log(F("SaveKey: reading it failed: {0}.", {error}));
    return;
  }
  TinyElfDrive drive;
  int size = tinyElfDrive(header, &drive) ? drive.bytes() : kTinyElfSaveKeyBytes;
  if (size > 32 * 1024) {
    log(F("SaveKey: its TinyELF drive is {0} KB; VCSIDE writes drives of up to 32 KB. Use SaveKey-Manager for this one.", {std::to_string(size / 1024)}));
    return;
  }
  std::vector<uint8_t> current;
  if (!bridge.read(kSaveKeyAddress, 0, size, &current, &error)) {
    log(F("SaveKey: reading it failed: {0}.", {error}));
    return;
  }
  std::vector<uint8_t> after;
  std::vector<int> pages;
  SaveKeyPlan plan = planSaveKey(current, "AUTORUN.BAS", program, mayFormat_, &after, &pages, &error);
  if (plan == SaveKeyPlan::NotFormatted) {
    log(T("SaveKey: it is not formatted for TinyELF (it may hold other games' saves). Nothing written."));
    std::lock_guard<std::mutex> lock(mutex_);
    formatQuestion_ = true;
    return;
  }
  if (plan == SaveKeyPlan::Error) {
    log(F("SaveKey: {0} Nothing written.", {error}));
    return;
  }
  {
    std::error_code ignored;
    fs::create_directories(fs::path(backupPath_).parent_path(), ignored);
    std::ofstream out(backupPath_, std::ios::binary);
    out.write((const char*)current.data(), (long)current.size());
    if (!out) {
      log(F("SaveKey: cannot save what it holds to {0}. Nothing written.", {backupPath_}));
      return;
    }
    log(F("SaveKey: what it held is in {0}.", {backupPath_}));
  }
  if (plan == SaveKeyPlan::Format) log(T("SaveKey: formatting it for TinyELF."));
  for (size_t k = 0; k < pages.size(); k++) {
    if (!bridge.write(kSaveKeyAddress, pages[k], &after[(size_t)pages[k]], kSaveKeyPage, &error)) {
      log(F("SaveKey: writing failed after {0} of {1} pages: {2}. What it held is in {3}.", {std::to_string(k), std::to_string(pages.size()), error, backupPath_}));
      return;
    }
  }
  std::vector<uint8_t> check;
  if (!bridge.read(kSaveKeyAddress, 0, (int)after.size(), &check, &error) || check != after) {
    log(F("SaveKey: what it holds now is not what was written ({0}). What it held is in {1}.", {error.empty() ? T("different bytes") : error, backupPath_}));
    return;
  }
  log(F("SaveKey: E1:AUTORUN.BAS saved ({0} bytes; {1} of {2} pages written, checked). Plug the SaveKey into the right joystick port and start TinyELF Basic on the cartridge: it runs the program.",
        {std::to_string(program.size()), std::to_string(pages.size()), std::to_string(after.size() / kSaveKeyPage)}));
}

}  // namespace vcs
