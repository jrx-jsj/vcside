// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Juan Sánchez Jurado
// Writes a TinyELF Basic program onto a real SaveKey through a PicoBridge.
//
// The PicoBridge (Al_Nafuur, part of his SaveKey-Manager) is a Raspberry Pi Pico running a
// plain USB-to-I2C bridge: a USB serial port that takes text commands, PING, SCAN,
// READ <addr> <memaddr> <len> and WRITE <addr> <memaddr> <len> followed by the bytes, and
// talks I2C to the SaveKey's EEPROM. It knows nothing about filesystems: VCSIDE reads the
// SaveKey, saves AUTORUN.BAS on that image as TinyELF's SAVE does (tinyelf_program.h) and
// writes back only the 64-byte pages that changed. A SaveKey that is not formatted for
// TinyELF (a classic one, with games' saves) is only formatted when the user agrees.
// Before writing, what the SaveKey held is kept in a file. Everything runs on a worker
// thread; the UI polls for log lines and for the question.
#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace vcs {

// A serial port, or a stand-in for one in the tests.
class SerialLink {
 public:
  virtual ~SerialLink() = default;
  virtual bool write(const uint8_t* bytes, size_t count) = 0;
  // Up to `capacity` bytes as soon as some arrive; 0 after `timeoutMs` without any, -1 when
  // the port is gone.
  virtual int read(uint8_t* bytes, size_t capacity, int timeoutMs) = 0;
};

// The serial ports a PicoBridge may be on: /dev/cu.usbmodem* (macOS), /dev/ttyACM*
// (Linux), COM1-COM64 (Windows, the ones that exist).
std::vector<std::string> serialPortCandidates();
// Opens one at 115200 baud, raw, with DTR on (the Pico only sends while DTR is set).
std::unique_ptr<SerialLink> openSerialPort(const std::string& path, std::string* error);

// The PicoBridge's command protocol over a link.
class PicoBridge {
 public:
  explicit PicoBridge(SerialLink& link) : link_(link) {}
  bool ping(int timeoutMs = 800);  // "OK PicoBridge"
  bool scan(std::vector<int>* addresses, std::string* error);
  bool read(int address, int memoryAddress, int count, std::vector<uint8_t>* bytes, std::string* error);
  bool write(int address, int memoryAddress, const uint8_t* bytes, int count, std::string* error);  // at most 256 bytes

 private:
  bool sendLine(const std::string& line);
  bool readLine(std::string* line, int timeoutMs);
  bool readExactly(uint8_t* bytes, size_t count, int timeoutMs);
  SerialLink& link_;
  std::vector<uint8_t> pending_;  // read but not used yet
};

constexpr int kSaveKeyAddress = 0x50;  // the SaveKey's EEPROM (TinyELF's E1:)
constexpr int kSaveKeyPage = 64;       // the 24LC256's write page

// What the SaveKey will hold after the program is saved on `current` (what it holds now):
// on a TinyELF drive, the file saved there; otherwise, when `mayFormat`, a fresh 32 KB TinyELF
// drive with the file alone. `pages` gets the offsets of the 64-byte pages that differ.
enum class SaveKeyPlan { Update, Format, NotFormatted, Error };
SaveKeyPlan planSaveKey(const std::vector<uint8_t>& current, const std::string& fileName, const std::vector<uint8_t>& data, bool mayFormat,
                        std::vector<uint8_t>* after, std::vector<int>* pages, std::string* error);

class SaveKeyWriter {
 public:
  ~SaveKeyWriter();
  bool busy() const { return busy_; }
  // Saves the file (AUTORUN.BAS's bytes) on the SaveKey; what it held goes to backupPath
  // first. Without mayFormat a SaveKey not formatted for TinyELF is left alone and
  // takeFormatQuestion() turns true.
  void send(const std::string& programPath, const std::string& backupPath, bool mayFormat);
  std::vector<std::string> takeLog();
  bool takeFormatQuestion();

  // For the tests: the link to use instead of looking for a PicoBridge.
  void useLinkForTests(std::unique_ptr<SerialLink> link) { testLink_ = std::move(link); }
  void wait() {
    if (thread_.joinable()) thread_.join();
  }

 private:
  void job();
  std::unique_ptr<SerialLink> findBridge();
  void log(const std::string& line);

  std::thread thread_;
  std::atomic<bool> busy_{false};
  std::mutex mutex_;
  std::vector<std::string> log_;
  bool formatQuestion_ = false;
  std::string programPath_, backupPath_;
  bool mayFormat_ = false;
  std::unique_ptr<SerialLink> testLink_;
};

}  // namespace vcs
