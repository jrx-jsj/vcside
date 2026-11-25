// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Juan Sánchez Jurado
// TinyELF Basic programs on a SaveKey.
//
// TinyELF Basic (Al_Nafuur) loads and runs E1:AUTORUN.BAS from the SaveKey when it starts
// (since v0.22). VCSIDE does not ship it: it is a tool, the ROM the user downloads. That file is what its SAVE writes: the program memory, the listing
// tokenized. VCSIDE tokenizes the project's listing the way TinyELF's ENTER does (its
// lexer and line store, from Stefan Lenz's Basic2), so the ROM stays TinyELF as released,
// and puts the file on a SaveKey image in TinyELF's filesystem (the format of Al_Nafuur's
// SaveKey-Manager, TinyELF-FS-SPEC.md). The image is a raw dump of the EEPROM, as
// Gopher2600 and Stella keep it and as SaveKey-Manager backs it up and restores it.
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace vcs {

struct TinyElfProblem {
  int line = 0;  // 1-based line of the listing
  bool error = false;
  std::string message;
};

struct TinyElfProgram {
  std::vector<uint8_t> memory;  // the program memory, as SAVE writes it
  int lines = 0;                // program lines stored
  std::vector<TinyElfProblem> problems;
};

// The TinyELF Basic version whose keyword table and storage format this follows.
const char* tinyElfVersion();

// The version a TinyELF Basic ROM says it is ("0.22", from its start banner "TinyELF Basic
// v0.22 "), or empty when the file is not one. tinyElfVersionLess compares two of them.
std::string tinyElfRomVersion(const std::vector<uint8_t>& rom);
bool tinyElfVersionLess(const std::string& left, const std::string& right);

// Tokenizes a listing (one program line per text line, each with its number, as LIST
// writes it and ENTER reads it): lines with the same number replace each other, a number
// alone deletes the line, lines without a number and lines starting with # are left out.
TinyElfProgram tokenizeTinyElf(const std::string& listing);

// A SaveKey EEPROM image (32 KiB: Gopher2600's and a plain SaveKey's size) formatted as
// TinyELF's FORMAT "E1:" does, holding the given files ("NAME.EXT", contents) in order.
// Empty with *error set when they do not fit.
std::vector<uint8_t> tinyElfSaveKeyImage(const std::vector<std::pair<std::string, std::vector<uint8_t>>>& files, std::string* error);

constexpr int kTinyElfSaveKeyBytes = 32 * 1024;

// The layout a TinyELF-formatted EEPROM declares in its header sector (sector 0, "TELF" at
// $18). False when the bytes (at least the first 38) are not TinyELF's: a blank EEPROM or a
// classic SaveKey with games' saves.
struct TinyElfDrive {
  int sectorSize = 0, totalSectors = 0;
  int mapStart = 0, directoryStart = 0, directorySectors = 0;
  int dataStart() const { return directoryStart + directorySectors; }
  int bytes() const { return sectorSize * totalSectors; }
};
bool tinyElfDrive(const std::vector<uint8_t>& image, TinyElfDrive* drive);

// Saves a file on a TinyELF-formatted image as TinyELF's SAVE (and SaveKey-Manager) do: a
// file with the same name (8.3, case-sensitive) is replaced in its directory slot, its
// sectors freed first; otherwise it takes the first free slot. The data goes into the first
// free sectors from the data area on. False with *error (and the image unchanged) when the
// image is not TinyELF's, the file is locked, its chain is broken or it does not fit.
bool tinyElfSaveFile(std::vector<uint8_t>& image, const std::string& fileName, const std::vector<uint8_t>& data, std::string* error);

}  // namespace vcs
