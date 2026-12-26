// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Juan Sánchez Jurado
// The Assistant panel, its settings window and the first-start question
// (docs/design-assistant.md).
#pragma once
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <deque>
#include <set>
#include <string>
#include <vector>

#include "assistant/agent.h"
#include "assistant/context_items.h"
#include "assistant/edits.h"
#include "assistant/embeddings.h"
#include "assistant/engine.h"
#include "assistant/first_pass.h"
#include "assistant/mask.h"
#include "assistant/model_list.h"
#include "assistant/grounding.h"
#include "assistant/models.h"
#include "assistant/project_index.h"
#include "assistant/prompt.h"
#include "assistant/guided.h"
#include "assistant/provider.h"
#include "assistant/settings.h"
#include "assistant/tools.h"
#include "kb.h"

struct ImFont;

namespace vcs::assistant {

// What the panel can offer to attach, filled by the App on each frame.
struct PanelContext {
  const KnowledgeBase* kb = nullptr;
  std::string projectDir;   // "" = no project: chats are not saved
  std::string projectInfo;  // "DASM, F8, NTSC, main.asm"
  GroundingContext grounding;
  std::string fileName, fileText, selection, errors;
  std::string fileRelative;  // the open file, relative to the project (for the index and the chips)
  int selectionFirst = 0, selectionLast = 0;  // the selected lines, 1-based
  int cursorLine = 0;                         // the cursor's line, 1-based (a long file is cut around it)
  std::function<void(const std::string& word)> showDoc;  // opens a register or an instruction in the documentation
  std::function<bool(const std::string& relative, std::string* text)> readOpenFile;  // the editor's text of an open file
  // for the agent's tools
  std::string spaceReport, symbols;                    // snapshots, see ToolEnv
  bool building = false;                               // a build is running
  std::string buildStatus;                             // how the last build ended
  std::function<void()> startBuild, runEmulator;
  // Writes a file: into the editor buffer when it is open (one undoable step), else to disk.
  // remove = true deletes a file the assistant created (the user's "undo everything").
  std::function<bool(const std::string& path, const std::string& text, bool remove)> applyEdit;
  // The project built in a temporary copy with one file's proposed text: false if this project cannot be judged that way; else
  // *errors is what the assembler said (empty: it assembled).
  std::function<bool(const std::string& relative, const std::string& text, std::string* errors)> assembleWith;
};

class AssistantPanel {
 public:
  AssistantPanel();
  ~AssistantPanel();
  void load(const nlohmann::json& settings);
  nlohmann::json save() const {  // during a run with the remote service offered, the provider the user chose is the one saved
    if (remoteRunFrom_ < 0) return settings_.toJson();
    Settings saved = settings_;
    saved.active = remoteRunFrom_, saved.guided = guidedBeforeRemote_;
    return saved.toJson();
  }
  // True once after the settings changed and the App should save them.
  bool takeChanged() { bool changed = changed_; changed_ = false; return changed; }
  // Why every AI tool is off, for people (VCSIDE started with --no-ai, a project made without AI, or the switch in the
  // settings); nullptr while they may be used. When off, the panel, its menu entry and Explain are gone, the first-start
  // question waits, and the panel stops whatever it was doing and lets the model go (dialogs()).
  const char* offReason() const;
  bool aiOn() const { return offReason() == nullptr; }
  void setProjectWithoutAi(bool without) { projectWithoutAi_ = without; }
  bool enabled() const { return aiOn() && settings_.chat; }
  bool explainEnabled() const { return enabled() && settings_.explainErrors; }
  // Asks the assistant to explain an error: sent as soon as the panel is open and idle.
  void explain(const std::string& question) { pendingQuestion_ = question; }
  bool needsFirstStart() const { return aiOn() && !settings_.asked; }
  bool settingsDialogOpen() const { return settingsOpen_; }  // for tests: in which window it opened

  void draw(const PanelContext& context, ImFont* mono, bool* open);  // the panel
  void forgetProjectChats(const std::string& projectDir);  // a new project in that folder: none of the old chats
  void dialogs();                                                     // first start, settings, apply
  void openSettings() { wantSettings_ = true; }
  void newChat();
  void closeProject();  // the project changed: forget the open chat

 private:
  Settings settings_;
  bool projectWithoutAi_ = false;  // the open project was made without AI (Project::ai)
  bool changed_ = false, wantSettings_ = false;
  // Each window has its own panel, so what its dialogs remember is the panel's, never shared: a dialog opened in one
  // window stays in that window.
  bool settingsOpen_ = false;
  struct FirstStartChoice {
    bool opened = false, chat = true, agent = false, completion = false, explain = false;
  } firstStart_;
  // conversation
  Chat chat_;
  ChatRequest request_;
  std::string streaming_, error_, lastRequest_;
  std::vector<std::string> streamingReference_;
  int promptTokens_ = 0, completionTokens_ = 0;
  std::string input_;
  bool focusInput_ = false, scrollDown_ = false;
  std::string chatProject_;
  // models and detection run on worker threads
  std::future<std::vector<Provider>> detectFuture_;
  ModelLists modelLists_;                              // what each service offers, asked of the service
  std::vector<KnownProvider> known_;
  bool knownLoaded_ = false;
  std::string modelFilter_;
  struct KeyMask {
    double at = -1e9;
    bool present = false;
    std::string mask;      // "...abcd": never the key
  };
  std::map<std::string, KeyMask> keyMasks_;
  bool detecting_ = false;
  std::string detectNote_;
  // the built-in model: the helper that ships with VCSIDE and the model files it runs
  Engine engine_;
  Download download_;
  std::vector<CatalogModel> catalog_;
  bool catalogLoaded_ = false, drawnThisFrame_ = false;
  unsigned int copiedId_ = 0;                          // the code block whose copy icon was just pressed
  double copiedAt_ = 0;
  Hardware hardware_;                                  // what this computer offers, asked once
  std::future<std::vector<Device>> probe_;
  Recommendation recommendation_;                      // the model that fits it best
  // the agent: a call is answered by running a tool, then the model is asked again
  // open conversations, one tab each; chat_ and the agent state below are the active tab's live copy
  struct ChatTabState {
    Chat chat;
    std::map<std::string, std::pair<bool, std::string>> originals;
    std::set<std::string> allowedRun, allowedEdit;
    bool privilegedTouched = false;
    unsigned uid = 0;
  };
  std::vector<ChatTabState> tabs_;
  int activeTab_ = 0, wantTab_ = -1;
  unsigned nextTabUid_ = 1;
  std::string chatsBase_;  // where chats are kept: the application's data folder (empty: the project's own .vcsai folder)
  ChatStore chatStore(const std::string& projectDir) const { return ChatStore(projectDir, chatsBase_); }
  void saveOpenTabs();     // which chats are open, for the next session
  void restoreOpenTabs();  // the chats that were open when this project was left
  void ensureTabs();
  void storeActiveTab();
  void loadTab(int index);
  void switchTab(int index);
  void addTab();
  void closeTab(int index);
  void drawTabs(bool busy);
  void openSavedChat(const Chat& loaded);
  // searching the project by meaning: a second copy of the helper with an embedding model, a worker
  // that embeds the chunks, and the vectors kept on disk
  Engine embedEngine_;
  EmbeddingWorker embedWorker_;
  EmbeddingCache embedCache_;
  Download embedDownload_;
  std::vector<CatalogModel> embedCatalog_;
  bool embedCatalogLoaded_ = false, embedWasRunning_ = false;
  std::string embedCacheFor_, embedNote_;
  double embedLastTick_ = -10;
  const CatalogModel* embedModel();
  void updateEmbeddings(const PanelContext& context);
  std::vector<float> queryVector(const std::string& text);
  void embedCard();
  // the chips above the input and the @ list
  ContextSet contextSet_;
  struct InputState {
    int cursor = 0;
    int deleteStart = -1, deleteLength = 0;  // text for the input to drop on its next frame (the "@name" just chosen)
  } inputState_;
  std::vector<std::string> mentionEntries_;
  std::string mentionQuery_, mentionNote_, mentionListFor_;
  int mentionStart_ = -1, mentionIndex_ = 0, mentionDismissed_ = -1;
  double mentionNoteAt_ = 0;
  double lastBusyAt_ = 0;                              // the last moment the built-in model was needed (it is unloaded after ten quiet minutes)
  bool resting_ = false;                               // unloaded after those minutes: the helper starts again with the next question, not before
  bool sendWhenLoaded_ = false;                        // that question: it goes as soon as the model is loaded
  double requestStartedAt_ = 0;                        // when the question went out, for the waiting line
  std::string waitingText_;                            // what the model is doing before its first word
  float chipsTopY_ = 0;
  float chipsRowHeight_ = 0;  // as measured on the last frame (one row of chips, or two when they wrap)
  float mentionX_ = 0, mentionY_ = 0, mentionWidth_ = 0;  // where the input is, for the list above it
  void drawContextChips(const PanelContext& context);
  void modeSwitch(float width);
  // How much the model reasons (Provider::reasoning): a menu under the mode when the model offers it; the levels it offers; the
  // service as a request goes to it (turn: a turn of Ask or Agent, which takes the level; anything else is asked without it).
  void reasoningSwitch(float width, Provider& provider);
  std::vector<std::string> reasoningChoices(const Provider& provider) const;
  Provider asSent(const Provider& provider, bool turn) const;
  std::string reasoningDefault(const Provider& provider) const;
  static const char* reasoningLabel(const std::string& level, bool builtin);
  void updateMention(const PanelContext& context);
  void drawMention(const PanelContext& context, float inputX, float inputY, float width);
  void pickMention(const PanelContext& context, const std::string& entry);
  // Working in English: the prose of the question goes to be translated (its code and names kept out), the model answers in
  // English, and the prose of the answer is translated back
  std::string chatLanguage_;                           // the user's language in this chat ("es"), "" while unknown
  MaskedText questionMask_;
  bool firstPassNeedsEnglish_ = false, translateThisTurn_ = false;
  OneShotRequest translation_;
  bool translating_ = false;
  int translatingIndex_ = -1;
  MaskedText answerMask_;
  void startTranslation(const PanelContext& context);
  bool busyWithModel() const { return request_.running() || firstPassPending_ || translating_; }
  FirstPassRequest firstPass_;
  bool firstPassPending_ = false;
  std::string firstPassQuestion_;
  mutable ProjectIndex index_;                                 // the project's files, searched for each question
  ImFont* monoFont_ = nullptr;
  long long spentTokens_ = 0;                          // remote tokens used this session
  int lastUsageSpent_ = 0;
  std::string keyInput_;                               // an API key being typed; never saved to a file
  std::string pendingQuestion_;
  AgentRun agent_;  // the rules of the run under way (agent.h)
  AgentSetup agentSetup(const std::string& request = {}, const std::string& openFile = {}) const;
  ChangeChecks changeChecks(const PanelContext& context) const;
  std::string exampleFile_ = "game.asm";  // the file the prompt's example reads and edits: the one the user works on
  int openProvider_ = -1;  // the service whose settings are open in the settings window (one at a time)
  // the guided procedure in progress (Guided chosen, a change asked on an assembly file), or null
  std::unique_ptr<Guided> guided_;
  bool startGuided(const PanelContext& context, const std::string& request);
  void askGuided(const GuidedStep& step);
  void guidedAnswer(const PanelContext& context, const std::string& answer, const std::string& note);
  bool guidedOffered() const;  // Guided is chosen: changes go through the guided procedure
  // A remote service the user set up with its key, offered when the guided procedure cannot make a change: no recipe has code
  // ready for it, or it gave up. Nothing goes to the service until the user accepts; then that one request runs in Agent mode
  // with it, and the chat goes back to the model it had once the run is over.
  struct RemoteOffer {
    int provider = -1;     // index in settings_.providers; -1: none offered
    std::string question;  // the request as the user wrote it
    long long tokens = 0;  // the estimate shown (remoteRunTokens)
  } remoteOffer_;
  int remoteRunFrom_ = -1;         // the service to go back to when the offered run is over; -1: none under way
  bool guidedBeforeRemote_ = false;  // the mode to go back to then (the offered run is in Agent mode)
  bool remoteRunStarted_ = false;  // the offered run's request has gone
  int offeredRemote() const;       // the first remote service with a key, or -1
  void offerRemote(const PanelContext& context);
  void drawRemoteOffer();
  void endRemoteRun(const PanelContext* context = nullptr);  // back to the model the chat had (and the chat saved so, with a context)
  bool creativeTools_ = false;  // this chat is about graphics or music: their tools are offered too
  // a change from a block of the chat's answer, found in the real file, waiting for Apply or Discard
  struct Placement {
    double at = -10;           // when it was last looked for (the file may change)
    bool ok = false;
    std::string problem;       // why it cannot be placed
    bool applied = false;      // the text it would write is already in the file
    EditProposal edit;
  };
  std::map<std::string, Placement> placements_;
  bool pendingEditFromChat_ = false;
  std::set<std::string> nativeOff_;                    // services that refused tool definitions: the text block is used for them
  bool smallModel() const;   // the agent's small kit: a built-in model, or a name that says 14B or less
  bool smallBySize() const;  // 14 billion parameters or fewer, by the catalogue or the model's name: Guided when it is chosen
  bool agentMode() const;   // the Agent mode is chosen (not Ask, not Guided)
  // Choosing another model sets the mode to what suits its size: Guided for a small one, Agent for a larger one (Ask stays Ask).
  void followModel();
  std::string modelKey_;  // the model the mode was last set for ("" until the first frame: the saved mode stands)
  int toolSet() const;  // 1 small model, 2 large
  void finishWithSummary(const PanelContext& context, const std::string& why);
  bool nativeCallSeen_ = false;                        // this answer already holds a native call
  std::deque<ToolCall> queuedCalls_;                   // the other calls of the answer being handled, run before the model is asked again
  void nextCallOrContinue(const PanelContext& context);
  std::string providerKey() const;
  bool useNativeTools() const;
  nlohmann::json nativeToolList(const Provider& provider) const;  // the tool definitions for a request, empty when none go
  bool answerCut_ = false;    // the answer stopped because the window was full
  bool answerRepeated_ = false;  // the answer was stopped because it kept repeating the same text
  std::string notice_;        // a line after the conversation: what the last Apply did
  const Placement& placementOf(const PanelContext& context, const std::string& key, const EditBlock& block);
  void drawEditBlock(const PanelContext& context, const EditBlock& block, const std::string& key, bool finished);
  bool pendingEditActive_ = false;
  EditProposal pendingEdit_;
  std::string pendingRun_;                             // "build" or "run_emulator", waiting for a click
  std::set<std::string> allowedRun_, allowedEdit_;     // this conversation's session grants
  std::map<std::string, std::pair<bool, std::string>> originals_;  // path -> (created here, text before the first change)
  bool privilegedTouched_ = false;                     // a Makefile or project file was changed: builds ask again
  bool waitingBuild_ = false, buildSeen_ = false;
  int buildFrames_ = 0;
  // dialogs
  bool wantInspector_ = false, wantRemote_ = false, wantHistory_ = false;
  std::set<std::string> remoteConfirmed_;
  std::string pendingRemote_, projectDir_;
  bool remoteDontAsk_ = false;
  bool sendConfirmed_ = false;  // "Send to it" was pressed: the message waiting in the input goes now  // the "Don't ask again" box of the remote question
  bool remoteAllowed(const Provider& provider) const { return provider.isLocal() || provider.builtin || provider.trusted || remoteConfirmed_.count(provider.baseUrl); }

  void send(const PanelContext& context, const std::string& question);
  // Room kept in the window for the answer: a change with its diff takes a couple of thousand tokens.
  void dispatch(const PanelContext& context, const std::string& question, const std::string& english);
  void poll(const PanelContext& context);
  void finishAnswer(const PanelContext& context, const std::string& note);
  void saveChat(const PanelContext& context);
  bool overBudget(const Provider& provider);
  void keyControls(Provider& provider, float wrapWidth);  // where the key comes from, then that way's fields
  void savedKeyControls(Provider& provider);
  void environmentKeyControls(Provider& provider, float wrapWidth);
  void keyStoreChoice(float wrapWidth);
  ToolEnv toolEnv(const PanelContext& context) const;
  void continueAgent(const PanelContext& context);
  void handleToolCall(const PanelContext& context, const ToolCall& call);
  void addToolResult(const PanelContext& context, const std::string& tool, const std::string& text, bool error);
  void performRun(const PanelContext& context, const std::string& tool);
  void decideEdit(const PanelContext& context, bool apply, bool allowFile);
  void undoEverything(const PanelContext& context);
  void agentCards(const PanelContext& context);
  void modelPicker(Provider& provider, const char* label, float width, bool withRefresh);
  const CatalogModel* catalogModel(const std::string& id) const;
  bool prepareBuiltin(Provider& provider);   // starts the helper when the model is there; true once it answers
  void builtinCard(Provider& provider);      // download offer, progress, loading, errors
  void modelCombo(Provider& provider, const char* label, float width);
  std::string systemPrompt() const;  // for the turn in hand: in English when the question was translated
  void firstStartDialog();
  void settingsDialog();
  void inspectorDialog();
  void remoteDialog();
  void historyDialog();
  void drawMessage(const ChatMessage& message, const std::string& text, const PanelContext& context, ImFont* mono, int index);
  void applyAllBlocks(const PanelContext& context, const std::vector<std::pair<EditBlock, std::string>>& blocks);
  void drawMessageContent(const ChatMessage& message, const std::string& text, const PanelContext& context, ImFont* mono, int index);
  int selectingIndex_ = -1;                            // the message shown as selectable text (right click > Select text)
};

}  // namespace vcs::assistant
