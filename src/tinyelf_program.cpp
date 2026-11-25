// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Juan Sánchez Jurado
#include "tinyelf_program.h"

#include <algorithm>
#include <cstring>
#include <map>

#include "i18n.h"

namespace vcs {

namespace {

// TinyELF Basic v0.22's keywords with their tokens, in the order its lexer tries them (the
// first one the input starts with wins: FORMAT before FOR). Taken from its main.c as the
// compiler sees it (tools/tinyelf_keywords.py); a new TinyELF version needs a new table.
struct Keyword {
  const char* word;
  int token;
};
const Keyword kKeywords[] = {
    {"=>", -121}, {"<=", -120}, {"<>", -119}, {"PRINT", -118}, {"LET", -117}, {"INPUT", -116}, {"GOTO", -115},
    {"GOSUB", -114}, {"RETURN", -113}, {"IF", -112}, {"FORMAT", 19}, {"FOR", -111}, {"TO", -110}, {"STEP", -109},
    {"NEXT", -108}, {"STOP", -107}, {"LIST", -106}, {"NEW", -105}, {"RUN", -104}, {"ABS", -103}, {"RND", -102},
    {"SIZE", -101}, {"REM", -100}, {"NOT", -99}, {"AND", -98}, {"OR", -97}, {"LEN", -96}, {"SGN", -95}, {"PEEK", -94},
    {"DIM", -93}, {"CLR", -92}, {"HIMEM", -91}, {"TAB", -90}, {"THEN", -89}, {"END", -88}, {"POKE", -87},
    {"CONT", -86}, {"SQR", -85}, {"POW", -84}, {"MAP", -83}, {"DUMP", -82}, {"BREAK", -81}, {"SAVE", -80},
    {"LOAD", -79}, {"GET", -78}, {"PUT", -77}, {"SET", -76}, {"CLS", -75}, {"LOCATE", -74}, {"ELSE", -73},
    {"DELAY", -67}, {"MILLIS", -66}, {"CATALOG", -61}, {"ENTER", -8}, {"DELETE", -60}, {"SIN", -54}, {"COS", -53},
    {"TAN", -52}, {"ATAN", -51}, {"LOG", -50}, {"EXP", -49}, {"INT", -48}, {"DATA", -40}, {"READ", -39},
    {"RESTORE", -38}, {"DEF", -37}, {"FN", -36}, {"ON", -35}, {"ERROR", -31}, {"ASC", 1}, {"CHR", 2}, {"RIGHT", 3},
    {"LEFT", 4}, {"MID", 5}, {"SPC", 6}, {"<<", 9}, {">>", 11}, {"BIT", 12}, {"GRAPHICS", 13}, {"STICK", 14},
    {"STRIG", 15}, {"PTRIG", 16}, {"PLOT", 17}, {"DRAWTO", 18}, {"STR", -29}, {"INSTR", -28}, {"VAL", -27},
};

// basic.h
constexpr int kNumber = -127, kLineNumber = -126, kString = -125, kVariable = -124, kStringVariable = -123, kArrayVariable = -122;
constexpr int kGreaterEqual = -121, kLesserEqual = -120, kNotEqual = -119, kShiftLeft = 9, kShiftRight = 11, kRem = -100;
constexpr size_t kMaxName = 32;
constexpr size_t kLineBuffer = 255;  // BUFSIZE 256, less the length byte

bool isDigit(char c) { return c >= '0' && c <= '9'; }

// the keyword the text starts with at position, compared upper case (btoupper), or null
const Keyword* keywordAt(const std::string& text, size_t position) {
  for (const Keyword& keyword : kKeywords) {
    size_t i = 0;
    for (; keyword.word[i]; i++) {
      char c = position + i < text.size() ? text[position + i] : '\0';
      if (c >= 'a' && c <= 'z') c = (char)(c - 32);
      if (c != keyword.word[i]) break;
    }
    if (!keyword.word[i]) return &keyword;
  }
  return nullptr;
}

// parsenumber(): the digits as a float, one multiplication at a time, as on the cartridge
size_t parseDigits(const std::string& text, size_t position, float& value) {
  size_t count = 0;
  value = 0;
  while (position + count < text.size() && isDigit(text[position + count])) {
    value = value * 10.0f + (float)(text[position + count] - '0');
    count++;
  }
  return count;
}

// parsenumber2(): integer part, fraction, exponent
size_t parseNumber(const std::string& text, size_t position, float& value) {
  size_t start = position;
  position += parseDigits(text, position, value);
  if (position < text.size() && text[position] == '.') {
    position++;
    float fraction = 0;
    size_t digits = parseDigits(text, position, fraction);
    position += digits;
    if (digits > 0) {
      for (size_t i = 0; i < digits; i++) fraction = fraction / 10.0f;
      value += fraction;
    }
  }
  if (position < text.size() && (text[position] == 'E' || text[position] == 'e')) {
    position++;
    bool negative = false;
    if (position < text.size() && text[position] == '-') position++, negative = true;
    float exponent = 0;
    position += parseDigits(text, position, exponent);
    while ((exponent -= 1.0f) >= 0) value = negative ? value / 10.0f : value * 10.0f;
  }
  return position - start;
}

void putFloat(std::vector<uint8_t>& out, float value) {
  uint32_t bits;
  std::memcpy(&bits, &value, sizeof bits);
  for (int i = 0; i < 4; i++) out.push_back((uint8_t)(bits >> (8 * i)));  // little-endian, as the Cortex-M4 stores it
}

// One line, as nexttoken() reads it and storetoken() stores it. The first token is the
// line number; returns false when the line has none.
bool tokenizeLine(std::string text, uint16_t& number, std::vector<uint8_t>& out) {
  size_t i = 0;
  auto at = [&](size_t k) { return k < text.size() ? text[k] : '\0'; };
  auto skipSpaces = [&] { while (at(i) == ' ' || at(i) == '\t') i++; };
  bool first = true;
  while (true) {
    skipSpaces();
    char c = at(i);
    if (c == '\0') return !first;
    if (isDigit(c) || c == '.') {
      float value;
      i += parseNumber(text, i, value);
      if (first) {
        number = (uint16_t)(uint32_t)value;
        first = false;
        continue;
      }
      out.push_back((uint8_t)kNumber);
      putFloat(out, value);
      continue;
    }
    if (first) return false;
    if (c == '"' || c == '\'') {
      size_t end = i + 1;
      while (at(end) != c && at(end) != '\0') end++;
      size_t length = end - i - 1;
      out.push_back((uint8_t)kString);
      out.push_back((uint8_t)length);
      out.insert(out.end(), text.begin() + (long)i + 1, text.begin() + (long)end);
      i = end + 1;
      continue;
    }
    if (c == '=' || c == '>' || c == '<') {
      i++;
      skipSpaces();
      char next = at(i);
      int token = c;
      if (c == '=' && next == '>') token = kGreaterEqual;
      else if (c == '=' && next == '<') token = kLesserEqual;
      else if (c == '>' && next == '=') token = kGreaterEqual;
      else if (c == '>' && next == '>') token = kShiftRight;
      else if (c == '<' && next == '=') token = kLesserEqual;
      else if (c == '<' && next == '>') token = kNotEqual;
      else if (c == '<' && next == '<') token = kShiftLeft;
      if (token != c) i++;
      out.push_back((uint8_t)token);
      continue;
    }
    // a word: its letters are made upper case in the buffer, as TinyELF does
    size_t wordLength = 0;
    for (size_t k = i;; k++) {
      char ch = at(k);
      if (ch >= 'a' && ch <= 'z') text[k] = (char)(ch - 32);
      else if (!((ch >= '@' && ch <= 'Z') || ch == '_')) break;
      wordLength++;
    }
    if (const Keyword* keyword = keywordAt(text, i)) {
      i += std::strlen(keyword->word);
      out.push_back((uint8_t)keyword->token);
      if (keyword->token == kRem) {  // the rest of the line, character by character
        out.insert(out.end(), text.begin() + (long)std::min(i, text.size()), text.end());
        return true;
      }
      continue;
    }
    if (wordLength > 0) {
      // a name: letters, digits and _ until a keyword starts (IFA=BTHEN), the first 32 kept
      int token = kVariable;
      std::string name;
      while (true) {
        char ch = at(i);
        if (!(isDigit(ch) || (ch >= '@' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || ch == '_')) break;
        if (!name.empty() && keywordAt(text, i)) break;
        if (name.size() < kMaxName) name += ch;
        i++;
      }
      if (at(i) == '$') token = kStringVariable, i++;
      skipSpaces();
      if (token == kVariable && at(i) == '(') token = kArrayVariable;
      out.push_back((uint8_t)token);
      out.push_back((uint8_t)name.size());
      out.insert(out.end(), name.begin(), name.end());
      continue;
    }
    out.push_back((uint8_t)c);  // any other character is its own token
    i++;
  }
}

}  // namespace

const char* tinyElfVersion() { return "0.22"; }

std::string tinyElfRomVersion(const std::vector<uint8_t>& rom) {
  static const std::string banner = "TinyELF Basic v";
  auto found = std::search(rom.begin(), rom.end(), banner.begin(), banner.end());
  std::string version;
  for (auto at = found == rom.end() ? rom.end() : found + (long)banner.size(); at != rom.end() && (isDigit((char)*at) || *at == '.'); ++at)
    version += (char)*at;
  return version;
}

bool tinyElfVersionLess(const std::string& left, const std::string& right) {
  auto parts = [](const std::string& version) {
    std::vector<int> numbers;
    for (size_t position = 0; position <= version.size();) {
      size_t end = version.find('.', position);
      if (end == std::string::npos) end = version.size();
      numbers.push_back(std::atoi(version.substr(position, end - position).c_str()));
      position = end + 1;
    }
    return numbers;
  };
  return parts(left) < parts(right);
}

TinyElfProgram tokenizeTinyElf(const std::string& listing) {
  TinyElfProgram program;
  std::map<uint16_t, std::vector<uint8_t>> lines;
  size_t start = 0;
  for (int lineNumber = 1; start <= listing.size(); lineNumber++) {
    size_t end = listing.find('\n', start);
    if (end == std::string::npos) end = listing.size();
    std::string text = listing.substr(start, end - start);
    start = end + 1;
    if (!text.empty() && text.back() == '\r') text.pop_back();
    size_t first = text.find_first_not_of(" \t");
    if (first == std::string::npos || text[first] == '#') {
      if (end == listing.size()) break;
      continue;
    }
    if (text.size() > kLineBuffer) {
      program.problems.push_back({lineNumber, true, F("The line is longer than TinyELF's {0} characters: it would be cut short.", {std::to_string(kLineBuffer)})});
      text.resize(kLineBuffer);
    }
    uint16_t number = 0;
    std::vector<uint8_t> tokens;
    if (!tokenizeLine(text, number, tokens)) {
      program.problems.push_back({lineNumber, false, T("No line number: TinyELF leaves this line out.")});
    } else if (number == 0) {
      program.problems.push_back({lineNumber, true, T("Line number 0: TinyELF's lines are numbered from 1.")});
    } else if (tokens.empty()) {
      lines.erase(number);  // a number alone deletes the line
    } else {
      std::vector<uint8_t> stored = {(uint8_t)kLineNumber, (uint8_t)(number & 0xFF), (uint8_t)(number >> 8)};
      stored.insert(stored.end(), tokens.begin(), tokens.end());
      lines[number] = std::move(stored);
    }
    if (end == listing.size()) break;
  }
  for (auto& [number, stored] : lines) program.memory.insert(program.memory.end(), stored.begin(), stored.end());
  program.lines = (int)lines.size();
  return program;
}

// TinyELF-FS-SPEC.md, for a 32 KiB EEPROM: 64-byte sectors (61 bytes of data and three
// control bytes), 512 of them; sector 0 the header, 1 the free-sector map, 2-5 the
// directory (16 files), the data from 6 on.
std::vector<uint8_t> tinyElfSaveKeyImage(const std::vector<std::pair<std::string, std::vector<uint8_t>>>& files, std::string* error) {
  constexpr int kSector = 64, kSectors = kTinyElfSaveKeyBytes / kSector, kMapStart = 1, kDirectoryStart = 2, kDirectorySectors = 4;
  constexpr int kDataStart = kDirectoryStart + kDirectorySectors, kPayload = kSector - 3;
  std::vector<uint8_t> image(kTinyElfSaveKeyBytes, 0xFF);  // an erased EEPROM
  auto sector = [&](int number) { return image.begin() + number * kSector; };
  auto put16 = [&](int offset, int value) { image[offset] = (uint8_t)(value >> 8), image[offset + 1] = (uint8_t)value; };  // big-endian
  std::fill(sector(0), sector(kDataStart), 0);
  image[0x00] = 1;  // not bootable
  image[0x11] = kPayload;
  put16(0x14, kSector);
  put16(0x16, kSectors);
  std::memcpy(&image[0x18], "TELF", 4);
  image[0x1C] = 1;  // filesystem version
  put16(0x1E, kMapStart);
  put16(0x20, 1);
  put16(0x22, kDirectoryStart);
  put16(0x24, kDirectorySectors);
  if ((int)files.size() > kDirectorySectors * kSector / 16) {
    if (error) *error = T("Too many files for the SaveKey's directory.");
    return {};
  }
  int next = kDataStart;
  for (size_t slot = 0; slot < files.size(); slot++) {
    const auto& [fileName, data] = files[slot];
    size_t dot = fileName.find('.');
    std::string name = fileName.substr(0, dot), extension = dot == std::string::npos ? "" : fileName.substr(dot + 1);
    int count = std::max(1, (int)((data.size() + kPayload - 1) / kPayload));
    if (next + count > kSectors) {
      if (error) *error = F("{0} does not fit on the SaveKey ({1} KB).", {fileName, std::to_string(kTinyElfSaveKeyBytes / 1024)});
      return {};
    }
    int first = next;
    for (int k = 0; k < count; k++, next++) {
      size_t from = (size_t)k * kPayload, used = std::min((size_t)kPayload, data.size() - std::min(data.size(), from));
      auto out = sector(next);
      std::fill(out, out + kSector, 0);
      std::copy(data.begin() + (long)from, data.begin() + (long)(from + used), out);
      int link = k + 1 < count ? next + 1 : 0;  // 0 ends the chain
      out[kPayload] = (uint8_t)used;
      out[kPayload + 1] = (uint8_t)((slot & 0x3F) | ((link >> 8) << 6));
      out[kPayload + 2] = (uint8_t)link;
    }
    uint8_t* entry = &image[kDirectoryStart * kSector + slot * 16];
    entry[0] = 0x42;  // in use, written by DOS 2
    entry[1] = (uint8_t)count, entry[2] = (uint8_t)(count >> 8);
    entry[3] = (uint8_t)first, entry[4] = (uint8_t)(first >> 8);
    for (int k = 0; k < 8; k++) entry[5 + k] = k < (int)name.size() ? (uint8_t)name[k] : ' ';
    for (int k = 0; k < 3; k++) entry[13 + k] = k < (int)extension.size() ? (uint8_t)extension[k] : ' ';
  }
  // the free-sector map: a bit a sector, most significant first, 1 = free
  for (int number = next; number < kSectors; number++) image[kMapStart * kSector + number / 8] |= (uint8_t)(0x80 >> (number % 8));
  return image;
}

bool tinyElfDrive(const std::vector<uint8_t>& image, TinyElfDrive* drive) {
  if (image.size() < 0x26 || std::memcmp(&image[0x18], "TELF", 4) != 0) return false;
  auto get16 = [&](int offset) { return image[offset] << 8 | image[offset + 1]; };  // big-endian
  TinyElfDrive found;
  found.sectorSize = get16(0x14), found.totalSectors = get16(0x16);
  found.mapStart = get16(0x1E), found.directoryStart = get16(0x22), found.directorySectors = get16(0x24);
  bool sizes = (found.sectorSize == 64 || found.sectorSize == 128 || found.sectorSize == 256) && found.totalSectors > found.dataStart() &&
               found.totalSectors <= 1024 && found.mapStart >= 1 && found.mapStart < found.directoryStart && found.directorySectors >= 1;
  if (!sizes) return false;
  *drive = found;
  return true;
}

bool tinyElfSaveFile(std::vector<uint8_t>& image, const std::string& fileName, const std::vector<uint8_t>& data, std::string* error) {
  auto fail = [&](const std::string& message) {
    if (error) *error = message;
    return false;
  };
  TinyElfDrive drive;
  if (!tinyElfDrive(image, &drive) || (int)image.size() < drive.bytes()) return fail(T("The SaveKey is not formatted for TinyELF."));
  const int sectorSize = drive.sectorSize, payload = sectorSize - 3;
  const int slots = std::min(64, drive.directorySectors * sectorSize / 16);  // the file number has 6 bits
  std::vector<uint8_t> changed = image;
  uint8_t* map = &changed[drive.mapStart * sectorSize];
  auto isFree = [&](int number) { return (map[number >> 3] & (0x80 >> (number & 7))) != 0; };  // 1 = free
  auto setFree = [&](int number, bool free) {
    if (free) map[number >> 3] |= (uint8_t)(0x80 >> (number & 7));
    else map[number >> 3] &= (uint8_t)~(0x80 >> (number & 7));
  };
  auto entryAt = [&](int slot) { return &changed[drive.directoryStart * sectorSize + slot * 16]; };
  auto inUse = [](const uint8_t* entry) { return entry[0] != 0 && !(entry[0] & 0x80); };  // 0 never used, $80 deleted

  size_t dot = fileName.find('.');
  std::string name = fileName.substr(0, dot), extension = dot == std::string::npos ? "" : fileName.substr(dot + 1);
  uint8_t padded[11];
  for (int k = 0; k < 8; k++) padded[k] = k < (int)name.size() ? (uint8_t)name[k] : ' ';
  for (int k = 0; k < 3; k++) padded[8 + k] = k < (int)extension.size() ? (uint8_t)extension[k] : ' ';

  // the same name: replace it there (its chain freed first, checked sector by sector so a
  // broken chain never frees another file's sectors); otherwise the first free slot
  int slot = -1;
  for (int k = 0; k < slots && slot < 0; k++)
    if (inUse(entryAt(k)) && std::memcmp(entryAt(k) + 5, padded, 11) == 0) slot = k;
  if (slot >= 0) {
    uint8_t* entry = entryAt(slot);
    if (entry[0] & 0x20) return fail(F("{0} is locked on the SaveKey.", {fileName}));
    std::vector<bool> seen(drive.totalSectors, false);
    for (int number = entry[3] | entry[4] << 8; number != 0;) {
      if (number < drive.dataStart() || number >= drive.totalSectors || seen[number]) return fail(F("{0} on the SaveKey has a broken sector chain.", {fileName}));
      const uint8_t* control = &changed[number * sectorSize + payload];
      if ((control[1] & 0x3F) != slot) return fail(F("{0} on the SaveKey has a broken sector chain.", {fileName}));
      seen[number] = true;
      setFree(number, true);
      number = (control[1] >> 6) << 8 | control[2];
    }
  } else {
    for (int k = 0; k < slots && slot < 0; k++)
      if (!inUse(entryAt(k))) slot = k;
    if (slot < 0) return fail(T("The SaveKey's directory is full."));
  }

  int count = std::max(1, (int)((data.size() + payload - 1) / payload));
  std::vector<int> sectors;
  for (int number = drive.dataStart(); number < drive.totalSectors && (int)sectors.size() < count; number++)
    if (isFree(number)) sectors.push_back(number);
  if ((int)sectors.size() < count) return fail(F("{0} does not fit on the SaveKey ({1} KB).", {fileName, std::to_string(drive.bytes() / 1024)}));
  for (int k = 0; k < count; k++) {
    size_t from = (size_t)k * payload, used = std::min((size_t)payload, data.size() - std::min(data.size(), from));
    uint8_t* out = &changed[sectors[k] * sectorSize];
    std::fill(out, out + sectorSize, 0);
    std::copy(data.begin() + (long)from, data.begin() + (long)(from + used), out);
    int link = k + 1 < count ? sectors[k + 1] : 0;  // 0 ends the chain
    out[payload] = (uint8_t)used;
    out[payload + 1] = (uint8_t)((slot & 0x3F) | ((link >> 8) << 6));
    out[payload + 2] = (uint8_t)link;
    setFree(sectors[k], false);
  }
  uint8_t* entry = entryAt(slot);
  if (!inUse(entry)) {
    entry[0] = 0x42;  // in use, written by DOS 2
    std::memcpy(entry + 5, padded, 11);
  }
  entry[1] = (uint8_t)count, entry[2] = (uint8_t)(count >> 8);
  entry[3] = (uint8_t)sectors[0], entry[4] = (uint8_t)(sectors[0] >> 8);
  image.swap(changed);
  return true;
}

}  // namespace vcs
