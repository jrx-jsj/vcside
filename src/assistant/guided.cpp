// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Juan Sánchez Jurado
#include "assistant/guided.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

#include "assistant/domain_checks.h"
#include "assistant/prompt.h"

namespace vcs::assistant {

using json = nlohmann::json;
using ojson = nlohmann::ordered_json;

namespace {

const char* kSystem =
    "You help make ONE change to an Atari 2600 game written in 6502 assembly for the DASM assembler. VCSIDE, the editor, leads: it asks you one small question at a time and you answer "
    "ONLY with the JSON object it asks for. The 2600 has a 6507 (a 6502: no 65C02 instructions such as bra, stz, phx), 128 bytes of RAM and the TIA and RIOT registers. "
    "Use only names that exist: the registers of the reference, the names of the file you are shown, and the new variables you declare.";

std::string lowered(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return (char)std::tolower(c); });
  return text;
}

std::string trimmed(const std::string& line) {
  size_t a = line.find_first_not_of(" \t\r"), b = line.find_last_not_of(" \t\r");
  return a == std::string::npos ? std::string() : line.substr(a, b - a + 1);
}

std::string codeOf(const std::string& line) {
  size_t semicolon = line.find(';');
  return semicolon == std::string::npos ? line : line.substr(0, semicolon);
}

std::vector<std::string> wordsOf(const std::string& text) {
  std::vector<std::string> words;
  std::istringstream in(text);
  for (std::string word; in >> word;) words.push_back(word);
  return words;
}

bool isIdentifier(const std::string& text) {
  if (text.empty() || !(std::isalpha((unsigned char)text[0]) || text[0] == '_')) return false;
  for (char c : text)
    if (!(std::isalnum((unsigned char)c) || c == '_')) return false;
  return true;
}

// directives that may stand at the start of a line and are not labels
bool isDirective(const std::string& word) {
  static const std::set<std::string> names = {"processor", "include", "incbin", "incdir", "org", "rorg", "rend", "seg", "seg.u", "mac", "endm", "macro", "if", "ifconst", "ifnconst", "else", "endif", "eif",
                                              "echo", "repeat", "repend", "align", "subroutine", "ds", "dc", "dc.b", "dc.w", "byte", "word", "hex", "err", "list", "equ", "set", "eqm", "end",
                                              ".byte", ".word", ".ds", ".dc", ".org", ".align"};
  return names.count(lowered(word)) > 0;
}

bool definesData(const std::string& word) {
  static const std::set<std::string> names = {"equ", "=", "set", "eqm", "ds", ".ds", "dc", "dc.b", "dc.w", ".byte", ".word", "byte", "word", "hex", "mac", "macro"};
  return names.count(lowered(word)) > 0;
}

std::string capped(const std::string& text, size_t limit) { return text.size() <= limit ? text : utf8Cut(text, limit) + "..."; }

// A definition (NAME = old ; comment, or NAME EQU old) with another value; the comment stays in its column when there is room.
std::string definitionWith(const std::string& line, const std::string& value) {
  size_t comment = line.find(';');
  std::string code = comment == std::string::npos ? line : line.substr(0, comment);
  size_t nameEnd = code.find_first_of(" \t=");
  size_t op = nameEnd == std::string::npos ? std::string::npos : code.find_first_not_of(" \t", nameEnd);
  if (op == std::string::npos) return line;
  size_t start = code[op] == '=' ? op + 1 : op + 3;  // past = or EQU
  size_t valueStart = code.find_first_not_of(" \t", start);
  if (valueStart == std::string::npos) valueStart = code.size();
  size_t valueEnd = code.find_last_not_of(" \t");
  valueEnd = valueEnd == std::string::npos || valueEnd < valueStart ? valueStart : valueEnd + 1;
  std::string result = code.substr(0, valueStart) + value;
  if (comment == std::string::npos) return result;
  std::string gap = code.substr(valueEnd);
  if (gap.find('\t') == std::string::npos) gap = std::string(std::max<long>(1, (long)gap.size() + (long)(valueEnd - valueStart) - (long)value.size()), ' ');
  return result + (gap.empty() ? " " : gap) + line.substr(comment);
}

// Whether a template tests something itself (a button, a time): a line that is not only a slot.
bool testsItself(const RecipeTemplate& recipe) {
  for (auto& line : recipe.code) {
    std::string text = trimmed(line);
    if (!(text.size() > 2 && text.front() == '{' && text.back() == '}')) return true;
  }
  return false;
}

// The first JSON object in what the model wrote.
json objectIn(const std::string& text) {
  size_t open = text.find('{'), close = text.rfind('}');
  if (open == std::string::npos || close == std::string::npos || close < open) return json();
  json value = json::parse(text.substr(open, close - open + 1), nullptr, false);
  return value.is_object() ? value : json();
}

}  // namespace

bool Guided::applies(const GuidedInput& input, std::string* why) {
  std::string extension = lowered(std::filesystem::path(input.file).extension().string());
  if (input.batariBasic || (extension != ".asm" && extension != ".s" && extension != ".a65" && extension != ".inc")) {
    if (why) *why = "the guided procedure works on a DASM assembly file: open the one to change";
    return false;
  }
  if (!input.kb || input.fileText.find_first_not_of(" \t\r\n") == std::string::npos) {
    if (why) *why = "there is no assembly file in front to change";
    return false;
  }
  return true;
}

bool Guided::start(const GuidedInput& input, GuidedStep* step, std::string* why) {
  if (!applies(input, why)) return false;
  input_ = input;
  lines_.clear(), routines_.clear(), variables_.clear(), recipes_.clear();
  variablesLine_ = 0, stage_ = 0, attempts_ = 0, withoutChangeValue_ = false;
  routine_.clear(), lastAnswer_.clear();
  {
    std::istringstream in(input.fileText);
    for (std::string line; std::getline(in, line);) {
      if (!line.empty() && line.back() == '\r') line.pop_back();
      lines_.push_back(line);
    }
  }
  // the routines (a label followed by instructions) and the RAM bytes the file declares before its code starts
  bool codeSeen = false;
  int instructions = 0;
  for (size_t i = 0; i < lines_.size(); i++) {
    std::vector<std::string> words = wordsOf(codeOf(lines_[i]));
    if (words.empty()) continue;
    bool atStart = !lines_[i].empty() && lines_[i][0] != ' ' && lines_[i][0] != '\t';
    std::string first = words[0];
    if (!first.empty() && first.back() == ':') first.pop_back();
    if (atStart && isIdentifier(first) && !isDirective(first) && !input.kb->instruction(first)) {
      std::string second = words.size() > 1 ? words[1] : "";
      if (lowered(second) == "ds" || lowered(second) == ".ds") {
        variables_.push_back(first);
        if (!codeSeen) variablesLine_ = (int)i + 1;
        continue;
      }
      if (definesData(second)) continue;
      if (!routines_.empty()) routines_.back().last = (int)i;
      if (!routines_.empty() && instructions < 2) routines_.pop_back();  // a label over data, or an empty one
      instructions = 0;
      Routine routine;
      routine.name = first, routine.first = (int)i + 1, routine.last = (int)lines_.size();
      size_t semicolon = lines_[i].find(';');
      if (semicolon != std::string::npos) routine.comment = trimmed(lines_[i].substr(semicolon + 1));
      else if (i > 0 && trimmed(lines_[i - 1]).rfind(";", 0) == 0) routine.comment = trimmed(trimmed(lines_[i - 1]).substr(1));
      routines_.push_back(routine);
      words.erase(words.begin());
      if (words.empty()) continue;
      first = words[0];
    }
    if (input.kb->instruction(first)) instructions++, codeSeen = true;
  }
  if (!routines_.empty() && instructions < 2) routines_.pop_back();
  // the constants the file defines: a "set" of one gives it a new value where it is defined
  constants_.clear();
  for (size_t i = 0; i < lines_.size(); i++) {
    const std::string& line = lines_[i];
    if (line.empty() || line[0] == ' ' || line[0] == '\t') continue;
    std::string code = codeOf(line);
    size_t nameEnd = 0;
    while (nameEnd < code.size() && (std::isalnum((unsigned char)code[nameEnd]) || code[nameEnd] == '_')) nameEnd++;
    std::string name = code.substr(0, nameEnd), rest = trimmed(code.substr(nameEnd));
    if (!isIdentifier(name) || rest.size() < 2) continue;
    bool equals = rest[0] == '=' && rest[1] != '=';
    bool equ = rest.size() > 4 && lowered(rest.substr(0, 3)) == "equ" && (rest[3] == ' ' || rest[3] == '\t');
    if (!equals && !equ) continue;
    constants_[name] = constants_.count(name) ? 0 : (int)i + 1;
  }
  if (routines_.empty()) {
    if (why) *why = "the file has no routine (a label followed by instructions) to put the change in";
    return false;
  }
  findEffects();
  stage_ = 1;
  *step = recipeStep();
  return true;
}

void Guided::findEffects() {
  effects_ = Effects();
  auto aboutSound = [](const std::string& word) {
    std::string low = lowered(word);
    for (const char* part : {"sfx", "sound", "effect", "snd"})
      if (low.find(part) != std::string::npos) return true;
    return false;
  };
  // the calls the file makes: a number loaded ("ldy #sfxSTEPS"), then on the next line of code a routine called with it
  std::map<std::string, Effects> calls;
  std::string loaded;
  char reg = 'a';
  for (auto& line : lines_) {
    std::vector<std::string> words = wordsOf(codeOf(line));
    if (words.empty()) continue;
    size_t at = 0;
    if (line[0] != ' ' && line[0] != '\t' && !input_.kb->instruction(words[0])) at = 1;  // a label in front
    if (at >= words.size()) continue;
    std::string operation = lowered(words[at]);
    std::string operand = at + 1 < words.size() ? words[at + 1] : "";
    if ((operation == "lda" || operation == "ldx" || operation == "ldy") && operand.size() > 1 && operand[0] == '#' && isIdentifier(operand.substr(1))) {
      loaded = operand.substr(1), reg = operation[2];
      continue;
    }
    if ((operation == "jsr" || operation == "jmp") && !loaded.empty() && isIdentifier(operand) && (aboutSound(loaded) || aboutSound(operand))) {
      Effects& found = calls[operand];
      found.routine = operand, found.reg = reg;
      if (std::find(found.names.begin(), found.names.end(), loaded) == found.names.end()) found.names.push_back(loaded);
    }
    loaded.clear();
  }
  for (auto& item : calls)
    if (item.second.names.size() > effects_.names.size()) effects_ = item.second;
  if (effects_.names.empty()) return;
  // the effects the project defines and has not used yet: names with the same beginning ("sfx", "MUSIC_EFFECT_"), defined with
  // = or EQU in the file or in a file it includes
  std::set<std::string> prefixes;
  for (auto& name : effects_.names) {
    size_t underscore = name.rfind('_');
    if (underscore != std::string::npos && underscore + 1 < name.size()) prefixes.insert(name.substr(0, underscore + 1));
    else {
      size_t lower = 0;
      while (lower < name.size() && std::islower((unsigned char)name[lower])) lower++;
      if (lower >= 2 && lower < name.size()) prefixes.insert(name.substr(0, lower));
    }
  }
  std::vector<std::string> texts = {input_.fileText};
  namespace fs = std::filesystem;
  fs::path fileDir = (fs::path(input_.projectDir) / input_.file).parent_path();
  for (auto& line : lines_) {
    std::vector<std::string> words = wordsOf(codeOf(line));
    if (words.size() < 2 || lowered(words[0]) != "include") continue;
    std::string name = words[1];
    name.erase(std::remove(name.begin(), name.end(), '"'), name.end());
    std::vector<fs::path> places = {fileDir / name, fs::path(input_.projectDir) / name, fs::path(input_.projectDir) / "generated" / name};
    std::error_code error;
    for (auto& folder : fs::directory_iterator(fs::path(input_.projectDir) / "generated", error))
      if (folder.is_directory()) places.push_back(folder.path() / name);
    for (auto& place : places) {
      if (!fs::is_regular_file(place, error) || fs::file_size(place, error) > 400000) continue;
      std::ifstream in(place, std::ios::binary);
      std::stringstream text;
      text << in.rdbuf();
      texts.push_back(text.str());
      break;
    }
  }
  for (auto& text : texts) {
    std::istringstream in(text);
    for (std::string line; std::getline(in, line) && effects_.names.size() < 30;) {
      if (line.empty() || line[0] == ' ' || line[0] == '\t') continue;
      std::vector<std::string> words = wordsOf(codeOf(line));
      if (words.empty()) continue;
      std::string name = words[0];
      size_t equals = name.find('=');
      bool defines = equals != std::string::npos || (words.size() > 1 && (words[1] == "=" || lowered(words[1]) == "equ" || words[1][0] == '='));
      if (equals != std::string::npos) name = name.substr(0, equals);
      if (!defines || !isIdentifier(name)) continue;
      bool ours = false;
      for (auto& prefix : prefixes) ours = ours || name.rfind(prefix, 0) == 0;
      if (ours && std::find(effects_.names.begin(), effects_.names.end(), name) == effects_.names.end()) effects_.names.push_back(name);
    }
  }
}

GuidedStep Guided::recipeStep() const {
  GuidedStep step;
  step.label = "Choosing the recipe";
  step.system = kSystem;
  ojson ids = ojson::array();
  std::string list;
  for (auto& technique : input_.kb->techniques()) {
    if (technique.id.rfind("7800-", 0) == 0 || technique.id.rfind("tinyelf-", 0) == 0) continue;  // other machines and languages
    if (withoutChangeValue_ && technique.id == "change-a-value") continue;
    ids.push_back(technique.id);
    list += "- " + technique.id + ": " + technique.title + "\n";
  }
  // what does not change comes first, the request last: the helper's prompt cache reuses the beginning a prompt shares with an
  // earlier one, so the list is read once, not on every request
  step.prompt = "These are the recipes of the reference:\n" + list + "\nThe user asks: \"" + input_.request + "\"\n\n"
                "Which of them are needed to do what the user asks? Name the one or two that fit best, the most specific first; an empty list if none fits.\n"
                "Answer with JSON: {\"recipes\": [\"<id>\", ...]}";
  step.schema = ojson{{"type", "object"}, {"properties", ojson{{"recipes", ojson{{"type", "array"}, {"items", ojson{{"type", "string"}, {"enum", ids}}}, {"maxItems", 2}}}}}, {"required", ojson::array({"recipes"})}};
  step.maxTokens = 80;
  return step;
}

GuidedStep Guided::routineStep() const {
  GuidedStep step;
  step.label = "Choosing the routine";
  step.system = kSystem;
  ojson names = ojson::array();
  std::string list;
  for (auto& routine : routines_) {
    names.push_back(routine.name);
    list += "- " + routine.name + " (lines " + std::to_string(routine.first) + "-" + std::to_string(routine.last) + ")" + (routine.comment.empty() ? "" : ": " + capped(routine.comment, 90)) + "\n";
    if (list.size() > 6000) break;
  }
  std::string recipes;
  for (auto& technique : input_.kb->techniques())
    if (std::find(recipes_.begin(), recipes_.end(), technique.id) != recipes_.end()) recipes += "- " + technique.title + ": " + capped(technique.summary, 300) + "\n";
  step.prompt = (input_.notes.empty() ? "" : "Notes from the author of the project (follow them):\n" + capped(input_.notes, 1800) + "\n\n") + "The routines of " + input_.file + ":\n" + list +
                "\nThe user asks: \"" + input_.request + "\"\n\n" + (recipes.empty() ? "" : "What the reference says:\n" + recipes + "\n") +
                "In which routine do the new lines go? Code that reads the controls or changes the game's state runs once per frame, outside the picture: it goes in the routine that already does that "
                "kind of thing. Never choose a routine that draws the screen (those are counted cycle by cycle).\n"
                "Answer with JSON: {\"routine\": \"<name>\"}";
  step.schema = ojson{{"type", "object"}, {"properties", ojson{{"routine", ojson{{"type", "string"}, {"enum", names}}}}}, {"required", ojson::array({"routine"})}};
  step.maxTokens = 60;
  return step;
}

ojson Guided::actionSchema() {
  return ojson{{"type", "object"},
               {"properties",
                ojson{{"do", ojson{{"type", "string"}, {"enum", ojson::array({"inc", "dec", "set", "add", "sub", "flip", "write", "call", "goto", "sound", "tone", "random"})}}},
                      {"target", ojson{{"type", "string"}}},
                      {"value", ojson{{"type", "string"}}},
                      {"a", ojson{{"type", "string"}}},
                      {"x", ojson{{"type", "string"}}},
                      {"y", ojson{{"type", "string"}}}}},
               {"required", ojson::array({"do", "target"})}};
}

// One action of a slot as assembly lines. A RAM variable the file does not have is added to *newVariables. Returns what is wrong
// with it, or "" if it could be written.
std::string Guided::actionLines(const json& action, const std::string& indent, std::vector<std::string>* lines, std::vector<std::string>* newVariables) const {
  auto text = [&](const char* key) {
    if (!action.contains(key)) return std::string();
    const json& value = action[key];
    return value.is_string() ? trimmed(value.get<std::string>()) : value.is_number_integer() ? std::to_string(value.get<long long>()) : std::string();
  };
  std::string what = lowered(text("do")), target = text("target"), value = text("value");
  while (!target.empty() && (target[0] == '#' || target[0] == '.')) target.erase(target.begin());
  while (!value.empty() && value[0] == '#') value.erase(value.begin());
  auto isNumber = [](const std::string& written) {
    if (written.empty()) return false;
    if (written[0] == '$') return written.size() > 1 && written.find_first_not_of("0123456789abcdefABCDEF", 1) == std::string::npos;
    if (written[0] == '%') return written.size() > 1 && written.find_first_not_of("01", 1) == std::string::npos;
    return written.find_first_not_of("0123456789") == std::string::npos;
  };
  auto isVariable = [&](const std::string& name) { return std::find(variables_.begin(), variables_.end(), name) != variables_.end() || std::find(newVariables->begin(), newVariables->end(), name) != newVariables->end(); };
  auto isLabel = [&](const std::string& name) {
    for (auto& routine : routines_)
      if (routine.name == name) return true;
    // any other label or constant of the file or the project
    return isIdentifier(name) && input_.inProject && input_.inProject(lowered(name)) && !input_.kb->reg(name) && !input_.kb->instruction(name);
  };
  // "#5", "5", "$1E", a constant of the project, or a variable: the operand of a load
  auto operand = [&](const std::string& written, std::string* out) {
    if (isNumber(written)) return *out = "#" + written, true;
    if (isVariable(written)) return *out = written, true;
    if (isLabel(written)) return *out = "#" + written, true;  // a constant
    return false;
  };
  auto variable = [&](std::string* wrong) {
    if (!isIdentifier(target) || input_.kb->reg(target) || input_.kb->instruction(target)) return *wrong = "\"" + target + "\" is not a name for a RAM variable (for a register of the 2600 use \"write\")", false;
    if (!isVariable(target)) {
      if (isLabel(target)) return *wrong = "\"" + target + "\" is a label or a constant of the file, not a RAM variable", false;
      newVariables->push_back(target);
    }
    return true;
  };
  std::string wrong, loaded;
  // "set" a register and "write" a variable mean the same as the other one: no try is spent on the name
  if (what == "set" && input_.kb->reg(target)) what = "write";
  else if (what == "write" && !input_.kb->reg(target) && isVariable(target)) what = "set";
  if (what == "set" && constants_.count(target) && !isVariable(target)) {
    // a constant of the file (LIVES = 3): its definition takes the new value, and every use of it with it
    int line = constants_.at(target);
    if (line == 0) return "\"" + target + "\" is defined in more than one place of the file: set a RAM variable instead";
    if (!isNumber(value) && !(value != target && isLabel(value))) return "\"value\" of set for the constant " + target + " must be a number or another constant; got \"" + value + "\"";
    replaced_[line] = definitionWith(lines_[line - 1], value);
  } else if (what == "inc" || what == "dec") {
    if (!variable(&wrong)) return wrong;
    lines->push_back(indent + what + " " + target);
  } else if (what == "set") {
    if (!variable(&wrong)) return wrong;
    if (!operand(value, &loaded)) return "\"value\" of set must be a number, a constant or a variable of the file; got \"" + value + "\"";
    lines->push_back(indent + "lda " + loaded);
    lines->push_back(indent + "sta " + target);
  } else if (what == "add" || what == "sub") {
    if (!variable(&wrong)) return wrong;
    if (value.size() > 1 && value[0] == '-') value.erase(value.begin()), what = what == "add" ? "sub" : "add";  // add -1 is sub 1
    if (!operand(value, &loaded)) return "\"value\" of " + what + " must be a number, a constant or a variable of the file; got \"" + value + "\"";
    lines->push_back(indent + "lda " + target);
    lines->push_back(indent + (what == "add" ? "clc" : "sec"));
    lines->push_back(indent + (what == "add" ? "adc " : "sbc ") + loaded);
    lines->push_back(indent + "sta " + target);
  } else if (what == "write") {
    const Register* reg = input_.kb->reg(target);
    if (!reg) return "\"" + target + "\" is not a register of the 2600 (for a RAM variable use \"set\")";
    if (!operand(value, &loaded)) return "\"value\" of write must be a number, a constant or a variable of the file; got \"" + value + "\"";
    lines->push_back(indent + "lda " + loaded);
    lines->push_back(indent + "sta " + reg->name);
  } else if (what == "call" || what == "goto") {
    bool known = false;
    for (auto& routine : routines_) known = known || routine.name == target;
    if (!known && !isLabel(target)) {
      std::string names;
      for (size_t i = 0; i < routines_.size() && i < 40; i++) names += (i ? ", " : "") + routines_[i].name;
      return "\"" + target + "\" is not a routine or a label of the file. The file has: " + names;
    }
    if (what == "call")
      for (const char* registerName : {"a", "x", "y"}) {
        std::string given = text(registerName);
        while (!given.empty() && given[0] == '#') given.erase(given.begin());
        if (given.empty()) continue;
        if (!operand(given, &loaded)) return std::string("\"") + registerName + "\" of call must be a number, a constant or a variable of the file; got \"" + given + "\"";
        lines->push_back(indent + "ld" + registerName + " " + loaded);
      }
    lines->push_back(indent + (what == "call" ? "jsr " : "jmp ") + target);
  } else if (what == "sound") {
    if (effects_.names.empty()) return "the project has no routine for sound effects: for a sound use \"tone\"";
    if (std::find(effects_.names.begin(), effects_.names.end(), target) == effects_.names.end()) {
      std::string names;
      for (auto& name : effects_.names) names += (names.empty() ? "" : ", ") + name;
      return "\"" + target + "\" is not one of the project's sound effects: " + names;
    }
    lines->push_back(indent + "ld" + std::string(1, effects_.reg) + " #" + target);
    lines->push_back(indent + "jsr " + effects_.routine);
  } else if (what == "tone") {
    // a short tone on channel 0; the countdown that ends it goes in front of the change (build)
    static const std::map<std::string, std::pair<int, int>> tones = {{"high", {4, 8}}, {"middle", {4, 17}}, {"low", {12, 15}}, {"noise", {8, 6}}};
    auto found = tones.find(lowered(target));
    if (found == tones.end()) return "\"target\" of tone must be high, middle, low or noise; got \"" + target + "\"";
    int frames = value.empty() ? 8 : value.find_first_not_of("0123456789") == std::string::npos && value.size() < 4 ? std::stoi(value) : -1;
    if (frames < 1 || frames > 120) return "\"value\" of tone is how many frames it lasts, 1 to 120; got \"" + value + "\"";
    lines->push_back(indent + "lda #" + std::to_string(found->second.first));
    lines->push_back(indent + "sta AUDC0");
    lines->push_back(indent + "lda #" + std::to_string(found->second.second));
    lines->push_back(indent + "sta AUDF0");
    lines->push_back(indent + "lda #8");
    lines->push_back(indent + "sta AUDV0");
    lines->push_back(indent + "lda #" + std::to_string(frames));
    lines->push_back(indent + "sta ToneTimer");
    if (std::find(variables_.begin(), variables_.end(), "ToneTimer") == variables_.end() && std::find(newVariables->begin(), newVariables->end(), "ToneTimer") == newVariables->end())
      newVariables->push_back("ToneTimer");
    tone_ = true;
  } else if (what == "random") {
    // a new pseudo-random number in a variable: one step of an 8-bit Galois shift register kept in RandomSeed, cut to 0..value.
    // Straight code (the branches skip one instruction each), so it fits in any slot.
    if (!variable(&wrong)) return wrong;
    std::string top = value.empty() ? "255" : value;
    static const std::set<std::string> tops = {"1", "3", "7", "15", "31", "63", "127", "255"};
    if (!tops.count(top)) return "\"value\" of random is the largest number it may give: 1, 3, 7, 15, 31, 63, 127 or 255; got \"" + value + "\"";
    lines->push_back(indent + "lda RandomSeed           ; a new pseudo-random number: a step of a Galois shift register");
    lines->push_back(indent + "lsr");
    lines->push_back(indent + "bcc *+4");
    lines->push_back(indent + "eor #$B4");
    lines->push_back(indent + "bne *+4                  ; a seed of 0 would stay 0");
    lines->push_back(indent + "lda #$B4");
    lines->push_back(indent + "sta RandomSeed");
    if (top != "255") lines->push_back(indent + "and #" + top);
    if (target != "RandomSeed") lines->push_back(indent + "sta " + target);
    if (std::find(variables_.begin(), variables_.end(), "RandomSeed") == variables_.end() && std::find(newVariables->begin(), newVariables->end(), "RandomSeed") == newVariables->end())
      newVariables->push_back("RandomSeed");
  } else if (what == "flip") {
    if (!variable(&wrong)) return wrong;
    lines->push_back(indent + "lda " + target);
    lines->push_back(indent + "eor #1                  ; 0 <-> 1");
    lines->push_back(indent + "sta " + target);
  } else {
    return "\"do\" must be one of inc, dec, set, add, sub, flip, write, call, goto, sound, tone, random";
  }
  return "";
}

std::vector<std::pair<std::string, const RecipeTemplate*>> Guided::variants() const {
  std::vector<std::pair<std::string, const RecipeTemplate*>> list;
  auto add = [&](const std::string& id) {
    for (auto& technique : input_.kb->techniques())
      if (technique.id == id)
        for (auto& recipe : technique.templates) {
          std::string name = technique.id + "/" + recipe.id;
          bool known = false;
          for (auto& item : list) known = known || item.first == name;
          if (!known) list.push_back({name, &recipe});
        }
  };
  for (auto& id : recipes_) {
    add(id);
    for (auto& technique : input_.kb->techniques())  // a general recipe lends the templates of the specific ones
      if (technique.id == id)
        for (auto& other : technique.templatesFrom) add(other);
  }
  return list;
}

GuidedStep Guided::codeStep(const std::string& problems) const {
  GuidedStep step;
  step.label = attempts_ == 0 ? "Writing the change" : "Correcting the change";
  step.system = kSystem;
  const Routine* routine = nullptr;
  for (auto& item : routines_)
    if (item.name == routine_) routine = &item;
  int first = routine ? routine->first : 1, last = routine ? std::min(routine->last, routine->first + 139) : 1;
  std::string listing;
  for (int line = first; line <= last && line <= (int)lines_.size(); line++) listing += std::to_string(line) + ": " + lines_[line - 1] + "\n";
  std::string recipes;
  for (auto& technique : input_.kb->techniques()) {
    if (std::find(recipes_.begin(), recipes_.end(), technique.id) == recipes_.end()) continue;
    recipes += "[" + technique.id + "] " + technique.title + "\n" + technique.summary + "\n";
    for (auto& stepText : technique.steps) recipes += "- " + stepText + "\n";
    if (!technique.example.empty()) recipes += "Example (its names are examples: use the file's names, or declare yours):\n" + capped(technique.example, 1400) + "\n";
    recipes += "\n";
  }
  std::string variables;
  for (size_t i = 0; i < variables_.size() && i < 70; i++) variables += (i ? ", " : "") + variables_[i];
  // with the recipe that changes a value: the constants the routine uses, as the file defines them (a starting value or a setting
  // is often one of them)
  std::string constants;
  if (std::find(recipes_.begin(), recipes_.end(), "change-a-value") != recipes_.end()) {
    std::set<std::string> seen;
    for (int line = first; line <= last && line <= (int)lines_.size(); line++) {
      std::string code = codeOf(lines_[line - 1]);
      for (size_t at = 0; at < code.size();) {
        if (!(std::isalpha((unsigned char)code[at]) || code[at] == '_')) {
          at++;
          continue;
        }
        size_t end = at;
        while (end < code.size() && (std::isalnum((unsigned char)code[end]) || code[end] == '_')) end++;
        std::string word = code.substr(at, end - at);
        at = end;
        auto found = constants_.find(word);
        if (found == constants_.end() || found->second == 0 || seen.size() >= 12 || !seen.insert(word).second) continue;
        constants += (constants.empty() ? "" : ", ") + trimmed(codeOf(lines_[found->second - 1]));
      }
    }
  }
  step.temperature = attempts_ == 0 ? 0.1 : attempts_ == 1 ? 0.5 : 0.8;
  auto available = variants();
  if (!available.empty()) {
    // recipes with holes: the branches and labels are written; the model says which variant, its choices and what goes in each hole
    ojson names = ojson::array(), slotProperties = ojson::object(), slotNames = ojson::array(), paramProperties = ojson::object(), paramNames = ojson::array();
    std::string shown;
    for (auto& item : available) {
      names.push_back(item.first);
      shown += "Variant \"" + item.first + "\": " + item.second->title + "\n";
      std::map<std::string, std::string> placeholders;  // the choices stay as they are written
      for (auto& param : item.second->params) {
        placeholders[param.name] = "{" + param.name + "}";
        for (auto& stands : param.stands)
          for (auto& name : stands) placeholders[name.first] = "{" + name.first + "}";
      }
      for (auto& line : item.second->code) {
        std::string text;
        TemplateLine kind = templateLine(*item.second, line, "{L}", placeholders, input_.fileText, &text);
        if (kind == TemplateLine::Dropped) continue;
        if (kind == TemplateLine::Slot) {
          std::string purpose;
          for (auto& known : item.second->slots)
            if (known.first == text) purpose = known.second;
          shown += "        <slot " + text + ": your lines; " + purpose + ">\n";
          if (!slotProperties.contains(text)) slotNames.push_back(text);
          slotProperties[text] = ojson{{"type", "array"}, {"items", actionSchema()}, {"maxItems", 8}};
        } else {
          shown += (text.rfind(".", 0) == 0 ? "" : "        ") + text + "\n";
        }
      }
      for (auto& param : item.second->params) {
        std::vector<std::string> values = paramValues(param);
        std::string list;
        for (size_t i = 0; i < values.size() && i < 70; i++) list += (i ? ", " : "") + values[i];
        std::string gives;
        if (!param.stands.empty() && !param.stands[0].empty())
          for (auto& name : param.stands[0]) gives += (gives.empty() ? " (it sets " : " and ") + name.first;
        shown += "    choice " + param.name + ": " + param.purpose + (gives.empty() ? "" : gives + ")") + ". One of: " + (list.empty() ? "(none)" : list) + "\n";
        if (values.empty()) continue;
        if (!paramProperties.contains(param.name)) {
          paramNames.push_back(param.name);
          paramProperties[param.name] = ojson{{"type", "string"}, {"enum", ojson::array()}};
        }
        // a choice with the same name in two variants takes the values of both
        ojson& allowed = paramProperties[param.name]["enum"];
        for (auto& value : values)
          if (std::find(allowed.begin(), allowed.end(), value) == allowed.end()) allowed.push_back(value);
      }
      shown += "\n";
    }
    names.push_back("write-my-own");
    std::string actions =
        "  {\"do\": \"inc\", \"target\": \"Presses\"}                    adds 1 to a RAM variable: this is how something is COUNTED (\"dec\" takes 1). A name the file does not have is declared for you.\n"
        "  {\"do\": \"set\", \"target\": \"Jumping\", \"value\": \"1\"}       puts a number (or a constant, or another variable) in a RAM variable." +
        std::string(constants.empty() ? "" : " On a CONSTANT of the file (NAME = value) it changes the definition itself: that is how a starting value or a setting is changed.") + "\n"
        "  {\"do\": \"add\", \"target\": \"PlayerX\", \"value\": \"2\"}       adds a number to a RAM variable (\"sub\" takes it away).\n";
    // flip, only when the request asks for one: offered to every request, it led the 9B to reset a counter that should keep going
    bool flip = false;
    for (const char* word : {"flip", "flips", "toggle", "toggles", "alternate", "alternates", "0 and 1", "1 and 0", "alterna", "alternar", "conmuta", "conmutar", "0 y 1", "1 y 0"})
      flip = flip || usesWord(input_.request, word);
    if (flip) actions += "  {\"do\": \"flip\", \"target\": \"Toggle\"}                  switches a RAM variable between 0 and 1.\n";
    bool random = std::find(recipes_.begin(), recipes_.end(), "random-numbers") != recipes_.end();
    for (const char* word : {"random", "randomly", "aleatorio", "aleatoria", "azar"}) random = random || usesWord(input_.request, word);
    if (random)
      actions += "  {\"do\": \"random\", \"target\": \"Roll\", \"value\": \"7\"}      puts a new RANDOM number from 0 to \"value\" (1, 3, 7, 15, 31, 63, 127 or 255) in a RAM variable; VCSIDE keeps the seed. "
                 "For a random number where something happens (a press, a collision), use this.\n";
    if (!effects_.names.empty()) {
      std::string list;
      for (auto& name : effects_.names) list += (list.empty() ? "" : ", ") + name;
      actions += "  {\"do\": \"sound\", \"target\": \"" + effects_.names[0] + "\"}            a SOUND: plays one of the project's own sound effects (" + list + "); VCSIDE calls " + effects_.routine +
                 " the way the project does. For any sound or beep, use this.\n";
    } else {
      actions += "  {\"do\": \"tone\", \"target\": \"high\", \"value\": \"8\"}       a SOUND: a short beep on channel 0 that lasts \"value\" frames (target: high, middle, low or noise); VCSIDE adds the lines that end it. "
                 "For a sound that stops by itself, use this.\n";
    }
    actions +=
        "  {\"do\": \"write\", \"target\": \"COLUBK\", \"value\": \"$44\"}    writes a number to a register of the 2600 (a sound that keeps going until another write: AUDC0 4, AUDF0 10, AUDV0 8; silence: AUDV0 0).\n"
        "  {\"do\": \"call\", \"target\": \"SomeRoutine\", \"y\": \"SomeConstant\"}  calls a routine of the file (jsr), with A, X or Y loaded first if you give \"a\", \"x\" or \"y\".\n"
        "  {\"do\": \"goto\", \"target\": \"Reset\"}                     jumps to a label of the file and does not come back (for example to restart).\n";
    step.prompt = (input_.notes.empty() ? "" : "Notes from the author of the project (follow them):\n" + capped(input_.notes, 1800) + "\n\n") +
                  "The routine " + routine_ + " of " + input_.file + ", with its line numbers:\n" + listing + "\n" + (variables.empty() ? "" : "RAM variables the file already has: " + variables + "\n\n") +
                  "The user asks: \"" + input_.request + "\"\n\n" + (constants.empty() ? "" : "Constants the routine uses, as the file defines them: " + constants + "\n\n") +
                  "The reference has this code ready, with slots for you to fill ({L} becomes a label prefix; VCSIDE declares the variables in braces):\n\n" + shown +
                  "Choose the variant that does what the user asks and say what happens in its slots. A slot is a list of ACTIONS, each one a JSON object; you do not write assembly:\n" + actions +
                  "Rules:\n"
                  "- \"variant\": the variant's name. (\"write-my-own\" only if none fits: then put assembly lines in \"new_lines\".)\n" +
                  (paramNames.empty() ? "" : "- \"params\": for each choice of the variant you chose, the value that does what the user asks (a choice of another variant: any of its values).\n") +
                  "- \"slots\": use exactly the slot names of the variant you chose; for each, its actions in order; a slot you do not need is an empty list. The variant already tests the button, the stick, the switch, the "
                  "collision or the time: the actions are only what happens then.\n"
                  "- \"after_line\": the number of the line of the routine after which the code is inserted (a place every frame passes through, not inside a branch that is skipped).\n"
                  "- \"new_variables\": leave it empty (variables named in actions are declared for you).\n"
                  "- Registers, routines and labels must exist: the 2600's registers, the names of the file.\n"
                  "- \"summary\": one sentence for the user: what it does and what is left to do, if anything.\n"
                  "Answer with JSON: {\"variant\": \"...\", " + (paramNames.empty() ? "" : "\"params\": {\"<CHOICE>\": \"...\"}, ") +
                  "\"after_line\": <number>, \"slots\": {\"<SLOT>\": [{\"do\": \"...\", \"target\": \"...\"}]}, \"new_lines\": [], \"new_variables\": [], \"summary\": \"...\"}";
    if (!problems.empty())
      step.prompt += "\n\nYour previous answer was:\n" + capped(lastAnswer_, 1500) + "\nIt cannot be used:\n" + problems + "Answer again with the whole corrected JSON.";
    // the keys in the order the model should decide them: the variant first, then its choices, then where, then what
    ojson properties = ojson::object();
    properties["variant"] = ojson{{"type", "string"}, {"enum", names}};
    if (!paramNames.empty()) properties["params"] = ojson{{"type", "object"}, {"properties", paramProperties}, {"required", paramNames}};
    properties["after_line"] = ojson{{"type", "integer"}, {"minimum", first}, {"maximum", last}};
    // every slot is asked for (an empty list will do), in the template's order
    properties["slots"] = ojson{{"type", "object"}, {"properties", slotProperties}, {"required", slotNames}};
    properties["new_lines"] = ojson{{"type", "array"}, {"items", ojson{{"type", "string"}}}, {"maxItems", 40}};
    properties["new_variables"] = ojson{{"type", "array"}, {"items", ojson{{"type", "string"}}}, {"maxItems", 4}};
    properties["summary"] = ojson{{"type", "string"}};
    ojson required = paramNames.empty() ? ojson::array({"variant", "after_line", "slots", "new_variables", "summary"}) : ojson::array({"variant", "params", "after_line", "slots", "new_variables", "summary"});
    step.schema = ojson{{"type", "object"}, {"properties", properties}, {"required", required}};
    step.maxTokens = 900;
    return step;
  }
  step.prompt = (input_.notes.empty() ? "" : "Notes from the author of the project (follow them):\n" + capped(input_.notes, 1800) + "\n\n") + "The routine " + routine_ + " of " + input_.file +
                ", with its line numbers:\n" + listing + "\n" + (variables.empty() ? "" : "RAM variables the file already has: " + variables + "\n\n") +
                "The user asks: \"" + input_.request + "\"\n\n" + (recipes.empty() ? "" : "Recipes of the reference:\n" + recipes) +
                "Write the lines to add to this routine. Rules:\n"
                "- \"after_line\": the number of the line after which your lines are inserted (they run right after it; choose a place every frame passes through, not inside a branch that is skipped).\n"
                "- \"new_lines\": your assembly lines in order, one per item, without line numbers. Local labels start with a dot (.Skip): every label you branch to must also be one of your lines. Do not repeat lines that are already there.\n"
                "- \"new_variables\": the names of the RAM bytes your lines need and the file does not have (one byte each); VCSIDE declares them. An empty list if none.\n"
                "- Only what the user asks, as small as it can be. If a part cannot be done in this one place, leave a comment line saying what is left.\n"
                "- \"summary\": one sentence for the user: what the lines do and what is left to do, if anything.\n"
                "Answer with JSON: {\"after_line\": <number>, \"new_lines\": [\"...\"], \"new_variables\": [\"...\"], \"summary\": \"...\"}";
  if (!problems.empty())
    step.prompt += "\n\nYour previous answer was:\n" + capped(lastAnswer_, 1500) + "\nIt cannot be used:\n" + problems + "Answer again with the whole corrected JSON.";
  step.schema = ojson{{"type", "object"},
                      {"properties",
                       ojson{{"after_line", ojson{{"type", "integer"}, {"minimum", first}, {"maximum", last}}},
                             {"new_lines", ojson{{"type", "array"}, {"items", ojson{{"type", "string"}}}, {"minItems", 1}, {"maxItems", 40}}},
                             {"new_variables", ojson{{"type", "array"}, {"items", ojson{{"type", "string"}}}, {"maxItems", 4}}},
                             {"summary", ojson{{"type", "string"}}}}},
                      {"required", ojson::array({"after_line", "new_lines", "new_variables", "summary"})}};
  step.maxTokens = 900;
  return step;
}

bool Guided::build(const json& answer, std::string* after, std::string* problems, int* firstLine, int* lastLine) const {
  const Routine* routine = nullptr;
  for (auto& item : routines_)
    if (item.name == routine_) routine = &item;
  if (!routine) return *problems = "- The routine is not in the file.\n", false;
  replaced_.clear();
  int afterLine = answer.value("after_line", 0);
  if (afterLine < routine->first || afterLine > routine->last || afterLine > (int)lines_.size()) {
    *problems = "- \"after_line\" must be a line of the routine: " + std::to_string(routine->first) + " to " + std::to_string(routine->last) + ".\n";
    return false;
  }
  // the indentation the routine's instructions have
  std::map<std::string, int> indents;
  for (int line = routine->first; line <= routine->last && line <= (int)lines_.size(); line++) {
    const std::string& text = lines_[line - 1];
    size_t at = text.find_first_not_of(" \t");
    if (at == std::string::npos || at == 0) continue;
    std::vector<std::string> words = wordsOf(codeOf(text));
    if (!words.empty() && input_.kb->instruction(words[0])) indents[text.substr(0, at)]++;
  }
  std::string indent = "\t";
  int most = 0;
  for (auto& item : indents)
    if (item.second > most) most = item.second, indent = item.first;
  // the new lines, placed as DASM wants them: labels at the start of the line, instructions indented
  std::vector<std::string> added;
  std::vector<std::string> templateVariables;
  const RecipeTemplate* chosen = nullptr;
  std::string variant = answer.value("variant", std::string());
  for (auto& item : variants())
    if (item.first == variant) chosen = item.second;
  if (chosen && answer.contains("slots") && answer["slots"].is_object()) {
    // the model may name one variant and fill the slots of another: a variant with no test of its own (a sound, right here)
    // gives way to the one whose slots and choices it filled, and so does one whose slots it left empty, to another variant of the
    // same recipe (while held / once per press). Another recipe's slots are not: the variant named says what was meant, and the
    // actions go to its own slots (below).
    const json& given = answer["slots"];
    auto filledSlots = [&](const RecipeTemplate* recipe) {
      int count = 0;
      for (auto& slot : recipe->slots) count += given.contains(slot.first) && given[slot.first].is_array() && !given[slot.first].empty();
      return count;
    };
    auto tests = [](const RecipeTemplate* recipe) {
      for (auto& line : recipe->code) {
        std::string text = trimmed(line);
        if (!(text.size() > 2 && text.front() == '{' && text.back() == '}')) return true;
      }
      return false;
    };
    auto recipeOf = [](const std::string& id) { return id.substr(0, id.find('/')); };
    bool noTest = !tests(chosen);
    if (noTest || filledSlots(chosen) == 0) {
      int best = 0;
      std::string named = recipeOf(variant);
      for (auto& item : variants()) {
        if (item.second == chosen || !tests(item.second) || filledSlots(item.second) == 0) continue;
        if (!noTest && recipeOf(item.first) != named) continue;
        int score = filledSlots(item.second);
        if (answer.contains("params") && answer["params"].is_object())
          for (auto& param : item.second->params) score += answer["params"].contains(param.name);
        if (score > best) best = score, chosen = item.second, variant = item.first;
      }
    }
  }
  // a label prefix that is free in the file
  auto freePrefix = [&](const std::string& base) {
    std::string prefix = base;
    for (int number = 2; (input_.fileText.find("." + prefix) != std::string::npos || usesWord(input_.fileText, prefix + "Lines")) && number < 50; number++) prefix = base + std::to_string(number);
    return prefix;
  };
  std::string prefix;
  tone_ = false;
  moved_.clear();
  if (chosen) {
    prefix = variant.substr(0, variant.find('-'));
    prefix = prefix.substr(0, prefix.find('/'));
    if (!prefix.empty()) prefix[0] = (char)std::toupper((unsigned char)prefix[0]);
    prefix = freePrefix(prefix);
    templateVariables = chosen->variables;  // (the actions add theirs)
    // the choices: each one from its list; a value may stand for several names
    std::map<std::string, std::string> values;
    json params = answer.contains("params") && answer["params"].is_object() ? answer["params"] : json::object();
    for (auto& param : chosen->params) {
      std::vector<std::string> allowed = paramValues(param);
      std::string value = params.contains(param.name) && params[param.name].is_string() ? trimmed(params[param.name].get<std::string>()) : params.contains(param.name) && params[param.name].is_number_integer() ? std::to_string(params[param.name].get<long long>()) : "";
      auto found = std::find(allowed.begin(), allowed.end(), value);
      if (found == allowed.end()) {
        std::string list;
        for (size_t i = 0; i < allowed.size() && i < 40; i++) list += (i ? ", " : "") + allowed[i];
        return *problems = "- \"params\": the choice " + param.name + " must be one of " + (list.empty() ? "(none: this file cannot use this variant)" : list) + "; got \"" + value + "\".\n", false;
      }
      values[param.name] = value;
      if (param.fileVariables && std::find(variables_.begin(), variables_.end(), value) == variables_.end()) templateVariables.push_back(value);  // the new one
      size_t index = found - allowed.begin();
      if (!param.fileVariables && index < param.stands.size())
        for (auto& name : param.stands[index]) values[name.first] = name.second;
    }
    // what the model put in the slots; a slot's name from another variant is taken for the empty slot it must have meant: the one
    // the request names ("while Select is held": SELECT), or else the first
    json filled = answer.contains("slots") && answer["slots"].is_object() ? answer["slots"] : json::object();
    {
      std::vector<std::string> strays, empty;
      for (auto it = filled.begin(); it != filled.end(); ++it) {
        bool own = false;
        for (auto& slot : chosen->slots) own = own || slot.first == it.key();
        if (!own && it.value().is_array() && !it.value().empty()) strays.push_back(it.key());
      }
      for (auto& slot : chosen->slots)
        if (!filled.contains(slot.first) || !filled[slot.first].is_array() || filled[slot.first].empty()) empty.push_back(slot.first);
      for (auto& stray : strays) {
        if (empty.empty()) break;
        auto target = empty.begin();
        std::vector<std::vector<std::string>::iterator> named;
        for (auto slot = empty.begin(); slot != empty.end(); ++slot)
          if (usesWord(input_.request, *slot)) named.push_back(slot);
        if (named.size() == 1) target = named[0];
        filled[*target] = filled[stray];
        empty.erase(target);
      }
    }
    int usedActions = 0;
    dropped_.clear();
    static const std::set<std::string> flow = {"bcc", "bcs", "beq", "bne", "bmi", "bpl", "bvc", "bvs", "rts", "rti", "brk"};
    for (auto& line : chosen->code) {
      std::string text;
      TemplateLine kind = templateLine(*chosen, line, prefix, values, input_.fileText, &text);
      if (kind == TemplateLine::Dropped) continue;
      if (kind == TemplateLine::Slot) {
        std::string name = text;
        if (!filled.contains(name) || !filled[name].is_array()) continue;
        for (auto& item : filled[name]) {
          if (item.is_object()) {  // an action: VCSIDE writes its assembly
            std::string wrong = actionLines(item, indent, &added, &templateVariables);
            if (!wrong.empty() && attempts_ >= 3) {  // the last try: the action is left out and said, the rest is kept
              dropped_ += (dropped_.empty() ? "" : "; ") + item.dump() + " (" + wrong + ")";
              continue;
            }
            if (!wrong.empty()) return *problems = "- In the slot " + name + ": " + wrong + "\n", false;
            usedActions++;
            continue;
          }
          usedActions++;
          if (!item.is_string()) continue;
          std::istringstream in(item.get<std::string>());
          for (std::string raw; std::getline(in, raw);) {
            std::string content = trimmed(raw);
            if (content.empty() || content.rfind("```", 0) == 0) continue;
            if (content[0] == ';') {
              added.push_back(indent + content);
              continue;
            }
            std::vector<std::string> words = wordsOf(codeOf(content));
            std::string first = words.empty() ? "" : lowered(words[0]);
            if (!input_.kb->instruction(first) || flow.count(first))
              return *problems = "- In the slot " + name + ", the line \"" + content + "\" is a label, a branch or a return. A slot takes straight code only (lda, sta, inc, jsr...): the variant already has the branches and the labels.\n", false;
            added.push_back(indent + content);
          }
        }
        continue;
      }
      added.push_back(text.rfind(".", 0) == 0 ? text : indent + text);
    }
    if (!replaced_.empty() && testsItself(*chosen))
      return *problems = "- A \"set\" on a constant changes its definition, once for the whole game: it cannot depend on a test (a button, a time). For that, set a RAM variable.\n", false;
    // the model's lines ran into nothing? a variant with every slot empty does nothing
    bool any = chosen->optional || usedActions > 0;
    left_ = chosen->left;
    if (!any) {
      std::string own;
      for (auto& slot : chosen->slots) own += (own.empty() ? "" : ", ") + slot.first;
      return *problems = "- Every slot of the variant " + variant + " is empty: write in its slots (" + own + ") the actions that do what the user asks.\n", false;
    }
  } else if (!variant.empty() && variant != "write-my-own") {
    return *problems = "- \"variant\" must be one of the variants shown, or \"write-my-own\".\n", false;
  }
  if (!chosen && (!answer.contains("new_lines") || !answer["new_lines"].is_array())) return *problems = "- \"new_lines\" must be a list of assembly lines.\n", false;
  if (!chosen)
  for (auto& item : answer["new_lines"]) {
    if (!item.is_string()) continue;
    std::istringstream in(item.get<std::string>());  // an item that holds several lines
    for (std::string raw; std::getline(in, raw);) {
      std::string content = trimmed(raw);
      if (content.rfind("```", 0) == 0) continue;
      // a line number copied from the listing
      size_t digits = 0;
      while (digits < content.size() && std::isdigit((unsigned char)content[digits])) digits++;
      if (digits > 0 && digits < content.size() && content[digits] == ':') content = trimmed(content.substr(digits + 1));
      if (content.empty()) continue;
      if (content[0] == ';') {
        added.push_back(indent + content);
        continue;
      }
      std::vector<std::string> words = wordsOf(codeOf(content));
      std::string first = words.empty() ? "" : words[0];
      if (input_.kb->instruction(first) || isDirective(first)) {
        added.push_back(indent + content);
        continue;
      }
      // a label, alone or in front of an instruction
      std::string label = first;
      if (!label.empty() && label.back() == ':') label.pop_back();
      std::string rest = trimmed(content.substr(content.find(first) + first.size()));
      added.push_back(label);
      if (!rest.empty()) added.push_back(indent + rest);
    }
  }
  if (added.empty() && replaced_.empty()) return *problems = "- \"new_lines\" is empty.\n", false;
  if (tone_ && std::find(variables_.begin(), variables_.end(), "ToneTimer") == variables_.end()) {
    // a tone lasts ToneTimer frames: in front of the change, each frame takes one off and the last one silences channel 0
    // (a file that has ToneTimer already has this countdown from an earlier change)
    std::string label = "." + freePrefix("Tone") + "Quiet";
    std::vector<std::string> countdown = {indent + "lda ToneTimer          ; frames left of the tone",
                                          indent + "beq " + label,
                                          indent + "dec ToneTimer",
                                          indent + "bne " + label,
                                          indent + "lda #0",
                                          indent + "sta AUDV0              ; the tone is over",
                                          label};
    added.insert(added.begin(), countdown.begin(), countdown.end());
  }
  // the variables to declare
  std::vector<std::string> declared;
  for (auto& name : templateVariables)
    if (std::find(variables_.begin(), variables_.end(), name) == variables_.end()) declared.push_back(name);
  if (answer.contains("new_variables") && answer["new_variables"].is_array())
    for (auto& item : answer["new_variables"]) {
      if (!item.is_string()) continue;
      std::string name = trimmed(item.get<std::string>());
      if (name.empty()) continue;
      if (!isIdentifier(name)) return *problems = "- \"" + name + "\" is not a name for a variable (letters, digits and _).\n", false;
      if (input_.kb->reg(name) || input_.kb->instruction(name)) return *problems = "- \"" + name + "\" is a register or an instruction of the 2600, not a name for your variable.\n", false;
      bool exists = std::find(variables_.begin(), variables_.end(), name) != variables_.end();
      for (auto& item2 : routines_) exists = exists || item2.name == name;
      if (!exists && std::find(declared.begin(), declared.end(), name) == declared.end()) declared.push_back(name);
    }
  if (!declared.empty() && variablesLine_ == 0)
    return *problems = "- The file declares no RAM variables (NAME DS 1) that VCSIDE can add yours to: use the variables it has, or none.\n", false;
  std::vector<std::string> declarations;
  if (!declared.empty()) {
    // written like the last one the file has: its name's column and its DS
    const std::string& model = lines_[variablesLine_ - 1];
    size_t nameEnd = model.find_first_of(" \t");
    size_t keyword = nameEnd == std::string::npos ? std::string::npos : model.find_first_not_of(" \t", nameEnd);
    std::string gap = nameEnd == std::string::npos || keyword == std::string::npos ? "\t" : model.substr(nameEnd, keyword - nameEnd);
    std::string word = keyword == std::string::npos ? "DS" : model.substr(keyword, model.find_first_of(" \t", keyword) - keyword);
    for (auto& name : declared) declarations.push_back(name + (gap.find('\t') != std::string::npos ? gap : std::string(std::max<size_t>(1, nameEnd + gap.size() > name.size() ? nameEnd + gap.size() - name.size() : 1), ' ')) + word + " 1");
  }
  // the file with the declarations, the lines rewritten, the block after afterLine and, if there is one, a routine of the change's
  // own after routineAfter; *blockFirst to *blockLast span what changed (the declarations aside)
  bool crlf = input_.fileText.find("\r\n") != std::string::npos;
  auto compose = [&](const std::vector<std::string>& block, int routineAfter, const std::vector<std::string>& routine, int* blockFirst, int* blockLast) {
    std::vector<std::string> result;
    *blockFirst = 0, *blockLast = 0;
    auto changed = [&](int first, int last) {
      if (first > last) return;
      if (*blockFirst == 0 || first < *blockFirst) *blockFirst = first;
      if (last > *blockLast) *blockLast = last;
    };
    for (int line = 1; line <= (int)lines_.size(); line++) {
      auto rewritten = replaced_.find(line);
      result.push_back(rewritten == replaced_.end() ? lines_[line - 1] : rewritten->second);
      if (rewritten != replaced_.end()) changed((int)result.size(), (int)result.size());
      if (line == variablesLine_)
        for (auto& declaration : declarations) result.push_back(declaration);
      if (line == afterLine) {
        int first = (int)result.size() + 1;
        for (auto& text : block) result.push_back(text);
        changed(first, (int)result.size());
      }
      if (line == routineAfter)
        for (auto& text : routine) result.push_back(text);
    }
    std::string joined;
    for (size_t i = 0; i < result.size(); i++) joined += result[i] + (i + 1 < result.size() || (!input_.fileText.empty() && input_.fileText.back() == '\n') ? (crlf ? "\r\n" : "\n") : "");
    return joined;
  };
  auto known = input_.inProject ? input_.inProject : [](const std::string&) { return false; };
  std::string joined = compose(added, 0, {}, firstLine, lastLine);
  *after = joined;
  // the checks of any proposed change, and the assembler
  *problems = proposalProblems(input_.request, input_.fileText, joined, *input_.kb, known, false);
  if (problems->empty() && input_.assemble) {
    std::string errors, before;
    bool blamed = input_.assemble(input_.file, joined, &errors) && !errors.empty() && !(input_.assemble(input_.file, input_.fileText, &before) && !before.empty());
    if (blamed && !added.empty() && lowered(errors).find("out of range") != std::string::npos) {
      // a branch of the file no longer reaches its label: the place has no room for more code. The lines go to a routine of
      // their own, where nothing falls into it, and the place only calls it (three bytes)
      int place = placeForRoutine(afterLine);
      if (place > afterLine) {
        std::string name = freePrefix(prefix.empty() ? "Added" : prefix) + "Lines";
        std::vector<std::string> routine = {"", "; " + name + ": called from " + routine_ + ", which has no room for these lines", name};
        routine.insert(routine.end(), added.begin(), added.end());
        routine.push_back(indent + "rts");
        int callFirst = 0, callLast = 0;
        std::string moved = compose({indent + "jsr " + name}, place, routine, &callFirst, &callLast);
        std::string movedErrors;
        if (proposalProblems(input_.request, input_.fileText, moved, *input_.kb, known, false).empty() && input_.assemble(input_.file, moved, &movedErrors) && movedErrors.empty()) {
          *after = moved, *firstLine = callFirst, *lastLine = callLast;
          moved_ = "The lines are in a routine of their own, " + name + ", called from " + routine_ + ": in " + routine_ + " itself they put a branch out of its reach.";
          blamed = false;
        }
      }
    }
    if (blamed) *problems = "- The project does not assemble with your lines. The assembler says:\n" + errors;
  }
  return problems->empty();
}

std::vector<std::string> Guided::paramValues(const TemplateParam& param) const {
  if (!param.fileVariables) return param.values;
  std::vector<std::string> list = variables_;
  // a name the user gives for a variable: written like one (PlayerX), or capitalised right after "called", "named", "variable"
  std::vector<std::string> words;
  std::string word;
  for (char c : input_.request + " ") {
    if (std::isalnum((unsigned char)c) || c == '_') word += c;
    else if (!word.empty()) words.push_back(word), word.clear();
  }
  static const std::set<std::string> namers = {"called", "named", "variable", "llamada", "llamado", "variable"};
  for (size_t i = 0; i < words.size(); i++) {
    const std::string& name = words[i];
    bool camel = std::isalpha((unsigned char)name[0]) && std::any_of(name.begin() + 1, name.end(), [](char c) { return std::isupper((unsigned char)c); }) &&
                 std::any_of(name.begin(), name.end(), [](char c) { return std::islower((unsigned char)c); });
    bool named = i > 0 && namers.count(lowered(words[i - 1])) && std::isupper((unsigned char)name[0]);
    if (!(camel || named) || input_.kb->reg(name) || input_.kb->instruction(name)) continue;
    bool label = false;
    for (auto& routine : routines_) label = label || routine.name == name;
    if (!label && std::find(list.begin(), list.end(), name) == list.end()) list.push_back(name);
  }
  if (!param.newName.empty() && std::find(list.begin(), list.end(), param.newName) == list.end()) list.push_back(param.newName);
  return list;
}

int Guided::placeForRoutine(int afterLine) const {
  // the first word of a line's code, past a label; ":label" for a label alone
  auto firstWord = [&](int line) -> std::string {
    std::vector<std::string> words = wordsOf(codeOf(lines_[line - 1]));
    if (words.empty()) return "";
    std::string word = words[0];
    bool atStart = lines_[line - 1][0] != ' ' && lines_[line - 1][0] != '\t';
    if (atStart && !input_.kb->instruction(word) && !isDirective(word)) {
      if (words.size() < 2) return ":label";
      word = words[1];
    }
    return lowered(word);
  };
  // the last line of code before a line, if nothing runs from it into that line (a return, a jump, data); 0 if not
  auto endOfFlow = [&](int line) {
    static const std::set<std::string> data = {".byte", ".word", "dc", "dc.b", "dc.w", "byte", "word", "hex", "ds", ".ds", ".long", "align", "incbin"};
    for (int at = line - 1; at > 0; at--) {
      std::string word = firstWord(at);
      if (word.empty()) continue;
      return word == "rts" || word == "rti" || word == "jmp" || data.count(word) ? at : 0;
    }
    return 0;
  };
  // the end of the code before the next ORG, RORG or SEG: what this bank has after the change, before its vectors
  for (int line = afterLine + 1; line <= (int)lines_.size(); line++) {
    std::string word = firstWord(line);
    if (word == "org" || word == "rorg" || word == "seg" || word == "seg.u" || word == ".org") {
      int end = endOfFlow(line);
      if (end > afterLine) return end;
      break;
    }
  }
  // or the end of a routine after it that returns or jumps
  for (auto& routine : routines_)
    if (routine.first > afterLine + 1) {
      int end = endOfFlow(routine.first);
      if (end > afterLine) return end;
    }
  return 0;
}

Guided::Outcome Guided::answer(const std::string& text, GuidedStep* next, EditProposal* proposal, std::string* message) {
  json value = objectIn(text);
  if (stage_ == 1) {
    recipes_.clear();
    if (value.contains("recipes") && value["recipes"].is_array())
      for (auto& item : value["recipes"]) {
        if (!item.is_string()) continue;
        for (auto& technique : input_.kb->techniques())
          if (technique.id == item.get<std::string>() && std::find(recipes_.begin(), recipes_.end(), technique.id) == recipes_.end()) recipes_.push_back(technique.id);
      }
    // a new value for a constant goes alone: beside another recipe, that one does the work (its tests cannot set a constant), so
    // the recipes are asked for again without it, and the second one is not lost
    auto changeValue = std::find(recipes_.begin(), recipes_.end(), "change-a-value");
    if (changeValue != recipes_.end() && recipes_.size() > 1) {
      if (!withoutChangeValue_) {
        withoutChangeValue_ = true;
        *next = recipeStep();
        return Outcome::Ask;
      }
      recipes_.erase(changeValue);
    }
    stage_ = 2;
    *next = routineStep();
    return Outcome::Ask;
  }
  if (stage_ == 2) {
    // objectIn gives null for an answer with no object in it (cut short, or not JSON), and value() throws on null
    std::string name = value.is_object() ? value.value("routine", std::string()) : std::string();
    bool known = false;
    for (auto& routine : routines_) known = known || routine.name == name;
    if (!known) {
      *message = "the model did not choose a routine of the file";
      return Outcome::Failed;
    }
    routine_ = name;
    stage_ = 3, attempts_ = 0;
    *next = codeStep("");
    return Outcome::Ask;
  }
  if (stage_ != 3) {
    *message = "the procedure was not started";
    return Outcome::Failed;
  }
  attempts_++;
  lastAnswer_ = value.is_object() ? value.dump() : text;
  std::string after, problems;
  int firstLine = 0, lastLine = 0;
  bool good = value.is_object() ? build(value, &after, &problems, &firstLine, &lastLine) : (problems = "- The answer was not the JSON object asked for.\n", false);
  if (!good) {
    if (attempts_ >= 3) {
      *message = "after three tries the change still has problems:\n" + problems;
      return Outcome::Failed;
    }
    *next = codeStep(problems);
    return Outcome::Ask;
  }
  proposal->path = (std::filesystem::path(input_.projectDir) / input_.file).string();
  proposal->relative = input_.file;
  proposal->before = input_.fileText, proposal->after = after;
  proposal->created = false, proposal->changes = 1;
  proposal->firstLine = firstLine, proposal->lastLine = lastLine;
  *message = value.value("summary", std::string());
  if (!moved_.empty()) *message += (message->empty() ? "" : " ") + moved_;
  if (!left_.empty()) *message += (message->empty() ? "" : " ") + left_;
  if (!dropped_.empty()) *message += (message->empty() ? "" : " ") + std::string("Left out, because it could not be written: ") + dropped_ + ".";
  return Outcome::Proposal;
}

}  // namespace vcs::assistant
