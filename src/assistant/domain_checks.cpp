// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Juan Sánchez Jurado
#include "assistant/domain_checks.h"

#include <algorithm>
#include <map>
#include <set>
#include <sstream>
#include <vector>

#include "assistant/validate.h"

namespace vcs::assistant {

namespace {
std::string lowered(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return (char)std::tolower(c); });
  return text;
}

bool hasWord(const std::string& text, const std::string& word) {  // a whole word, case sensitive
  for (size_t at = text.find(word); at != std::string::npos; at = text.find(word, at + 1)) {
    bool before = at == 0 || !(std::isalnum((unsigned char)text[at - 1]) || text[at - 1] == '_');
    bool after = at + word.size() >= text.size() || !(std::isalnum((unsigned char)text[at + word.size()]) || text[at + word.size()] == '_');
    if (before && after) return true;
  }
  return false;
}

// the code of a line, without its comment
std::string withoutComment(const std::string& line) {
  size_t semicolon = line.find(';');
  return semicolon == std::string::npos ? line : line.substr(0, semicolon);
}
}  // namespace

bool asksForNewFile(const std::string& request) {
  std::string text = lowered(request);
  for (const char* word : {"new file", "nuevo archivo", "nuevo fichero", "nueva carpeta", "create a file", "crea un archivo", "crea un fichero", "crea el archivo", "crea el fichero", "create the file", "split", "separate file", "archivo aparte", "fichero aparte"})
    if (text.find(word) != std::string::npos) return true;
  return false;
}

std::string addedLines(const std::string& before, const std::string& after) {
  std::multiset<std::string> had;
  std::istringstream old(before);
  std::string line;
  while (std::getline(old, line)) had.insert(line);
  std::ostringstream added;
  std::istringstream now(after);
  while (std::getline(now, line)) {
    auto found = had.find(line);
    if (found != had.end()) had.erase(found);
    else added << line << "\n";
  }
  return added.str();
}

namespace {
// the lines `before` has and `after` has not
std::vector<std::string> removedLineList(const std::string& before, const std::string& after) {
  std::multiset<std::string> kept;
  std::istringstream now(after);
  std::string line;
  while (std::getline(now, line)) kept.insert(line);
  std::vector<std::string> gone;
  std::istringstream old(before);
  while (std::getline(old, line)) {
    auto found = kept.find(line);
    if (found != kept.end()) kept.erase(found);
    else gone.push_back(line);
  }
  return gone;
}

bool isBlankOrComment(const std::string& line) {
  size_t at = line.find_first_not_of(" \t\r");
  return at == std::string::npos || line[at] == ';';
}

// labels, constants and variables the text defines: a name at the start of a line, or followed by EQU, =, DS or SET
std::set<std::string> definedNames(const std::string& text) {
  std::set<std::string> names;
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    std::string code = withoutComment(line);
    if (code.empty()) continue;
    size_t i = 0;
    if (!(std::isalpha((unsigned char)code[0]) || code[0] == '_' || code[0] == '.')) {
      // an indented name followed by EQU/=/DS/SET is a definition too
      i = code.find_first_not_of(" \t");
      if (i == std::string::npos) continue;
    }
    size_t end = i;
    while (end < code.size() && (std::isalnum((unsigned char)code[end]) || code[end] == '_' || code[end] == '.')) end++;
    if (end == i) continue;
    std::string name = code.substr(i, end - i);
    bool atStart = i == 0;
    std::istringstream rest(code.substr(end));
    std::string next;
    rest >> next;
    std::string upper = next;
    for (auto& c : upper) c = (char)std::toupper((unsigned char)c);
    if (atStart || upper == "EQU" || upper == "=" || upper == "DS" || upper == "SET" || upper == ".DS") names.insert(name);
  }
  return names;
}
}  // namespace

namespace {
std::vector<std::string> linesOf(const std::string& text) {
  std::vector<std::string> lines;
  std::istringstream in(text);
  for (std::string line; std::getline(in, line);) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    lines.push_back(line);
  }
  return lines;
}

bool identifierStart(char c) { return std::isalpha((unsigned char)c) || c == '_' || c == '.'; }
bool identifierPart(char c) { return std::isalnum((unsigned char)c) || c == '_' || c == '.'; }

// A word DASM reads as a directive (with or without a dot before it: "byte", ".byte").
bool isDasmDirective(const std::string& word) {
  static const std::set<std::string> directives = {"processor", "include", "incbin", "incdir", "org", "rorg", "rend", "seg", "seg.u", "align", "echo", "if", "ifconst", "ifnconst", "else",
                                                   "endif", "eif", "repeat", "repend", "mac", "macro", "endm", "subroutine", "byte", "word", "long", "dc", "dc.b", "dc.w", "ds", "ds.b",
                                                   "ds.w", "hex", "err", "list", "end", "equ", "set", "eqm"};
  std::string name = lowered(word);
  return directives.count(!name.empty() && name[0] == '.' ? name.substr(1) : name) > 0;
}

// The label a line defines at its start ("Loop", ".skip", "Loop:"), or "".
std::string labelOf(const std::string& line) {
  if (line.empty() || !identifierStart(line[0])) return "";
  size_t end = 0;
  while (end < line.size() && identifierPart(line[end])) end++;
  std::string name = line.substr(0, end);
  if (isDasmDirective(name)) return "";
  std::string rest = withoutComment(line.substr(end));
  size_t next = rest.find_first_not_of(" \t:");
  if (next != std::string::npos) {  // NAME = 1, NAME EQU 1, NAME DS 1 define names too, but not labels of code
    std::string word = lowered(rest.substr(next, rest.find_first_of(" \t", next) - next));
    if (word == "=" || word.rfind("=", 0) == 0 || word == "equ" || word == "set" || word == "eqm") return "";
  }
  return name;
}

// The instruction of a line and its first operand's name ("bne", ".noMove"); empty when the line has none.
void instructionOf(const std::string& line, std::string* op, std::string* operand) {
  op->clear(), operand->clear();
  std::string code = withoutComment(line);
  std::istringstream words(code);
  std::string first;
  if (!(words >> first)) return;
  if (!code.empty() && !std::isspace((unsigned char)code[0])) {  // a label first
    if (!(words >> first)) return;
  }
  *op = lowered(first);
  std::string argument;
  words >> argument;
  while (!argument.empty() && (argument[0] == '#' || argument[0] == '<' || argument[0] == '>' || argument[0] == '(' || argument[0] == '[')) argument.erase(argument.begin());
  size_t end = 0;
  while (end < argument.size() && identifierPart(argument[end])) end++;
  if (end > 0 && identifierStart(argument[0])) *operand = argument.substr(0, end);
}

// Which lines of `after` a change added (the same matching as addedLines: a line `before` had is not new).
std::vector<bool> addedLineFlags(const std::vector<std::string>& before, const std::vector<std::string>& after) {
  std::multiset<std::string> had(before.begin(), before.end());
  std::vector<bool> flags(after.size(), false);
  for (size_t i = 0; i < after.size(); i++) {
    auto found = had.find(after[i]);
    if (found != had.end()) had.erase(found);
    else flags[i] = true;
  }
  return flags;
}

// The directive a line holds, lowered and without a dot before it ("subroutine", "mac", "if"), or "": the first word, or the
// second after a label.
std::string directiveOf(const std::string& line) {
  std::istringstream words(lowered(withoutComment(line)));
  std::string word;
  for (int position = 0; position < 2 && words >> word; position++) {
    std::string name = !word.empty() && word[0] == '.' ? word.substr(1) : word;
    if (isDasmDirective(name)) return name;
  }
  return "";
}

// DASM's local labels (.name) belong to the code between two SUBROUTINE directives, and each macro's body has its own (every
// expansion gets a fresh scope): the scope of each line. A macro's body gets a negative number, so it never matches a routine.
std::vector<int> subroutineScopes(const std::vector<std::string>& lines) {
  std::vector<int> scopes(lines.size(), 0);
  int scope = 0, macros = 0;
  bool inMacro = false;
  for (size_t i = 0; i < lines.size(); i++) {
    std::string directive = directiveOf(lines[i]);
    if (directive == "mac" || directive == "macro") inMacro = true, macros++;
    else if (directive == "subroutine" && !inMacro) scope++;
    scopes[i] = inMacro ? -macros : scope;
    if (directive == "endm") inMacro = false;
  }
  return scopes;
}

// Whether each line is inside an IF ... ENDIF block: there a label may be defined once per branch (a table for PAL and another
// for NTSC), so a second definition is not an error to report.
std::vector<bool> conditionalLines(const std::vector<std::string>& lines) {
  std::vector<bool> inside(lines.size(), false);
  int depth = 0;
  for (size_t i = 0; i < lines.size(); i++) {
    std::string directive = directiveOf(lines[i]);
    if (directive == "if" || directive == "ifconst" || directive == "ifnconst") depth++;
    inside[i] = depth > 0;
    if ((directive == "endif" || directive == "eif") && depth > 0) depth--;
  }
  return inside;
}
}  // namespace

std::string labelAndVariableProblems(const std::string& beforeText, const std::string& afterText, const KnowledgeBase& kb,
                                     const std::function<bool(const std::string&)>& inProject, std::set<std::string>* named) {
  std::vector<std::string> before = linesOf(beforeText), after = linesOf(afterText);
  std::vector<bool> added = addedLineFlags(before, after);
  std::vector<int> scopes = subroutineScopes(after);
  std::vector<bool> conditional = conditionalLines(after);
  std::set<std::string> defined = definedNames(afterText);
  std::map<std::pair<int, std::string>, std::vector<size_t>> locals;  // (scope, .name) -> the lines that define it
  std::map<std::string, std::vector<size_t>> globals;                 // label -> the lines that define it
  for (size_t i = 0; i < after.size(); i++) {
    std::string label = labelOf(after[i]);
    if (label.empty()) continue;
    if (label[0] == '.') locals[{scopes[i], label}].push_back(i);
    else globals[label].push_back(i);
  }
  static const std::set<std::string> jumps = {"jsr", "jmp", "bne", "beq", "bcc", "bcs", "bmi", "bpl", "bvc", "bvs"};
  static const std::set<std::string> data = {"lda", "ldx", "ldy", "sta", "stx", "sty", "cmp", "cpx", "cpy", "inc", "dec", "adc", "sbc", "and", "ora", "eor", "bit", "asl", "lsr", "rol", "ror"};
  std::string problems;
  std::set<std::string> reported;
  auto known = [&](const std::string& name) { return kb.reg(name) || kb.instruction(name) || (inProject && inProject(lowered(name))); };
  for (size_t i = 0; i < after.size(); i++) {
    if (!added[i]) continue;
    // a label the change defines that the routine or the file already has: DASM stops at the second one
    std::string label = labelOf(after[i]);
    if (!label.empty() && !conditional[i] && !reported.count("defined " + label)) {
      const std::vector<size_t>& places = label[0] == '.' ? locals[{scopes[i], label}] : globals[label];
      for (size_t other : places)
        if (other != i && !added[other] && !conditional[other]) {
          reported.insert("defined " + label);
          problems += "- Your change adds the label " + label + ", which " + (label[0] == '.' ? std::string("this routine") : std::string("the file")) + " already has at line " + std::to_string(other + 1) +
                      ": DASM does not accept a label twice. Give yours another name (and use that name in your branches).\n";
          break;
        } else if (other > i && added[other] && !conditional[other]) {  // twice in the change itself
          reported.insert("defined " + label);
          problems += "- Your change puts the label " + label + " on two lines (" + std::to_string(i + 1) + " and " + std::to_string(other + 1) +
                      "): DASM does not accept a label twice. Keep one, or give the other another name (and use that name in its branches).\n";
          break;
        }
    }
    std::string op, name;
    instructionOf(after[i], &op, &name);
    if (name.empty() || reported.count(name)) continue;
    if (jumps.count(op)) {
      bool exists = name[0] == '.' ? locals.count({scopes[i], name}) > 0 : (globals.count(name) > 0 || defined.count(name) > 0 || known(name));
      if (exists) continue;
      reported.insert(name);
      if (named) named->insert(name);
      std::string code = after[i].substr(after[i].find_first_not_of(" \t") == std::string::npos ? 0 : after[i].find_first_not_of(" \t"));
      code = withoutComment(code);
      while (!code.empty() && (code.back() == ' ' || code.back() == '\t')) code.pop_back();
      if (op == "jsr")
        problems += "- \"" + code + "\" calls " + name + ", and there is no routine " + name + ". Write it in your change (its label, its code and an rts) or do the work where you are, without the jsr.\n";
      else if (name[0] == '.')
        problems += "- \"" + code + "\" goes to " + name + ", and this routine has no label " + name + " (a label starting with a dot only exists between two SUBROUTINE lines). Put " + name +
                    " at the start of the line where the code must go on, in your change, or use a label of this routine.\n";
      else
        problems += "- \"" + code + "\" goes to " + name + ", and there is no label " + name + ". Put " + name + " at the start of the line where the code must go on, in your change, or use a label that exists.\n";
      continue;
    }
    if (!data.count(op) || name[0] == '.' || defined.count(name) || known(name)) continue;
    reported.insert(name);
    if (named) named->insert(name);
    bool written = op == "sta" || op == "stx" || op == "sty" || op == "inc" || op == "dec";
    problems += "- " + name + " is " + (written ? "written" : "used") + " by your change and defined nowhere. " +
                (written ? "If it is a new RAM byte, list it in \"new_variables\" of edit_file and VCSIDE declares it (or add a line " + name + " ds 1 among the RAM variables). "
                         : "If it is a new RAM byte, give it a value first, and list it in \"new_variables\" of edit_file so VCSIDE declares it. ") +
                "Or use a name that exists.\n";
  }
  // a label the change took away that lines it kept still go to: usually lines replaced where new ones were meant to be added
  std::map<std::string, int> countBefore, countAfter;
  std::map<std::string, size_t> lineBefore;
  for (size_t i = 0; i < before.size(); i++)
    if (std::string label = labelOf(before[i]); !label.empty()) countBefore[label]++, lineBefore.emplace(label, i);
  for (auto& line : after)
    if (std::string label = labelOf(line); !label.empty()) countAfter[label]++;
  std::string taken;
  for (size_t i = 0; i < after.size(); i++) {
    if (added[i]) continue;
    std::string op, name;
    instructionOf(after[i], &op, &name);
    if (name.empty() || !jumps.count(op) || reported.count(name) || countBefore[name] <= countAfter[name]) continue;
    bool exists = name[0] == '.' ? locals.count({scopes[i], name}) > 0 : globals.count(name) > 0;
    if (exists) continue;
    reported.insert(name);
    if (named) named->insert(name);
    auto shown = [](const std::string& line) {
      std::string code = withoutComment(line);
      size_t first = code.find_first_not_of(" \t");
      code = first == std::string::npos ? "" : code.substr(first);
      while (!code.empty() && (code.back() == ' ' || code.back() == '\t' || code.back() == '\r')) code.pop_back();
      return code;
    };
    taken += "- Your change takes away the line \"" + shown(before[lineBefore[name]]) + "\" (line " + std::to_string(lineBefore[name] + 1) + "), and \"" + shown(after[i]) + "\", which it keeps (line " +
             std::to_string(i + 1) + " now), still goes to " + name + ". To add lines without taking any away use after_line; from_line and to_line replace the lines they name.\n";
  }
  // the same for a RAM byte or a constant: its line replaced ("Frame ds 1" where a new byte was meant to go after it)
  std::set<std::string> definedBefore = definedNames(beforeText);
  for (size_t i = 0; i < after.size(); i++) {
    if (added[i]) continue;
    std::string op, name;
    instructionOf(after[i], &op, &name);
    if (name.empty() || name[0] == '.' || !data.count(op) || reported.count(name) || !definedBefore.count(name) || defined.count(name)) continue;
    size_t where = before.size();
    for (size_t line = 0; line < before.size() && where == before.size(); line++)
      if (definedNames(before[line]).count(name)) where = line;
    if (where == before.size()) continue;
    reported.insert(name);
    if (named) named->insert(name);
    std::string code = withoutComment(after[i]);
    size_t first = code.find_first_not_of(" \t");
    code = first == std::string::npos ? "" : code.substr(first);
    while (!code.empty() && (code.back() == ' ' || code.back() == '\t' || code.back() == '\r')) code.pop_back();
    std::string old = withoutComment(before[where]);
    while (!old.empty() && (old.back() == ' ' || old.back() == '\t' || old.back() == '\r')) old.pop_back();
    taken += "- Your change takes away the line \"" + old + "\" (line " + std::to_string(where + 1) + "), and \"" + code + "\", which it keeps (line " + std::to_string(i + 1) +
             " now), still uses " + name + ". To add lines without taking any away use after_line; from_line and to_line replace the lines they name.\n";
  }
  return taken + problems;
}

int ramDeclarationLine(const std::string& text) {
  // "Name ds 1" at the start of a line, in a SEG.U segment (RAM), or before any segment and any instruction. With several
  // segments of RAM (the variables, and another laid over them for a routine's own bytes), the one that declares the most.
  struct Place {
    int declarations = 0, lastLine = 0;
  };
  std::vector<Place> places(1);  // the first: before any segment
  int current = 0;               // the place of this line; -1 in a segment that is not RAM
  bool codeSeen = false;
  std::vector<std::string> lines = linesOf(text);
  for (size_t i = 0; i < lines.size(); i++) {
    std::string code = withoutComment(lines[i]);
    std::istringstream words(code);
    std::string first, second;
    words >> first >> second;
    std::string firstLower = lowered(first), secondLower = lowered(second);
    if (firstLower == "seg.u" || firstLower == "seg" || secondLower == "seg.u" || secondLower == "seg") {
      bool ram = firstLower == "seg.u" || secondLower == "seg.u";
      if (ram) places.emplace_back();
      current = ram ? (int)places.size() - 1 : -1;
      continue;
    }
    if (first.empty()) continue;
    bool atStart = !code.empty() && !std::isspace((unsigned char)code[0]);
    bool declares = atStart && identifierStart(first[0]) && first[0] != '.' && (secondLower == "ds" || secondLower == ".ds" || secondLower == "ds.b");
    if (declares && current >= 0 && (current > 0 || !codeSeen)) places[current].declarations++, places[current].lastLine = (int)i + 1;
    else if (!atStart && !declares && firstLower != "org" && firstLower != "processor" && firstLower != "include") codeSeen = true;
  }
  int found = 0, most = 0;
  for (const Place& place : places)
    if (place.declarations > most) most = place.declarations, found = place.lastLine;
  return found;
}

bool declareRamBytes(const std::string& text, const std::vector<std::string>& names, const KnowledgeBase& kb, std::string* result, std::string* declared, std::string* error) {
  std::vector<std::string> lines = linesOf(text), wanted;
  std::set<std::string> defined = definedNames(text);
  std::map<std::string, size_t> jumpedTo;  // where jsr, jmp and the branches go: routines and labels, never RAM
  for (size_t i = 0; i < lines.size(); i++) {
    std::string op, operand;
    instructionOf(lines[i], &op, &operand);
    static const std::set<std::string> jumps = {"jsr", "jmp", "bne", "beq", "bcc", "bcs", "bmi", "bpl", "bvc", "bvs"};
    if (jumps.count(op) && !operand.empty()) jumpedTo.emplace(operand, i);
  }
  for (auto& raw : names) {
    std::string name = raw;
    while (!name.empty() && std::isspace((unsigned char)name.back())) name.pop_back();
    while (!name.empty() && std::isspace((unsigned char)name.front())) name.erase(name.begin());
    if (name.empty() || defined.count(name) || std::find(wanted.begin(), wanted.end(), name) != wanted.end()) continue;
    bool identifier = std::isalpha((unsigned char)name[0]) || name[0] == '_';
    for (char c : name) identifier = identifier && (std::isalnum((unsigned char)c) || c == '_');
    if (!identifier) return *error = "\"" + name + "\" is not a name for a variable (letters, digits and _, not starting with a digit)", false;
    if (kb.reg(name) || kb.instruction(name)) return *error = "\"" + name + "\" is a register or an instruction of the 2600, not a name for a new variable", false;
    if (auto jump = jumpedTo.find(name); jump != jumpedTo.end())
      return *error = "\"" + name + "\" is where the code goes (line " + std::to_string(jump->second + 1) + ": " + withoutComment(lines[jump->second]).substr(lines[jump->second].find_first_not_of(" \t") == std::string::npos ? 0 : lines[jump->second].find_first_not_of(" \t")) +
                      "), a routine or a label, not a RAM byte. If your change took its line away, keep that line", false;
    wanted.push_back(name);
  }
  *result = text;
  if (declared) declared->clear();
  if (wanted.empty()) return true;
  int line = ramDeclarationLine(text);
  if (line == 0) {
    *error = "this file declares no RAM variables (lines NAME ds 1 in a SEG.U segment) for VCSIDE to add yours to: declare them yourself where the project declares its RAM";
    return false;
  }
  // written like the line before them: the name, the same gap to DS, the same DS
  const std::string& model = lines[line - 1];
  size_t nameEnd = model.find_first_of(" \t");
  size_t keyword = nameEnd == std::string::npos ? std::string::npos : model.find_first_not_of(" \t", nameEnd);
  std::string gap = keyword == std::string::npos ? "\t" : model.substr(nameEnd, keyword - nameEnd);
  std::string word = keyword == std::string::npos ? "ds" : model.substr(keyword, model.find_first_of(" \t;", keyword) - keyword);
  size_t column = keyword == std::string::npos ? 0 : keyword;  // where DS starts, when the gap is spaces
  std::vector<std::string> added;
  for (auto& name : wanted) {
    std::string space = gap.find('\t') != std::string::npos ? gap : std::string(column > name.size() ? column - name.size() : 1, ' ');
    added.push_back(name + space + word + " 1");
    if (declared) *declared += (declared->empty() ? "" : ", ") + name;
  }
  bool crlf = text.find("\r\n") != std::string::npos;
  std::string eol = crlf ? "\r\n" : "\n";
  std::string joined;
  for (size_t i = 0; i < lines.size(); i++) {
    joined += lines[i] + (i + 1 < lines.size() || (!text.empty() && text.back() == '\n') ? eol : "");
    if ((int)i + 1 == line)
      for (auto& declaration : added) joined += declaration + eol;
  }
  if (line == (int)lines.size() && !text.empty() && text.back() != '\n') {  // the last line had no line end: the declarations go after it
    joined = text + eol;
    for (size_t k = 0; k < added.size(); k++) joined += added[k] + (k + 1 < added.size() ? eol : "");
  }
  *result = joined;
  return true;
}

namespace {
// A line written with space before it that DASM needs at column 0: a name followed by =, EQU, SET, DS or SUBROUTINE, a name with a
// colon, or a local label alone on its line. An indented name followed by anything else may be a macro, and stays.
bool definitionIndented(const std::string& line, const KnowledgeBase& kb) {
  if (line.empty() || (line[0] != ' ' && line[0] != '\t')) return false;
  std::string code = withoutComment(line);
  size_t start = code.find_first_not_of(" \t");
  if (start == std::string::npos || !identifierStart(code[start])) return false;
  size_t end = start;
  while (end < code.size() && identifierPart(code[end])) end++;
  std::string name = code.substr(start, end - start);
  if (kb.instruction(name) || isDasmDirective(name)) return false;
  bool colon = end < code.size() && code[end] == ':';
  std::istringstream rest(code.substr(end + (colon ? 1 : 0)));
  std::string next;
  rest >> next;
  next = lowered(next);
  if (colon) return true;
  if (next == "=" || next.rfind("=", 0) == 0 || next == "equ" || next == "set" || next == "eqm" || next == "ds" || next == ".ds" || next == "ds.b" || next == "ds.w" || next == "subroutine") return true;
  return name[0] == '.' && next.empty();
}
}  // namespace

std::string dedentAsmDefinitions(const std::string& text, const KnowledgeBase& kb, size_t firstLine, size_t lastLine) {
  std::string result;
  size_t lineNumber = 0;
  for (size_t start = 0; start <= text.size();) {
    size_t end = text.find('\n', start);
    std::string line = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
    if (lineNumber >= firstLine && lineNumber <= lastLine && definitionIndented(line, kb)) line = line.substr(line.find_first_not_of(" \t"));
    result += line;
    if (end == std::string::npos) break;
    result += '\n';
    start = end + 1;
    lineNumber++;
  }
  return result;
}

std::string strayRamDeclarations(const std::string& beforeText, const std::string& afterText, std::vector<std::string>* names) {
  if (ramDeclarationLine(afterText) == 0) return afterText;  // nowhere to move them to
  std::vector<std::string> before = linesOf(beforeText), after = linesOf(afterText), kept;
  std::vector<bool> added = addedLineFlags(before, after);
  bool inRam = false, segments = false, moved = false;
  for (size_t i = 0; i < after.size(); i++) {
    std::string code = withoutComment(after[i]);
    std::istringstream words(code);
    std::string first, second, third, more;
    words >> first >> second >> third >> more;
    std::string firstLower = lowered(first), secondLower = lowered(second);
    if (firstLower == "seg.u" || firstLower == "seg" || secondLower == "seg.u" || secondLower == "seg") segments = true, inRam = firstLower == "seg.u" || secondLower == "seg.u";
    bool atStart = !code.empty() && !std::isspace((unsigned char)code[0]);
    bool oneByte = atStart && identifierStart(first[0]) && first[0] != '.' && (secondLower == "ds" || secondLower == ".ds" || secondLower == "ds.b") && (third.empty() || third == "1") && more.empty();
    if (added[i] && oneByte && segments && !inRam) {
      names->push_back(first);
      moved = true;
      continue;
    }
    kept.push_back(after[i]);
  }
  if (!moved) return afterText;
  const std::string eol = afterText.find("\r\n") != std::string::npos ? "\r\n" : "\n";
  std::string joined;
  for (size_t i = 0; i < kept.size(); i++) joined += kept[i] + (i + 1 < kept.size() || (!afterText.empty() && afterText.back() == '\n') ? eol : "");
  return joined;
}

std::vector<std::string> undeclaredStores(const std::string& beforeText, const std::string& afterText, const KnowledgeBase& kb,
                                          const std::function<bool(const std::string&)>& inProject) {
  std::vector<std::string> before = linesOf(beforeText), after = linesOf(afterText), names;
  std::vector<bool> added = addedLineFlags(before, after);
  std::set<std::string> defined = definedNames(afterText);
  for (size_t i = 0; i < after.size(); i++) {
    if (!added[i]) continue;
    std::string op, name;
    instructionOf(after[i], &op, &name);
    if (!(op == "sta" || op == "stx" || op == "sty" || op == "inc" || op == "dec") || name.empty() || name[0] == '.') continue;
    if (defined.count(name) || kb.reg(name) || kb.instruction(name) || (inProject && inProject(lowered(name)))) continue;
    if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
  }
  return names;
}

std::string proposalProblems(const std::string& request, const std::string& before, const std::string& after, const KnowledgeBase& kb,
                             const std::function<bool(const std::string&)>& inProject, bool batariBasic) {
  auto withoutSpaces = [](const std::string& text) {
    std::string kept;
    for (char c : text)
      if (c != ' ' && c != '\t' && c != '\r' && c != '\n') kept += c;
    return kept;
  };
  if (withoutSpaces(before) == withoutSpaces(after))
    return "- The change changes nothing: the new text is the old one with other spaces. Put the code you add in \"replace\" (keep the line you search for and add the new lines after it).\n";
  std::string added = addedLines(before, after), problems;
  if (added.empty()) return "";
  std::string asked = lowered(request);
  // the fire button is not in the joystick port: it is INPT4 (player 0) and INPT5 (player 1), bit 7, 0 when pressed
  bool aboutFire = false;
  for (const char* word : {"botón", "boton", "button", "disparo", "fire", "trigger", "pulse", "pulsa", "press"})
    aboutFire = aboutFire || asked.find(word) != std::string::npos;
  std::string code;
  {
    std::istringstream in(added);
    std::string line;
    while (std::getline(in, line)) code += withoutComment(line) + "\n";
  }
  bool readsPort = hasWord(code, "SWCHA"), readsFire = hasWord(code, "INPT4") || hasWord(code, "INPT5");
  if (!readsFire) {  // a routine rewritten around the read of the button it keeps: the read is a few lines before or after the change
    std::vector<std::string> beforeLines = linesOf(before), afterLines = linesOf(after);
    std::vector<bool> addedFlags = addedLineFlags(beforeLines, afterLines);
    int firstAdded = -1, lastAdded = -1;
    for (int i = 0; i < (int)addedFlags.size(); i++)
      if (addedFlags[i]) lastAdded = i, firstAdded = firstAdded < 0 ? i : firstAdded;
    for (int i = std::max(0, firstAdded - 15); firstAdded >= 0 && i <= std::min((int)afterLines.size() - 1, lastAdded + 15) && !readsFire; i++) {
      std::string near = withoutComment(afterLines[i]);
      readsFire = hasWord(near, "INPT4") || hasWord(near, "INPT5");
    }
  }
  if (!readsPort && !readsFire) {
    // the change tests bits right after a read of SWCHA that was already there ("lda SWCHA" / "and #%00000001  ; fire button"): look at the lines before the first added one
    std::set<std::string> had;
    {
      std::istringstream old(before);
      std::string line;
      while (std::getline(old, line)) had.insert(line);
    }
    std::vector<std::string> lines;
    {
      std::istringstream now(after);
      std::string line;
      while (std::getline(now, line)) lines.push_back(line);
    }
    size_t firstAdded = lines.size();
    for (size_t i = 0; i < lines.size() && firstAdded == lines.size(); i++)
      if (!had.count(lines[i])) firstAdded = i;
    std::string talksAboutFire = lowered(added);
    bool mentionsFire = talksAboutFire.find("fire") != std::string::npos || talksAboutFire.find("button") != std::string::npos || talksAboutFire.find("disparo") != std::string::npos ||
                        talksAboutFire.find("botón") != std::string::npos || talksAboutFire.find("boton") != std::string::npos;
    for (size_t i = firstAdded > 10 ? firstAdded - 10 : 0; i < firstAdded; i++) readsPort = readsPort || (mentionsFire && hasWord(withoutComment(lines[i]), "SWCHA"));
  }
  bool addsInstructions = false;  // a change of RAM bytes and constants alone (a step of a larger one) reads no button anywhere
  {
    std::istringstream in(added);
    std::string line, op, operand;
    while (!addsInstructions && std::getline(in, line)) {
      instructionOf(line, &op, &operand);
      addsInstructions = !op.empty() && kb.instruction(op);
    }
  }
  if (addsInstructions) {
    // a change that deals with the button (it says so in a comment or a label) and reads neither INPT4 nor INPT5 has found the button somewhere it is not
    std::string addedLower = lowered(added);
    bool addedMentionsFire = addedLower.find("fire") != std::string::npos || addedLower.find("button") != std::string::npos || addedLower.find("disparo") != std::string::npos ||
                             addedLower.find("botón") != std::string::npos || addedLower.find("boton") != std::string::npos;
    readsPort = readsPort || addedMentionsFire;
  }
  if (aboutFire && readsPort && !readsFire && !batariBasic)
    problems += "- The fire button is not in SWCHA or any other register you named (SWCHA has only the four directions of each joystick). Read it from INPT4 (player 0) or INPT5 (player 1): "
                "bit 7 is 0 while the button is pressed (lda INPT4 / bmi NotPressed). To act once per press, keep the previous state in a RAM byte.\n";
  if (!batariBasic) {  // instructions of the 65C02 that the 2600's 6507 does not have
    static const std::set<std::string> only65c02 = {"bra", "phx", "phy", "plx", "ply", "stz", "trb", "tsb", "wai", "stp"};
    std::istringstream in(added);
    std::string line;
    std::set<std::string> seen;
    std::string list;
    while (std::getline(in, line)) {
      std::istringstream words(withoutComment(line));
      std::string first;
      words >> first;
      if (!first.empty() && (line[0] == ' ' || line[0] == '\t') == false) words >> first;  // a label first
      std::string op = lowered(first);
      if (only65c02.count(op) && seen.insert(op).second) list += (list.empty() ? "" : ", ") + op;
    }
    if (!list.empty())
      problems += "- The 2600's 6507 is a 6502: it has no " + list + " instruction (those are 65C02). Use jmp for bra, and the 6502 way for the others.\n";
  }
  if (readsFire && !batariBasic) {
    // INPT4/INPT5 bit 7 is 0 while pressed: bmi branches when the button is RELEASED, bpl when it is PRESSED. A label that says the opposite is a sign of the mix-up.
    std::istringstream in(added);
    std::string line, previous;
    while (std::getline(in, line)) {
      std::string code = withoutComment(line);
      std::istringstream words(code);
      std::string first, label;
      words >> first >> label;
      std::string op = lowered(first);
      if ((op == "bmi" || op == "bpl") && (hasWord(previous, "INPT4") || hasWord(previous, "INPT5"))) {
        std::string name = lowered(label);
        auto has = [&](std::initializer_list<const char*> parts) {
          for (const char* part : parts)
            if (name.find(part) != std::string::npos) return true;
          return false;
        };
        bool saysPressed = has({"press", "fire", "jump", "shoot", "pushed", "down"}) && !has({"not", "no", "release", "skip", "idle", "up", "done", "end", "exit", "out"});
        bool saysReleased = has({"release", "notpress", "nofire", "nojump", "skip", "idle"});
        if (op == "bmi" && saysPressed)
          problems += "- After lda INPT4, bmi branches when the button is NOT pressed (bit 7 = 1 means released); \"" + label + "\" sounds like the pressed case. Use bpl to branch when it is pressed, or bmi to skip the code.\n";
        else if (op == "bpl" && saysReleased)
          problems += "- After lda INPT4, bpl branches when the button IS pressed (bit 7 = 0); \"" + label + "\" sounds like the released case. Use bmi to branch when it is released.\n";
      }
      if (!code.empty() && code.find_first_not_of(" \t") != std::string::npos) previous = code;
    }
  }
  {  // code that was there is not thrown away by a change that only adds something
    bool wantsRemoval = false;
    for (const char* word : {"quita", "elimina", "borra", "remove", "delete", "sustituye", "reemplaza", "replace", "cambia", "change", "arregla", "fix", "corrige", "refactor", "simplifica", "limpia", "clean", "mueve", "move", "renombra", "rename"})
      wantsRemoval = wantsRemoval || asked.find(word) != std::string::npos;
    std::vector<std::string> gone = removedLineList(before, after);
    int code = 0;
    for (auto& line : gone) code += !isBlankOrComment(line);
    if (!wantsRemoval && code >= 3)
      problems += "- Your change deletes " + std::to_string(code) + " lines of the existing code (for example \"" + [&] {
        for (auto& line : gone)
          if (!isBlankOrComment(line)) {
            size_t at = line.find_first_not_of(" \t");
            return line.substr(at);
          }
        return std::string();
      }() + "\") and the user did not ask for that. Keep them: the \"replace\" text must contain every old line you do not mean to change, with your new lines among them.\n";
  }
  std::set<std::string> namedAbove;  // names the checks of labels and variables reported: not reported again as unknown
  if (!batariBasic) problems += labelAndVariableProblems(before, after, kb, inProject, &namedAbove);
  {
    auto unknown = unknownNames("```\n" + added + "```", kb, inProject, 6, batariBasic);
    unknown.erase(std::remove_if(unknown.begin(), unknown.end(), [&](const std::string& name) { return namedAbove.count(name) > 0; }), unknown.end());
    if (!unknown.empty()) {
      problems += "- These names exist nowhere (not in the 2600's registers, not in the project, not defined by your change): ";
      for (size_t i = 0; i < unknown.size(); i++) problems += (i ? ", " : "") + unknown[i];
      problems += ". Define each one in your change (a label, NAME EQU value, or a RAM byte: a line NAME DS 1 among the variables at the top of the file) or use a name that exists.\n";
    }
  }
  return problems;
}

namespace {
// a line DASM would take as a label although it is meant as a statement
bool statementAtColumnZero(const std::string& line, const KnowledgeBase& kb) {
  if (line.empty() || std::isspace((unsigned char)line[0]) || line[0] == ';' || line[0] == '*') return false;
  std::string word = line.substr(0, line.find_first_of(" \t;"));
  if (!word.empty() && word.back() == ':') return false;  // Label:
  std::string bare = lowered(word);
  if (!bare.empty() && bare[0] == '.') bare.erase(0, 1);
  static const std::set<std::string> directives = {"processor", "include", "incbin", "incdir", "org", "rorg", "seg", "seg.u", "align", "echo",
                                                   "if", "ifconst", "ifnconst", "else", "endif", "eif", "repeat", "repend", "mac", "macro",
                                                   "endm", "subroutine", "byte", "word", "long", "dc", "dc.b", "dc.w", "ds", "ds.b", "ds.w",
                                                   "hex", "err", "list", "end", "byte.b", "word.w"};
  if (directives.count(bare)) return true;
  std::string upper = bare;
  for (auto& character : upper) character = (char)std::toupper((unsigned char)character);
  return kb.instruction(upper) != nullptr && word.find('.') == std::string::npos;
}
}  // namespace

std::string indentAsmStatements(const std::string& text, const KnowledgeBase& kb, size_t firstLine, size_t lastLine) {
  std::string result;
  size_t lineNumber = 0;
  for (size_t start = 0; start <= text.size();) {
    size_t end = text.find('\n', start);
    std::string line = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
    if (lineNumber >= firstLine && lineNumber <= lastLine && statementAtColumnZero(line, kb)) result += '\t';
    result += line;
    if (end == std::string::npos) break;
    result += '\n';
    start = end + 1;
    lineNumber++;
  }
  return result;
}

std::string indentAsmCodeBlocks(const std::string& answer, const KnowledgeBase& kb) {
  static const std::set<std::string> assembly = {"asm", "dasm", "6502", "assembly", "s", "a65", "ca65"};
  std::string result;
  bool inside = false, fixing = false;
  std::string block;
  for (size_t start = 0; start <= answer.size();) {
    size_t end = answer.find('\n', start);
    std::string line = answer.substr(start, end == std::string::npos ? std::string::npos : end - start);
    size_t firstCharacter = line.find_first_not_of(" \t");
    std::string trimmed = firstCharacter == std::string::npos ? "" : line.substr(firstCharacter);
    bool fence = trimmed.rfind("```", 0) == 0;
    if (fence && !inside) {
      inside = true;
      std::string info = lowered(trimmed.substr(3));
      info = info.substr(0, info.find_first_of(" \t"));
      fixing = assembly.count(info) > 0;
      result += line;
    } else if (fence && inside) {
      inside = false;
      result += line;
    } else {
      result += inside && fixing && statementAtColumnZero(line, kb) ? "\t" + line : line;
    }
    if (end == std::string::npos) break;
    result += '\n';
    start = end + 1;
  }
  return result;
}

}  // namespace vcs::assistant
