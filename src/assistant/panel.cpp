// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Juan Sánchez Jurado
#include "assistant/panel.h"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>

#include "assistant/agent.h"
#include "assistant/chat_tabs.h"
#include "assistant/tool_schema.h"
#include "assistant/validate.h"
#include "assistant/http.h"
#include "assistant/markdown.h"
#include "assistant/markdown_view.h"
#include "assistant/secrets.h"
#include "assistant/creative_tools.h"
#include "assistant/domain_checks.h"
#ifdef __APPLE__
#include "platform/apple_backends.h"
#endif
#include "i18n.h"
#include "paths.h"
#include "theme_ui.h"

namespace vcs::assistant {

// The service is one VCSIDE knows to be limited in requests per minute, not in tokens (NVIDIA's free models): there each request
// carries more (the whole open file, whole tool results), so a task needs fewer of them.
static bool limitedByRequests(const Provider& provider) {
  static const std::vector<KnownProvider> known = loadKnownProviders(dataDir() + "/assistant/providers.json");
  if (provider.preset.empty()) return false;
  for (auto& item : known)
    if (item.id == provider.preset) return item.limitedByRequests;
  return false;
}

namespace {
// A model file the user already has: the provider's model is "file:<path>".
std::string ownModelFile(const Provider& provider) { return provider.model.rfind("file:", 0) == 0 ? provider.model.substr(5) : ""; }

std::mutex pickedMutex;
std::string pickedModel;                  // set by the file dialog's callback, taken by the panel that asked
const void* pickedModelFor = nullptr;     // that panel (each window has its own)
void SDLCALL modelFilePicked(void* panel, const char* const* files, int) {
  if (files && files[0]) {
    std::lock_guard<std::mutex> lock(pickedMutex);
    pickedModel = files[0], pickedModelFor = panel;
  }
}

std::string oneLine(const std::string& text, size_t limit) {
  std::string line;
  for (char c : text) {
    if (c == '\n' || c == '\r' || c == '\t') c = ' ';
    if (c == ' ' && !line.empty() && line.back() == ' ') continue;
    line += c;
  }
  if (line.size() > limit) line = utf8Cut(line, limit) + "...";
  return line;
}

// ---- small controls: icon buttons, toggle chips, a combo that fits its text ----------------

enum class Icon { Chats, Settings, Request, Refresh };

// A square button with a drawn icon and a tooltip; the icons are lines, so they follow the text colour.
bool iconButton(const char* id, Icon icon, const char* tooltip) {
  float size = ImGui::GetFrameHeight();
  ImVec2 at = ImGui::GetCursorScreenPos();
  bool pressed = ImGui::InvisibleButton(id, ImVec2(size, size));
  bool hovered = ImGui::IsItemHovered();
  ImDrawList* drawList = ImGui::GetWindowDrawList();
  if (hovered) drawList->AddRectFilled(at, ImVec2(at.x + size, at.y + size), ImGui::GetColorU32(ImGuiCol_ButtonHovered), 4.0f);
  ImU32 colour = ImGui::GetColorU32(theme::colv(hovered ? theme::Role::UiAccent : theme::Role::UiText));
  ImVec2 centre(at.x + size * 0.5f, at.y + size * 0.5f);
  float radius = size * 0.28f, thickness = std::max(1.5f, size * 0.08f);
  switch (icon) {
    case Icon::Chats:  // a list
      for (int line = -1; line <= 1; line++) {
        float y = centre.y + line * radius * 0.85f;
        drawList->AddCircleFilled(ImVec2(centre.x - radius, y), thickness * 0.8f, colour);
        drawList->AddLine(ImVec2(centre.x - radius * 0.35f, y), ImVec2(centre.x + radius * 1.1f, y), colour, thickness);
      }
      break;
    case Icon::Settings: {  // a cog
      drawList->AddCircle(centre, radius * 0.72f, colour, 0, thickness);
      for (int tooth = 0; tooth < 8; tooth++) {
        float angle = tooth * 3.14159265f / 4.0f;
        ImVec2 direction(std::cos(angle), std::sin(angle));
        drawList->AddLine(ImVec2(centre.x + direction.x * radius * 0.72f, centre.y + direction.y * radius * 0.72f),
                          ImVec2(centre.x + direction.x * radius * 1.3f, centre.y + direction.y * radius * 1.3f), colour, thickness * 1.6f);
      }
      drawList->AddCircleFilled(centre, radius * 0.25f, colour);
      break;
    }
    case Icon::Request: {  // a magnifying glass
      ImVec2 lens(centre.x - radius * 0.2f, centre.y - radius * 0.2f);
      drawList->AddCircle(lens, radius * 0.75f, colour, 0, thickness);
      drawList->AddLine(ImVec2(lens.x + radius * 0.55f, lens.y + radius * 0.55f), ImVec2(centre.x + radius * 1.1f, centre.y + radius * 1.1f), colour, thickness * 1.4f);
      break;
    }
    case Icon::Refresh: {  // a circular arrow
      drawList->PathArcTo(centre, radius, 0.6f, 5.4f);
      drawList->PathStroke(colour, 0, thickness);
      ImVec2 tip(centre.x + std::cos(5.4f) * radius, centre.y + std::sin(5.4f) * radius);
      drawList->AddTriangleFilled(ImVec2(tip.x - radius * 0.1f, tip.y - radius * 0.65f), ImVec2(tip.x + radius * 0.55f, tip.y + radius * 0.2f), ImVec2(tip.x - radius * 0.55f, tip.y + radius * 0.25f), colour);
      break;
    }
  }
  if (hovered) ImGui::SetTooltip("%s", tooltip);
  return pressed;
}

std::string ellipsize(const std::string& text, float maxWidth) { return ellipsizeText(text, maxWidth); }

// A combo as wide as its text (up to maxWidth, then "..."), whose list may be wider.
bool beginFittedCombo(const char* id, const std::string& shown, float maxWidth, float listWidth) {
  const ImGuiStyle& style = ImGui::GetStyle();
  float extras = style.FramePadding.x * 2 + ImGui::GetFrameHeight();
  float width = std::min(maxWidth, ImGui::CalcTextSize(shown.c_str()).x + extras);
  std::string text = ellipsize(shown, width - extras);
  ImGui::SetNextItemWidth(width);
  ImGui::SetNextWindowSizeConstraints(ImVec2(listWidth, 0), ImVec2(FLT_MAX, FLT_MAX));
  bool open = ImGui::BeginCombo(id, text.c_str());
  if (!open && text != shown && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", shown.c_str());
  return open;
}


}  // namespace

AssistantPanel::AssistantPanel() : settings_(Settings::fromJson(nlohmann::json::object())) {
#ifdef __APPLE__
  registerAppleBackends();  // HTTPS and the Keychain
#endif
}
AssistantPanel::~AssistantPanel() {
  request_.cancel();
  engine_.stop();
}

std::string AssistantPanel::providerKey() const {
  const Provider* provider = settings_.providers.empty() ? nullptr : &settings_.providers[std::clamp(settings_.active, 0, (int)settings_.providers.size() - 1)];
  return provider ? provider->name + "|" + provider->baseUrl + "|" + provider->model : "";
}

nlohmann::json AssistantPanel::nativeToolList(const Provider& provider) const {
  if (!useNativeTools()) return nlohmann::json::array();
  return nativeTools(toolNames(settings_.toolProfile, toolSet(), creativeTools_), provider.dialect == "anthropic", toolSet() == 1);
}

// A model that runs on this computer, or whose name says it has 14 billion parameters or fewer ("qwen3-8b"): short prompt, small
// set of tools, small answers.
int AssistantPanel::toolSet() const { return smallModel() ? 1 : 2; }

bool AssistantPanel::smallModel() const {
  if (settings_.providers.empty()) return false;
  const Provider& provider = settings_.providers[std::clamp(settings_.active, 0, (int)settings_.providers.size() - 1)];
  return provider.builtin || smallByName(provider.model) == 1;  // the agent's kit for the built-in models is the one measured
}

// 14 billion parameters or fewer, which makes Guided the mode when the model is chosen: the catalogue says how large its models
// are; any other model, its name. A built-in model of unknown size counts as small, a service's as large.
bool AssistantPanel::smallBySize() const {
  if (settings_.providers.empty()) return false;
  const Provider& provider = settings_.providers[std::clamp(settings_.active, 0, (int)settings_.providers.size() - 1)];
  if (provider.builtin) {
    for (auto& model : catalog_)
      if (model.id == provider.model && model.billions > 0) return model.billions <= 14;
    return smallByName(provider.model) != 0;
  }
  return smallByName(provider.model) == 1;
}

bool AssistantPanel::agentMode() const { return settings_.agent && !settings_.guided; }

void AssistantPanel::followModel() {
  if (!catalogLoaded_) {  // the sizes of the built-in models
    catalog_ = loadCatalog(dataDir() + "/assistant/models.json");
    catalogLoaded_ = true;
  }
  std::string key = providerKey();
  if (key == modelKey_) return;
  bool first = modelKey_.empty();
  modelKey_ = key;
  if (first || remoteRunFrom_ >= 0) return;  // at start the saved mode stands; the offered run keeps the Agent mode
  if (settings_.agent && settings_.guided != smallBySize()) settings_.guided = smallBySize(), changed_ = true;
}

// Native tool calls: the service's own mechanism, with a schema per tool, when the user did not turn it off and the service did not refuse it.
bool AssistantPanel::useNativeTools() const { return agentMode() && settings_.nativeTools && !nativeOff_.count(providerKey()); }

AgentSetup AssistantPanel::agentSetup(const std::string& request, const std::string& openFile) const {
  AgentSetup setup;
  setup.small = smallModel();
  setup.toolProfile = settings_.toolProfile;
  setup.native = useNativeTools();
  setup.creative = creativeTools_;
  setup.openFile = openFile, setup.request = request;
  return setup;
}

std::string AssistantPanel::systemPrompt() const {
  // Agent mode: the work is done with the tools (agent.cpp). Ask mode: answers, and changes as blocks the user reviews.
  std::ifstream file(dataDir() + "/assistant/system.txt");
  std::stringstream stream;
  if (file) stream << file.rdbuf();
  return assistantSystemPrompt(stream.str(), agentMode(), agentSetup(), exampleFile_, translateThisTurn_);
}

void AssistantPanel::newChat() {
  request_.cancel();
  endRemoteRun();
  remoteOffer_ = RemoteOffer();
  firstPass_.cancel(), firstPassPending_ = false;
  translation_.cancel(), translating_ = false, translateThisTurn_ = false, chatLanguage_.clear();
  chat_ = Chat();
  selectingIndex_ = -1;
  streaming_.clear(), error_.clear(), lastRequest_.clear();
  promptTokens_ = completionTokens_ = 0;
  agent_ = AgentRun(), queuedCalls_.clear();
  creativeTools_ = false;
  guided_.reset();
  placements_.clear(), notice_.clear(), pendingEditFromChat_ = false;
  pendingEditActive_ = false, pendingRun_.clear(), allowedRun_.clear(), allowedEdit_.clear(), originals_.clear();
  privilegedTouched_ = waitingBuild_ = false;
  focusInput_ = true;
}

void AssistantPanel::ensureTabs() {
  if (!tabs_.empty()) return;
  tabs_.emplace_back();
  tabs_[0].uid = nextTabUid_++;
  activeTab_ = 0;
}

void AssistantPanel::storeActiveTab() {
  ensureTabs();
  ChatTabState& tab = tabs_[activeTab_];
  tab.chat = chat_, tab.originals = originals_, tab.allowedRun = allowedRun_, tab.allowedEdit = allowedEdit_, tab.privilegedTouched = privilegedTouched_;
}

void AssistantPanel::load(const nlohmann::json& settings) {
  settings_ = Settings::fromJson(settings);
  setSecretFile((std::filesystem::path(configDir()) / "keys.json").string());
  useSecretFile(settings_.keysInFile);
  chatsBase_ = (std::filesystem::path(configDir()) / "chats").string();
}

void AssistantPanel::loadTab(int index) {
  request_.cancel();
  endRemoteRun();
  remoteOffer_ = RemoteOffer();
  firstPass_.cancel(), firstPassPending_ = false;
  translation_.cancel(), translating_ = false, translateThisTurn_ = false;
  chatLanguage_.clear();
  ChatTabState& tab = tabs_[index];
  chat_ = tab.chat;
  // each chat keeps the service and model it was talking to: opening or switching to it selects them again (a new chat has none:
  // it goes on with the ones of the chat before, which are still selected)
  if (!chat_.provider.empty())
    for (size_t i = 0; i < settings_.providers.size(); i++)
      if (settings_.providers[i].name == chat_.provider) {
        if (settings_.active != (int)i) settings_.active = (int)i, changed_ = true;
        if (!chat_.model.empty() && !settings_.providers[i].builtin && settings_.providers[i].model != chat_.model) settings_.providers[i].model = chat_.model, changed_ = true;
        else if (!chat_.model.empty() && settings_.providers[i].builtin && settings_.providers[i].model != chat_.model && catalogModel(chat_.model)) settings_.providers[i].model = chat_.model, changed_ = true;
        break;
      }
  selectingIndex_ = -1;
  streaming_.clear(), error_.clear(), lastRequest_.clear();
  promptTokens_ = completionTokens_ = 0;
  agent_ = AgentRun(), queuedCalls_.clear();
  creativeTools_ = false;
  guided_.reset();
  placements_.clear(), notice_.clear(), pendingEditFromChat_ = false;
  pendingEditActive_ = false, pendingRun_.clear(), waitingBuild_ = false;
  originals_ = tab.originals, allowedRun_ = tab.allowedRun, allowedEdit_ = tab.allowedEdit, privilegedTouched_ = tab.privilegedTouched;
  activeTab_ = index, wantTab_ = index;
  scrollDown_ = true, focusInput_ = true;
}

void AssistantPanel::switchTab(int index) {
  if (index == activeTab_ || index < 0 || index >= (int)tabs_.size()) return;
  storeActiveTab();
  loadTab(index);
  saveOpenTabs();
}

// Which chats are open and which one is in front, kept per project: the next session opens them again, as it does the files.
void AssistantPanel::saveOpenTabs() {
  if (projectDir_.empty() || tabs_.empty()) return;
  ChatStore::OpenTabs open;
  for (size_t i = 0; i < tabs_.size(); i++) {
    const std::string& id = (int)i == activeTab_ ? chat_.id : tabs_[i].chat.id;
    if (id.empty()) continue;  // a chat nothing was said in is not kept
    open.ids.push_back(id);
    if ((int)i == activeTab_) open.active = id;
  }
  try {
    chatStore(projectDir_).saveOpenTabs(open);
  } catch (const std::exception&) {
  }
}

void AssistantPanel::restoreOpenTabs() {
  if (projectDir_.empty()) return;
  try {
    ChatStore store = chatStore(projectDir_);
    ChatStore::OpenTabs open = store.loadOpenTabs();
    std::vector<ChatTabState> restored;
    int front = -1;
    for (auto& id : open.ids) {
      Chat chat;
      if (!store.load(id, false, &chat) || chat.messages.empty()) continue;
      ChatTabState tab;
      tab.chat = chat;
      tab.uid = nextTabUid_++;
      if (id == open.active) front = (int)restored.size();
      restored.push_back(tab);
    }
    if (restored.empty()) return;
    tabs_ = restored;
    loadTab(front >= 0 ? front : (int)tabs_.size() - 1);
  } catch (const std::exception&) {
  }
}

void AssistantPanel::addTab() {
  storeActiveTab();
  ChatTabState tab;
  tab.uid = nextTabUid_++;
  tabs_.push_back(tab);
  loadTab((int)tabs_.size() - 1);
  saveOpenTabs();
}

void AssistantPanel::closeTab(int index) {
  if (index < 0 || index >= (int)tabs_.size()) return;
  storeActiveTab();
  tabs_.erase(tabs_.begin() + index);
  if (tabs_.empty()) {
    ensureTabs();
    loadTab(0);
  } else if (index == activeTab_) {
    loadTab(std::min(index, (int)tabs_.size() - 1));
  } else {
    if (index < activeTab_) activeTab_--;
    wantTab_ = activeTab_;
  }
  saveOpenTabs();
}

// A saved chat from the list: shown in its own tab, or in the current one if that is still empty.
void AssistantPanel::openSavedChat(const Chat& loaded) {
  storeActiveTab();
  for (size_t i = 0; i < tabs_.size(); i++)
    if (!loaded.id.empty() && tabs_[i].chat.id == loaded.id) {
      loadTab((int)i);
      return;
    }
  if (!tabs_[activeTab_].chat.messages.empty()) {
    ChatTabState tab;
    tab.uid = nextTabUid_++;
    tabs_.push_back(tab);
    activeTab_ = (int)tabs_.size() - 1;
  }
  tabs_[activeTab_].chat = loaded;
  tabs_[activeTab_].originals.clear(), tabs_[activeTab_].allowedRun.clear(), tabs_[activeTab_].allowedEdit.clear(), tabs_[activeTab_].privilegedTouched = false;
  loadTab(activeTab_);
  saveOpenTabs();
}

// One tab per open conversation, as the files in the editor; "+" starts another.
void AssistantPanel::drawTabs(bool busy) {
  ensureTabs();
  tabs_[activeTab_].chat.title = chat_.title, tabs_[activeTab_].chat.id = chat_.id;  // the live copy gives the title
  std::vector<TabView> views;
  for (auto& tab : tabs_) views.push_back({tab.chat.title.empty() ? std::string(T("New chat")) : tab.chat.title, tab.uid});
  TabAction action = drawChatTabs(views, activeTab_, &wantTab_, busy, T("New chat"), theme::em(150));
  switch (action.kind) {
    case TabAction::New:
      if (!chat_.messages.empty()) addTab();  // an empty chat is already a new one
      else focusInput_ = true;
      break;
    case TabAction::Close: closeTab(action.index); break;
    case TabAction::Switch: switchTab(action.index); break;
    case TabAction::None: break;
  }
}

void AssistantPanel::closeProject() {
  newChat();
  chatProject_.clear();
}

void AssistantPanel::forgetProjectChats(const std::string& projectDir) {
  if (projectDir.empty()) return;
  if (chatProject_ == projectDir || projectDir_ == projectDir) {  // the panel still holds them: start over
    tabs_.clear();
    ensureTabs();
    newChat();
    chatProject_.clear();
    projectDir_.clear();
  }
  try {
    chatStore(projectDir).removeAll();
  } catch (const std::exception&) {
  }
}

const CatalogModel* AssistantPanel::catalogModel(const std::string& id) const {
  for (auto& model : catalog_)
    if (model.id == id) return &model;
  return nullptr;
}

// Drives the helper for the built-in provider. Returns true when it can take a request.
bool AssistantPanel::prepareBuiltin(Provider& provider) {
  {
    std::lock_guard<std::mutex> lock(pickedMutex);
    if (!pickedModel.empty() && pickedModelFor == this) provider.model = "file:" + pickedModel, pickedModel.clear(), changed_ = true;
  }
  if (std::string own = ownModelFile(provider); !own.empty()) {  // a .gguf the user already has
    if (!fileExists(own)) {
      engine_.stop();
      return false;
    }
    bool wrongModel = engine_.state() != Engine::State::Stopped && engine_.modelPath() != own;
    if (wrongModel) engine_.stop();
    if (engine_.state() == Engine::State::Stopped && !resting_) engine_.start(own, provider.contextTokens, memoryLockArguments(provider.lockMemory));
    provider.baseUrl = engine_.baseUrl();
    return engine_.state() == Engine::State::Ready;
  }
  if (!catalogLoaded_) {
    catalog_ = loadCatalog(dataDir() + "/assistant/models.json");
    catalogLoaded_ = true;
  }
  // What this computer can run: its memory and CPUs at once, its GPUs from the helper (a second or two).
  if (!hardware_.probed && !probe_.valid()) {
    hardware_ = basicHardware();
    // 8K tokens is too little for a file and an answer with a change: with 16 GB or more the window goes to 16K, once (it can be
    // changed in the settings afterwards)
    if (!settings_.contextTuned) {
      if (provider.contextTokens == 8192 && hardware_.ramGb >= 16) provider.contextTokens = 16384;
      settings_.contextTuned = true, changed_ = true;
    }
    probe_ = std::async(std::launch::async, [path = helperPath()] { return probeDevices(path); });
  }
  if (probe_.valid() && probe_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    hardware_.devices = probe_.get();
    hardware_.probed = true;
    recommendation_ = recommend(catalog_, hardware_);
  }
  if (!catalogModel(provider.model)) {  // none chosen yet: the one that fits this computer best
    if (!hardware_.probed) return false;  // the card says it is checking
    const CatalogModel* pick = recommendation_.model;
    if (!pick && !catalog_.empty()) pick = &catalog_.front();  // too little memory for any: the smallest, and the card says so
    provider.model = pick ? pick->id : "";
    changed_ = true;
  }
  const CatalogModel* model = catalogModel(provider.model);
  if (!model || !isInstalled(*model)) {
    engine_.stop();
    return false;
  }
  std::string path = modelPath(*model);
  bool wrongModel = engine_.state() != Engine::State::Stopped && engine_.modelPath() != path;
  if (wrongModel) engine_.stop();
  if (engine_.state() == Engine::State::Stopped && !resting_) engine_.start(path, provider.contextTokens, memoryLockArguments(provider.lockMemory));
  provider.baseUrl = engine_.baseUrl();
  return engine_.state() == Engine::State::Ready;
}

void AssistantPanel::modelCombo(Provider& provider, const char* label, float width) {
  const CatalogModel* current = catalogModel(provider.model);
  std::string own = ownModelFile(provider);
  std::string shown = !own.empty() ? std::filesystem::path(own).filename().string() : current ? current->name : std::string(T("(choose a model)"));
  if (beginFittedCombo(label, shown, width, theme::em(360))) {
    if (ImGui::Selectable(T("A model file I already have..."), !own.empty())) {
      static const SDL_DialogFileFilter filters[] = {{"GGUF models", "gguf"}};
      SDL_ShowOpenFileDialog(modelFilePicked, this, SDL_GetKeyboardFocus(), filters, 1, nullptr, false);
    }
    ImGui::Separator();
    for (auto& model : catalog_) {
      std::string line = model.name + "  -  " + formatBytes(model.bytes) + (isInstalled(model) ? std::string("  (") + T("downloaded") + ")" : "") +
                         (recommendation_.model == &model ? std::string("  (") + T("recommended") + ")" : "") +
                         (!fitsHere(model, hardware_) ? std::string("  (") + T("too large for this computer") + ")" : "");
      if (ImGui::Selectable(line.c_str(), model.id == provider.model)) provider.model = model.id, changed_ = true;
    }
    ImGui::EndCombo();
  }
}

// Loading the model takes as long as it takes (the file, the memory): a bar that keeps moving, like the download's, without a size.
static void loadingBar(const std::string& label) {
  ImGui::TextUnformatted(label.c_str());
  ImGui::ProgressBar(-1.0f * (float)ImGui::GetTime(), ImVec2(-theme::em(90), 0), "");
  ImGui::TextDisabled("%s", T("Chat is available once the model has loaded."));
}

// What the panel says while the built-in model rests after ten quiet minutes.
static void restingLine() {
  ImGui::PushTextWrapPos(0);
  ImGui::TextDisabled("%s", T("After ten minutes without questions the model gave its memory back. Your next question loads it again."));
  ImGui::PopTextWrapPos();
}

void AssistantPanel::builtinCard(Provider& provider) {
  if (std::string own = ownModelFile(provider); !own.empty()) {
    if (!fileExists(own)) ImGui::TextColored(theme::colv(theme::Role::MsgWarning), "%s", F("The model file is missing: {0}", {own}).c_str());
    else if (engine_.state() == Engine::State::Failed) ImGui::TextColored(theme::colv(theme::Role::MsgError), "%s", engine_.error().c_str());
    else if (resting_ && engine_.state() == Engine::State::Stopped) restingLine();
    else loadingBar(F("Loading {0}...", {std::filesystem::path(own).filename().string()}));
    return;
  }
  const CatalogModel* model = catalogModel(provider.model);
  if (!model) {
    ImGui::TextWrapped("%s", T("This build has no model list."));
    return;
  }
  if (!isInstalled(*model)) {
    using DState = Download::State;
    if (download_.state() == DState::Running || download_.state() == DState::Verifying) {
      ImGui::TextUnformatted(F("Downloading {0}...", {model->name}).c_str());
      std::string percent = std::to_string((int)(download_.progress() * 100)) + " %";
      theme::progressBar((float)download_.progress(), ImVec2(-theme::em(90), 0), percent.c_str());
      ImGui::SameLine();
      if (download_.state() == DState::Running && theme::dialogButton(T("Cancel"), ImVec2(theme::em(80), 0))) download_.cancel();
      if (download_.state() == DState::Verifying) ImGui::TextDisabled("%s", T("Checking the file..."));
      return;
    }
    Url url = parseUrl(model->url);
    if (!hardware_.probed) {
      ImGui::TextDisabled("%s", T("Checking this computer..."));
    } else if (recommendation_.model) {
      char memory[16];
      std::snprintf(memory, sizeof memory, "%.1f", recommendation_.memoryGb);
      std::string line = recommendation_.onGpu ? F("Recommended for this computer: {0}. It fits in the {1} GB free on the GPU {2}.", {recommendation_.model->name, memory, recommendation_.device})
                                               : F("Recommended for this computer: {0}. It fits in the {1} GB of memory and runs on the CPU.", {recommendation_.model->name, std::to_string((int)recommendation_.memoryGb)});
      if (recommendation_.model != model) line += " " + std::string(T("You can choose another above."));
      ImGui::TextColored(theme::colv(theme::Role::MsgInfo), "%s", line.c_str());
    } else {
      ImGui::TextColored(theme::colv(theme::Role::MsgWarning), "%s", T("This computer has little memory for these models: the smallest is preselected and may be slow."));
    }
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(F("The assistant runs a language model on this computer. Download {0} ({1}, licence {2}) from {3}? The file is checked against a fixed checksum, and nothing from your project is sent.",
                             {model->name, formatBytes(model->bytes), model->license, url.host}).c_str());
    if (!model->note.empty()) ImGui::TextDisabled("%s", model->note.c_str());
    ImGui::PopTextWrapPos();
    if (download_.state() == DState::Failed) ImGui::TextColored(theme::colv(theme::Role::MsgError), "%s", download_.error().c_str());
    ImGui::BeginDisabled(!download_.available());
    if (theme::primaryButton(F("Download ({0})", {formatBytes(model->bytes)}).c_str())) download_.start(*model);
    ImGui::EndDisabled();
    if (!download_.available()) ImGui::TextDisabled("%s", T("curl was not found on this computer, so the download cannot start here."));
    return;
  }
  switch (engine_.state()) {
    case Engine::State::Starting: loadingBar(F("Loading {0}...", {model->name})); break;
    case Engine::State::Failed:
      ImGui::TextColored(theme::colv(theme::Role::MsgError), "%s", T("The built-in model could not start."));
      ImGui::TextWrapped("%s", engine_.error().c_str());
      if (theme::dialogButton(T("Try again"))) engine_.stop();
      break;
    case Engine::State::Stopped:
      if (resting_) restingLine();
      break;
    default: break;
  }
}

// A checkbox whose label wraps to `width` (the label of ImGui's own does not), and toggles when clicked.
static bool wrappedCheckbox(const char* label, bool* value, float width) {
  ImGui::PushID(label);
  bool changed = ImGui::Checkbox("##box", value);
  ImGui::SameLine();
  float indent = ImGui::GetCursorPosX();
  ImGui::PushTextWrapPos(indent + std::max(width - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemInnerSpacing.x, ImGui::GetFontSize() * 10));
  ImGui::TextUnformatted(label);
  ImGui::PopTextWrapPos();
  if (ImGui::IsItemClicked()) *value = !*value, changed = true;
  ImGui::PopID();
  return changed;
}

// The few messages the model list gives, in the language of the interface (anything else is shown as the service said it).
static std::string listMessage(const std::string& message) {
  if (message == "The service refused the key: check it, or save it again.") return T("The service refused the key: check it, or save it again.");
  if (message == "The service has no list of models at this address; type the name of the model.") return T("The service has no list of models at this address; type the name of the model.");
  if (message == "The service lists no models.") return T("The service lists no models.");
  return message;
}

// The model of a remote service: a list asked of the service itself, with a box to filter it (OpenRouter has hundreds) and the
// name typed as it is when the list does not have it or cannot be had. A refresh icon asks again.
void AssistantPanel::modelPicker(Provider& provider, const char* label, float width, bool withRefresh) {
  const ModelLists::Entry& entry = modelLists_.of(provider);
  std::string shown = provider.model.empty() ? std::string(T("(choose a model)")) : provider.model;
  if (beginFittedCombo(label, shown, width, theme::em(380))) {
    if (ImGui::IsWindowAppearing()) modelFilter_.clear(), ImGui::SetKeyboardFocusHere(), modelLists_.request(provider);
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##modelfilter", T("Type to filter, or the name of a model"), &modelFilter_);
    std::string needle;
    for (char c : modelFilter_) needle += (char)std::tolower((unsigned char)c);
    bool exact = false;
    int shownCount = 0;
    for (auto& id : entry.ids) {
      std::string lower;
      for (char c : id) lower += (char)std::tolower((unsigned char)c);
      if (!needle.empty() && lower.find(needle) == std::string::npos) continue;
      exact = exact || id == modelFilter_;
      if (++shownCount > 200) break;
      if (ImGui::Selectable(id.c_str(), id == provider.model)) provider.model = id, changed_ = true;
    }
    if (!modelFilter_.empty() && !exact && ImGui::Selectable(F("Use \"{0}\"", {modelFilter_}).c_str())) provider.model = modelFilter_, changed_ = true;
    if (entry.ids.empty()) {
      std::string why = modelLists_.needsKey(provider) ? std::string(T("Save an API key to list its models, or type the name of one.")) : entry.fetching ? std::string(T("Asking the service...")) : entry.error.empty() ? std::string(T("The list has not been asked for yet.")) : listMessage(entry.error);
      ImGui::TextDisabled("%s", why.c_str());
    }
    ImGui::EndCombo();
  }
  if (withRefresh) {
    ImGui::SameLine();
    if (iconButton("##refresh", Icon::Refresh, T("Ask the service for its models again"))) modelLists_.request(provider, true);
  }
}

// ---- the chips above the input and the @ list ---------------------------------------------------

namespace {
// The input box tells the panel where its cursor is, and drops the "@name" that was just chosen.
int inputCallback(ImGuiInputTextCallbackData* data) {
  auto* state = static_cast<int*>(data->UserData);  // points at the cursor; the deletion comes through the next two ints
  state[0] = data->CursorPos;
  if (state[1] >= 0) {
    data->DeleteChars(state[1], state[2]);
    state[1] = -1;
  }
  return 0;
}

// One chip: its label, a cross to remove it. Returns true when the cross was pressed.
bool drawChip(const char* id, const std::string& label, ImVec4 tint, const std::string& tooltip) {
  const ImGuiStyle& style = ImGui::GetStyle();
  float height = ImGui::GetFrameHeight() * 0.95f, cross = height * 0.42f;
  float width = style.FramePadding.x * 1.5f + ImGui::CalcTextSize(label.c_str()).x + style.ItemInnerSpacing.x + cross + style.FramePadding.x;
  ImVec2 at = ImGui::GetCursorScreenPos();
  ImGui::PushID(id);
  ImGui::InvisibleButton("chip", ImVec2(width, height));
  bool hoveredChip = ImGui::IsItemHovered();
  ImVec2 crossMin(at.x + width - style.FramePadding.x - cross, at.y + (height - cross) * 0.5f);
  ImVec2 mouse = ImGui::GetIO().MousePos;
  bool overCross = hoveredChip && mouse.x >= crossMin.x - 3 && mouse.x <= crossMin.x + cross + 3;
  bool removed = ImGui::IsItemClicked(ImGuiMouseButton_Left) && overCross;
  ImGui::PopID();
  ImDrawList* drawList = ImGui::GetWindowDrawList();
  ImVec2 end(at.x + width, at.y + height);
  drawList->AddRectFilled(at, end, ImGui::GetColorU32(ImVec4(tint.x, tint.y, tint.z, 0.20f)), height * 0.5f);
  drawList->AddRect(at, end, ImGui::GetColorU32(ImVec4(tint.x, tint.y, tint.z, 0.9f)), height * 0.5f, 0, 1.2f);
  ImU32 textColour = ImGui::GetColorU32(theme::colv(theme::Role::UiText));
  drawList->AddText(ImVec2(at.x + style.FramePadding.x * 1.5f, at.y + (height - ImGui::GetTextLineHeight()) * 0.5f), textColour, label.c_str());
  ImU32 crossColour = ImGui::GetColorU32(overCross ? theme::colv(theme::Role::MsgError) : theme::colv(theme::Role::UiTextDim));
  drawList->AddLine(crossMin, ImVec2(crossMin.x + cross, crossMin.y + cross), crossColour, 1.6f);
  drawList->AddLine(ImVec2(crossMin.x + cross, crossMin.y), ImVec2(crossMin.x, crossMin.y + cross), crossColour, 1.6f);
  if (hoveredChip) {
    ImGui::SetMouseCursor(overCross ? ImGuiMouseCursor_Hand : ImGuiMouseCursor_Arrow);
    ImGui::SetTooltip("%s", overCross ? T("Take it out of what is sent") : tooltip.c_str());
  }
  return removed;
}
}  // namespace

// The row above the input: what goes along with the question. The open file or the selected lines and the
// build errors are there by themselves; a cross takes one out until it changes; @ in the input adds more.
// Ask answers and proposes changes the user reviews; Guided has VCSIDE lead the model through one change to the assembly file in
// front; Agent does the work with the tools (read, edit, build), every change still waiting for a click. Any of the three with any
// model; choosing a model sets Guided or Agent by its size (followModel). A combo as wide as the Send button, so it fits whatever
// language the labels are in.
void AssistantPanel::modeSwitch(float width) {
  bool busy = busyWithModel() || pendingEditActive_ || !pendingRun_.empty() || waitingBuild_;
  int mode = !settings_.agent ? 0 : settings_.guided ? 1 : 2;
  const char* labels[] = {T("Ask"), T("Guided"), T("Agent")};
  const char* tips[] = {
      T("Ask: answers your question and proposes changes in the chat, which you review and apply."),
      T("Guided: for a change to the assembly file in front, VCSIDE leads the model step by step: the model chooses a recipe, the routine and what happens; VCSIDE writes the code, checks it, assembles it and shows it to you. One change at a time. Anything else is answered as in Ask. Chosen by itself for models of 14B or less."),
      T("Agent: reads your project and makes the changes itself with its tools. Every change, build and run waits for your click. Chosen by itself for models larger than 14B.")};
  ImGui::BeginDisabled(busy);
  ImGui::SetNextItemWidth(width);
  if (ImGui::BeginCombo("##mode", labels[mode])) {
    for (int choice = 0; choice < 3; choice++) {
      if (ImGui::Selectable(labels[choice], choice == mode)) settings_.agent = choice > 0, settings_.guided = choice == 1, changed_ = true;
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tips[choice]);
    }
    ImGui::EndCombo();
  }
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tips[mode]);
}

// The levels the reasoning menu offers for this model, in order; none when the model does not reason or its service does not say
// so. "" is the service's own default (a built-in model does not reason unless a level is chosen).
std::vector<std::string> AssistantPanel::reasoningChoices(const Provider& provider) const {
  if (provider.builtin) {
    for (auto& model : catalog_)
      if (model.id == provider.model && model.thinking) return {"off", "low", "medium", "high"};
    return {};
  }
  const auto& offered = modelLists_.of(provider).reasoning;
  auto found = offered.find(provider.model);
  if (found == offered.end()) return {};
  std::vector<std::string> choices = {""};
  if (found->second.canTurnOff) choices.push_back("off");
  for (auto& level : found->second.levels) choices.push_back(level);
  return choices;
}

// The service as a request goes to it: its reasoning level only with a turn of Ask or Agent, and only one its model offers. With
// none chosen, a built-in model reasons in Agent mode at the level its catalogue entry gives (reasoningDefault).
Provider AssistantPanel::asSent(const Provider& provider, bool turn) const {
  Provider sent = provider;
  std::vector<std::string> choices = turn ? reasoningChoices(provider) : std::vector<std::string>();
  if (std::find(choices.begin(), choices.end(), sent.reasoning) == choices.end()) sent.reasoning.clear();
  if (turn && sent.reasoning.empty() && provider.builtin) sent.reasoning = reasoningDefault(provider);
  return sent;
}

// What no level chosen means for this model now: for a built-in model in Agent mode, its catalogue's "agent_reasoning" (where
// reasoning was measured to help it as an agent); otherwise "" (a built-in model does not reason, a service does as it sets).
std::string AssistantPanel::reasoningDefault(const Provider& provider) const {
  if (!provider.builtin || !agentMode()) return "";
  const CatalogModel* model = catalogModel(provider.model);
  return model ? model->agentReasoning : "";
}

const char* AssistantPanel::reasoningLabel(const std::string& level, bool builtin) {
  if (level == "low") return T("Reasoning: low");
  if (level == "medium") return T("Reasoning: medium");
  if (level == "high") return T("Reasoning: high");
  if (level == "off" || builtin) return T("Reasoning: off");
  return T("Reasoning: default");
}

// Under the mode, when the model can reason and the mode is not Guided: how much it reasons before it answers. Saved with the
// service. A built-in model does not reason unless asked (measured with the 4B, it was not right more often and took three to
// four times as long), except in Agent mode when its catalogue entry gives a level (the 9B: more changes right at "low").
void AssistantPanel::reasoningSwitch(float width, Provider& provider) {
  std::vector<std::string> choices = reasoningChoices(provider);
  std::string byDefault = reasoningDefault(provider);
  std::string current = std::find(choices.begin(), choices.end(), provider.reasoning) != choices.end() ? provider.reasoning
                        : !byDefault.empty()                                                           ? byDefault
                                                                                                       : choices.front();
  bool busy = busyWithModel() || pendingEditActive_ || !pendingRun_.empty() || waitingBuild_;
  auto tip = [&](const std::string& level) -> const char* {
    if (level.empty()) return T("Default: the model reasons as its service sets it.");
    if (level == "off") return provider.builtin && byDefault.empty() ? T("Off: the model answers at once. For the built-in models this is usually best: measured with Qwen3 4B, reasoning took three to four times as long and was not right more often.")
                                                                     : T("Off: the model answers at once, without reasoning first.");
    if (level == byDefault) return T("The default for this model in Agent mode: measured, it got more changes right reasoning this much first, though each answer takes longer.");
    return provider.builtin ? T("How much the model reasons before it answers, within a part of its window. It may help a hard question; the answer takes longer.")
                            : T("How much the model reasons before it answers. It may help a hard question; the answer takes longer, and the service charges the reasoning as part of the answer.");
  };
  ImGui::BeginDisabled(busy);
  ImGui::SetNextItemWidth(width);
  if (ImGui::BeginCombo("##reasoning", reasoningLabel(current, provider.builtin))) {
    for (auto& level : choices) {
      if (ImGui::Selectable(reasoningLabel(level, provider.builtin), level == current) && level != current) provider.reasoning = level, changed_ = true;
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip(level));
    }
    ImGui::EndCombo();
  }
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tip(current));
}

void AssistantPanel::drawContextChips(const PanelContext& context) {
  ContextSources sources;
  sources.fileRelative = context.fileRelative;
  sources.hasSelection = !context.selection.empty();
  sources.selectionFirst = context.selectionFirst, sources.selectionLast = context.selectionLast;
  sources.hasErrors = !context.errors.empty();
  sources.errorsKey = std::to_string(std::hash<std::string>()(context.errors));
  contextSet_.sync(sources);
  auto chips = contextSet_.chips(T("Build errors"));
  chipsTopY_ = ImGui::GetCursorScreenPos().y;  // the @ list goes above this row
  // as tall as its chips: one row usually, more when they wrap or a note shows. A group, not a child window:
  // it takes exactly the room its items use, so the input always starts below it, at any display scale.
  ImGui::BeginGroup();
  {
    float available = ImGui::GetContentRegionAvail().x, used = 0, gap = ImGui::GetStyle().ItemSpacing.x;
    int removeIndex = -1;
    ImVec4 accent = theme::colv(theme::Role::UiAccent), warning = theme::colv(theme::Role::MsgWarning);
    for (size_t i = 0; i < chips.size(); i++) {
      const ContextChip& chip = chips[i];
      std::string label = ellipsizeText(chip.label, theme::em(180));
      float width = ImGui::GetStyle().FramePadding.x * 3.5f + ImGui::CalcTextSize(label.c_str()).x + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::GetFrameHeight() * 0.4f;
      if (i > 0 && used + width + gap < available) ImGui::SameLine(), used += gap;
      else if (i > 0) used = 0;
      std::string tooltip = chip.kind == ContextChip::Errors ? std::string(T("The errors of the last build")) : chip.kind == ContextChip::Selection ? F("The selected lines of {0}", {chip.path}) : chip.path;
      if (drawChip(("c" + std::to_string(i)).c_str(), label, chip.kind == ContextChip::Errors ? warning : accent, tooltip)) removeIndex = (int)i;
      used += width;
    }
    if (chips.empty() || !contextSet_.addedCount()) {
      if (!chips.empty()) ImGui::SameLine();
      ImGui::PushStyleColor(ImGuiCol_Text, theme::colv(theme::Role::UiTextDim));
      ImGui::TextUnformatted(T("@ adds a file or a folder"));
      ImGui::PopStyleColor();
    }
    if (!mentionNote_.empty() && ImGui::GetTime() - mentionNoteAt_ < 6.0) {
      ImGui::PushStyleColor(ImGuiCol_Text, theme::colv(theme::Role::MsgWarning));
      ImGui::TextUnformatted(mentionNote_.c_str());
      ImGui::PopStyleColor();
    }
    if (removeIndex >= 0) contextSet_.remove((size_t)removeIndex);
  }
  ImGui::EndGroup();
  chipsRowHeight_ = ImGui::GetItemRectSize().y;
}

// Looks at what is being typed: an "@" at the start of a word, up to the cursor, opens the list.
void AssistantPanel::updateMention(const PanelContext& context) {
  mentionStart_ = -1;
  int cursor = std::min(inputState_.cursor, (int)input_.size());
  int at = cursor - 1;
  while (at >= 0 && input_[at] != '@' && !std::isspace((unsigned char)input_[at])) at--;
  if (at < 0 || input_[at] != '@' || (at > 0 && !std::isspace((unsigned char)input_[at - 1])) || at == mentionDismissed_) return;
  if (context.projectDir.empty()) return;
  mentionStart_ = at;
  mentionQuery_ = input_.substr((size_t)at + 1, (size_t)(cursor - at - 1));
  std::string key = context.projectDir + "|" + mentionQuery_;
  if (key != mentionListFor_) {
    mentionEntries_ = listProjectEntries(context.projectDir, mentionQuery_, 8);
    mentionListFor_ = key;
    mentionIndex_ = 0;
  }
}

void AssistantPanel::pickMention(const PanelContext& context, const std::string& entry) {
  if (!entry.empty() && entry.back() == '/') {  // a folder: its files, up to a limit
    constexpr size_t kMaxFolderFiles = 8;
    size_t total = 0;
    auto files = filesInFolder(context.projectDir, entry, kMaxFolderFiles, &total);
    contextSet_.addFiles(files);
    if (total > files.size()) mentionNote_ = F("{0} has {1} files: the first {2} were added", {entry, std::to_string(total), std::to_string(files.size())}), mentionNoteAt_ = ImGui::GetTime();
    else if (files.empty()) mentionNote_ = F("{0} has no text files", {entry}), mentionNoteAt_ = ImGui::GetTime();
  } else {
    contextSet_.addFiles({entry});
  }
  inputState_.deleteStart = mentionStart_;
  inputState_.deleteLength = 1 + (int)mentionQuery_.size();
  mentionStart_ = -1, mentionListFor_.clear();
  focusInput_ = true;
}

// The list sits above the input, inside the panel (a window of its own would end up behind the panel
// whenever the panel is brought to the front).
void AssistantPanel::drawMention(const PanelContext& context, float inputX, float inputY, float width) {
  if (mentionStart_ < 0) return;
  float row = ImGui::GetTextLineHeightWithSpacing();
  float height = std::max(1, (int)mentionEntries_.size()) * row + ImGui::GetStyle().WindowPadding.y * 2;
  (void)inputY;
  ImGui::SetCursorScreenPos(ImVec2(inputX, chipsTopY_ - height - 2));
  ImVec4 listBackground = ImGui::GetStyleColorVec4(ImGuiCol_PopupBg);
  listBackground.w = 1.0f;  // nothing shows through it
  ImGui::PushStyleColor(ImGuiCol_ChildBg, listBackground);
  if (ImGui::BeginChild("##mention", ImVec2(std::min(width, theme::em(420)), height), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoNav)) {
    if (mentionEntries_.empty()) ImGui::TextDisabled("%s", T("No file or folder matches"));
    std::string chosenEntry;
    for (int i = 0; i < (int)mentionEntries_.size(); i++) {
      bool folder = mentionEntries_[i].back() == '/';
      if (folder) ImGui::PushStyleColor(ImGuiCol_Text, theme::colv(theme::Role::UiAccent));
      if (ImGui::Selectable(mentionEntries_[i].c_str(), i == mentionIndex_)) chosenEntry = mentionEntries_[i];
      if (folder) ImGui::PopStyleColor();
      ImGuiIO& io = ImGui::GetIO();
      if (ImGui::IsItemHovered() && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0)) mentionIndex_ = i;
    }
    if (!chosenEntry.empty()) pickMention(context, chosenEntry);
  }
  ImGui::EndChild();
  ImGui::PopStyleColor();
}

// ---- searching the project by meaning ------------------------------------------------------

const CatalogModel* AssistantPanel::embedModel() {
  if (!embedCatalogLoaded_) {
    embedCatalog_ = loadEmbeddingCatalog(dataDir() + "/assistant/models.json");
    embedCatalogLoaded_ = true;
  }
  for (auto& model : embedCatalog_)
    if (model.id == settings_.embeddingModel) return &model;
  return embedCatalog_.empty() ? nullptr : &embedCatalog_.front();
}

namespace {
// The vectors are derived data: they live in the application's data folder, beside the chats, not in the project.
std::string embeddingCachePath(const std::string& projectDir, const std::string& modelId) {
  return (std::filesystem::path(configDir()) / "index" / ChatStore::folderKey(projectDir) / (modelId + ".vec")).string();
}
}  // namespace

// Every frame while the panel is open: starts the embedding helper when the option is on and the
// model is there, embeds the chunks that have no vector (the cache first), and keeps the cache.
void AssistantPanel::updateEmbeddings(const PanelContext& context) {
  const CatalogModel* model = embedModel();
  bool wanted = settings_.smartSearch && model && isInstalled(*model) && !context.projectDir.empty() && embedEngine_.available();
  if (!wanted) {
    if (embedEngine_.state() != Engine::State::Stopped) embedEngine_.stop(), embedWorker_.cancel();
    return;
  }
  if (embedEngine_.state() == Engine::State::Stopped) {
    const std::string batch = std::to_string(kEmbeddingContext);
    embedEngine_.start(modelPath(*model), kEmbeddingContext, {"--embedding", "--pooling", model->pooling.empty() ? "mean" : model->pooling, "-b", batch, "-ub", batch});
    return;
  }
  if (embedEngine_.state() != Engine::State::Ready) return;
  index_.useEmbeddings(model->id);
  double now = ImGui::GetTime();
  if (now - embedLastTick_ > 3.0 && !embedWorker_.running()) {  // the files may have changed
    embedLastTick_ = now;
    index_.update(context.projectDir);
    std::string cacheId = context.projectDir + "|" + model->id;
    if (embedCacheFor_ != cacheId) {
      embedCache_.load(embeddingCachePath(context.projectDir, model->id));
      embedCacheFor_ = cacheId;
    }
    std::vector<EmbeddingWorker::Job> jobs;
    for (auto& item : index_.missing()) {
      if (const std::vector<float>* cached = embedCache_.find(item.first)) index_.setVector(item.first, *cached);
      else jobs.push_back({item.first, item.second});
    }
    if (!jobs.empty()) {
      embedWorker_.start(embedEngine_.baseUrl(), model->documentPrefix, std::move(jobs));
      embedWasRunning_ = true;
    }
  }
  for (auto& done : embedWorker_.poll()) {
    index_.setVector(done.key, done.vector);
    embedCache_.put(done.key, done.vector);
  }
  if (embedWasRunning_ && !embedWorker_.running()) {  // finished (or stopped by an error): keep what was done
    embedWasRunning_ = false;
    for (auto& done : embedWorker_.poll()) {
      index_.setVector(done.key, done.vector);
      embedCache_.put(done.key, done.vector);
    }
    embedNote_ = embedWorker_.error();
    embedCache_.keepOnly(index_.keysInUse());  // what no chunk uses any more is dropped
    embedCache_.save(embeddingCachePath(context.projectDir, model->id));
  }
}

// The question as a vector, or empty when meaning-based search is not ready.
std::vector<float> AssistantPanel::queryVector(const std::string& text) {
  const CatalogModel* model = embedModel();
  if (!model || embedEngine_.state() != Engine::State::Ready || index_.embedded() == 0) return {};
  std::vector<std::vector<float>> vectors;
  std::string error;
  std::atomic<bool> never{false};
  if (!requestEmbeddings(embedEngine_.baseUrl(), {model->queryPrefix + utf8Cut(text, kEmbeddingTextBytes - std::min(model->queryPrefix.size(), kEmbeddingTextBytes / 2))}, &vectors, &error, never, 5) || vectors.empty()) return {};
  return vectors[0];
}

// The offer to download the embedding model, and how the indexing is going.
void AssistantPanel::embedCard() {
  const CatalogModel* model = embedModel();
  if (!settings_.smartSearch || !model) return;
  using DState = Download::State;
  if (!isInstalled(*model)) {
    if (embedDownload_.state() == DState::Running || embedDownload_.state() == DState::Verifying) {
      ImGui::TextUnformatted(F("Downloading {0}...", {model->name}).c_str());
      std::string percent = std::to_string((int)(embedDownload_.progress() * 100)) + " %";
      theme::progressBar((float)embedDownload_.progress(), ImVec2(-theme::em(90), 0), percent.c_str());
      ImGui::SameLine();
      if (embedDownload_.state() == DState::Running && theme::dialogButton(T("Cancel"), ImVec2(theme::em(80), 0))) embedDownload_.cancel();
      return;
    }
    ImGui::TextWrapped("%s", F("Searching the project by meaning needs {0} ({1}), which runs on this computer. {2}", {model->name, formatBytes(model->bytes), model->note}).c_str());
    if (embedDownload_.state() == DState::Failed) ImGui::TextColored(theme::colv(theme::Role::MsgError), "%s", embedDownload_.error().c_str());
    ImGui::BeginDisabled(!embedDownload_.available());
    if (theme::primaryButton(F("Download ({0})", {formatBytes(model->bytes)}).c_str())) embedDownload_.start(*model);
    ImGui::EndDisabled();
    ImGui::Separator();
    return;
  }
  if (embedEngine_.state() == Engine::State::Failed) ImGui::TextColored(theme::colv(theme::Role::MsgError), "%s", embedEngine_.error().c_str());
  else if (embedEngine_.state() == Engine::State::Starting) ImGui::TextDisabled("%s", T("Starting the search model..."));
  else if (embedWorker_.running()) ImGui::TextDisabled("%s", F("Indexing the project by meaning: {0} of {1} parts", {std::to_string(embedWorker_.finished()), std::to_string(embedWorker_.total())}).c_str());
  else if (!embedNote_.empty()) ImGui::TextColored(theme::colv(theme::Role::MsgWarning), "%s", embedNote_.c_str());
}

void AssistantPanel::saveChat(const PanelContext& context) {
  if (context.projectDir.empty() || chat_.messages.empty()) return;
  try {
    if (const Provider* active = settings_.provider()) chat_.provider = active->name, chat_.model = active->model;  // what it talks to now
    chatStore(context.projectDir).save(chat_);
    saveOpenTabs();
  } catch (const std::exception&) {  // a chat that cannot be saved must never end the program
  }
}

bool AssistantPanel::overBudget(const Provider& provider) {
  bool remote = !provider.builtin && !provider.isLocal();
  if (!remote || settings_.budgetTokens <= 0 || spentTokens_ < settings_.budgetTokens) return false;
  error_ = F("The token budget for remote models ({0}) is used up. Raise it in the Assistant settings to go on.", {std::to_string(settings_.budgetTokens)});
  return true;
}

// The first message of a chat starts with a short question to the model for the tab's title, the language and the request in
// English (the reference and the index are English); the question itself is sent when that comes back, a second or two later.
void AssistantPanel::send(const PanelContext& context, const std::string& question) {
  Provider* provider = settings_.provider();
  if (!provider || question.empty()) return;
  if (overBudget(*provider)) return;
  if (chat_.id.empty()) chat_.id = ChatStore::newId();
  if (chat_.title.empty()) chat_.title = oneLine(question, 48);  // until the model gives a better one
  chat_.provider = provider->name, chat_.model = provider->model;
  bool first = chat_.messages.empty();
  chat_.messages.push_back({"user", question, {}, "", ""});  // shown at once, in its bubble
  streaming_.clear(), error_.clear(), notice_.clear();
  answerCut_ = false, answerRepeated_ = false;
  scrollDown_ = true;
  // the prose goes to be translated and the code and names stay out of it, unless it is English already
  auto isMnemonic = [&](const std::string& word) { return context.kb && context.kb->instruction(word) != nullptr; };
  MaskedText masked = maskCode(question, isMnemonic);
  // A large remote model understands the user's language: translating would cost two more requests of a paid service for nothing.
  bool translate = settings_.workInEnglish && smallModel() && masked.hasProse() && !looksEnglish(masked.text);
  translateThisTurn_ = false;
  if (first || translate) {
    questionMask_ = masked;
    firstPassQuestion_ = question;
    firstPassNeedsEnglish_ = translate;
    firstPassPending_ = true;
    waitingText_ = T("Understanding your request");
    requestStartedAt_ = ImGui::GetTime();
    firstPass_.start(asSent(*provider, false), masked.text, first, translate);
    return;
  }
  dispatch(context, question, "");
}

bool AssistantPanel::guidedOffered() const { return settings_.agent && settings_.guided && !settings_.providers.empty(); }

// The guided procedure for a small model: its questions go out one at a time, each with the shape of its answer, and nothing of
// them is shown but what stage it is in; the result is a change for the user to review, or the reason there is none.
bool AssistantPanel::startGuided(const PanelContext& context, const std::string& request) {
  GuidedInput input;
  input.request = request;
  input.projectDir = context.projectDir;
  input.file = context.fileRelative;
  input.fileText = context.fileText;
  input.kb = context.kb;
  input.batariBasic = context.grounding.batariBasic;
  std::string ignored;
  if (!context.projectDir.empty()) readProjectFile(context.projectDir, "VCSIDE.md", &input.notes, &ignored, 8192);
  input.inProject = [this](const std::string& word) { return index_.knows(word); };
  input.assemble = context.assembleWith;
  auto guided = std::make_unique<Guided>();
  GuidedStep step;
  std::string why;
  if (context.projectDir.empty() || !guided->start(input, &step, &why)) return false;  // not a case for it: answered as a question
  guided_ = std::move(guided);
  askGuided(step);
  return true;
}

void AssistantPanel::askGuided(const GuidedStep& step) {
  Provider* provider = settings_.provider();
  if (!provider) {
    guided_.reset();
    return;
  }
  std::vector<Message> messages = {{"system", step.system}, {"user", step.prompt}};
  lastRequest_ = withResponseSchema(chatRequestBody(*provider, messages), step.schema);
  streaming_.clear();
  streamingReference_.clear();
  waitingText_ = T(step.label.c_str());
  requestStartedAt_ = ImGui::GetTime();
  request_.setSchema(step.schema);
  request_.setTemperature(step.temperature);
  request_.start(asSent(*provider, false), messages);  // the guided steps are asked without reasoning
  scrollDown_ = true;
}

void AssistantPanel::guidedAnswer(const PanelContext& context, const std::string& answer, const std::string& note) {
  if (!guided_) return;
  if (note == "stopped" || !error_.empty() || answer.empty()) {
    guided_.reset();
    return;
  }
  GuidedStep next;
  EditProposal proposal;
  std::string message;
  Guided::Outcome outcome = guided_->answer(answer, &next, &proposal, &message);
  if (outcome == Guided::Outcome::Ask) {
    askGuided(next);
    return;
  }
  ChatMessage said;
  said.role = "assistant";
  said.reference = guided_->recipes();  // the recipes it was built from, as links to their cards
  if (outcome == Guided::Outcome::Proposal) {
    said.content = F("With the guided procedure, in the routine `{0}` of {1}:", {guided_->routine(), proposal.relative}) + "\n\n" + message;
    pendingEdit_ = proposal;
    pendingEditActive_ = true, pendingEditFromChat_ = true;
  } else {
    said.content = F("The guided procedure could not make this change: {0}", {message}) + "\n\n" +
                   T("It can explain how to do it if you ask it as a question, or Agent mode can try it (better with a model larger than 14B).");
  }
  bool offer = outcome == Guided::Outcome::Failed || guided_->outsideRecipes();
  guided_.reset();
  chat_.messages.push_back(said);
  saveChat(context);
  if (offer) offerRemote(context);
  scrollDown_ = true;
}

int AssistantPanel::offeredRemote() const {
  for (size_t index = 0; index < settings_.providers.size(); index++) {
    const Provider& provider = settings_.providers[index];
    if (!provider.builtin && !provider.isLocal() && !provider.model.empty() && !keyOf(provider).empty()) return (int)index;
  }
  return -1;
}

// What the offered run would cost, roughly: an Agent-mode run of a large model takes about six requests (read, search, change,
// build, answer), and each one sends the conversation so far again. The first request is the system prompt, the tool
// definitions, the reference entries, the part of the file that goes and the question; every later one adds a call and its
// result (about 950 tokens), and each answer is about 200. Not measured on a remote service: an estimate, rounded up.
static long long remoteRunTokens(long long firstRequest) {
  const long long requests = 6, perStep = 950, answer = 200;
  long long total = requests * firstRequest + perStep * requests * (requests - 1) / 2 + requests * answer;
  return (total + 4999) / 5000 * 5000;
}

void AssistantPanel::offerRemote(const PanelContext& context) {
  remoteOffer_ = RemoteOffer();
  if (remoteRunFrom_ >= 0) return;  // already a run with a remote service
  int index = offeredRemote();
  if (index < 0) return;
  for (auto it = chat_.messages.rbegin(); it != chat_.messages.rend(); ++it)
    if (it->role == "user" && it->kind.empty()) {
      remoteOffer_.question = it->content;
      break;
    }
  if (remoteOffer_.question.empty()) return;
  const Provider& remote = settings_.providers[index];
  // the first request as Agent mode would send it to that service
  AgentSetup setup = agentSetup(remoteOffer_.question, context.fileRelative);
  setup.small = false, setup.native = settings_.nativeTools;
  std::ifstream file(dataDir() + "/assistant/system.txt");
  std::stringstream systemText;
  if (file) systemText << file.rdbuf();
  std::string system = assistantSystemPrompt(systemText.str(), true, setup, exampleFile_, false);
  std::string tools = settings_.nativeTools ? nativeTools(toolNames(settings_.toolProfile, 2, creativeTools_), remote.dialect == "anthropic", false).dump() : std::string();
  size_t fileChars = limitedByRequests(remote) ? context.fileText.size() : std::min<size_t>(context.fileText.size(), 2400);
  long long first = promptTokens(system) + promptTokens(tools) + promptTokens(context.fileText.substr(0, fileChars) + remoteOffer_.question) + 700;  // + the reference entries
  remoteOffer_.provider = index;
  remoteOffer_.tokens = remoteRunTokens(first);
}

void AssistantPanel::drawRemoteOffer() {
  if (remoteOffer_.provider < 0 || remoteOffer_.provider >= (int)settings_.providers.size()) return;
  if (busyWithModel() || remoteRunFrom_ >= 0) return;
  const Provider& remote = settings_.providers[remoteOffer_.provider];
  auto thousands = [](long long value) {  // 45000 -> "45,000"
    std::string digits = std::to_string(value), grouped;
    for (size_t k = 0; k < digits.size(); k++) grouped += (k && (digits.size() - k) % 3 == 0 ? "," : "") + std::string(1, digits[k]);
    return grouped;
  };
  ImGui::Separator();
  ImGui::PushTextWrapPos(0);
  ImGui::TextUnformatted(F("This is outside the local model's recipes. Try with {0}: it uses your account there, about {1} tokens.", {remote.name, thousands(remoteOffer_.tokens)}).c_str());
  ImGui::PushStyleColor(ImGuiCol_Text, theme::colv(theme::Role::UiTextDim));
  ImGui::TextUnformatted(F("Your request, the file and parts of the project go to {0}, in Agent mode with the model {1}. Then the chat goes back to the model it had.", {remote.baseUrl, remote.model}).c_str());
  ImGui::PopStyleColor();
  ImGui::PopTextWrapPos();
  ImGui::BeginDisabled(pendingEditActive_ || !pendingRun_.empty() || waitingBuild_);
  if (theme::primaryButton(F("Try with {0}", {remote.name}).c_str())) {
    remoteRunFrom_ = settings_.active;
    remoteRunStarted_ = false;
    guidedBeforeRemote_ = settings_.guided;
    settings_.active = remoteOffer_.provider, settings_.guided = false;  // the offer says Agent mode
    remoteConfirmed_.insert(remote.baseUrl);  // the button is the consent: what goes and where was said above
    pendingQuestion_ = remoteOffer_.question;
    remoteOffer_ = RemoteOffer();
    scrollDown_ = true;
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (theme::dialogButton(T("No, thanks"))) remoteOffer_ = RemoteOffer();
  ImGui::Separator();
}

void AssistantPanel::endRemoteRun(const PanelContext* context) {
  if (remoteRunFrom_ < 0) return;
  if (remoteRunFrom_ < (int)settings_.providers.size()) {
    settings_.active = remoteRunFrom_, settings_.guided = guidedBeforeRemote_;
    modelKey_ = providerKey();  // back to the mode the user had, not the one its size suggests
    changed_ = true;  // so that the settings saved meanwhile do not keep the remote service as the one chosen
    // the chat is the local model's again: opened later, it selects that one
    chat_.provider = settings_.providers[remoteRunFrom_].name, chat_.model = settings_.providers[remoteRunFrom_].model;
    if (context) saveChat(*context);
  }
  remoteRunFrom_ = -1, remoteRunStarted_ = false;
}

void AssistantPanel::dispatch(const PanelContext& context, const std::string& question, const std::string& english) {
  Provider* provider = settings_.provider();
  if (!provider) return;
  Attachments attachments;
  attachments.projectInfo = context.projectInfo;
  {  // VCSIDE.md at the top of the project: written by its author for the assistant
    std::string notes, ignored;
    if (!context.projectDir.empty() && readProjectFile(context.projectDir, "VCSIDE.md", &notes, &ignored, 8192)) attachments.projectNotes = notes;
  }
  std::string modelQuestion = english.empty() ? question : english;
  if (guidedOffered() && asksForChange(modelQuestion) && startGuided(context, modelQuestion)) return;  // a small model: VCSIDE leads
  auto chips = contextSet_.chips(T("Build errors"));
  std::string skipFile;  // the open file is attached whole: its chunks are not offered again as excerpts
  for (auto& chip : chips)
    if (chip.kind == ContextChip::File) skipFile = chip.path;
  // The whole project, not only what is open: the files that match the question go along as excerpts
  // (searched in an index of the project's files), and a map of the files and their names.
  int excerptCount = 0;
  std::string searchText = question + " " + english + " " + oneLine(context.selection, 400) + " " + oneLine(context.errors, 400);
  if (!context.projectDir.empty()) {
    index_.update(context.projectDir);
    std::vector<float> meaning = queryVector(searchText);  // empty when search by meaning is off or not ready
    const CatalogModel* searchModel = embedModel();
    attachments.excerpts = formatExcerpts(index_.search(searchText, 4, skipFile, meaning.empty() ? nullptr : &meaning, searchModel ? searchModel->minSimilarity : 0.45), !attachments.projectNotes.empty(), &excerptCount);
    attachments.projectMap = index_.map(searchText, 900);
  }
  // The reference entries come from what the question asks and from the selection and the errors; the names in a whole
  // attached file (STA, LDA, VSYNC...) are in every file and would crowd out what was asked.
  std::string codeText = attachments.selection + "\n" + attachments.errors;
  std::vector<GroundedEntry> entries;
  if (context.kb) entries = groundText(*context.kb, english.empty() ? question : question + " " + english, codeText, context.grounding);
  attachments.grounding = groundingBlock(entries);  // for the sizes below; what is sent leaves out the entries the model already has
  streamingReference_.clear();
  for (auto& entry : entries) streamingReference_.push_back(entry.id);
  // What the chips come to must leave room for the answer: the window minus the system prompt, the reference entries, the
  // excerpts and map, the question, the history (at most a quarter of it) and the reserve for the answer itself.
  int window = provider->contextTokens, reserve = replyRoom(asSent(*provider, !guidedOffered()));
  int historyTokens = 0;
  for (size_t k = 0; k + 1 < chat_.messages.size(); k++) historyTokens += estimateTokens(chat_.messages[k].english.empty() ? chat_.messages[k].content : chat_.messages[k].english);
  historyTokens = std::min(historyTokens, window / 4);
  // Code and hex take more tokens than prose (about 2.8 characters each, not 3.5): the estimates are raised by a quarter.
  creativeTools_ = creativeTools_ || wantsCreativeTools(question, context.fileRelative);  // once on, it stays for the chat
  exampleFile_ = context.fileRelative.empty() ? "game.asm" : context.fileRelative;  // the example of the prompt names a file the model really has
  int fixedTokens = (estimateTokens(systemPrompt()) + estimateTokens(attachments.projectInfo + attachments.projectNotes.substr(0, 4000) + attachments.projectMap + attachments.excerpts + attachments.grounding + modelQuestion)) * 5 / 4 + historyTokens;
  size_t chipChars = (size_t)std::clamp((window - reserve - fixedTokens) * 14 / 5, 1200, window * 2);
  // In Agent mode the open file goes as the part around the cursor: the agent reads the rest with its tools when it needs it, and
  // the whole file would travel again with every step. A service limited in requests, not tokens, gets it whole (if it fits):
  // reading it in pieces would cost a request each.
  size_t openFileChars = agentMode() && !limitedByRequests(*provider) ? 2400 : (size_t)-1;
  GatheredContext gathered = gatherContext(chips, {context.fileText, context.selection, context.errors, context.cursorLine}, context.projectDir, chipChars, openFileChars);
  attachments.selection = gathered.selection, attachments.selectionLabel = gathered.selectionLabel;
  attachments.errors = gathered.errors;
  attachments.fileName = gathered.fileName, attachments.fileText = gathered.fileText;
  attachments.extraFiles = gathered.extraFiles;
  // What the model already has from the earlier messages of this chat is not sent again, and the history starts where it did
  // for the message before while it fits: the request then starts like the last one (prompt.h, "a chat only grows"). When the
  // history has to start later, what was only in the part that went is sent again, so the turn is built once more.
  chat_.messages.back().english = english;
  std::vector<ChatMessage> history(chat_.messages.begin(), chat_.messages.end() - 1);  // the question itself is `turn`
  std::string systemText = systemPrompt(), fileNow = gathered.fileText.empty() ? std::string() : sanitizeUtf8(context.fileText);
  int fileLines = (int)std::count(fileNow.begin(), fileNow.end(), '\n') + (fileNow.empty() || fileNow.back() == '\n' ? 0 : 1);
  HistoryStart start = chat_.start;
  int givenFirst = 0, givenLast = 0;  // the lines of the open file the model keeps from an earlier message, when they are not sent again
  std::string turn = fitTurn(history, &start, window - reserve - promptTokens(systemText), [&](const std::string& before) {
    Attachments now = attachments;
    now.grounding = groundingBlock(entries, before);
    if (!gathered.fileText.empty()) now.fileText = filePartToSend(before, gathered.fileName, fileNow, context.cursorLine, gathered.fileText, &givenFirst, &givenLast);
    return userTurn(modelQuestion, now, before);
  });
  chat_.start = start;
  chat_.messages.back().sent = turn == modelQuestion ? std::string() : turn;
  std::vector<Message> messages = listMessages(systemText, history, start, turn);
  // What went along, and what did not go whole and why (the window of the model is what limits it).
  if (givenFirst > 0) {  // the open file: the lines the model has are the ones of the earlier message
    auto note = std::find_if(gathered.notes.begin(), gathered.notes.end(), [&](const ContextCut& cut) { return cut.label == gathered.fileName; });
    bool whole = givenFirst == 1 && givenLast >= fileLines;
    if (note != gathered.notes.end() && whole) gathered.notes.erase(note);
    else if (!whole) {
      if (note == gathered.notes.end()) gathered.notes.push_back({}), note = gathered.notes.end() - 1, note->label = gathered.fileName;
      note->firstLine = givenFirst, note->lastLine = givenLast, note->totalLines = fileLines, note->reason.clear();
    }
  }
  std::string attachedNote = gathered.summary;
  if (!gathered.notes.empty()) {
    auto number = [](int value) {  // 1830 -> "1,830"
      std::string digits = std::to_string(value), grouped;
      for (size_t k = 0; k < digits.size(); k++) grouped += (k && (digits.size() - k) % 3 == 0 ? "," : "") + std::string(1, digits[k]);
      return grouped;
    };
    std::string cuts;
    for (auto& cut : gathered.notes) {
      std::string part;
      if (!cut.reason.empty()) part = cut.label + ": " + cut.reason;
      else if (cut.firstLine <= 1) part = F("{0}: the first {1} of {2} lines", {cut.label, number(cut.lastLine), number(cut.totalLines)});
      else part = F("{0}: lines {1} to {2} of {3}, around the cursor", {cut.label, number(cut.firstLine), number(cut.lastLine), number(cut.totalLines)});
      cuts += (cuts.empty() ? "" : "; ") + part;
    }
    // the open file alone, with room for more of it: what cut it is the most a question takes of a file (kAttachedFileChars)
    bool fileCapped = chipChars > kAttachedFileChars && gathered.notes.size() == 1 && gathered.notes[0].label == gathered.fileName && gathered.notes[0].reason.empty();
    std::string why = agentMode() ? std::string(T("the assistant reads the rest with its tools"))
                      : fileCapped ? F("at most {0} characters of a file go with a question", {number((int)kAttachedFileChars)})
                                   : F("the model's window is {0}K tokens, and the answer needs room", {std::to_string(window / 1024)});
    attachedNote += (attachedNote.empty() ? "" : " ") + std::string("(") + cuts + " - " + why + ")";
  }
  chat_.messages.back().attached = attachedNote;
  agent_.begin(agentSetup(modelQuestion, context.fileRelative));
  queuedCalls_.clear(), pendingEditActive_ = false, pendingEditFromChat_ = false, pendingRun_.clear(), waitingBuild_ = false;
  lastRequest_ = chatRequestBody(*provider, messages);
  {
    int files = (attachments.fileText.empty() ? 0 : 1) + (int)attachments.extraFiles.size();
    waitingText_ = files > 0 && excerptCount > 0 ? F("Reading your question, {0} file(s) and {1} part(s) of the project", {std::to_string(files), std::to_string(excerptCount)})
                   : files > 0                   ? F("Reading your question and {0} file(s)", {std::to_string(files)})
                   : excerptCount > 0            ? F("Reading your question and {0} part(s) of the project", {std::to_string(excerptCount)})
                                                 : std::string(T("Reading your question"));
    requestStartedAt_ = ImGui::GetTime();
  }
  nativeCallSeen_ = false;
  nlohmann::json tools = nativeToolList(*provider);
  lastRequest_ = chatRequestBody(*provider, messages, tools.empty() ? nullptr : &tools);
  request_.start(asSent(*provider, !guidedOffered()), messages, tools.empty() ? nullptr : &tools);
  scrollDown_ = true;
}

// The note after an answer stopped in a loop: for the model too, so it is not translated.
static const char* kRepeatedNote = "stopped: it kept repeating the same text";

void AssistantPanel::finishAnswer(const PanelContext& context, const std::string& note) {
  const bool repeated = note == kRepeatedNote;
  answerRepeated_ = false;
  if (guided_) {  // an answer to one of the guided procedure's questions: not shown, it moves the procedure on
    std::string answer = streaming_;
    streaming_.clear();
    spentTokens_ += lastUsageSpent_;
    lastUsageSpent_ = 0;
    guidedAnswer(context, answer, note);
    return;
  }
  if (!streaming_.empty() && context.kb && !context.grounding.batariBasic) streaming_ = indentAsmCodeBlocks(streaming_, *context.kb);
  if (!streaming_.empty() || repeated) {
    ChatMessage answer{"assistant", streaming_ + (note.empty() ? "" : "\n\n[" + note + "]"), streamingReference_, ""};
    if (context.kb) {  // names in its code that exist nowhere: said after the answer, not corrected
      auto unknown = unknownNames(streaming_, *context.kb, [this](const std::string& word) { return index_.knows(word); }, 6, context.grounding.batariBasic);
      for (size_t k = 0; k < unknown.size(); k++) answer.warnings += (k ? ", " : "") + unknown[k];
    }
    chat_.messages.push_back(answer);
  }
  spentTokens_ += lastUsageSpent_;  // this request's tokens, as the server counted them
  lastUsageSpent_ = 0;
  std::string answer = streaming_;
  streaming_.clear();
  if (agent_.toolsUsedUp() && !chat_.messages.empty() && chat_.messages.back().role == "assistant" && !agent_.callsToRun(answer).empty()) {
    // the last turn has no tools, yet the model wrote a call: what it said before is kept, the call is not shown as if it were the answer
    std::string before = AgentRun::textBeforeCall(answer);
    chat_.messages.back().content = before.empty() ? F("The model asked for another tool, but the tool calls for this message were used up. Ask it to go on, or ask again more precisely.", {}) : before;
    answer = chat_.messages.back().content;
  }
  bool working = agentMode() && !agent_.toolsUsedUp() && note != "stopped" && error_.empty() && (!answer.empty() || repeated) && !chat_.messages.empty() && chat_.messages.back().role == "assistant";
  if (working) {
    std::vector<ToolCall> calls = agent_.callsToRun(answer);
    if (!calls.empty()) {
      chat_.messages.back().kind = "call";
      saveChat(context);
      // every call of the answer runs before the model is asked again
      queuedCalls_.assign(calls.begin() + 1, calls.end());
      handleToolCall(context, calls.front());
      return;
    }
  }
  if (working && chat_.messages.back().kind.empty()) {
    // a loop that was stopped, edit blocks that cannot be used, or a change asked for and not made: the model is sent back to work (agent.cpp)
    std::string reminder = repeated ? agent_.afterRepeating() : agent_.afterAnswer(answer, toolEnv(context), changeChecks(context));
    if (!reminder.empty()) {
      ChatMessage message;
      message.role = "user", message.kind = "result", message.content = reminder;
      chat_.messages.push_back(message);
      saveChat(context);
      continueAgent(context);
      return;
    }
  }
  if (answerCut_) {
    notice_ = F("The answer was cut off because the model's window ({0}K tokens) is full. Ask it to go on, or raise the context size in the settings.", {std::to_string(settings_.provider() ? settings_.provider()->contextTokens / 1024 : 0)});
    answerCut_ = false;
  }
  if (repeated) notice_ = T("The answer was stopped because the model kept repeating the same text. Ask again, perhaps in other words.");
  saveChat(context);
  if (translateThisTurn_ && note != "stopped" && error_.empty() && !answer.empty() && !chat_.messages.empty() && chat_.messages.back().role == "assistant" && chat_.messages.back().kind.empty())
    startTranslation(context);  // the final answer, not a tool call
}

// The model answered in English: its prose goes back into the user's language, its code and names untouched.
void AssistantPanel::startTranslation(const PanelContext& context) {
  Provider* provider = settings_.provider();
  if (!provider || chatLanguage_.empty()) return;
  auto isMnemonic = [&](const std::string& word) { return context.kb && context.kb->instruction(word) != nullptr; };
  answerMask_ = maskCode(chat_.messages.back().content, isMnemonic);
  if (!answerMask_.hasProse()) return;  // only code: nothing to translate
  translatingIndex_ = (int)chat_.messages.size() - 1;
  translating_ = true;
  waitingText_ = F("Translating the answer to {0}", {languageName(chatLanguage_)});
  requestStartedAt_ = ImGui::GetTime();
  int tokens = std::clamp(estimateTokens(answerMask_.text) * 2 + 100, 300, 3500);
  translation_.start(asSent(*provider, false), translationPrompt(languageName(chatLanguage_), "English"), answerMask_.text, tokens, 120);
}

// ---- the agent --------------------------------------------------------------------------
// A tool call in an answer is run (or shown to the user for a decision), its result goes back to the model as the next turn, and
// the model answers again, until it gives a final answer without a call. The rules are agent.cpp's; the limits are in
// docs/design-assistant.md.

ToolEnv AssistantPanel::toolEnv(const PanelContext& context) const {
  ToolEnv env;
  env.projectDir = context.projectDir;
  env.kb = context.kb;
  env.grounding = context.grounding;
  env.projectInfo = context.projectInfo;
  env.buildErrors = context.errors;
  env.spaceReport = context.spaceReport;
  env.symbols = context.symbols;
  env.openFileText = context.readOpenFile;
  env.knows = [self = const_cast<AssistantPanel*>(this)](const std::string& word) { return self->index_.knows(word); };
  if (const Provider* provider = settings_.providers.empty() ? nullptr : &settings_.providers[std::clamp(settings_.active, 0, (int)settings_.providers.size() - 1)])
    sizeToolEnv(&env, provider->contextTokens, limitedByRequests(*provider));
  if (!context.projectDir.empty())
    env.findCode = [self = const_cast<AssistantPanel*>(this), dir = context.projectDir](const std::string& query) {
      self->index_.update(dir);
      std::string out;
      std::vector<float> meaning = self->queryVector(query);
      const CatalogModel* searchModel = self->embedModel();
      for (auto& hit : self->index_.search(query, 4, "", meaning.empty() ? nullptr : &meaning, searchModel ? searchModel->minSimilarity : 0.45)) {
        std::string piece = hit.file + ":" + std::to_string(hit.firstLine) + "-" + std::to_string(hit.lastLine) + "\n" + utf8Cut(hit.text, 1200) + "\n";
        if (out.size() + piece.size() > 4000) break;
        out += piece + "\n";
      }
      return out;
    };
  return env;
}

ChangeChecks AssistantPanel::changeChecks(const PanelContext& context) const {
  ChangeChecks checks;
  checks.kb = context.kb;
  checks.batariBasic = context.grounding.batariBasic;
  checks.inProject = [this](const std::string& word) { return index_.knows(word); };
  checks.assemble = context.assembleWith;
  return checks;
}

void AssistantPanel::addToolResult(const PanelContext& context, const std::string& tool, const std::string& text, bool error) {
  const Provider* provider = settings_.provider();
  size_t cap = provider ? resultCap(provider->contextTokens, limitedByRequests(*provider)) : 6000;
  chat_.messages.push_back(toolResultMessage(tool, text, error, cap));
  saveChat(context);
}

void AssistantPanel::continueAgent(const PanelContext& /*context*/) {  // the history is in chat_; the context is not needed to ask again
  Provider* provider = settings_.provider();
  if (!provider || chat_.messages.empty()) return;
  if (overBudget(*provider)) return;
  std::vector<Message> messages = agentRequestMessages(systemPrompt(), chat_.messages, &chat_.start, provider->contextTokens, replyRoom(asSent(*provider, true)));
  lastRequest_ = chatRequestBody(*provider, messages);
  streaming_.clear();
  waitingText_ = T("Reading the result of the tool");
  requestStartedAt_ = ImGui::GetTime();
  nativeCallSeen_ = false;
  nlohmann::json tools = nativeToolList(*provider);
  lastRequest_ = chatRequestBody(*provider, messages, tools.empty() ? nullptr : &tools);
  request_.start(asSent(*provider, !guidedOffered()), messages, tools.empty() ? nullptr : &tools);
  scrollDown_ = true;
}

void AssistantPanel::handleToolCall(const PanelContext& context, const ToolCall& call) {
  AgentRun::Admission admission = agent_.admit(call, context.projectDir);
  if (admission.kind == AgentRun::Admission::Finish) {
    finishWithSummary(context, admission.text);
    return;
  }
  if (admission.kind == AgentRun::Admission::Reply) {
    addToolResult(context, describeCall(call), admission.text, admission.error);
    nextCallOrContinue(context);
    return;
  }
  Tier tier = Tier::Read;
  toolTier(call.name, &tier);
  if (tier == Tier::Read) {
    ToolResult result = runTool(toolEnv(context), call);
    addToolResult(context, describeCall(call), agent_.readResult(call, result), result.error);
    nextCallOrContinue(context);
    return;
  }
  if (tier == Tier::Propose) {
    ToolResult result = runTool(toolEnv(context), call);
    if (!result.proposed) {
      addToolResult(context, describeCall(call), result.text, true);
      nextCallOrContinue(context);
      return;
    }
    std::string problems = agent_.reviewProposal(result.edit, changeChecks(context));  // what the checks and the assembler say first
    if (!problems.empty()) {
      addToolResult(context, describeCall(call), problems, true);
      nextCallOrContinue(context);
      return;
    }
    pendingEdit_ = result.edit;
    pendingEditActive_ = true;
    if (allowedEdit_.count(pendingEdit_.path) && !pendingEdit_.privileged) decideEdit(context, true, false);  // this file was allowed for the session
    return;
  }
  // run tier: asks first, unless this conversation allowed it (a changed Makefile or project file takes the grant away)
  bool granted = allowedRun_.count(call.name) && !(call.name == "build" && privilegedTouched_);
  if (granted) performRun(context, call.name);
  else pendingRun_ = call.name;
}

// After a tool's result: the next call of the same answer, or, when there is none left, the model is asked again with all the results.
void AssistantPanel::nextCallOrContinue(const PanelContext& context) {
  if (!agent_.toolsUsedUp() && !queuedCalls_.empty()) {
    ToolCall next = queuedCalls_.front();
    queuedCalls_.pop_front();
    handleToolCall(context, next);
    return;
  }
  queuedCalls_.clear();
  continueAgent(context);
}

void AssistantPanel::finishWithSummary(const PanelContext& context, const std::string& why) {
  queuedCalls_.clear();
  addToolResult(context, "tools", agent_.finish(why), false);
  nextCallOrContinue(context);
}

void AssistantPanel::performRun(const PanelContext& context, const std::string& tool) {
  pendingRun_.clear();
  if (tool == "build") {
    if (!context.startBuild) {
      addToolResult(context, tool, "building is not available here", true);
      nextCallOrContinue(context);
      return;
    }
    context.startBuild();
    waitingBuild_ = true, buildSeen_ = false, buildFrames_ = 0;
    return;
  }
  if (context.runEmulator) context.runEmulator();
  addToolResult(context, tool, context.runEmulator ? "The emulator was started (or VCSIDE asked the user to set it up)." : "not available here", !context.runEmulator);
  nextCallOrContinue(context);
}

void AssistantPanel::decideEdit(const PanelContext& context, bool apply, bool allowFile) {
  EditProposal edit = pendingEdit_;
  bool fromChat = pendingEditFromChat_;
  pendingEditActive_ = false, pendingEditFromChat_ = false;
  auto answer = [&](const std::string& forTheModel, const std::string& forTheUser, bool error) {  // a chat block only tells the user
    if (fromChat) notice_ = forTheUser;
    else addToolResult(context, (edit.tool.empty() ? std::string("edit_file") : edit.tool) + " " + edit.relative, forTheModel, error), nextCallOrContinue(context);
  };
  if (!apply) {
    answer(agent_.decided(edit, false), T("Change discarded. Nothing was written."), false);
    return;
  }
  // the file must still be what the change was made against: never write over what changed since
  if (!edit.created) {
    std::string now;
    bool read = (context.readOpenFile && context.readOpenFile(edit.relative, &now)) || readProjectFile(context.projectDir, edit.relative, &now, nullptr);
    if (!read || now != edit.before) {
      answer("the file changed since the edit was shown, so it was not applied; read it again", F("{0} changed after the change was shown, so nothing was written. Ask for it again.", {edit.relative}), true);
      return;
    }
  }
  bool written = context.applyEdit && context.applyEdit(edit.path, edit.after, false);
  if (!written) {
    answer("the edit could not be applied (is the file open in a graphics or music editor?)", F("{0} could not be changed (is it open in a graphics or music editor?).", {edit.relative}), true);
    return;
  }
  originals_.emplace(edit.path, std::make_pair(edit.created, edit.before));
  if (edit.privileged) privilegedTouched_ = true;
  if (allowFile && !edit.privileged) allowedEdit_.insert(edit.path);
  answer(agent_.decided(edit, true), F("Applied to {0}. Ctrl+Z in the editor undoes it, or \"{1}\".", {edit.relative, T("Undo everything this conversation changed")}), false);
}

// Every change of an answer, one after another: each is placed again in the file as the previous ones left it, so two changes
// to one file do not overwrite each other. A change to a file that decides what Build runs is never applied in bulk.
void AssistantPanel::applyAllBlocks(const PanelContext& context, const std::vector<std::pair<EditBlock, std::string>>& blocks) {
  int applied = 0, skipped = 0;
  for (auto& item : blocks) {
    ToolResult found = runTool(toolEnv(context), {"edit_file", editArguments(item.first)});
    if (!found.proposed || found.edit.privileged) {
      skipped++;
      continue;
    }
    if (context.applyEdit && context.applyEdit(found.edit.path, found.edit.after, false)) {
      originals_.emplace(found.edit.path, std::make_pair(found.edit.created, found.edit.before));
      applied++;
    } else {
      skipped++;
    }
  }
  placements_.clear();
  notice_ = skipped ? F("Applied {0} changes; {1} could not be applied. \"{2}\" brings the files back.", {std::to_string(applied), std::to_string(skipped), T("Undo everything this conversation changed")})
                    : F("Applied {0} changes. \"{1}\" brings the files back.", {std::to_string(applied), T("Undo everything this conversation changed")});
}

void AssistantPanel::undoEverything(const PanelContext& context) {
  for (auto& item : originals_)
    if (context.applyEdit) context.applyEdit(item.first, item.second.second, item.second.first);
  originals_.clear();
  allowedEdit_.clear();
}

namespace {
// The changed lines with their neighbours, each with its line number in the file: enough to judge an edit at a glance and to see
// where it goes. A change in two places (a variable declared at the top, the code further down) shows as two groups with "..."
// between them, not as everything in between rewritten. Returns how many lines it draws (or would draw, when only measuring).
// The comparison is kept for the last pair of texts: the card is drawn on every frame.
size_t drawDiff(const std::string& before, const std::string& after, bool measureOnly = false) {
  struct Row {
    int kind;  // 0 context, 1 removed, 2 added, 3 gap
    size_t number;
    std::string text;
  };
  static std::string cachedBefore, cachedAfter;
  static std::vector<Row> rows;
  if (before != cachedBefore || after != cachedAfter || rows.empty()) {
    cachedBefore = before, cachedAfter = after;
    rows.clear();
    auto split = [](const std::string& text) {
      std::vector<std::string> lines;
      std::istringstream in(text);
      std::string line;
      while (std::getline(in, line)) lines.push_back(line);
      return lines;
    };
    auto a = split(before), b = split(after);
    size_t prefix = 0;
    while (prefix < a.size() && prefix < b.size() && a[prefix] == b[prefix]) prefix++;
    size_t suffix = 0;
    while (suffix < a.size() - prefix && suffix < b.size() - prefix && a[a.size() - 1 - suffix] == b[b.size() - 1 - suffix]) suffix++;
    size_t n = a.size() - prefix - suffix, m = b.size() - prefix - suffix;
    // what happened to each line of the middle: 0 the same, 1 removed, 2 added
    std::vector<std::pair<int, size_t>> steps;  // kind, index in a (kept and removed) or in b (added)
    if (n <= 2500 && m <= 2500) {
      std::vector<int> table((n + 1) * (m + 1), 0);
      auto at = [&](size_t i, size_t j) -> int& { return table[i * (m + 1) + j]; };
      for (size_t i = n; i-- > 0;)
        for (size_t j = m; j-- > 0;) at(i, j) = a[prefix + i] == b[prefix + j] ? at(i + 1, j + 1) + 1 : std::max(at(i + 1, j), at(i, j + 1));
      size_t i = 0, j = 0;
      while (i < n || j < m) {
        if (i < n && j < m && a[prefix + i] == b[prefix + j]) steps.push_back({0, prefix + i}), i++, j++;
        else if (j < m && (i == n || at(i, j + 1) >= at(i + 1, j))) steps.push_back({2, prefix + j}), j++;
        else steps.push_back({1, prefix + i}), i++;
      }
    } else {  // too long to compare line by line: the whole middle, old then new
      for (size_t i = 0; i < n; i++) steps.push_back({1, prefix + i});
      for (size_t j = 0; j < m; j++) steps.push_back({2, prefix + j});
    }
    // the changes with three lines around each; what is far from any change is a gap
    std::vector<Row> all;
    for (size_t i = prefix > 3 ? prefix - 3 : 0; i < prefix; i++) all.push_back({0, i + 1, a[i]});
    for (auto& step : steps) all.push_back({step.first, step.second + 1, step.first == 2 ? b[step.second] : a[step.second]});
    for (size_t i = a.size() - suffix; i < std::min(a.size(), a.size() - suffix + 3); i++) all.push_back({0, i + 1, a[i]});
    std::vector<bool> near(all.size(), false);
    for (size_t i = 0; i < all.size(); i++)
      if (all[i].kind != 0)
        for (size_t k = i > 3 ? i - 3 : 0; k < std::min(all.size(), i + 4); k++) near[k] = true;
    size_t changed = 0;
    for (size_t i = 0; i < all.size(); i++) {
      if (!near[i]) {
        if (rows.empty() || rows.back().kind != 3) rows.push_back({3, 0, ""});
        continue;
      }
      if (all[i].kind != 0 && ++changed > 120) {
        rows.push_back({3, 0, ""});
        break;
      }
      rows.push_back(all[i]);
    }
    while (!rows.empty() && rows.back().kind == 3) rows.pop_back();
    if (rows.empty()) rows.push_back({3, 0, ""});
  }
  if (measureOnly) return rows.size();
  auto dim = theme::colv(theme::Role::UiTextDim);
  for (auto& row : rows) {
    if (row.kind == 3) ImGui::TextColored(dim, "     ...");
    else ImGui::TextColored(row.kind == 1 ? theme::colv(theme::Role::MsgError) : row.kind == 2 ? theme::colv(theme::Role::MsgInfo) : dim, "%4zu %s %s", row.number, row.kind == 1 ? "-" : row.kind == 2 ? "+" : " ", row.text.c_str());
  }
  return rows.size();
}
}  // namespace

const AssistantPanel::Placement& AssistantPanel::placementOf(const PanelContext& context, const std::string& key, const EditBlock& block) {
  Placement& placement = placements_[chat_.id + "|" + key];
  double now = ImGui::GetTime();
  if (now - placement.at > 1.5) {  // the file may have changed since the answer came
    placement.at = now;
    ToolResult found = runTool(toolEnv(context), {"edit_file", editArguments(block)});
    placement.ok = found.proposed;
    placement.edit = found.edit;
    placement.problem = found.proposed ? "" : found.text.rfind("Error: ", 0) == 0 ? found.text.substr(7) : found.text;
    placement.applied = false;
    if (!found.proposed && !block.sections.empty() && !block.sections[0].search.empty()) {  // after an Apply the old text is gone: is the new one there?
      EditBlock reversed = block;
      bool every = true;
      for (auto& section : reversed.sections) {
        std::swap(section.search, section.replace);
        every = every && !section.search.empty();
      }
      placement.applied = every && runTool(toolEnv(context), {"edit_file", editArguments(reversed)}).proposed;
    }
  }
  return placement;
}

// A change the model proposed in its answer: the lines it removes and adds as a diff, where it goes in the real file
// (or that it cannot be placed), and a button only when the place is certain. A block with no place is an example.
void AssistantPanel::drawEditBlock(const PanelContext& context, const EditBlock& block, const std::string& key, bool finished) {
  ImGui::PushStyleColor(ImGuiCol_Text, theme::colv(theme::Role::UiAccent));
  ImGui::TextUnformatted(F("Change to {0}", {block.path}).c_str());
  ImGui::PopStyleColor();
  const Placement* placed = finished ? &placementOf(context, key, block) : nullptr;
  bool exact = placed && placed->ok;  // the real lines of the real file, with their numbers, instead of what the model wrote
  size_t lines = 0;
  if (exact) lines = drawDiff(placed->edit.before, placed->edit.after, true);
  else
    for (auto& section : block.sections) lines += (size_t)std::count(section.search.begin(), section.search.end(), '\n') + (section.search.empty() ? 0 : 1) + (size_t)std::count(section.replace.begin(), section.replace.end(), '\n') + 1 + 1;
  float height = std::min<float>((float)lines, 16.0f) * ImGui::GetTextLineHeight() + ImGui::GetStyle().WindowPadding.y * 2;
  ImGui::PushFont(monoFont_);
  ImGui::PushStyleColor(ImGuiCol_ChildBg, theme::colv(theme::Role::EdBackground));
  if (ImGui::BeginChild("edit_diff", ImVec2(-ImGui::GetFontSize() * 0.9f, height), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar)) {
    if (exact) {
      drawDiff(placed->edit.before, placed->edit.after);
    } else {
    auto draw = [](const std::string& text, const char* sign, ImVec4 colour) {
      std::istringstream in(text);
      std::string line;
      while (std::getline(in, line)) ImGui::TextColored(colour, "%s %s", sign, line.c_str());
    };
    for (size_t i = 0; i < block.sections.size(); i++) {
      if (i) ImGui::TextColored(theme::colv(theme::Role::UiTextDim), "  ...");
      if (!block.sections[i].search.empty()) draw(block.sections[i].search, "-", theme::colv(theme::Role::MsgError));
      if (!block.sections[i].replace.empty()) draw(block.sections[i].replace, "+", theme::colv(theme::Role::MsgInfo));
    }
    }
  }
  ImGui::EndChild();
  ImGui::PopStyleColor();
  ImGui::PopFont();
  if (!finished) return;
  const Placement& placement = *placed;
  if (!placement.ok && placement.applied) {
    ImGui::PushStyleColor(ImGuiCol_Text, theme::colv(theme::Role::UiTextDim));
    ImGui::TextWrapped("%s", F("Already in {0}: the new text is there.", {block.path}).c_str());
    ImGui::PopStyleColor();
    return;
  }
  if (!placement.ok) {
    ImGui::PushStyleColor(ImGuiCol_Text, theme::colv(theme::Role::MsgWarning));
    ImGui::TextWrapped("%s", F("Only a suggestion, and it does not fit {0}: VCSIDE cannot tell where it goes, so it offers no Apply button. {1}", {block.path, placement.problem}).c_str());
    ImGui::PopStyleColor();
    return;
  }
  std::string where = placement.edit.created ? F("A new file: {0}", {placement.edit.relative})
                      : placement.edit.firstLine == placement.edit.lastLine ? F("In {0}, line {1}", {placement.edit.relative, std::to_string(placement.edit.firstLine)})
                                                                            : F("In {0}, lines {1} to {2}", {placement.edit.relative, std::to_string(placement.edit.firstLine), std::to_string(placement.edit.lastLine)});
  ImGui::PushStyleColor(ImGuiCol_Text, theme::colv(theme::Role::UiTextDim));
  ImGui::TextUnformatted(where.c_str());
  ImGui::PopStyleColor();
  ImGui::SameLine();
  ImGui::BeginDisabled(pendingEditActive_ || busyWithModel());
  if (theme::dialogButton(T("Review and apply..."), ImVec2(0, 0), true)) {
    pendingEdit_ = placement.edit;
    pendingEditActive_ = true, pendingEditFromChat_ = true;
    scrollDown_ = true;
  }
  ImGui::EndDisabled();
}

void AssistantPanel::agentCards(const PanelContext& context) {
  if (pendingEditActive_) {
    ImGui::Separator();
    std::string title = pendingEdit_.created ? F("New file {0}", {pendingEdit_.relative})
                        : pendingEdit_.firstLine > 0 && pendingEdit_.firstLine == pendingEdit_.lastLine ? F("Proposed change to {0}, line {1}", {pendingEdit_.relative, std::to_string(pendingEdit_.firstLine)})
                        : pendingEdit_.firstLine > 0 ? F("Proposed change to {0}, lines {1} to {2}", {pendingEdit_.relative, std::to_string(pendingEdit_.firstLine), std::to_string(pendingEdit_.lastLine)})
                                                     : F("Proposed change to {0}", {pendingEdit_.relative});
    ImGui::TextUnformatted(title.c_str());
    if (pendingEdit_.privileged) ImGui::TextColored(theme::colv(theme::Role::MsgWarning), "%s", T("This changes what Build runs, so it is asked each time."));
    ImGui::PushFont(monoFont_);
    if (pendingEdit_.preview.empty()) drawDiff(pendingEdit_.before, pendingEdit_.after);
    else ImGui::TextUnformatted(pendingEdit_.preview.c_str());  // a graphics or music file: the drawing or the pattern, not its JSON
    ImGui::PopFont();
    if (!pendingEdit_.preview.empty()) {
      ImGui::PushStyleColor(ImGuiCol_Text, theme::colv(theme::Role::UiTextDim));
      ImGui::TextWrapped("%s", T("If you apply it, it opens in its editor as one step that Undo takes back; saving there writes the tables for the program."));
      ImGui::PopStyleColor();
    }
    ImGui::Spacing();
    if (theme::primaryButton(T("Apply"))) decideEdit(context, true, false);
    if (!pendingEdit_.privileged && !pendingEditFromChat_) {
      ImGui::SameLine();
      if (theme::dialogButton(T("Apply and allow edits to this file this session"))) decideEdit(context, true, true);
    }
    ImGui::SameLine();
    if (theme::dialogButton(T("Discard"))) decideEdit(context, false, false);
    ImGui::Separator();
  } else if (!pendingRun_.empty()) {
    ImGui::Separator();
    ImGui::TextUnformatted(pendingRun_ == "build" ? T("The assistant wants to build the project.") : T("The assistant wants to start the game in the emulator."));
    if (pendingRun_ == "build" && privilegedTouched_) ImGui::TextColored(theme::colv(theme::Role::MsgWarning), "%s", T("It changed a file that decides what Build runs."));
    if (theme::primaryButton(T("Allow once"))) performRun(context, pendingRun_);
    if (!(pendingRun_ == "build" && privilegedTouched_)) {
      ImGui::SameLine();
      if (theme::dialogButton(T("Allow for this session"))) {
        allowedRun_.insert(pendingRun_);
        performRun(context, pendingRun_);
      }
    }
    ImGui::SameLine();
    if (theme::dialogButton(T("Deny"))) {
      std::string tool = pendingRun_;
      pendingRun_.clear();
      addToolResult(context, tool, "The user did not allow it.", false);
      nextCallOrContinue(context);
    }
    ImGui::Separator();
  } else if (waitingBuild_) {
    ImGui::TextDisabled("%s", T("Building..."));
  }
}

void AssistantPanel::poll(const PanelContext& context) {
  if (translating_) {
    std::string translated, error;
    if (translation_.poll(&translated, &error)) {
      translating_ = false;
      bool restored = false;
      std::string text = error.empty() ? unmaskCode(translated, answerMask_.spans, &restored) : std::string();
      if (restored && !text.empty() && translatingIndex_ >= 0 && translatingIndex_ < (int)chat_.messages.size()) {
        ChatMessage& message = chat_.messages[translatingIndex_];
        message.english = message.content;  // what the model wrote stays for the history it sees
        message.content = text;
        saveChat(context);
      } else {
        notice_ = T("The answer could not be translated, so it is shown in English.");
      }
    }
  }
  FirstPass first;
  if (firstPassPending_ && firstPass_.poll(&first)) {
    firstPassPending_ = false;
    if (first.ok && !first.title.empty()) chat_.title = first.title;
    std::string english;
    if (first.ok && !first.language.empty() && first.language != "en") chatLanguage_ = first.language;
    if (first.ok && firstPassNeedsEnglish_ && first.language != "en") {  // the translation, with the code and names put back
      bool restored = false;
      english = unmaskCode(first.english, questionMask_.spans, &restored);
      if (!restored) english.clear();  // a marker was lost: the question goes as it was
    }
    translateThisTurn_ = !english.empty() && !chatLanguage_.empty();
    saveChat(context);
    dispatch(context, firstPassQuestion_, english);
  }
  if (waitingBuild_) {
    if (context.building) buildSeen_ = true;
    else if (buildSeen_ || ++buildFrames_ > 3) {
      waitingBuild_ = false;
      std::string text = context.errors.empty() ? std::string("The build finished with no errors.") : "Build errors:\n" + context.errors;
      if (!context.buildStatus.empty()) text += "\n" + context.buildStatus;
      addToolResult(context, "build", text, false);
      nextCallOrContinue(context);
    }
  }
  for (auto& event : request_.poll()) {
    switch (event.kind) {
      case Event::Text: streaming_ += event.text, scrollDown_ = true; break;
      case Event::Thinking: waitingText_ = T("Reasoning before it answers"); break;  // shown, with the seconds, until the first word
      case Event::Usage:
        // Anthropic reports the input tokens first and the output ones at the end: keep what is known
        if (event.promptTokens) promptTokens_ = event.promptTokens;
        if (event.completionTokens) completionTokens_ = event.completionTokens;
        lastUsageSpent_ = promptTokens_ + completionTokens_;
        break;
      case Event::Error: error_ = event.text, finishAnswer(context, ""); break;
      case Event::Length: answerCut_ = true; break;
      case Event::Repeating:  // the loop goes; what came before it is the answer
        if (event.promptTokens > 0) streaming_.resize(streaming_.size() - std::min(streaming_.size(), (size_t)event.promptTokens));
        answerRepeated_ = true;
        break;
      case Event::NoNativeTools: nativeOff_.insert(providerKey()); break;  // the service refused the definitions: the text block from now on
      case Event::ToolCall: {  // every call of the answer becomes a block; they run one after another before the model is asked again
        nativeCallSeen_ = true;
        appendNativeCall(&streaming_, event.text, event.arguments);
        scrollDown_ = true;
        break;
      }
      case Event::Retry:
        waitingText_ = event.completionTokens > 0 ? F("The service is busy ({0}). Trying again in {1} s...", {std::to_string(event.promptTokens), std::to_string(event.completionTokens)})
                                                  : F("The service was busy ({0}). Trying again now...", {std::to_string(event.promptTokens)});
        requestStartedAt_ = ImGui::GetTime();
        break;
      case Event::Done: finishAnswer(context, event.text == "cancelled" ? "stopped" : answerRepeated_ ? kRepeatedNote : ""); break;
    }
  }
}

// Every message can be copied whole or selected in part: right click it. Selecting shows the text in a read-only box,
// wrapped to the panel's width, where the mouse and the keyboard select and copy as in any text field.
void AssistantPanel::drawMessage(const ChatMessage& message, const std::string& text, const PanelContext& context, ImFont* mono, int index) {
  if (message.kind == "result" || message.kind == "call" || index == 9999) {  // tool traffic and the answer still arriving
    drawMessageContent(message, text, context, mono, index);
    return;
  }
  ImGui::PushID(index + 500000);
  if (selectingIndex_ == index) {
    float width = ImGui::GetContentRegionAvail().x - ImGui::GetFontSize() * 0.9f;
    std::string wrapped;
    {
      ImFont* font = ImGui::GetFont();
      float size = ImGui::GetFontSize(), room = std::max(40.0f, width - ImGui::GetStyle().FramePadding.x * 2 - 4.0f);
      size_t start = 0;
      while (start <= text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        const char* lineBegin = text.c_str() + start;
        const char* lineEnd = text.c_str() + end;
        while (lineBegin < lineEnd) {
          const char* cut = font->CalcWordWrapPositionA(1.0f, lineBegin, lineEnd, room);
          if (cut <= lineBegin) cut = lineEnd;
          wrapped.append(lineBegin, cut);
          if (cut < lineEnd) wrapped += '\n';
          while (cut < lineEnd && *cut == ' ') cut++;
          lineBegin = cut;
        }
        if (end < text.size()) wrapped += '\n';
        start = end + 1;
      }
      (void)size;
    }
    float lines = 1;
    for (char c : wrapped) lines += c == '\n';
    float height = std::min(lines, 30.0f) * ImGui::GetTextLineHeight() + ImGui::GetStyle().FramePadding.y * 2 + 4.0f;
    ImGui::PushFont(mono);
    ImGui::InputTextMultiline("##select", const_cast<char*>(wrapped.c_str()), wrapped.size() + 1, ImVec2(width, height), ImGuiInputTextFlags_ReadOnly);
    ImGui::PopFont();
    if (theme::dialogButton(T("Copy all"))) ImGui::SetClipboardText(text.c_str());
    ImGui::SameLine();
    if (theme::dialogButton(T("Done"))) selectingIndex_ = -1;
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::PopID();
    return;
  }
  ImVec2 top = ImGui::GetCursorScreenPos();
  drawMessageContent(message, text, context, mono, index);
  ImVec2 bottom = ImGui::GetCursorScreenPos();
  ImVec2 high(top.x + ImGui::GetContentRegionAvail().x, bottom.y);
  if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && ImGui::IsMouseHoveringRect(top, high) && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) ImGui::OpenPopup("message_menu");
  if (theme::beginMenuPopup("message_menu")) {
    if (ImGui::MenuItem(T("Copy"))) ImGui::SetClipboardText(text.c_str());
    if (ImGui::MenuItem(T("Select text"))) selectingIndex_ = index;
    theme::endMenuPopup();
  }
  ImGui::PopID();
}

void AssistantPanel::drawMessageContent(const ChatMessage& message, const std::string& text, const PanelContext& context, ImFont* mono, int index) {
  bool user = message.role == "user";
  if (message.kind == "result") {  // what a tool answered: one dim line, the model got all of it
    std::string first = message.content.substr(0, message.content.find('\n'));
    size_t lines = (size_t)std::count(message.content.begin(), message.content.end(), '\n');
    bool failed = first.rfind("Tool ", 0) == 0 && first.find(" failed") != std::string::npos;
    if (failed) {  // a failure says why: the model's call went wrong, and the user can see how
      std::string reason = oneLine(message.content.substr(std::min(message.content.size(), first.size() + 1)), 220);
      ImGui::PushStyleColor(ImGuiCol_Text, theme::colv(theme::Role::MsgWarning));
      ImGui::TextWrapped("  %s", (oneLine(first.substr(0, first.find(" (data")), 90) + ": " + reason).c_str());
      ImGui::PopStyleColor();
      return;
    }
    ImGui::PushStyleColor(ImGuiCol_Text, theme::colv(theme::Role::UiTextDim));
    ImGui::TextWrapped("  %s", (oneLine(first, 90) + (lines > 1 ? "  (" + std::to_string(lines - 1) + " " + T("lines") + ")" : "")).c_str());
    ImGui::PopStyleColor();
    return;
  }
  if (message.kind == "call") {
    ToolCall call;
    std::string before;
    if (findToolCall(text, &call, &before)) {
      while (!before.empty() && (before.back() == '\n' || before.back() == ' ')) before.pop_back();
      if (!before.empty()) drawMarkdown(before, mono);
      ImGui::PushStyleColor(ImGuiCol_Text, theme::colv(theme::Role::UiAccent));
      ImGui::TextWrapped("%s %s", T("Tool:"), describeCall(call).c_str());
      ImGui::PopStyleColor();
      return;
    }
  }
  if (user) {  // what you typed, in a bubble: tinted, rounded, set off to the right, shown as typed
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    ImDrawListSplitter splitter;
    splitter.Split(drawList, 2);
    splitter.SetCurrentChannel(drawList, 1);
    float available = ImGui::GetContentRegionAvail().x, pad = ImGui::GetFontSize() * 0.7f, left = available * 0.10f;
    ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(ImVec2(origin.x + left + pad, origin.y + pad));
    ImGui::BeginGroup();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + available - left - pad * 2);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
    ImVec2 low(origin.x + left, origin.y), high(origin.x + available - 1, ImGui::GetItemRectMax().y + pad);
    splitter.SetCurrentChannel(drawList, 0);
    ImVec4 accent = theme::colv(theme::Role::UiAccent);
    drawList->AddRectFilled(low, high, ImGui::GetColorU32(ImVec4(accent.x, accent.y, accent.z, 0.16f)), pad * 1.2f);
    drawList->AddRect(low, high, ImGui::GetColorU32(ImVec4(accent.x, accent.y, accent.z, 0.55f)), pad * 1.2f, 0, 1.0f);
    splitter.Merge(drawList);
    ImGui::SetCursorScreenPos(ImVec2(origin.x, high.y + ImGui::GetStyle().ItemSpacing.y));
    if (!message.attached.empty()) {
      ImGui::PushStyleColor(ImGuiCol_Text, theme::colv(theme::Role::UiTextDim));
      ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + available);
      ImGui::TextWrapped("%s", F("Sent with: {0}", {message.attached}).c_str());
      ImGui::PopTextWrapPos();
      ImGui::PopStyleColor();
    }
    ImGui::Spacing();
    return;
  }
  ImGui::PushStyleColor(ImGuiCol_Text, theme::colv(theme::Role::UiTextDim));
  ImGui::TextUnformatted(T("Assistant"));
  ImGui::PopStyleColor();
  int blockIndex = 0;
  std::vector<std::pair<EditBlock, std::string>> editsHere;  // the changes this answer proposes, to apply them all at once
  for (auto& block : splitBlocks(text)) {
    if (block.code && block.text.find_first_not_of(" \t\r\n") == std::string::npos) continue;  // an empty fence shows nothing
    ImGui::PushID(index * 1000 + blockIndex++);
    EditBlock edit;
    std::string editProblem;
    EditParse kind = (!block.code || user) ? EditParse::NotAnEdit : parseEditBlock(block.language, block.text, &edit, &editProblem);
    if (kind != EditParse::NotAnEdit && !agentMode()) {  // in Ask mode nothing is applied: what the model proposed is shown as the code it is, not as a diff
      std::string code;
      for (size_t k = 0; k < edit.sections.size(); k++) code += (k ? "\n...\n" : "") + edit.sections[k].replace;
      if (kind == EditParse::Edit && !code.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, theme::colv(theme::Role::UiTextDim));
        ImGui::TextUnformatted(F("For {0}:", {edit.path}).c_str());
        ImGui::PopStyleColor();
        block.text = code;
      }
      kind = EditParse::NotAnEdit;
    }
    if (!block.code) {
      std::string prose = block.text;
      while (!prose.empty() && (prose.back() == '\n' || prose.back() == ' ')) prose.pop_back();
      if (!prose.empty()) {
        if (user) ImGui::TextWrapped("%s", prose.c_str());  // what you typed is shown as typed
        else drawMarkdown(prose, mono);
      }
    } else if (kind == EditParse::Edit) {
      drawEditBlock(context, edit, std::to_string(index) + "/" + std::to_string(blockIndex), index != 9999);
      if (index != 9999) editsHere.push_back({edit, std::to_string(index) + "/" + std::to_string(blockIndex)});
    } else if (kind == EditParse::Broken && index != 9999) {  // meant as a change but cut off or without a file: said, and not applied
      ImGui::TextColored(theme::colv(theme::Role::MsgWarning), "%s", F("This change cannot be applied: {0}.", {editProblem}).c_str());
    } else {
      ImGui::PushFont(mono);
      ImGui::PushStyleColor(ImGuiCol_ChildBg, theme::colv(theme::Role::EdBackground));
      float lines = 1;
      for (char c : block.text) lines += c == '\n';
      float height = std::min(lines, 18.0f) * ImGui::GetTextLineHeight() + ImGui::GetStyle().WindowPadding.y * 2;
      float margin = ImGui::GetFontSize() * 0.9f;  // the blocks do not run to the window's edge
      if (ImGui::BeginChild("code", ImVec2(-margin, height), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar)) {
        ImGui::TextUnformatted(block.text.c_str());
        // the copy icon sits inside the block, top right, and stays there when the code scrolls
        ImGuiID id = ImGui::GetID("copy");
        float size = ImGui::GetFontSize() * 1.15f, pad = 5.0f;
        ImVec2 corner = ImGui::GetWindowPos();
        float right = corner.x + ImGui::GetWindowWidth() - (ImGui::GetScrollMaxY() > 0 ? ImGui::GetStyle().ScrollbarSize : 0.0f) - pad;
        ImVec2 low(right - size, corner.y + pad), high(right, corner.y + pad + size);
        bool hovered = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(low, high);
        bool copied = copiedId_ == id && ImGui::GetTime() - copiedAt_ < 1.4;
        if (hovered) {
          ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
          ImGui::SetTooltip("%s", copied ? T("Copied") : T("Copy"));
          if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            ImGui::SetClipboardText(block.text.c_str());
            copiedId_ = id, copiedAt_ = ImGui::GetTime();
          }
        }
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        ImU32 background = ImGui::GetColorU32(theme::colv(theme::Role::EdBackground));
        ImU32 color = ImGui::GetColorU32(theme::colv(hovered || copied ? theme::Role::UiAccent : theme::Role::UiTextDim));
        drawList->AddRectFilled(ImVec2(low.x - 3, low.y - 3), ImVec2(high.x + 3, high.y + 3), background, 4.0f);
        if (copied) {  // a check mark
          drawList->AddPolyline(std::vector<ImVec2>{{low.x + size * 0.15f, low.y + size * 0.55f}, {low.x + size * 0.42f, low.y + size * 0.82f}, {low.x + size * 0.88f, low.y + size * 0.2f}}.data(), 3, color, 0, 2.0f);
        } else {  // two sheets
          float s = size * 0.68f;
          drawList->AddRect(ImVec2(low.x, low.y), ImVec2(low.x + s, low.y + s), color, 2.0f, 0, 1.4f);
          drawList->AddRectFilled(ImVec2(low.x + size - s, low.y + size - s), ImVec2(high.x, high.y), background, 2.0f);
          drawList->AddRect(ImVec2(low.x + size - s, low.y + size - s), ImVec2(high.x, high.y), color, 2.0f, 0, 1.4f);
        }
      }
      ImGui::EndChild();
      ImGui::PopStyleColor();
      ImGui::PopFont();
    }
    ImGui::PopID();
  }
  if (editsHere.size() >= 2) {
    size_t placeable = 0;
    for (auto& item : editsHere) placeable += placementOf(context, item.second, item.first).ok;
    if (placeable >= 2) {
      ImGui::BeginDisabled(pendingEditActive_ || busyWithModel());
      if (theme::primaryButton(F("Apply all ({0})", {std::to_string(placeable)}).c_str())) applyAllBlocks(context, editsHere);
      ImGui::EndDisabled();
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", T("Applies every change of this answer that fits its file, one after another. Undo everything this conversation changed brings the files back."));
    }
  }
  if (!message.reference.empty() && !user) {  // after the answer: which reference entries it was given
    // each entry is a link to its card in the documentation
    auto topicOf = [&](const std::string& id) -> std::string {
      if (!context.kb) return "";
      if (context.kb->instruction(id)) return "I:" + context.kb->instruction(id)->mnemonic;
      if (context.kb->reg(id)) return "R:" + context.kb->reg(id)->name;
      if (context.kb->format(id)) return "F:" + context.kb->format(id)->id;
      if (context.kb->tv(id)) return "T:" + context.kb->tv(id)->id;
      for (auto& technique : context.kb->techniques())
        if (technique.id == id) return "K:" + technique.id;
      return "";
    };
    ImGui::PushStyleColor(ImGuiCol_Text, theme::colv(theme::Role::UiTextDim));
    ImGui::TextUnformatted((std::string(T("From the knowledge base")) + ":").c_str());
    ImGui::PopStyleColor();
    bool explained = ImGui::IsItemHovered();
    for (size_t k = 0; k < message.reference.size(); k++) {
      const std::string& id = message.reference[k];
      std::string topic = topicOf(id);
      std::string label = id + (k + 1 < message.reference.size() ? "," : "");
      float width = ImGui::CalcTextSize(label.c_str()).x + ImGui::GetStyle().ItemSpacing.x;
      if (ImGui::GetContentRegionAvail().x > width) ImGui::SameLine();
      if (topic.empty() || !context.showDoc) {
        ImGui::PushStyleColor(ImGuiCol_Text, theme::colv(theme::Role::UiTextDim));
        ImGui::TextUnformatted(label.c_str());
        ImGui::PopStyleColor();
        continue;
      }
      ImGui::PushStyleColor(ImGuiCol_Text, theme::colv(theme::Role::UiAccent));
      ImGui::TextUnformatted(label.c_str());
      ImGui::PopStyleColor();
      if (ImGui::IsItemHovered()) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ImGui::SetTooltip("%s", T("Open in the documentation"));
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) context.showDoc(topic);
      }
    }
    if (explained)
      ImGui::SetTooltip("%s", T("VCSIDE found these in its reference (instructions, registers, cartridge formats, TV standards) for your question and gave them to the model, which was asked to answer from them and to say when something is not confirmed."));
  }
  if (!message.warnings.empty() && !user) {
    ImGui::PushStyleColor(ImGuiCol_Text, theme::colv(theme::Role::MsgWarning));
    ImGui::TextWrapped("%s", F("Not found in the reference or in your files: {0}. The model may have made them up: check them before using them.", {message.warnings}).c_str());
    ImGui::PopStyleColor();
    if (ImGui::IsItemHovered())
      ImGui::SetTooltip("%s", T("These names are in the code of the answer, but they are not registers, instructions or formats that VCSIDE knows, nor names in your project, nor defined by the answer itself."));
  }
  if (user && !message.attached.empty()) {
    ImGui::PushStyleColor(ImGuiCol_Text, theme::colv(theme::Role::UiTextDim));
    ImGui::TextWrapped("%s", F("Sent with: {0}", {message.attached}).c_str());
    ImGui::PopStyleColor();
  }
  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();
}

void AssistantPanel::draw(const PanelContext& context, ImFont* mono, bool* open) {
  if (!enabled() || !open || !*open) return;
  drawnThisFrame_ = true;
  followModel();
  monoFont_ = mono;
  if (context.projectDir != chatProject_) {  // another project: its own chats
    tabs_.clear();
    ensureTabs();
    newChat();
    chatProject_ = context.projectDir;
    projectDir_ = context.projectDir;
    restoreOpenTabs();  // what was open when the project was left
  }
  projectDir_ = context.projectDir;
  poll(context);
  char title[64];
  snprintf(title, sizeof title, "%s###assistant", T("Assistant"));
  ImGui::SetNextWindowSize(ImVec2(theme::em(560), theme::em(620)), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowPos(ImVec2(theme::em(120), theme::em(90)), ImGuiCond_FirstUseEver);
  if (!theme::beginPanel(title, open)) {
    theme::endPanel();
    return;
  }
  Provider* provider = settings_.provider();
  if (!provider) {
    ImGui::TextWrapped("%s", T("No model is set up yet. Choose one in the settings."));
    if (theme::dialogButton(T("Settings..."))) wantSettings_ = true;
    theme::endPanel();
    return;
  }
  // models for this service; its list, asked once as the model menu would ask it, also says which of them reason (the menu under
  // the mode)
  modelLists_.poll();
  if (!provider->builtin) modelLists_.request(*provider);
  bool builtinReady = true;
  if (provider->builtin) builtinReady = prepareBuiltin(*provider);
  // the built-in model was unloaded after ten quiet minutes: a question loads it again, and goes when it is loaded
  bool resting = provider->builtin && resting_ && engine_.state() == Engine::State::Stopped;
  bool loading = provider->builtin && engine_.state() == Engine::State::Starting;
  // a remote service's list is asked for when its combo opens: reading its key at start-up would make the system ask for it

  // the open conversations
  bool busyNow = busyWithModel() || pendingEditActive_ || !pendingRun_.empty() || waitingBuild_;
  drawTabs(busyNow);

  // header: where the text goes, the model, and the buttons (icons, with a tooltip each)
  bool local = provider->builtin || provider->isLocal();
  const std::string whereText = local ? T("local") : (std::string(T("remote")) + ": " + provider->name);
  float button = ImGui::GetFrameHeight(), gap = ImGui::GetStyle().ItemSpacing.x;
  float groupWidth = button * 3 + gap * 2, refreshWidth = provider->builtin ? 0.0f : button + gap;
  auto icons = [&]() {  // at the right edge of the row
    float rightEdge = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    if (rightEdge - groupWidth > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(rightEdge - groupWidth);
    if (iconButton("##chats", Icon::Chats, T("Saved chats of this project"))) wantHistory_ = true;
    ImGui::SameLine();
    if (iconButton("##settings", Icon::Settings, T("Assistant settings"))) wantSettings_ = true;
    ImGui::SameLine();
    if (iconButton("##request", Icon::Request, T("View the request sent to the model")) && !lastRequest_.empty()) wantInspector_ = true;
  };
  // Where the text goes, the model and the icons share a row when they fit; in a narrow panel (a big zoom, a big font) the icons
  // get a row of their own, so none of them is pushed out of the window.
  float labelWidth = ImGui::CalcTextSize(whereText.c_str()).x + ImGui::GetFrameHeight() + ImGui::GetStyle().FramePadding.x * 2 + gap;
  bool narrow = ImGui::GetContentRegionAvail().x < labelWidth + theme::em(90) + refreshWidth + gap + groupWidth;
  if (narrow) icons();
  // the service: a combo with the ones set up, so a chat can switch to another without the settings
  ImGui::PushStyleColor(ImGuiCol_Text, theme::colv(local ? theme::Role::MsgInfo : theme::Role::MsgWarning));
  ImGui::BeginDisabled(busyNow);
  bool serviceOpen = ImGui::BeginCombo("##service", whereText.c_str(), ImGuiComboFlags_WidthFitPreview | ImGuiComboFlags_HeightLarge);
  ImGui::PopStyleColor();
  if (serviceOpen) {
    for (size_t i = 0; i < settings_.providers.size(); i++) {
      const Provider& candidate = settings_.providers[i];
      bool candidateLocal = candidate.builtin || candidate.isLocal();
      std::string name = candidate.name + "  (" + (candidateLocal ? T("local") : T("remote")) + ")###service" + std::to_string(i);
      if (ImGui::Selectable(name.c_str(), settings_.active == (int)i) && settings_.active != (int)i) {
        settings_.active = (int)i, changed_ = true;
        // the chat goes on with it (and opening it again selects it)
        if (!chat_.messages.empty()) chat_.provider = candidate.name, chat_.model = candidate.model;
      }
    }
    ImGui::Separator();
    if (ImGui::Selectable(T("Set up services..."))) wantSettings_ = true;
    ImGui::EndCombo();
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  float comboMax = ImGui::GetContentRegionAvail().x - refreshWidth - (narrow ? 0.0f : groupWidth + gap);
  comboMax = std::max(theme::em(narrow ? 40 : 90), comboMax);
  if (provider->builtin) {
    modelCombo(*provider, "##model", comboMax);
  } else {
    modelPicker(*provider, "##model", comboMax, true);
  }
  if (!narrow) {
    ImGui::SameLine();
    icons();
  }

  if (provider->builtin && !builtinReady) {
    builtinCard(*provider);
    ImGui::Separator();
  }
  updateEmbeddings(context);
  embedCard();

  // conversation
  // below it: the chips (their height from the last frame) and the input, nothing more
  bool reasoningShown = !guidedOffered() && !reasoningChoices(*provider).empty();
  int columnItems = reasoningShown ? 3 : 2;  // beside the input: Send, the mode and, when the model reasons, its level
  float inputHeight = std::max(ImGui::GetTextLineHeightWithSpacing() * 3.2f,
                               columnItems * ImGui::GetFrameHeight() + (columnItems - 1) * ImGui::GetStyle().ItemSpacing.y);
  float footer = std::max(chipsRowHeight_, ImGui::GetFrameHeight()) + inputHeight + ImGui::GetStyle().ItemSpacing.y * 2;
  if (ImGui::BeginChild("conversation", ImVec2(0, -footer), ImGuiChildFlags_None)) {
    if (chat_.messages.empty() && streaming_.empty()) {
      ImGui::PushStyleColor(ImGuiCol_Text, theme::colv(theme::Role::UiTextDim));
      ImGui::TextWrapped("%s", T("Ask about your code, the TIA, the 6502 or the cartridge formats. The names VCSIDE knows in your question and in what you attach are looked up in its knowledge base and shown to the model."));
      ImGui::PopStyleColor();
    }
    MdLinks links{context.kb, context.showDoc};
    setMarkdownLinks(&links);
    for (size_t i = 0; i < chat_.messages.size(); i++) drawMessage(chat_.messages[i], chat_.messages[i].content, context, mono, (int)i);
    if (request_.running() || firstPassPending_ || !streaming_.empty()) {
      ChatMessage live{"assistant", streaming_, {}, ""};  // the knowledge-base footer comes with the finished answer
      if (streaming_.empty() || guided_) {
        // before the first word: what is going on, and for how long
        ImGui::PushStyleColor(ImGuiCol_Text, theme::colv(theme::Role::UiTextDim));
        ImGui::TextUnformatted(T("Assistant"));
        ImGui::PopStyleColor();
        double elapsed = std::max(0.0, ImGui::GetTime() - requestStartedAt_);
        static const char* dots[] = {"   ", ".  ", ".. ", "..."};
        ImGui::TextDisabled("%s%s  %d s", waitingText_.c_str(), dots[(int)(elapsed * 2.5) % 4], (int)elapsed);
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
      } else {
        drawMessage(live, streaming_, context, mono, 9999);
      }
    }
    setMarkdownLinks(nullptr);
    if (translating_) {
      double elapsed = std::max(0.0, ImGui::GetTime() - requestStartedAt_);
      static const char* dots[] = {"   ", ".  ", ".. ", "..."};
      ImGui::TextDisabled("%s%s  %d s", waitingText_.c_str(), dots[(int)(elapsed * 2.5) % 4], (int)elapsed);
    }
    agentCards(context);
    drawRemoteOffer();
    if (!notice_.empty()) {
      ImGui::PushStyleColor(ImGuiCol_Text, theme::colv(theme::Role::UiTextDim));
      ImGui::TextWrapped("%s", notice_.c_str());
      ImGui::PopStyleColor();
    }
    if (!error_.empty()) {
      ImGui::PushStyleColor(ImGuiCol_Text, theme::colv(theme::Role::MsgError));
      ImGui::TextWrapped("%s", error_.c_str());
      ImGui::PopStyleColor();
    }
    if (scrollDown_) ImGui::SetScrollHereY(1.0f), scrollDown_ = false;
  }
  ImGui::EndChild();

  // what goes along with the question: chips the user can take out, and "@" to add files
  drawContextChips(context);
  if (settings_.explainErrors && !context.errors.empty() && !busyWithModel() && !pendingEditActive_ && pendingRun_.empty() && !waitingBuild_) {
    ImGui::SameLine();
    if (theme::dialogButton(T("Explain the errors"), ImVec2(0, 0), true)) pendingQuestion_ = "Explain these build errors and how to fix them.";
  }
  if (!originals_.empty()) {
    ImGui::SameLine();
    if (theme::dialogButton(T("Undo everything this conversation changed"), ImVec2(0, 0), true)) undoEverything(context);
  }
  if (promptTokens_ || completionTokens_ || chat_.start.sent) {
    ImGui::SameLine();
    std::string usage = F("{0} + {1} tokens", {std::to_string(promptTokens_), std::to_string(completionTokens_)});
    if (chat_.start.sent) usage += " - " + F("{0} older messages left out", {std::to_string(chat_.start.sent)});
    ImGui::TextDisabled("%s", usage.c_str());
  }
  // input
  if (focusInput_) ImGui::SetKeyboardFocusHere(), focusInput_ = false;
  bool running = busyWithModel();
  bool waitingForUser = pendingEditActive_ || !pendingRun_.empty() || waitingBuild_;
  float buttonWidth = theme::em(90);
  if (reasoningShown)  // wide enough for the reasoning menu's longest label
    for (auto& level : reasoningChoices(*provider))
      buttonWidth = std::max(buttonWidth, ImGui::CalcTextSize(reasoningLabel(level, provider->builtin)).x + ImGui::GetFrameHeight() + ImGui::GetStyle().FramePadding.x * 2);
  ImGui::BeginDisabled(running || waitingForUser);
  // Enter sends, unless the @ list is open: then it chooses; Up and Down move in the list, Escape closes it
  bool listWasOpen = mentionStart_ >= 0 && !mentionEntries_.empty();
  if (listWasOpen) {
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) mentionIndex_ = std::min(mentionIndex_ + 1, (int)mentionEntries_.size() - 1);
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) mentionIndex_ = std::max(mentionIndex_ - 1, 0);
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) mentionDismissed_ = mentionStart_;
  }
  int callbackState[3] = {inputState_.cursor, inputState_.deleteStart, inputState_.deleteLength};
  bool enter = ImGui::InputTextMultiline("##input", &input_, ImVec2(-buttonWidth - ImGui::GetStyle().ItemSpacing.x, inputHeight),
                                         ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CtrlEnterForNewLine | ImGuiInputTextFlags_CallbackAlways, inputCallback, callbackState);
  inputState_.cursor = callbackState[0], inputState_.deleteStart = callbackState[1];
  ImVec2 inputMin = ImGui::GetItemRectMin();
  float inputWidth = ImGui::GetItemRectSize().x;
  ImGui::EndDisabled();
  if (!ImGui::IsItemActive() && !ImGui::IsItemFocused() && mentionStart_ >= 0 && !ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows)) mentionStart_ = -1;
  updateMention(context);
  if (mentionStart_ < 0) mentionDismissed_ = (mentionDismissed_ >= 0 && mentionDismissed_ < (int)input_.size() && input_[mentionDismissed_] == '@') ? mentionDismissed_ : -1;
  if (enter && listWasOpen && mentionStart_ >= 0 && mentionIndex_ < (int)mentionEntries_.size()) {
    pickMention(context, mentionEntries_[mentionIndex_]);
    enter = false;
  }
  mentionX_ = inputMin.x, mentionY_ = inputMin.y, mentionWidth_ = inputWidth;
  ImGui::SameLine();
  ImVec2 buttonCorner = ImGui::GetCursorScreenPos();
  bool clicked = false;
  if (running) {
    if (theme::dialogButton(T("Stop"), ImVec2(buttonWidth, 0))) {
      if (firstPassPending_) {  // before the question went out: take it back into the box
        firstPass_.cancel();
        firstPassPending_ = false;
        input_ = firstPassQuestion_;
        if (!chat_.messages.empty()) chat_.messages.pop_back();
        chat_.start.sent = std::min(chat_.start.sent, (int)chat_.messages.size()), chat_.start.full = std::min(chat_.start.full, (int)chat_.messages.size());
        if (chat_.messages.empty()) chat_.title.clear();
      } else if (translating_) {  // keep the answer in English
        translation_.cancel();
        translating_ = false;
      } else {
        request_.cancel();
      }
    }
  } else {
    ImGui::BeginDisabled(!(builtinReady || resting) || waitingForUser);
    clicked = theme::primaryButton(T("Send"), ImVec2(buttonWidth, 0));
    ImGui::EndDisabled();
  }
  ImGui::SetCursorScreenPos(ImVec2(buttonCorner.x, buttonCorner.y + ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.y));  // under the button: how the assistant works
  modeSwitch(buttonWidth);
  if (reasoningShown) {  // under the mode
    ImGui::SetCursorScreenPos(ImVec2(buttonCorner.x, buttonCorner.y + 2 * (ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.y)));
    reasoningSwitch(buttonWidth, *provider);
  }
  if (!pendingQuestion_.empty() && (resting || loading)) {  // the built-in model is on its way: the question waits for it
    resting_ = false;
  } else if (!pendingQuestion_.empty()) {  // from "Explain this error" in Problems, the button above, or the offer of a remote service
    if (!running && !waitingForUser && builtinReady && remoteAllowed(*provider)) {
      send(context, pendingQuestion_);
      if (remoteRunFrom_ >= 0) remoteRunStarted_ = true;
    } else if (remoteRunFrom_ >= 0) {
      endRemoteRun(&context);  // it could not go: back to the model the chat had
    }
    pendingQuestion_.clear();
  } else if (remoteRunFrom_ >= 0 && remoteRunStarted_ && !running && !waitingForUser && queuedCalls_.empty()) {
    endRemoteRun(&context);  // the offered run is over: the chat goes on with the model it had
  }
  bool confirmed = sendConfirmed_;
  sendConfirmed_ = false;
  if ((enter || clicked || confirmed) && resting && !running && !waitingForUser && !input_.empty()) {
    resting_ = false, sendWhenLoaded_ = true;  // the question stays in the box while the model loads
    enter = clicked = confirmed = false;
  }
  if (sendWhenLoaded_ && (!provider->builtin || engine_.state() == Engine::State::Ready || engine_.state() == Engine::State::Failed)) {
    sendWhenLoaded_ = false;  // loaded: it goes; if the model could not start, the question stays in the box
    confirmed = builtinReady;
  }
  if ((enter || clicked || confirmed) && !running && !waitingForUser && !input_.empty() && builtinReady) {
    if (!remoteAllowed(*provider)) {
      pendingRemote_ = provider->baseUrl;
      wantRemote_ = true;
    } else {
      send(context, input_);
      input_.clear();
      focusInput_ = true;
    }
  }
  drawMention(context, mentionX_, mentionY_, mentionWidth_);
  theme::endPanel();
}

void AssistantPanel::dialogs() {
  modelLists_.poll();  // also when the panel itself is not drawn: the settings window asks for lists too
  download_.poll();
  embedDownload_.poll();
  engine_.poll();
  embedEngine_.poll();
  if (!drawnThisFrame_) {  // the panel is closed: stop the answer and give the memory back
    request_.cancel();
    firstPass_.cancel(), firstPassPending_ = false;
    translation_.cancel(), translating_ = false;
    engine_.stop();
    embedWorker_.cancel();
    embedEngine_.stop();
    embedCacheFor_.clear();
  }
  // The built-in model is not needed while nobody asks it anything: after ten quiet minutes the helper process lets go of the model's
  // memory. The next question starts it again (the chats are sent whole every time, so nothing is lost; only the first answer
  // is slower, as the prompt has to be read again).
  bool busyNow = request_.running() || firstPassPending_ || translating_ || !streaming_.empty() || waitingBuild_ || pendingEditActive_ || !pendingRun_.empty();
  if (busyNow || engine_.state() != Engine::State::Ready) lastBusyAt_ = ImGui::GetTime();
  else if (ImGui::GetTime() - lastBusyAt_ > 600) engine_.stop(), resting_ = true, lastBusyAt_ = ImGui::GetTime();
  drawnThisFrame_ = false;
  firstStartDialog();
  settingsDialog();
  inspectorDialog();
  remoteDialog();
  historyDialog();
}

const char* AssistantPanel::offReason() const {
  if (aiOffForThisRun()) return T("VCSIDE was started without AI (--no-ai or VCSIDE_NO_AI): no AI tool runs until it is started again without it.");
  if (projectWithoutAi_) return T("This project is set up without AI (Project settings): no AI tool runs while it is open.");
  if (settings_.off) return T("AI tools are turned off in every project (Settings > Assistant).");
  return nullptr;
}

void AssistantPanel::firstStartDialog() {
  if (settings_.asked || !aiOn()) return;  // asked once AI may be used
  FirstStartChoice& choice = firstStart_;
  bool &opened = choice.opened, &chat = choice.chat, &agent = choice.agent, &completion = choice.completion, &explain = choice.explain;
  if (!opened) ImGui::OpenPopup("###assistant_first"), opened = true;
  char title[96];
  snprintf(title, sizeof title, "%s###assistant_first", T("AI tools"));
  if (!theme::beginModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;  // as big as its text and buttons
  // the text and the checkboxes' labels wrap to one width, so no label sets the window wider than the rest
  const float wrapWidth = theme::em(460);
  ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + wrapWidth);
  ImGui::TextUnformatted(T("VCSIDE can include optional AI tools. Nothing is sent anywhere and nothing is installed unless you turn them on and set up a model. You can change this at any time in the Assistant settings."));
  ImGui::PopTextWrapPos();
  ImGui::Spacing();
  wrappedCheckbox(T("Chat (ask about your project and the 2600)"), &chat, wrapWidth);
  wrappedCheckbox(T("Agent (reads project files, proposes edits, builds when you allow it)"), &agent, wrapWidth);
  wrappedCheckbox(T("Explain errors (a button in Problems and in the assistant)"), &explain, wrapWidth);
  ImGui::BeginDisabled();
  wrappedCheckbox(T("Extra code completion (coming later)"), &completion, wrapWidth);
  ImGui::EndDisabled();
  ImGui::Spacing();
  if (theme::dialogButton(T("Use none"))) {
    settings_.asked = true, settings_.chat = false;
    changed_ = true, opened = false;
    ImGui::CloseCurrentPopup();
  }
  ImGui::SameLine();
  if (theme::primaryButton(T("Use the selected"))) {
    settings_.asked = true, settings_.chat = chat, settings_.agent = chat && agent, settings_.explainErrors = chat && explain;
    settings_.guided = smallBySize();
    changed_ = true, opened = false;
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

// A box that is em(n) wide, but never wider than what is left of the row once its label is beside it: at any zoom the label stays inside.
static float fitWidth(float wanted, const char* label) {
  float room = ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(label, nullptr, true).x - ImGui::GetStyle().ItemInnerSpacing.x - ImGui::GetStyle().ScrollbarSize;
  return std::max(theme::em(24), std::min(wanted, room));
}

// The key goes to the system's secret store; the window shows only its last four characters.
// Where the service's key comes from, chosen first, and then only the fields of that way: the key saved by VCSIDE (in the
// system's secret store or the file), or an environment variable whose name is given.
void AssistantPanel::keyControls(Provider& provider, float wrapWidth) {
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(T("API key:"));
  ImGui::SameLine();
  if (ImGui::RadioButton(T("Saved by VCSIDE"), !provider.keyFromEnvironment)) provider.keyFromEnvironment = false, changed_ = true, keyMasks_.clear(), modelLists_.forgetKeys();
  ImGui::SameLine();
  if (ImGui::RadioButton(T("From an environment variable"), provider.keyFromEnvironment)) provider.keyFromEnvironment = true, changed_ = true, keyMasks_.clear(), modelLists_.forgetKeys();
  ImGui::Indent();
  if (provider.keyFromEnvironment) environmentKeyControls(provider, wrapWidth);
  else savedKeyControls(provider);
  ImGui::Unindent();
}

void AssistantPanel::environmentKeyControls(Provider& provider, float wrapWidth) {
  ImGui::SetNextItemWidth(fitWidth(theme::em(200), T("Variable name")));
  std::string example = (provider.preset.empty() ? std::string("MY_SERVICE") : provider.preset) + "_API_KEY";  // "NVIDIA_API_KEY"
  std::transform(example.begin(), example.end(), example.begin(), [](unsigned char c) { return (char)std::toupper(c); });
  if (ImGui::InputTextWithHint(T("Variable name"), example.c_str(), &provider.keyEnv)) changed_ = true, modelLists_.forgetKeys();
  const char* value = provider.keyEnv.empty() ? nullptr : std::getenv(provider.keyEnv.c_str());
  if (provider.keyEnv.empty()) ImGui::TextDisabled("%s", T("Type the name of the variable that holds the key, not the key."));
  else if (value && *value) ImGui::TextDisabled("%s", F("{0} holds a key: {1}", {provider.keyEnv, maskKey(value)}).c_str());
  else ImGui::TextColored(theme::colv(theme::Role::MsgWarning), "%s", F("{0} is not set where VCSIDE is running.", {provider.keyEnv}).c_str());
#ifdef __APPLE__
  ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + wrapWidth);
  ImGui::TextDisabled("%s", T("An app opened from the Finder or the Dock does not get the variables of your shell: start VCSIDE from a terminal for this to work."));
  ImGui::PopTextWrapPos();
#else
  (void)wrapWidth;
#endif
}

void AssistantPanel::savedKeyControls(Provider& provider) {
  (void)N_("a file only you can read");  // a name secretStoreName() gives, translated where it is shown
  // asked of the secret store every couple of seconds, not every frame
  double now = ImGui::GetTime();
  KeyMask& cached = keyMasks_[provider.name];
  if (now - cached.at > 2.0) {
    std::string stored;
    cached.at = now, cached.present = loadSecret(provider.name, &stored), cached.mask = cached.present ? maskKey(stored) : "";
  }
  bool has = cached.present;
  if (has) ImGui::TextDisabled("%s", F("Key saved in {0}: {1}", {T(secretStoreName()), cached.mask}).c_str());
  else ImGui::TextDisabled("%s", secretsPersistent() ? T("No key saved.") : T("No key saved (it will be kept for this session only)."));
  ImGui::SetNextItemWidth(fitWidth(theme::em(260), T("API key")));
  // a saved key shows in the box as asterisks and its last four characters; typing replaces it
  std::string savedHint = has ? "************" + cached.mask.substr(std::min<size_t>(3, cached.mask.size())) : std::string();
  ImGui::InputTextWithHint(T("API key"), savedHint.c_str(), &keyInput_, ImGuiInputTextFlags_Password);
  // the buttons go under the box, never beside it: at any zoom the row cannot grow past the window
  ImGui::BeginDisabled(keyInput_.empty());
  if (theme::dialogButton(T("Save key"), ImVec2(0, 0), true)) {
    saveSecret(provider.name, keyInput_);
    std::fill(keyInput_.begin(), keyInput_.end(), '\0');
    keyInput_.clear();
    keyMasks_.clear(), modelLists_.forgetKeys();  // asked again at once: the list of models can be had now
  }
  ImGui::EndDisabled();
  if (has) {
    ImGui::SameLine();
    if (theme::dialogButton(T("Remove key"), ImVec2(0, 0), true)) removeSecret(provider.name), keyMasks_.clear(), modelLists_.forgetKeys();
  }
}

// Where every key is kept: the system's secret store (the default) or a file of VCSIDE's settings that only this account
// can read. Changing it moves the saved keys across.
void AssistantPanel::keyStoreChoice(float wrapWidth) {
  bool inFile = settings_.keysInFile;
  if (wrappedCheckbox(T("Keep API keys in a file only you can read, not in the system's secret store"), &inFile, wrapWidth)) {
    std::vector<std::string> accounts;
    for (auto& provider : settings_.providers)
      if (!provider.builtin) accounts.push_back(provider.name);
    if (!inFile) useSecretFile(false);  // the move reads the file and writes to the system's store
    moveSecrets(accounts, inFile);
    useSecretFile(inFile);
    settings_.keysInFile = inFile, changed_ = true;
    keyMasks_.clear(), modelLists_.forgetKeys();
  }
  ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + wrapWidth);
  ImGui::TextDisabled("%s", T("The system never asks for a key in that file, but any program you run can read it."));
  ImGui::PopTextWrapPos();
}

void AssistantPanel::settingsDialog() {
  bool& opened = settingsOpen_;
  if (wantSettings_) ImGui::OpenPopup("###assistant_settings"), wantSettings_ = false, opened = true, openProvider_ = settings_.active;
  if (!opened) return;
  char title[96];
  snprintf(title, sizeof title, "%s###assistant_settings", T("Assistant settings"));
  // wide enough for the text's wrap width (em(560) below) and a scrollbar; as tall as the window allows, or as its few lines
  // while AI is off (0: fitted to them)
  ImVec2 workSize = ImGui::GetMainViewport()->WorkSize;
  ImGui::SetNextWindowSize(ImVec2(theme::em(560) + theme::em(16) * 3 + ImGui::GetStyle().ScrollbarSize, aiOn() ? workSize.y * 0.85f : 0.0f), ImGuiCond_Appearing);
  bool open = true;
  if (!theme::beginModal(title, &open)) {
    if (!open) opened = false;
    return;
  }
  // every text in this window wraps to the same width, long labels of checkboxes included
  const float wrapWidth = std::max(theme::em(200), std::min(theme::em(560), ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ScrollbarSize - ImGui::GetStyle().WindowPadding.x));
  ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + wrapWidth);
  if (detecting_ && detectFuture_.valid() && detectFuture_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    auto found = detectFuture_.get();
    detecting_ = false;
    int added = 0;
    for (auto& provider : found) {
      bool known = false;
      for (auto& existing : settings_.providers) known = known || existing.baseUrl == provider.baseUrl;
      if (!known) settings_.providers.push_back(provider), added++;
    }
    detectNote_ = found.empty() ? T("No local model server answered.") : F("{0} found, {1} added.", {std::to_string(found.size()), std::to_string(added)});
    changed_ = true;
  }
  auto closeButton = [&] {
    if (theme::primaryButton(T("Close")) || theme::dialogEscape()) {
      opened = false;
      ImGui::CloseCurrentPopup();
    }
  };
  // Above everything else: the switch that turns every AI tool off. While AI is off, the window shows only this.
  theme::dialogHeading(T("AI in VCSIDE"));
  const char* offLabel = T("Turn off every AI tool, in every project");
  if (aiOffForThisRun()) {
    bool alwaysOn = true;
    ImGui::BeginDisabled();
    wrappedCheckbox(offLabel, &alwaysOn, wrapWidth);
    ImGui::EndDisabled();
  } else if (wrappedCheckbox(offLabel, &settings_.off, wrapWidth)) {
    changed_ = true;
  }
  if (!aiOn()) {
    ImGui::TextDisabled("%s", offReason());
    ImGui::TextDisabled("%s", T("Nothing of the assistant runs: no panel, no explanations, no model in memory, nothing sent to a service."));
    ImGui::Spacing();
    closeButton();
    ImGui::PopTextWrapPos();
    ImGui::EndPopup();
    return;
  }
  theme::dialogHeading(T("Features"));
  if (wrappedCheckbox(T("Chat panel"), &settings_.chat, wrapWidth)) changed_ = true, settings_.asked = true;
  if (wrappedCheckbox(T("Agent (reads project files, proposes edits, builds when you allow it)"), &settings_.agent, wrapWidth))
    settings_.guided = smallBySize(), changed_ = true;  // Guided or Agent by the model's size; the panel's menu changes it
  if (wrappedCheckbox(T("Explain errors (a button in Problems and in the assistant)"), &settings_.explainErrors, wrapWidth)) changed_ = true;
  if (wrappedCheckbox(T("Work in English: translate my questions and the answers (code and names are not translated). Only for small and local models"), &settings_.workInEnglish, wrapWidth)) changed_ = true;
  if (ImGui::IsItemHovered())
    ImGui::SetTooltip("%s", T("The reference, the project index and most models work best in English. Your question goes to the model in English and its answer comes back in your language; code, registers, labels and file names are never translated. Each translation takes a few seconds."));
  if (wrappedCheckbox(T("Search the project by meaning (a small model, downloaded once)"), &settings_.smartSearch, wrapWidth)) changed_ = true;
  if (settings_.smartSearch) ImGui::TextDisabled("%s", T("Each part of your project is turned into numbers on this computer; the numbers stay in the application's data folder, not in your project."));
  ImGui::SetNextItemWidth(fitWidth(theme::em(140), T("Token budget for remote models (0 = none)")));
  if (ImGui::InputInt(T("Token budget for remote models (0 = none)"), &settings_.budgetTokens, 10000, 100000)) settings_.budgetTokens = std::max(0, settings_.budgetTokens), changed_ = true;
  if (settings_.budgetTokens > 0) ImGui::TextDisabled("%s", F("Used in this session: {0}", {std::to_string(spentTokens_)}).c_str());
  if (settings_.agent && wrappedCheckbox(T("Use the model's own tool calls when it has them (otherwise the tools are asked for in text)"), &settings_.nativeTools, wrapWidth)) changed_ = true;
  if (settings_.agent) {
    const char* profiles[] = {T("Read only"), T("Read and propose edits"), T("Also build and run (each time you are asked)")};
    ImGui::SetNextItemWidth(fitWidth(theme::em(320), T("Tools")));
    if (ImGui::BeginCombo(T("Tools"), profiles[settings_.toolProfile])) {
      for (int i = 0; i < 3; i++)
        if (ImGui::Selectable(profiles[i], i == settings_.toolProfile)) settings_.toolProfile = i, changed_ = true;
      ImGui::EndCombo();
    }
    ImGui::TextDisabled("%s", T("The agent can only see this project's folder. Every edit waits for your click; building and running ask first."));
  }
  ImGui::TextDisabled("%s", T("Nothing is sent anywhere until a model is chosen below and you send a message."));
  theme::dialogHeading(T("Models"));
  ImGui::TextWrapped("%s", T("A local server (llama.cpp's llama-server, Ollama, LM Studio) keeps everything on this computer. A service that needs a key keeps it in the system's secret store, or in a file only you can read."));
  if (theme::dialogButton(T("Detect local servers"))) {
    detecting_ = true;
    detectNote_.clear();
    detectFuture_ = std::async(std::launch::async, [] { return detectLocalServers(); });
  }
  if (detecting_ || !detectNote_.empty()) {  // (a SameLine with nothing after it would pull the next row up beside the button)
    ImGui::SameLine();
    ImGui::TextUnformatted(detecting_ ? T("Looking...") : detectNote_.c_str());
  }
  if (!catalogLoaded_) {
    catalog_ = loadCatalog(dataDir() + "/assistant/models.json");
    catalogLoaded_ = true;
  }
  if (!knownLoaded_) known_ = loadKnownProviders(dataDir() + "/assistant/providers.json"), knownLoaded_ = true;
  int removeIndex = -1;
  for (size_t i = 0; i < settings_.providers.size(); i++) {
    Provider& provider = settings_.providers[i];
    ImGui::PushID((int)i);
    // one service open at a time (the others show only their name and model, selected or not)
    if (i == 0) ImGui::Spacing();
    if (ImGui::RadioButton("##active", settings_.active == (int)i)) settings_.active = (int)i, changed_ = true;
    ImGui::SameLine();
    {
      std::string heading = provider.builtin ? std::string(T("Built-in model")) : provider.name.empty() ? std::string(T("(no name)")) : provider.name;
      if (!provider.model.empty()) heading += "   -   " + provider.model;
      ImGui::SetNextItemOpen(openProvider_ == (int)i, ImGuiCond_Always);
      bool shown = ImGui::CollapsingHeader((heading + "###provider").c_str());
      if (ImGui::IsItemToggledOpen()) openProvider_ = shown ? (int)i : -1;
      if (!shown) {
        ImGui::PopID();
        continue;
      }
    }
    if (provider.builtin) {
      ImGui::TextWrapped("%s", T("Runs on this computer; no server to set up."));
      modelCombo(provider, T("Model"), fitWidth(theme::em(320), T("Model")));
      ImGui::SetNextItemWidth(fitWidth(theme::em(120), T("Context tokens")));
      changed_ |= ImGui::InputInt(T("Context tokens"), &provider.contextTokens, 1024, 8192);
      provider.contextTokens = std::clamp(provider.contextTokens, 1024, 1 << 20);
      if (memoryLockHelps()) {
        if (ImGui::Checkbox(T("Reserve memory for the model"), &provider.lockMemory))
          changed_ = true, engine_.stop();  // it starts again with the setting
        // what it does and what it costs, with the memory it holds: the model's file
        int64_t modelBytes = 0;
        if (const CatalogModel* listed = catalogModel(provider.model)) modelBytes = listed->bytes;
        else if (std::string own = ownModelFile(provider); !own.empty()) {
          std::error_code missing;
          auto size = std::filesystem::file_size(own, missing);
          if (!missing) modelBytes = (int64_t)size;
        }
        if (modelBytes > 0)
          ImGui::TextDisabled("%s", F("While the model is loaded (with the assistant panel open, until ten minutes pass without a question), the {0} it takes are kept for it alone: the system cannot give them to other programs or move them to disk.", {formatBytes(modelBytes)}).c_str());
        else
          ImGui::TextDisabled("%s", T("While the model is loaded (with the assistant panel open, until ten minutes pass without a question), the memory it takes is kept for it alone: the system cannot give it to other programs or move it to disk."));
        ImGui::TextDisabled("%s", T("So it answers just as fast even when other programs use a lot of memory. In exchange, those programs have less left, and if it is not enough for them, they are the ones that slow down."));
        if (provider.lockMemory && engine_.lockRefused())
          ImGui::TextColored(theme::colv(theme::Role::MsgWarning), "%s", T("The system did not allow all of that memory to be reserved, so the model runs as if this option were off. (macOS limits it with the setting vm.user_wire_limit; Linux, with ulimit -l.)"));
      } else {
        // a Mac with Apple silicon: shown off and greyed, with the reason; a setting saved as on is kept and not used
        bool off = false;
        ImGui::BeginDisabled();
        ImGui::Checkbox(T("Reserve memory for the model"), &off);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled)) {
          ImGui::BeginTooltip();
          ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30);
          ImGui::TextUnformatted(T("On a Mac with Apple silicon the model runs on the GPU, and the GPU already keeps the memory the model takes for it alone: the system does not give it to other programs or move it to disk. This option would change nothing, so it stays off. On a Mac with an Intel processor, on Windows and on Linux, it can be turned on."));
          ImGui::PopTextWrapPos();
          ImGui::EndTooltip();
        }
        ImGui::TextDisabled("%s", T("Not needed on this Mac: the GPU already keeps the model's memory for it alone."));
      }
      ImGui::TextDisabled("%s", F("Models are kept in {0}", {modelsDir()}).c_str());
      const CatalogModel* chosen = catalogModel(provider.model);
      if (chosen && isInstalled(*chosen) && theme::dialogButton(T("Delete the downloaded model"), ImVec2(0, 0), true)) {
        engine_.stop();
        std::error_code ignored;
        std::filesystem::remove(modelPath(*chosen), ignored);
      }
      if (!engine_.available()) ImGui::TextColored(theme::colv(theme::Role::MsgWarning), "%s", T("This build does not include the language-model helper."));
      ImGui::PopID();
      continue;
    }
    ImGui::SetNextItemWidth(fitWidth(theme::em(200), T("Name")));
    changed_ |= ImGui::InputText(T("Name"), &provider.name);
    ImGui::SetNextItemWidth(fitWidth(theme::em(360), T("Address")));
    changed_ |= ImGui::InputText(T("Address"), &provider.baseUrl);
    modelLists_.request(provider);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(T("Model"));
    ImGui::SameLine();
    modelPicker(provider, "##settingsmodel", fitWidth(theme::em(320), T("Model")) - ImGui::GetFrameHeight() * 2, true);
    {  // how the list is doing, in words
      const ModelLists::Entry& entry = modelLists_.of(provider);
      if (entry.fetching) ImGui::TextDisabled("%s", T("Asking the service for its models..."));
      else if (entry.fetched && entry.error.empty()) ImGui::TextDisabled("%s", F("{0} models available", {std::to_string(entry.ids.size())}).c_str());
      else if (!entry.error.empty()) ImGui::TextColored(theme::colv(theme::Role::MsgWarning), "%s", listMessage(entry.error).c_str());
      else if (modelLists_.needsKey(provider)) ImGui::TextDisabled("%s", T("Save an API key below and the list of models appears here."));
    }
    // wide enough for the longer choice and the arrow
    float protocolWidth = ImGui::CalcTextSize("OpenAI chat completions").x + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetFrameHeight();
    ImGui::SetNextItemWidth(fitWidth(protocolWidth, T("Protocol")));
    if (ImGui::BeginCombo(T("Protocol"), provider.dialect == "anthropic" ? "Anthropic Messages" : "OpenAI chat completions")) {
      if (ImGui::Selectable("OpenAI chat completions", provider.dialect != "anthropic")) provider.dialect = "openai", changed_ = true;
      if (ImGui::Selectable("Anthropic Messages", provider.dialect == "anthropic")) {
        provider.dialect = "anthropic", changed_ = true;
        if (provider.baseUrl.find("11434") != std::string::npos || provider.baseUrl.empty()) provider.baseUrl = "https://api.anthropic.com/v1";
      }
      ImGui::EndCombo();
    }
    if (!provider.isLocal()) {
      for (auto& known : known_)
        if (known.id == provider.preset && !known.keyPage.empty()) {
          ImGui::TextDisabled("%s", F("{0} gives the key at {1}", {known.name, known.keyPage}).c_str());
          if (theme::dialogButton(T("Open"), ImVec2(0, 0), true)) SDL_OpenURL(known.keyPage.c_str());
        }
    }
    keyControls(provider, wrapWidth);
    ImGui::SetNextItemWidth(fitWidth(theme::em(120), T("Context tokens")));
    changed_ |= ImGui::InputInt(T("Context tokens"), &provider.contextTokens, 1024, 8192);
    provider.contextTokens = std::clamp(provider.contextTokens, 1024, 1 << 20);
    if (!provider.isLocal()) {
      ImGui::TextColored(theme::colv(theme::Role::MsgWarning), "%s", T("Remote: your messages and attached code leave this computer."));
      bool ask = !provider.trusted;
      if (ImGui::Checkbox(T("Ask before sending to it"), &ask)) provider.trusted = !ask, changed_ = true;
    }
    if (theme::dialogButton(T("Remove"), ImVec2(0, 0), true)) removeIndex = (int)i;
    ImGui::PopID();
  }
  if (removeIndex >= 0) {
    settings_.providers.erase(settings_.providers.begin() + removeIndex);
    if (settings_.active >= (int)settings_.providers.size()) settings_.active = 0;
    openProvider_ = -1;
    changed_ = true;
  }
  ImGui::Separator();
  keyStoreChoice(wrapWidth);
  if (!knownLoaded_) known_ = loadKnownProviders(dataDir() + "/assistant/providers.json"), knownLoaded_ = true;
  if (theme::dialogButton(T("Add a service..."))) ImGui::OpenPopup("##addservice");
  if (ImGui::BeginPopup("##addservice")) {
    for (auto& known : known_) {
      if (ImGui::Selectable(known.name.c_str())) {
        Provider made = providerFrom(known);
        std::string base = made.name;
        for (int number = 2;; number++) {  // each name once: the key is kept under it
          bool taken = false;
          for (auto& existing : settings_.providers) taken = taken || existing.name == made.name;
          if (!taken) break;
          made.name = base + " " + std::to_string(number);
        }
        settings_.providers.push_back(made);
        settings_.active = (int)settings_.providers.size() - 1;
        openProvider_ = settings_.active;
        changed_ = true;
      }
      if (ImGui::IsItemHovered() && !known.note.empty()) ImGui::SetTooltip("%s", T(known.note.c_str()));  // the notes are in the catalogs too (tools/i18n_check.py reads them)
    }
    ImGui::EndPopup();
  }
  {
    float needed = ImGui::CalcTextSize(T("Add a model server")).x + theme::em(4);  // the button's padding and the gap, with room to spare
    float rightEdge = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;  // the row's end (the cursor is at its start)
    if (rightEdge - ImGui::GetItemRectMax().x - ImGui::GetStyle().ItemSpacing.x > needed) ImGui::SameLine();
  }
  if (theme::dialogButton(T("Add a model server"))) {
    settings_.providers.push_back(Provider());
    openProvider_ = (int)settings_.providers.size() - 1;
    changed_ = true;
  }
  ImGui::Spacing();
  closeButton();
  ImGui::PopTextWrapPos();
  ImGui::EndPopup();
}

void AssistantPanel::inspectorDialog() {
  if (wantInspector_) ImGui::OpenPopup("###assistant_inspector"), wantInspector_ = false;
  char title[96];
  snprintf(title, sizeof title, "%s###assistant_inspector", T("Last request, exactly as sent"));
  if (!theme::beginModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
  std::string pretty = nlohmann::json::parse(lastRequest_, nullptr, false).dump(2);
  ImGui::BeginChild("request", ImVec2(theme::em(640), theme::em(380)), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
  ImGui::TextUnformatted(pretty.c_str());
  ImGui::EndChild();
  if (theme::dialogButton(T("Copy"))) ImGui::SetClipboardText(pretty.c_str());
  ImGui::SameLine();
  if (theme::primaryButton(T("Close")) || theme::dialogEscape()) ImGui::CloseCurrentPopup();
  ImGui::EndPopup();
}

void AssistantPanel::remoteDialog() {
  if (wantRemote_) ImGui::OpenPopup("###assistant_remote"), wantRemote_ = false;
  char title[96];
  snprintf(title, sizeof title, "%s###assistant_remote", T("Send to a remote server?"));
  if (!theme::beginModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;  // as big as its text and buttons
  ImGui::PushTextWrapPos(theme::em(460));
  ImGui::TextUnformatted(F("This model runs on {0}, not on this computer. Your messages, and the file, selection, build output and parts of your project that go with them, will be sent there.", {pendingRemote_}).c_str());
  ImGui::PopTextWrapPos();
  ImGui::Checkbox(T("Don't ask again for this server"), &remoteDontAsk_);
  if (theme::primaryButton(T("Send to it"))) {
    remoteConfirmed_.insert(pendingRemote_);
    if (remoteDontAsk_) {  // kept in the settings; the server's entry there can ask again
      for (auto& provider : settings_.providers)
        if (provider.baseUrl == pendingRemote_) provider.trusted = true;
      changed_ = true;
    }
    remoteDontAsk_ = false;
    sendConfirmed_ = true;
    ImGui::CloseCurrentPopup();
  }
  ImGui::SameLine();
  if (theme::dialogButton(T("Cancel")) || theme::dialogEscape()) ImGui::CloseCurrentPopup();
  ImGui::EndPopup();
}

void AssistantPanel::historyDialog() {
  if (wantHistory_) ImGui::OpenPopup("###assistant_history"), wantHistory_ = false;
  char title[96];
  snprintf(title, sizeof title, "%s###assistant_history", T("Chats of this project"));
  if (!theme::beginModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
  if (projectDir_.empty()) {
    ImGui::TextUnformatted(T("Open a project to keep chats."));
  } else {
    ChatStore store = chatStore(projectDir_);
    auto items = store.list();
    if (items.empty()) ImGui::TextUnformatted(T("No saved chats yet."));
    ImGui::BeginChild("chats", ImVec2(theme::em(520), theme::em(260)), ImGuiChildFlags_Borders);
    for (auto& item : items) {
      ImGui::PushID((item.id + (item.archived ? "a" : "")).c_str());
      std::string label = (item.title.empty() ? item.id : item.title) + (item.archived ? std::string("  [") + T("archived") + "]" : "");
      if (ImGui::Selectable(label.c_str(), item.id == chat_.id)) {
        Chat loaded;
        if (store.load(item.id, item.archived, &loaded)) openSavedChat(loaded);
      }
      ImGui::SameLine(ImGui::GetContentRegionAvail().x - theme::em(120));
      if (!item.archived && theme::dialogButton(T("Archive"), ImVec2(0, 0), true)) {
        store.archive(item.id);
        ImGui::PopID();
        break;
      }
      ImGui::SameLine();
      if (theme::dialogButton(T("Delete"), ImVec2(0, 0), true)) {
        store.remove(item.id, item.archived);
        storeActiveTab();
        for (size_t t = 0; t < tabs_.size(); t++)
          if (tabs_[t].chat.id == item.id) {
            closeTab((int)t);
            break;
          }
        ImGui::PopID();
        break;
      }
      ImGui::PopID();
    }
    ImGui::EndChild();
  }
  if (theme::primaryButton(T("Close")) || theme::dialogEscape()) ImGui::CloseCurrentPopup();
  ImGui::EndPopup();
}

}  // namespace vcs::assistant
