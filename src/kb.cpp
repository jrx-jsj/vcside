// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Juan Sánchez Jurado
#include "kb.h"

#include <filesystem>

#include "i18n.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <nlohmann/json.hpp>

using nlohmann::json;

namespace vcs {

std::string upper(std::string text) {
  for (auto& character : text) character = (char)std::toupper((unsigned char)character);
  return text;
}

static int parseNumber(const std::string& text) {
  if (text.empty()) return -1;
  try {
    if (text[0] == '$') return std::stoi(text.substr(1), nullptr, 16);
    if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) return std::stoi(text.substr(2), nullptr, 16);
    return std::stoi(text);
  } catch (...) {
    return -1;
  }
}

int Register::addr() const { return parseNumber(address); }

std::vector<std::string> dasmDirectives() {
  return {"PROCESSOR", "ORG", "RORG", "SEG", "SEG.U", "INCLUDE", "INCBIN", "INCDIR", "EQU", "SET",
          "DC", "DC.B", "DC.W", "DS", "DS.B", "DS.W", "BYTE", ".BYTE", "WORD", ".WORD", "HEX",
          "ALIGN", "ECHO", "ERR", "IF", "IFCONST", "IFNCONST", "ELSE", "ENDIF", "EIF", "REPEAT",
          "REPEND", "MAC", "ENDM", "MEXIT", "SUBROUTINE", "LIST", "END", "VERTICAL_SYNC",
          "SLEEP", "CLEAN_START"};
}

static std::string stringValue(const json& object, const char* key) {
  auto found = object.find(key);
  if (found == object.end() || found->is_null()) return {};
  if (found->is_string()) return found->get<std::string>();
  return found->dump();
}

static std::vector<std::string> stringList(const json& object, const char* key) {
  std::vector<std::string> result;
  auto found = object.find(key);
  if (found != object.end() && found->is_array())
    for (auto& element : *found) result.push_back(element.is_string() ? element.get<std::string>() : element.dump());
  return result;
}

static int numberValue(const json& object, const char* key) {
  auto found = object.find(key);
  if (found == object.end()) return 0;
  if (found->is_number()) return found->get<int>();
  if (found->is_string()) return std::max(0, parseNumber(found->get<std::string>()));
  return 0;
}

static void readSources(const json& object, std::map<std::string, Source>& sources) {
  auto found = object.find("sources");
  if (found == object.end() || !found->is_array()) return;
  for (auto& source : *found)
    if (source.is_object()) sources[stringValue(source, "id")] = {stringValue(source, "id"), stringValue(source, "title"), stringValue(source, "author"), stringValue(source, "url")};
}

// "i18n": {"<language>": {"<field>": "text" | ["item", ...] | [{"name": ..., "meaning": ...}, ...]}}
static Translations readTranslations(const json& entry) {
  Translations translations;
  auto found = entry.find("i18n");
  if (found == entry.end() || !found->is_object()) return translations;
  for (auto& [language, fields] : found->items()) {
    if (!fields.is_object()) continue;
    for (auto& [field, value] : fields.items()) {
      if (value.is_string()) translations.texts[language][field] = value.get<std::string>();
      else if (value.is_array()) {
        std::vector<std::string> items;
        std::map<std::string, std::vector<std::string>> parts;  // "fields": one list per key of its objects
        for (auto& item : value) {
          if (item.is_string()) items.push_back(item.get<std::string>());
          else if (item.is_object())
            for (const char* part : {"name", "meaning"}) parts[part].push_back(stringValue(item, part));
        }
        if (!items.empty()) translations.lists[language][field] = items;
        for (auto& [part, partItems] : parts) translations.lists[language][field + "." + part] = partItems;
      }
    }
  }
  return translations;
}

static bool readJson(const std::string& path, json& result, std::string* error) {
  std::ifstream stream(path);
  if (!stream) return false;  // missing file: not an error
  try {
    result = json::parse(stream);
    return true;
  } catch (const std::exception& exception) {
    if (error) *error += path + ": " + exception.what() + "\n";
    result = json();
    return false;
  }
}

bool KnowledgeBase::load(const std::string& dir, std::string* error) {
  bool ok = true;
  json cpuDocument;
  if (readJson(dir + "/6502.json", cpuDocument, error)) {
    cpuNotes_ = stringList(cpuDocument, "notes");
    cpuNotesI18n_ = readTranslations(cpuDocument);
    readSources(cpuDocument, sources_);
    for (auto& opcodeJson : cpuDocument["opcodes"]) {
      Opcode opcode;
      opcode.code = parseNumber(stringValue(opcodeJson, "op"));
      opcode.mnemonic = stringValue(opcodeJson, "mnemonic");
      opcode.mode = stringValue(opcodeJson, "mode");
      opcode.bytes = numberValue(opcodeJson, "bytes");
      opcode.cycles = numberValue(opcodeJson, "cycles");
      opcode.pagePenalty = opcodeJson.value("page_penalty", false);
      opcode.branch = opcodeJson.value("branch", false);
      opcode.illegal = opcodeJson.value("illegal", false);
      opcode.stable = opcodeJson.value("stable", true);
      opcode.dasm = opcodeJson.value("dasm", true);
      opcodes_.push_back(opcode);
    }
    for (auto& [mnemonic, definition] : cpuDocument["instructions"].items()) {
      Instruction& instruction = instructions_[mnemonic];
      instruction.mnemonic = mnemonic;
      instruction.summary = stringValue(definition, "summary");
      instruction.flags = stringValue(definition, "flags");
      instruction.description = stringValue(definition, "description");
      instruction.illegal = definition.value("illegal", false);
      instruction.verified = definition.value("verified", true);
      instruction.sources = stringList(definition, "sources");
      instruction.aliases = stringList(definition, "aliases");
      instruction.i18n = readTranslations(definition);
    }
    // Official opcodes first so that opcode(mn, mode) prefers them.
    std::stable_sort(opcodes_.begin(), opcodes_.end(),
                     [](const Opcode& left, const Opcode& right) { return !left.illegal && right.illegal; });
    for (auto& opcode : opcodes_) instructions_[opcode.mnemonic].opcodes.push_back(&opcode);
  } else if (!cpuDocument.is_null()) ok = false;

  // the chips' registers; a7800.json is MARIA's and the 7800's, as a Chameleon Cart ELF reaches them
  for (const char* file : {"tia.json", "riot.json", "a7800.json"}) {
    json chipDocument;
    if (!readJson(dir + "/" + file, chipDocument, error)) {
      if (!chipDocument.is_null()) ok = false;
      continue;
    }
    if (std::string(file) == "tia.json") tiaNotes_ = stringList(chipDocument, "notes"), tiaNotesI18n_ = readTranslations(chipDocument);
    if (std::string(file) == "a7800.json") a7800Notes_ = stringList(chipDocument, "notes"), a7800NotesI18n_ = readTranslations(chipDocument);
    readSources(chipDocument, sources_);
    std::string chip = stringValue(chipDocument, "chip");
    for (auto& registerJson : chipDocument["registers"]) {
      Register reg;
      reg.chip = registerJson.contains("chip") ? stringValue(registerJson, "chip") : chip;  // INPTCTRL is the console's
      reg.name = stringValue(registerJson, "name");
      reg.address = stringValue(registerJson, "address");
      reg.access = stringValue(registerJson, "access");
      reg.bits = stringValue(registerJson, "bits");
      reg.summary = stringValue(registerJson, "summary");
      reg.description = stringValue(registerJson, "description");
      reg.timing = stringValue(registerJson, "timing");
      reg.example = stringValue(registerJson, "example");
      reg.issues = stringList(registerJson, "issues");
      reg.sources = stringList(registerJson, "sources");
      reg.seeAlso = stringList(registerJson, "see_also");
      if (registerJson.contains("fields") && registerJson["fields"].is_array())
        for (auto& field : registerJson["fields"])
          if (field.is_object()) reg.fields.push_back({stringValue(field, "bits"), stringValue(field, "name"), stringValue(field, "meaning")});
      reg.verified = registerJson.value("verified", true);
      reg.i18n = readTranslations(registerJson);
      registers_.push_back(reg);
    }
  }
  for (size_t i = 0; i < registers_.size(); i++) regIndex_.emplace(upper(registers_[i].name), i);

  json formatsDocument;
  if (readJson(dir + "/formats.json", formatsDocument, error)) {
    readSources(formatsDocument, sources_);
    for (auto& formatJson : formatsDocument["formats"]) {
      CartFormat format;
      format.id = stringValue(formatJson, "id");
      format.name = stringValue(formatJson, "name");
      format.category = stringValue(formatJson, "category");
      format.size = stringValue(formatJson, "size");
      format.description = stringValue(formatJson, "description");
      format.stella = stringValue(formatJson, "stella");
      format.gopher2600 = stringValue(formatJson, "gopher2600");
      format.detection = stringValue(formatJson, "detection");
      format.ram = stringValue(formatJson, "ram");
      format.hotspots = stringList(formatJson, "hotspots");
      format.issues = stringList(formatJson, "issues");
      format.sources = stringList(formatJson, "sources");
      format.verified = formatJson.value("verified", true);
      format.i18n = readTranslations(formatJson);
      if (formatJson.contains("space") && formatJson["space"].is_object()) {
        auto& spaceJson = formatJson["space"];
        format.space.known = true;
        format.space.romSizes = spaceJson.value("rom_sizes", std::vector<long>{});
        format.space.bankSize = spaceJson.value("bank_size", 4096L);
        format.space.ramBytes = spaceJson.value("ram_bytes", 0L);
        for (auto& range : spaceJson.value("reserved", std::vector<std::string>{}))
          if (auto parsedRange = parseRange(range)) format.space.reserved.push_back(*parsedRange);
        for (auto& range : spaceJson.value("ram_windows", std::vector<std::string>{}))
          if (auto parsedRange = parseRange(range)) format.space.ramWindows.push_back(*parsedRange);
      }
      formats_.push_back(format);
    }
  }
  json tvDocument;
  if (readJson(dir + "/tv.json", tvDocument, error)) {
    readSources(tvDocument, sources_);
    for (auto& standardJson : tvDocument["standards"]) {
      TvStandard standard;
      standard.id = stringValue(standardJson, "id");
      standard.linesTotal = numberValue(standardJson, "lines_total");
      standard.vsync = numberValue(standardJson, "vsync");
      standard.vblank = numberValue(standardJson, "vblank");
      standard.visible = numberValue(standardJson, "visible");
      standard.overscan = numberValue(standardJson, "overscan");
      standard.fps = stringValue(standardJson, "fps");
      standard.palette = stringValue(standardJson, "palette");
      standard.stellaTv = stringValue(standardJson, "stella_tv");
      standard.notes = stringList(standardJson, "notes");
      standard.sources = stringList(standardJson, "sources");
      standard.verified = standardJson.value("verified", true);
      standard.i18n = readTranslations(standardJson);
      tv_.push_back(standard);
    }
  }
  json emulatorsDocument;
  json techniquesDocument;
  if (readJson(dir + "/techniques.json", techniquesDocument, error)) {
    readSources(techniquesDocument, sources_);
    for (auto& item : techniquesDocument["techniques"]) {
      Technique technique;
      technique.id = stringValue(item, "id");
      technique.title = stringValue(item, "title");
      technique.summary = stringValue(item, "summary");
      technique.example = stringValue(item, "example");
      technique.note = stringValue(item, "note");
      technique.keywords = stringList(item, "keywords");
      technique.steps = stringList(item, "steps");
      technique.related = stringList(item, "related");
      technique.sources = stringList(item, "sources");
      technique.verified = item.value("verified", true);
      technique.i18n = readTranslations(item);
      technique.templatesFrom = stringList(item, "templates_from");
      if (item.contains("templates") && item["templates"].is_array())
        for (auto& entry : item["templates"]) {
          RecipeTemplate recipe;
          recipe.id = stringValue(entry, "id");
          recipe.title = stringValue(entry, "title");
          recipe.code = stringList(entry, "code");
          recipe.variables = stringList(entry, "variables");
          recipe.sources = stringList(entry, "sources");
          recipe.optional = entry.value("optional", false);
          recipe.left = stringValue(entry, "left");
          recipe.i18n = readTranslations(entry);
          if (entry.contains("slots") && entry["slots"].is_object())
            for (auto slot = entry["slots"].begin(); slot != entry["slots"].end(); ++slot)
              if (slot.value().is_string()) recipe.slots.push_back({slot.key(), slot.value().get<std::string>()});
          if (entry.contains("params") && entry["params"].is_object())
            for (auto item2 = entry["params"].begin(); item2 != entry["params"].end(); ++item2) {
              if (!item2.value().is_object()) continue;
              TemplateParam param;
              param.name = item2.key();
              param.purpose = stringValue(item2.value(), "purpose");
              param.newName = stringValue(item2.value(), "new");
              const json& values = item2.value().contains("values") ? item2.value()["values"] : json();
              if (values.is_string() && values.get<std::string>() == "variables") param.fileVariables = true;
              else if (values.is_array()) {
                for (auto& value : values)
                  if (value.is_string()) param.values.push_back(value.get<std::string>()), param.stands.emplace_back();
              } else if (values.is_object()) {
                // an object's keys come sorted as text ("0-1", "0-127", "0-15"): put them in natural order, numbers by value
                std::vector<std::pair<std::string, std::map<std::string, std::string>>> choices;
                for (auto value = values.begin(); value != values.end(); ++value) {
                  std::map<std::string, std::string> names;
                  if (value.value().is_object())
                    for (auto name = value.value().begin(); name != value.value().end(); ++name)
                      if (name.value().is_string()) names[name.key()] = name.value().get<std::string>();
                  choices.push_back({value.key(), names});
                }
                std::stable_sort(choices.begin(), choices.end(), [](auto& a, auto& b) { return naturalLess(a.first, b.first); });
                for (auto& choice : choices) param.values.push_back(choice.first), param.stands.push_back(choice.second);
              }
              if (param.fileVariables || !param.values.empty()) recipe.params.push_back(param);
            }
          if (!recipe.id.empty() && !recipe.code.empty()) technique.templates.push_back(recipe);
        }
      if (!technique.id.empty()) techniques_.push_back(technique);
    }
  } else if (!techniquesDocument.is_null()) ok = false;

  if (readJson(dir + "/emulators.json", emulatorsDocument, error)) {
    readSources(emulatorsDocument, sources_);
    if (emulatorsDocument.contains("emulators") && emulatorsDocument["emulators"].is_object())
      for (auto& [id, emulatorJson] : emulatorsDocument["emulators"].items()) {
        EmulatorInfo info;
        info.id = id;
        info.name = stringValue(emulatorJson, "name");
        for (auto& optionJson : emulatorJson["options"]) {
          EmuOption option;
          option.id = stringValue(optionJson, "id");
          option.group = stringValue(optionJson, "group");
          option.label = stringValue(optionJson, "label");
          option.description = stringValue(optionJson, "description");
          option.type = stringValue(optionJson, "type");
          option.arg = stringValue(optionJson, "arg");
          option.noValue = optionJson.value("no_value", false);
          option.developer = optionJson.value("developer", false);
          option.flag = stringValue(optionJson, "flag");
          option.pref = stringValue(optionJson, "pref");
          option.min = optionJson.value("min", 0);
          option.max = optionJson.value("max", 0);
          if (optionJson.contains("values"))
            for (auto& valueJson : optionJson["values"]) option.values.push_back({stringValue(valueJson, "value"), stringValue(valueJson, "label")});
          if (optionJson.contains("i18n") && optionJson["i18n"].is_object())
            for (auto& [language, translation] : optionJson["i18n"].items()) option.i18n[language] = {stringValue(translation, "label"), stringValue(translation, "description")};
          info.options.push_back(option);
        }
        emulators_.push_back(info);
      }
  }
  ok = loadLanguage(dir + "/batari-basic.json", "bb", "batari Basic", true, error) && ok;
  ok = loadLanguage(dir + "/tinyelf-basic.json", "tinyelf", "TinyELF Basic", false, error) && ok;
  ok = loadLanguage(dir + "/elf.json", "elf", "ELF", true, error) && ok;
  // the editor's batari Basic words: not the values of set and kernel_options ("size", "pal"...),
  // which would colour the variables a program names so; the documentation and F1 still have them
  basic_.clear();
  if (languages_.count("bb"))
    for (auto& [word, keyword] : languages_["bb"].words)
      if (keyword.kind != "option") basic_[word] = keyword;
  return ok && (!error || error->empty());
}

// The words of a language (batari-basic.json, tinyelf-basic.json, elf.json); a missing file is no error.
bool KnowledgeBase::loadLanguage(const std::string& path, const std::string& id, const std::string& title, bool caseSensitive, std::string* error) {
  json basicDocument;
  std::error_code existsError;
  if (!std::filesystem::exists(path, existsError)) return true;
  if (!readJson(path, basicDocument, error)) return false;
  LanguageWords& languageWords = languages_[id];
  languageWords.id = id, languageWords.title = title, languageWords.caseSensitive = caseSensitive;
  languageWords.notes = stringList(basicDocument, "notes");
  languageWords.i18n = readTranslations(basicDocument);
  std::map<std::string, BasicKeyword>& basic_ = languageWords.words;
  readSources(basicDocument, sources_);
    if (basicDocument.contains("keywords") && basicDocument["keywords"].is_array())
      for (auto& keywordJson : basicDocument["keywords"]) {
        BasicKeyword keyword;
        keyword.word = stringValue(keywordJson, "word");
        if (!caseSensitive) keyword.word = upper(keyword.word);
        keyword.kind = stringValue(keywordJson, "kind");
        keyword.syntax = stringValue(keywordJson, "syntax");
        keyword.summary = stringValue(keywordJson, "summary");
        keyword.description = stringValue(keywordJson, "description");
        keyword.example = stringValue(keywordJson, "example");
        keyword.sources = stringList(keywordJson, "sources");
        keyword.seeAlso = stringList(keywordJson, "seeAlso");
        keyword.available = keywordJson.value("available", true);
        // "es": "summary", or "es": {"summary": ..., "description": ...}
        if (keywordJson.contains("i18n") && keywordJson["i18n"].is_object())
          for (auto& [language, translation] : keywordJson["i18n"].items()) {
            if (translation.is_string()) keyword.i18n[language] = translation.get<std::string>();
            else if (translation.is_object()) {
              keyword.i18n[language] = stringValue(translation, "summary");
              keyword.i18nDescription[language] = stringValue(translation, "description");
            }
          }
        // "joyNup" with "range": [0, 3] is joy0up ... joy3up; a word in capitals marks the number
        // with # instead ("NUSIZ#": NUSIZ2 ... NUSIZ9), since its own letters may be N
        const bool hashMarker = keyword.word.find('#') != std::string::npos;
        auto markerPosition = hashMarker ? keyword.word.find('#') : keyword.word.find('N');
        if (markerPosition != std::string::npos && keywordJson.contains("range") && keywordJson["range"].is_array() && keywordJson["range"].size() == 2) {
          for (int i = keywordJson["range"][0].get<int>(); i <= keywordJson["range"][1].get<int>(); i++) {
            BasicKeyword one = keyword;
            // # anywhere; N after a lowercase letter (joyNup) or standing alone ("joystick N")
            auto put = [&](std::string& text) {
              auto alnum = [&](size_t position) { return position < text.size() && std::isalnum((unsigned char)text[position]); };
              for (size_t position = 0; (position = text.find('#', position)) != std::string::npos; position++)
                if (hashMarker) text.replace(position, 1, std::to_string(i));
              for (size_t position = 0; (position = text.find('N', position)) != std::string::npos; position++) {
                bool after = !hashMarker && position > 0 && std::islower((unsigned char)text[position - 1]);
                bool alone = (position == 0 || !alnum(position - 1)) && !alnum(position + 1);
                if (after || alone) text.replace(position, 1, std::to_string(i));
              }
            };
            put(one.word);
            put(one.syntax);
            put(one.summary);
            put(one.description);
            put(one.example);
            for (auto& [language, translation] : one.i18n) put(translation);
            for (auto& [language, translation] : one.i18nDescription) put(translation);
            for (auto& other : one.seeAlso) put(other);
            languageWords.entryOf[one.word] = keyword.word;
            basic_[one.word] = one;
          }
        } else {
          basic_[keyword.word] = keyword;
        }
        languageWords.entries.push_back(keyword);
      }
  return true;
}

const EmulatorInfo* KnowledgeBase::emulator(const std::string& id) const {
  for (auto& emulator : emulators_)
    if (emulator.id == id) return &emulator;
  return nullptr;
}

const EmuOption* EmulatorInfo::option(const std::string& optionId) const {
  for (auto& emulatorOption : options)
    if (emulatorOption.id == optionId) return &emulatorOption;
  return nullptr;
}

// "pt-BR" falls back to "pt", then to English.
template <typename Value>
static const Value* translatedField(const std::map<std::string, std::map<std::string, Value>>& byLanguage, const std::string& field) {
  std::string language = currentLanguage();
  for (;;) {
    auto found = byLanguage.find(language);
    if (found != byLanguage.end()) {
      auto value = found->second.find(field);
      if (value != found->second.end() && !value->second.empty()) return &value->second;
    }
    size_t dash = language.find_last_of("-_");
    if (dash == std::string::npos) return nullptr;
    language.resize(dash);
  }
}

const std::string& Translations::text(const std::string& field, const std::string& english) const {
  const std::string* translated = translatedField(texts, field);
  return translated ? *translated : english;
}

const std::vector<std::string>& Translations::list(const std::string& field, const std::vector<std::string>& english) const {
  const std::vector<std::string>* translated = translatedField(lists, field);
  return translated && translated->size() == english.size() ? *translated : english;  // a list out of step: the English one
}

std::vector<BitField> Register::fieldsText() const {
  std::vector<BitField> result = fields;
  std::vector<std::string> names, meanings;
  for (auto& field : fields) names.push_back(field.name), meanings.push_back(field.meaning);
  const std::vector<std::string>&translatedNames = i18n.list("fields.name", names), &translatedMeanings = i18n.list("fields.meaning", meanings);
  for (size_t i = 0; i < result.size(); i++) {
    if (!translatedNames[i].empty()) result[i].name = translatedNames[i];
    if (!translatedMeanings[i].empty()) result[i].meaning = translatedMeanings[i];
  }
  return result;
}

static const std::pair<std::string, std::string>* translation(const EmuOption& option) {
  std::string language = currentLanguage();
  for (;;) {
    auto found = option.i18n.find(language);
    if (found != option.i18n.end()) return &found->second;
    size_t dash = language.find_last_of("-_");
    if (dash == std::string::npos) return nullptr;
    language.resize(dash);
  }
}

const std::string& EmuOption::labelText() const {
  auto* entry = translation(*this);
  return entry && !entry->first.empty() ? entry->first : label;
}

const std::string& EmuOption::descriptionText() const {
  auto* entry = translation(*this);
  return entry && !entry->second.empty() ? entry->second : description;
}

const std::string& BasicKeyword::summaryText() const {
  std::string language = currentLanguage();
  for (;;) {
    auto found = i18n.find(language);
    if (found != i18n.end() && !found->second.empty()) return found->second;
    size_t dash = language.find_last_of("-_");
    if (dash == std::string::npos) return summary;
    language.resize(dash);
  }
}

const std::string& BasicKeyword::descriptionText() const {
  std::string language = currentLanguage();
  for (;;) {
    auto found = i18nDescription.find(language);
    if (found != i18nDescription.end() && !found->second.empty()) return found->second;
    size_t dash = language.find_last_of("-_");
    if (dash == std::string::npos) return description;
    language.resize(dash);
  }
}

const BasicKeyword* LanguageWords::entry(const std::string& word) const {
  std::string key = caseSensitive ? word : upper(word);
  for (auto& written : entries)
    if (written.word == key) return &written;
  auto found = words.find(key);
  return found == words.end() ? nullptr : &found->second;
}

const std::vector<std::string>& KnowledgeBase::languageIds() {
  static const std::vector<std::string> ids = {"bb", "tinyelf", "elf"};
  return ids;
}

const LanguageWords* KnowledgeBase::language(const std::string& id) const {
  auto found = languages_.find(id);
  return found == languages_.end() ? nullptr : &found->second;
}

const BasicKeyword* KnowledgeBase::languageWord(const std::string& languageId, const std::string& word) const {
  const LanguageWords* words = language(languageId);
  if (!words) return nullptr;
  auto found = words->words.find(words->caseSensitive ? word : upper(word));
  return found == words->words.end() ? nullptr : &found->second;
}

const BasicKeyword* KnowledgeBase::basic(const std::string& word) const {
  auto found = basic_.find(word);
  return found == basic_.end() ? nullptr : &found->second;
}

const Source* KnowledgeBase::source(const std::string& id) const {
  auto found = sources_.find(id);
  return found == sources_.end() ? nullptr : &found->second;
}

const Instruction* KnowledgeBase::instruction(const std::string& mnemonic) const {
  auto found = instructions_.find(upper(mnemonic));
  return found == instructions_.end() ? nullptr : &found->second;
}

const Opcode* KnowledgeBase::opcode(const std::string& mnemonic, const std::string& mode) const {
  const Instruction* found = instruction(mnemonic);
  if (!found) return nullptr;
  for (auto* opcode : found->opcodes)
    if (opcode->mode == mode) return opcode;
  return nullptr;
}

const Register* KnowledgeBase::reg(const std::string& name) const {
  auto found = regIndex_.find(upper(name));
  return found == regIndex_.end() ? nullptr : &registers_[found->second];
}

const CartFormat* KnowledgeBase::format(const std::string& id) const {
  for (auto& format : formats_)
    if (upper(format.id) == upper(id)) return &format;
  return nullptr;
}

const TvStandard* KnowledgeBase::tv(const std::string& id) const {
  for (auto& standard : tv_)
    if (upper(standard.id) == upper(id)) return &standard;
  return nullptr;
}

std::vector<KbEntry> KnowledgeBase::complete(const std::string& prefix, size_t max) const {
  std::vector<KbEntry> result;
  if (prefix.empty()) return result;
  std::string upperPrefix = upper(prefix);
  auto starts = [&](const std::string& word) { return upper(word).compare(0, upperPrefix.size(), upperPrefix) == 0; };
  for (auto& [mnemonic, instruction] : instructions_)
    if (starts(mnemonic) && result.size() < max) result.push_back({KbEntry::Mnemonic, mnemonic, instruction.summaryText()});
  for (auto& registerEntry : registers_)
    if (starts(registerEntry.name) && result.size() < max) result.push_back({KbEntry::Register, registerEntry.name, registerEntry.summaryText()});
  for (auto& directive : dasmDirectives())
    if (starts(directive) && result.size() < max) result.push_back({KbEntry::Directive, directive, "DASM directive"});
  return result;
}

bool naturalLess(const std::string& left, const std::string& right) {
  size_t i = 0, j = 0;
  while (i < left.size() && j < right.size()) {
    if (std::isdigit((unsigned char)left[i]) && std::isdigit((unsigned char)right[j])) {
      size_t leftEnd = i, rightEnd = j;
      while (leftEnd < left.size() && std::isdigit((unsigned char)left[leftEnd])) leftEnd++;
      while (rightEnd < right.size() && std::isdigit((unsigned char)right[rightEnd])) rightEnd++;
      // compare by length without leading zeros, then digit by digit
      size_t leftSignificant = i, rightSignificant = j;
      while (leftSignificant + 1 < leftEnd && left[leftSignificant] == '0') leftSignificant++;
      while (rightSignificant + 1 < rightEnd && right[rightSignificant] == '0') rightSignificant++;
      if (leftEnd - leftSignificant != rightEnd - rightSignificant) return leftEnd - leftSignificant < rightEnd - rightSignificant;
      int comparison = left.compare(leftSignificant, leftEnd - leftSignificant, right, rightSignificant, rightEnd - rightSignificant);
      if (comparison != 0) return comparison < 0;
      i = leftEnd, j = rightEnd;
      continue;
    }
    int leftChar = std::tolower((unsigned char)left[i]), rightChar = std::tolower((unsigned char)right[j]);
    if (leftChar != rightChar) return leftChar < rightChar;
    i++, j++;
  }
  return left.size() - i < right.size() - j;
}

std::vector<std::pair<std::string, std::string>> formatCategories() {
  return {{"atari", T("Atari")},
          {"classic", T("Other makers of the time")},
          {"homebrew", T("Modern bank switching")},
          {"arm", T("ARM cartridges (Harmony, PlusCart, Chameleon...)")}};
}

bool usesWord(const std::string& fileText, const std::string& word) {
  if (word.empty()) return false;
  auto isNamePart = [](char c) { return std::isalnum((unsigned char)c) || c == '_'; };
  size_t lineStart = 0;
  while (lineStart < fileText.size()) {
    size_t lineEnd = fileText.find('\n', lineStart);
    if (lineEnd == std::string::npos) lineEnd = fileText.size();
    size_t codeEnd = std::min(lineEnd, fileText.find(';', lineStart));
    for (size_t at = lineStart; at + word.size() <= codeEnd; at++) {
      if (at > lineStart && isNamePart(fileText[at - 1])) continue;
      if (at + word.size() < codeEnd && isNamePart(fileText[at + word.size()])) continue;
      bool same = true;
      for (size_t i = 0; i < word.size() && same; i++) same = std::tolower((unsigned char)fileText[at + i]) == std::tolower((unsigned char)word[i]);
      if (same) return true;
    }
    lineStart = lineEnd + 1;
  }
  return false;
}

TemplateLine templateLine(const RecipeTemplate& recipe, const std::string& line, const std::string& labelPrefix, const std::map<std::string, std::string>& values,
                          const std::string& fileText, std::string* out) {
  size_t first = line.find_first_not_of(" \t\r"), last = line.find_last_not_of(" \t\r");
  std::string text = first == std::string::npos ? std::string() : line.substr(first, last - first + 1);
  if (text.rfind("{?", 0) == 0) {
    size_t close = text.find('}');
    if (close == std::string::npos) return TemplateLine::Dropped;
    if (usesWord(fileText, text.substr(2, close - 2))) return TemplateLine::Dropped;
    text = text.substr(close + 1);
    first = text.find_first_not_of(" \t");
    text = first == std::string::npos ? std::string() : text.substr(first);
  }
  if (text.size() > 2 && text.front() == '{' && text.back() == '}' && text.find(' ') == std::string::npos && text != "{L}" && !values.count(text.substr(1, text.size() - 2))) {
    *out = text.substr(1, text.size() - 2);
    return TemplateLine::Slot;
  }
  auto replaceAll = [&](const std::string& name, const std::string& value) {
    for (size_t at = text.find("{" + name + "}"); at != std::string::npos; at = text.find("{" + name + "}", at + value.size())) text.replace(at, name.size() + 2, value);
  };
  replaceAll("L", labelPrefix);
  for (auto& item : values) replaceAll(item.first, item.second);
  for (auto& name : recipe.variables) replaceAll(name, name);
  *out = text;
  return TemplateLine::Code;
}

std::string templateText(const RecipeTemplate& recipe, const std::string& labelPrefix, const std::string& fileText, const std::string& indent) {
  std::string text;
  if (!recipe.variables.empty()) {
    text += "; needs RAM:";
    for (auto& name : recipe.variables) text += " " + name + " ds 1" + (&name == &recipe.variables.back() ? "" : ",");
    text += "\n";
  }
  // the choices at their first value (a variable: the name it suggests), each one said in a comment to change
  std::map<std::string, std::string> values;
  for (auto& param : recipe.params) {
    std::string value = param.fileVariables ? (param.newName.empty() ? param.name : param.newName) : param.values.front();
    values[param.name] = value;
    if (!param.fileVariables && !param.stands.empty())
      for (auto& name : param.stands.front()) values[name.first] = name.second;
    std::string others;
    for (size_t i = 1; i < param.values.size(); i++) others += (others.empty() ? "" : ", ") + param.values[i];
    text += "; " + param.name + " = " + value + ": " + param.purpose + (param.fileVariables ? " (a RAM variable)" : others.empty() ? "" : " (or " + others + ")") + "\n";
  }
  for (auto& line : recipe.code) {
    std::string code;
    TemplateLine kind = templateLine(recipe, line, labelPrefix, values, fileText, &code);
    if (kind == TemplateLine::Dropped) continue;
    if (kind == TemplateLine::Slot) {
      std::string purpose;
      for (auto& known : recipe.slots)
        if (known.first == code) purpose = known.second;
      text += indent + "; <" + code + ": " + purpose + ">\n";
      continue;
    }
    text += (code.rfind(".", 0) == 0 ? code : indent + code) + "\n";
  }
  return text;
}

}  // namespace vcs
