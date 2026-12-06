// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Juan Sánchez Jurado
#include "c_syntax.h"

#include <algorithm>
#include <cctype>
#include <unordered_map>
#include <unordered_set>

namespace vcs {

static bool wordChar(char character) { return std::isalnum((unsigned char)character) || character == '_'; }

static const std::unordered_set<std::string>& controlKeywords() {
  static const std::unordered_set<std::string> words = {
      "if", "else", "for", "while", "do", "switch", "case", "default", "break", "continue", "return", "goto",
      "sizeof", "alignof", "_Alignof", "new", "delete", "try", "catch", "throw", "this", "using", "namespace",
      "template", "typename", "operator", "public", "private", "protected", "friend", "true", "false", "nullptr",
      "NULL", "asm", "__asm__", "__attribute__", "static_assert", "_Static_assert", "constexpr", "noexcept"};
  return words;
}

static const std::unordered_set<std::string>& typeKeywords() {
  static const std::unordered_set<std::string> words = {
      "void", "char", "short", "int", "long", "float", "double", "signed", "unsigned", "bool", "_Bool",
      "const", "volatile", "static", "extern", "inline", "register", "restrict", "auto", "struct", "union",
      "enum", "typedef", "class", "virtual", "override", "final", "mutable", "explicit",
      "int8_t", "int16_t", "int32_t", "int64_t", "uint8_t", "uint16_t", "uint32_t", "uint64_t",
      "intptr_t", "uintptr_t", "size_t", "ptrdiff_t"};
  return words;
}

// Scans one line. With tokens, records them; without, it only follows the comment state.
static int scanLine(const KnowledgeBase* kb, const std::string& line, int state, std::vector<Token>* tokens) {
  int length = (int)line.size(), index = 0;
  auto push = [&](int start, int end, TokenKind kind) {
    if (tokens && end > start) tokens->push_back({start, end, kind});
  };
  if (state == CLineBlockComment) {
    size_t close = line.find("*/");
    if (close == std::string::npos) {
      push(0, length, TokenKind::Comment);
      return CLineBlockComment;
    }
    index = (int)close + 2;
    push(0, index, TokenKind::Comment);
    state = CLineCode;
  }
  // a preprocessor line: the directive itself, then the rest is coloured as code (#include <x.h> as a string)
  size_t firstNonBlank = line.find_first_not_of(" \t");
  bool preprocessor = firstNonBlank != std::string::npos && (int)firstNonBlank >= index && line[firstNonBlank] == '#';
  if (preprocessor) {
    int directiveEnd = (int)firstNonBlank + 1;
    while (directiveEnd < length && (line[directiveEnd] == ' ' || line[directiveEnd] == '\t')) directiveEnd++;
    while (directiveEnd < length && wordChar(line[directiveEnd])) directiveEnd++;
    push((int)firstNonBlank, directiveEnd, TokenKind::Directive);
    index = directiveEnd;
    size_t nameStart = line.find_first_not_of(" \t", firstNonBlank + 1);
    if (nameStart != std::string::npos && line.compare(nameStart, 7, "include") == 0) {
      size_t open = line.find('<', index);
      size_t close = open == std::string::npos ? std::string::npos : line.find('>', open);
      if (close != std::string::npos) push((int)open, (int)close + 1, TokenKind::String), index = (int)close + 1;
    }
  }
  while (index < length) {
    char character = line[index];
    int tokenStart = index;
    if (character == '/' && index + 1 < length && line[index + 1] == '/') {
      push(index, length, TokenKind::Comment);
      return CLineCode;
    }
    if (character == '/' && index + 1 < length && line[index + 1] == '*') {
      size_t close = line.find("*/", index + 2);
      if (close == std::string::npos) {
        push(index, length, TokenKind::Comment);
        return CLineBlockComment;
      }
      index = (int)close + 2;
      push(tokenStart, index, TokenKind::Comment);
    } else if (character == '"' || character == '\'') {
      index++;
      while (index < length && line[index] != character) index += line[index] == '\\' ? 2 : 1;
      index = std::min(length, index + 1);
      push(tokenStart, index, TokenKind::String);
    } else if (std::isdigit((unsigned char)character) || (character == '.' && index + 1 < length && std::isdigit((unsigned char)line[index + 1]))) {
      // 42, 0x1F, 0b1010, 3.5f, 100UL, 1'000 (C++)
      index++;
      while (index < length && (wordChar(line[index]) || line[index] == '.' || line[index] == '\'')) index++;
      push(tokenStart, index, TokenKind::Number);
    } else if (std::isalpha((unsigned char)character) || character == '_') {
      while (index < length && wordChar(line[index])) index++;
      if (!tokens) continue;
      std::string word = line.substr(tokenStart, index - tokenStart);
      TokenKind kind = TokenKind::Text;
      bool hasLower = false, hasLetter = false;
      for (char letter : word) {
        hasLower = hasLower || std::islower((unsigned char)letter);
        hasLetter = hasLetter || std::isalpha((unsigned char)letter);
      }
      if (controlKeywords().count(word)) kind = TokenKind::Mnemonic;
      else if (typeKeywords().count(word)) kind = TokenKind::Directive;
      else if (!hasLower && kb && kb->reg(word)) kind = TokenKind::Register;  // COLUBK; a variable called swcha is not one
      else if (index < length && line[index] == '(') kind = TokenKind::Label;  // a call or a definition (#define NAME (x) is not one)
      else if (!hasLower && hasLetter && word.size() > 1) kind = TokenKind::Symbol;  // a macro or a constant, by the usual convention
      if (kind != TokenKind::Text) push(tokenStart, index, kind);
    } else {
      index++;
    }
  }
  return state;
}

int cLineEndState(const std::string& line, int startState) { return scanLine(nullptr, line, startState, nullptr); }

std::vector<Token> tokenizeC(const KnowledgeBase& kb, const std::string& line, int startState) {
  std::vector<Token> tokens;
  scanLine(&kb, line, startState, &tokens);
  return tokens;
}

namespace {

bool isIdentifierCharacter(char character) { return std::isalnum((unsigned char)character) || character == '_'; }

// The line without comments and string contents (a /* */ that goes on is cut where it starts).
std::string codeOnly(const std::string& line) {
  std::string code;
  for (size_t index = 0; index < line.size(); index++) {
    char character = line[index];
    if (character == '/' && index + 1 < line.size() && line[index + 1] == '/') break;
    if (character == '/' && index + 1 < line.size() && line[index + 1] == '*') {
      size_t end = line.find("*/", index + 2);
      if (end == std::string::npos) break;
      code += ' ';
      index = end + 1;
      continue;
    }
    if (character == '"' || character == '\'') {
      code += character;
      for (index++; index < line.size() && line[index] != character; index++)
        if (line[index] == '\\') index++;
      code += character;
      continue;
    }
    code += character;
  }
  while (!code.empty() && std::isspace((unsigned char)code.back())) code.pop_back();
  return code;
}

std::string trimmed(const std::string& text) {
  size_t first = text.find_first_not_of(" \t");
  if (first == std::string::npos) return "";
  size_t last = text.find_last_not_of(" \t");
  return text.substr(first, last - first + 1);
}

}  // namespace

int cDefinitionRank(const std::string& line, const std::string& word) {
  if (word.empty() || !(std::isalpha((unsigned char)word[0]) || word[0] == '_')) return 0;
  std::string code = codeOnly(line);
  std::string body = trimmed(code);
  if (body.empty() || body[0] == '*') return 0;  // the inside of a comment
  // the word, whole
  size_t at = std::string::npos;
  for (size_t from = 0; (from = code.find(word, from)) != std::string::npos; from++) {
    bool startsWord = from == 0 || !isIdentifierCharacter(code[from - 1]);
    bool endsWord = from + word.size() >= code.size() || !isIdentifierCharacter(code[from + word.size()]);
    if (startsWord && endsWord) {
      at = from;
      break;
    }
  }
  if (at == std::string::npos) return 0;
  std::string before = trimmed(code.substr(0, at));
  std::string after = trimmed(code.substr(at + word.size()));
  char next = after.empty() ? '\0' : after[0];
  // #define WORD
  if (body[0] == '#') return before == "#define" || before == "# define" ? 2 : 0;
  // } WORD; (the end of a typedef struct/enum)
  if (before == "}" && (next == ';' || next == ',')) return 2;
  // struct WORD {, enum WORD {, union WORD {
  if ((before == "struct" || before == "enum" || before == "union" || before == "typedef struct" || before == "typedef enum" ||
       before == "typedef union") &&
      (next == '{' || next == '\0'))
    return 2;
  // an enum constant on its own line: WORD, / WORD = 3, / WORD
  if (before.empty())
    return (next == ',' || next == '\0' || (next == '=' && after.find(';') == std::string::npos && after.compare(0, 2, "==") != 0)) ? 1 : 0;
  // A declaration: a type before (only names, * and spaces), then (, =, ;, [, , or the end.
  for (char character : before)
    if (!isIdentifierCharacter(character) && character != '*' && character != ' ' && character != '\t') return 0;
  std::string firstName = before.substr(0, before.find_first_of(" \t*"));
  static const char* statements[] = {"return", "if", "else", "while", "for", "switch", "case", "goto", "do", "sizeof", "break", "continue", "default"};
  for (const char* statement : statements)
    if (firstName == statement) return 0;
  if (next == '(') {
    if (line[0] == ' ' || line[0] == '\t') return 0;  // functions start at column 0; inside a body it is a call
    if (code.back() == ';') return 1;                   // a prototype
    return 2;
  }
  if (!(next == '=' || next == ';' || next == '[' || next == ',' || next == '\0' || next == ':')) return 0;
  if (next == '=' && after.compare(0, 2, "==") == 0) return 0;
  if (firstName == "extern") return 1;
  if (before.find_first_of(" \t*") == std::string::npos && before.back() != '*' && next == '\0') return 0;  // "a b" on its own: unclear
  return 2;
}

const std::vector<std::pair<std::string, TokenKind>>& cKeywordList() {
  static const std::vector<std::pair<std::string, TokenKind>> list = [] {
    std::vector<std::pair<std::string, TokenKind>> words;
    for (auto& word : controlKeywords()) words.push_back({word, TokenKind::Mnemonic});
    for (auto& word : typeKeywords()) words.push_back({word, TokenKind::Directive});
    std::sort(words.begin(), words.end());
    return words;
  }();
  return list;
}

bool isCKeyword(const std::string& word) { return controlKeywords().count(word) || typeKeywords().count(word); }

std::vector<CName> scanCNames(const std::vector<std::string>& lines) {
  std::vector<CName> names;
  std::unordered_map<std::string, size_t> indexOf;
  // The open { of the code so far, true for a struct's or union's body, whose declarations are fields; and what the
  // statement being read has had since its last ; { or } ("struct", an "=": struct Point p = {1, 2} is no body).
  std::vector<bool> braces;
  bool statementHasStruct = false, statementHasAssignment = false;
  int state = CLineCode;
  for (const std::string& rawLine : lines) {
    int startState = state;
    state = cLineEndState(rawLine, startState);
    // a line that starts inside a /* */ comment: only what follows its end is code
    std::string line = rawLine;
    if (startState == CLineBlockComment) {
      size_t close = rawLine.find("*/");
      line = close == std::string::npos ? std::string() : rawLine.substr(close + 2);
    }
    std::string code = codeOnly(line);
    std::string body = trimmed(code);
    if (body.empty() || body[0] == '*') continue;  // the inside of a comment written without its /*
    size_t index = 0;
    const bool preprocessor = body[0] == '#';
    if (preprocessor) {
      // the directive's own word is not a name; #include's file name and #pragma's words neither
      index = code.find('#') + 1;
      while (index < code.size() && (code[index] == ' ' || code[index] == '\t')) index++;
      size_t directiveEnd = index;
      while (directiveEnd < code.size() && isIdentifierCharacter(code[directiveEnd])) directiveEnd++;
      std::string directive = code.substr(index, directiveEnd - index);
      if (directive == "include" || directive == "pragma" || directive == "error" || directive == "warning" || directive == "line") continue;
      index = directiveEnd;
    }
    std::string declaration = body.size() > 60 ? body.substr(0, 57) + "..." : body;
    while (index < code.size()) {
      char character = code[index];
      if (!preprocessor && (character == '{' || character == '}' || character == ';')) {
        if (character == '{') braces.push_back(statementHasStruct && !statementHasAssignment);
        if (character == '}' && !braces.empty()) braces.pop_back();
        statementHasStruct = statementHasAssignment = false;
        index++;
        continue;
      }
      if (!preprocessor && character == '=' && (index + 1 >= code.size() || code[index + 1] != '=') &&
          (index == 0 || std::string("=!<>").find(code[index - 1]) == std::string::npos))
        statementHasAssignment = true;
      if (std::isdigit((unsigned char)character)) {  // a number (0x1F, 3.5f): its letters are not names
        while (index < code.size() && (isIdentifierCharacter(code[index]) || code[index] == '.')) index++;
        continue;
      }
      if (!std::isalpha((unsigned char)character) && character != '_') {
        index++;
        continue;
      }
      size_t start = index;
      while (index < code.size() && isIdentifierCharacter(code[index])) index++;
      std::string word = code.substr(start, index - start);
      if (isCKeyword(word)) {
        if (!preprocessor && (word == "struct" || word == "union")) statementHasStruct = true;
        continue;
      }
      size_t previous = code.find_last_not_of(" \t", start == 0 ? std::string::npos : start - 1);
      bool afterDot = start > 0 && previous != std::string::npos &&
                      (code[previous] == '.' || (code[previous] == '>' && previous > 0 && code[previous - 1] == '-'));
      auto found = indexOf.find(word);
      if (found == indexOf.end()) {
        found = indexOf.emplace(word, names.size()).first;
        CName name;
        name.name = word;
        names.push_back(name);
      }
      CName& name = names[found->second];
      int rank = afterDot ? 0 : cDefinitionRank(line, word);
      // in a struct's body, a name that a declaration gives (y in "uint8_t x, y;", data in "uint8_t data[SIZE];") is a field
      size_t after = code.find_first_not_of(" \t", index);
      bool endsDeclarator = after != std::string::npos && std::string(",;[:)").find(code[after]) != std::string::npos;
      bool field = !preprocessor && (rank > 0 || endsDeclarator) && !braces.empty() && braces.back();
      if (afterDot || field) name.member = true;
      else name.plain = true;
      if (field) rank = 2;  // the field's declaration, also when cDefinitionRank cannot tell (the y of "x, y")
      if (rank > name.rank) {
        name.rank = rank, name.declaration = declaration, name.macro = preprocessor;
        name.function = !preprocessor && after != std::string::npos && code[after] == '(';
      }
    }
  }
  return names;
}

}  // namespace vcs
