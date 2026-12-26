// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Juan Sánchez Jurado
// The assistant's user settings (kept in settings.json under "assistant") and the chats
// of a project (.vcsai/chats). No key is ever stored here: a provider names an
// environment variable (docs/design-assistant.md, "Privacy and secrets").
#pragma once
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

#include "assistant/provider.h"

namespace vcs::assistant {

// Every AI tool off for this run of VCSIDE, whatever the settings and the project say: started with --no-ai, or with the
// environment variable VCSIDE_NO_AI set to anything but "" or "0" (docs/design-assistant.md, "Without AI").
bool aiOffForThisRun();
void turnAiOffForThisRun();

struct Settings {
  bool off = false;    // every AI tool turned off, in every project (Settings > Assistant): above the features below
  bool asked = false;  // the first-start question has been answered
  bool chat = false;   // the chat panel
  // Planned features, remembered so the first-start answer is kept as given.
  bool agent = false, completion = false, explainErrors = false;
  // With agent: VCSIDE leads the model through a change (the Guided mode) instead of the Agent mode. Chosen in the panel; choosing
  // a model sets it to what suits its size (Guided for 14B or less, Agent above).
  bool guided = false;
  bool nativeTools = true;           // Agent: use the service's own tool calls when it takes them (the text block is the fallback)
  bool contextTuned = false;         // the built-in model's window was raised once for a computer with the memory for it
  bool workInEnglish = true;         // translate the question to English and the answer back, code and names untouched
  bool smartSearch = false;          // search the project by meaning too (embeddings; downloads a small model)
  std::string embeddingModel = "qwen3-embedding-0.6b";
  bool keysInFile = false;  // API keys in a file only the user can read, instead of the system's secret store
  int budgetTokens = 0;  // remote models: stop asking after this many tokens in a session (0 = no limit)
  int toolProfile = 2;  // what the agent may use: 0 read only, 1 + propose edits, 2 + build and run (each asked)
  std::vector<Provider> providers;
  int active = 0;

  bool anyFeature() const { return !off && (chat || agent || completion || explainErrors); }
  Provider* provider() { return active >= 0 && active < (int)providers.size() ? &providers[active] : nullptr; }
  nlohmann::json toJson() const;
  static Settings fromJson(const nlohmann::json& value);
};

// One saved conversation.
struct ChatMessage {
  std::string role, content;
  std::vector<std::string> reference;  // ids of the knowledge-base entries the answer was grounded on
  std::string kind;                    // "": a message; "call": the assistant asked for a tool; "result": the tool's answer
  std::string english = {};            // what the model saw or wrote when the text was translated (content is what the user sees)
  std::string warnings = {};           // names in the answer's code that exist neither in the reference nor in the project, comma separated
  std::string attached = {};           // what went along with a question: "main.asm:12-20, Build errors"
  // A question as the model received it, with what went along (the file, the reference entries): later requests repeat it
  // word for word. For a tool's result: what it is replaced by once it is no longer sent (leftOutResult); empty while it is.
  std::string sent = {};
};
// Where a chat's history starts for the model, once it no longer fits the model's window. Messages before `sent` are not sent any
// more; from there up to `full` they go without what was attached to them (the question alone); from `full` on, as they were sent.
// Both only move forward, and in large steps (buildMessages), so the start of a request stays the same from one message to the next.
struct HistoryStart {
  int sent = 0, full = 0;
  bool operator==(const HistoryStart& other) const { return sent == other.sent && full == other.full; }
};
struct Chat {
  std::string id;      // file name without extension
  std::string title;
  std::string model, provider;
  std::vector<ChatMessage> messages;
  HistoryStart start;
};

// One JSON file per chat, archived ones in archive/. Where: with a `chatsBase` (the application's own data folder) in
// <chatsBase>/<project name>-<hash of its path>/, so conversations (which hold code and tool results) never land in a project
// folder or in git; without one, as before, in <project>/.vcsai/chats (and .vcsai/.gitignore keeps them out of git).
// (Chats an older version left in a project's .vcsai/chats are not brought across: the feature is in beta.) Which chats were open in the tabs is kept too, so the next session shows them again.
class ChatStore {
 public:
  explicit ChatStore(std::string projectDir, std::string chatsBase = "") : projectDir_(std::move(projectDir)), chatsBase_(std::move(chatsBase)) {}
  struct Item {
    std::string id, title;
    bool archived = false;
  };
  struct OpenTabs {
    std::vector<std::string> ids;  // in tab order
    std::string active;
  };
  std::vector<Item> list() const;  // newest first
  bool load(const std::string& id, bool archived, Chat* chat) const;
  bool save(const Chat& chat);
  bool archive(const std::string& id);
  bool remove(const std::string& id, bool archived);
  // A new project in the folder of one that was deleted starts with no chats: the old ones (kept in the application's
  // data folder, under a key made from the path) are removed. Chats kept in the project's own .vcsai folder are left.
  void removeAll();
  OpenTabs loadOpenTabs() const;
  void saveOpenTabs(const OpenTabs& tabs);
  static std::string newId();
  static std::string folderKey(const std::string& projectDir);  // "osito-panda-3fa9c2d1"
  std::string chatsDir() const;

 private:
  std::string projectDir_, chatsBase_;
  bool ensureFolders() const;
};

}  // namespace vcs::assistant
