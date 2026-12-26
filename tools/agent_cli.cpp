// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Juan Sánchez Jurado
// Runs the assistant's Agent mode outside the IDE, against a model server, to measure it (tools/assistant_eval):
//   vcside_agent <project.vcsproj> <file, relative> "<request>" --url <server /v1> [--model ID] [--data DIR] [--context N]
//                [--large] [--prompted] [--cursor LINE] [--no-assemble] [--reasoning off|low|medium|high]
// --model is a catalogue id or the model's file name (data/assistant/models.json): without --reasoning the model reasons at its
// entry's "agent_reasoning", as in the panel's Agent mode.
// With VCSIDE_AGENT_PROVIDER=<name>, the requests go to that service as saved in VCSIDE's settings instead of --url, the way the
// panel sends them in Agent mode (its address, key, window and reasoning level; --model and --reasoning still choose; the kit by
// the size in the model's name, the settings' tools): to measure a remote model against the small local ones.
// It drives the same run the panel drives (src/assistant/agent.h): the same system prompt, first message, tools, limits,
// reminders and checks, with the answers streamed through the same request code. Where the panel asks the user, it says yes:
// every change that reaches the user is applied, every build runs. It works on the project in place, so give it a copy.
// Prints one JSON object: the outcome, the calls, what the run sent back to the model, the tokens and the conversation.
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>

#include <nlohmann/json.hpp>

#include "assemble_check.h"
#include "assistant/agent.h"
#include "assistant/context_items.h"
#include "assistant/creative_tools.h"
#include "assistant/domain_checks.h"
#include "assistant/edits.h"
#include "assistant/grounding.h"
#include "assistant/models.h"
#include "assistant/project_index.h"
#include "assistant/prompt.h"
#include "assistant/provider.h"
#include "assistant/tool_schema.h"
#include "assistant/tools.h"
#include "kb.h"
#ifdef __APPLE__
#include "platform/apple_backends.h"
#endif
#include "project.h"
#include "saved_service.h"
#include "toolchain.h"

using namespace vcs;
using namespace vcs::assistant;
namespace fs = std::filesystem;

static std::string readAll(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::stringstream text;
  text << in.rdbuf();
  return text.str();
}

static double secondsSince(std::chrono::steady_clock::time_point start) { return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(); }

int main(int argc, char** argv) {
  if (argc < 4) {
    std::fprintf(stderr, "usage: vcside_agent <project.vcsproj> <file> \"<request>\" --url U [--model ID] [--data DIR] [--context N] [--large] [--prompted] [--cursor LINE] [--no-assemble] [--reasoning off|low|medium|high]\n");
    return 2;
  }
  std::string url, model = "model", dataDir = "data";
  int window = 16384, cursorLine = 1;
  bool large = false, prompted = false, assemble = true;
  std::string reasoning;
  for (int i = 4; i < argc; i++) {
    std::string flag = argv[i];
    if (flag == "--large") large = true;
    else if (flag == "--prompted") prompted = true;
    else if (flag == "--no-assemble") assemble = false;
    else if (i + 1 < argc && flag == "--url") url = argv[++i];
    else if (i + 1 < argc && flag == "--model") model = argv[++i];
    else if (i + 1 < argc && flag == "--data") dataDir = argv[++i];
    else if (i + 1 < argc && flag == "--context") window = std::atoi(argv[++i]);
    else if (i + 1 < argc && flag == "--reasoning") reasoning = argv[++i];
    else if (i + 1 < argc && flag == "--cursor") cursorLine = std::atoi(argv[++i]);
  }
  const char* savedName = std::getenv("VCSIDE_AGENT_PROVIDER");
  const bool saved = savedName && *savedName;
  if (url.empty() && !saved) return std::fprintf(stderr, "--url is needed\n"), 2;
  std::string error;
  Project project;
  if (!project.load(argv[1], &error)) return std::fprintf(stderr, "project: %s\n", error.c_str()), 1;
  KnowledgeBase kb;
  if (!kb.load(dataDir + "/kb", &error)) return std::fprintf(stderr, "knowledge base: %s\n", error.c_str()), 1;
  Toolchain toolchain;
  toolchain.detect();
  ProjectIndex index;
  index.update(project.dir);
  const std::string question = argv[3], fileRelative = argv[2];
  const std::string fileName = fs::path(fileRelative).filename().string();

  // the service: VCSIDE's own helper (low temperature; no reasoning unless --reasoning gives a level, as the panel's menu does); a
  // small model unless --large. Or a service saved in VCSIDE, as the panel sends to it.
  Provider provider;
  AgentSetup setup;
  bool limited = false;  // the service's limit is requests a minute: the panel gives each request more
  if (saved) {
#ifdef __APPLE__
    registerAppleBackends();  // https, as in the app
#endif
    Settings assistant;
    if (!savedService(savedName, &provider, &assistant, &error)) return std::fprintf(stderr, "%s\n", error.c_str()), 2;
    if (model != "model") provider.model = model;
    if (!reasoning.empty()) provider.reasoning = reasoning;
    window = provider.contextTokens;
    for (const KnownProvider& known : loadKnownProviders((fs::path(dataDir) / "assistant" / "providers.json").string()))
      if (!provider.preset.empty() && known.id == provider.preset) limited = known.limitedByRequests;
    setup.small = !large && smallByName(provider.model) == 1;  // as the panel's smallModel
    setup.toolProfile = assistant.toolProfile;
    setup.native = !prompted && assistant.nativeTools;
  } else {
    provider.baseUrl = url, provider.model = model, provider.dialect = "openai", provider.builtin = true, provider.contextTokens = window;
    provider.reasoning = reasoning;
    if (provider.reasoning.empty()) {  // none given: the catalogue's level for Agent mode, as the panel sends it
      std::vector<CatalogModel> catalog = loadCatalog((fs::path(dataDir) / "assistant" / "models.json").string());
      if (const CatalogModel* listed = findCatalogModel(catalog, model)) provider.reasoning = listed->agentReasoning;
    }
    setup.small = !large;
    setup.toolProfile = 2;
    setup.native = !prompted;
  }
  setup.creative = wantsCreativeTools(question, fileRelative);
  setup.openFile = fileRelative, setup.request = question;
  const std::string systemText = assistantSystemPrompt(readAll(fs::path(dataDir) / "assistant" / "system.txt"), true, setup, fileRelative, false);
  nlohmann::json tools = setup.native ? nativeTools(toolNames(setup.toolProfile, agentToolSet(setup), setup.creative), false, agentToolSet(setup) == 1) : nlohmann::json::array();

  // what the panel gives the tools and the checks
  GroundingContext grounding;
  grounding.format = project.format, grounding.tv = project.tv, grounding.batariBasic = project.language == Language::BatariBasic;
  ToolEnv env;
  env.projectDir = project.dir;
  env.kb = &kb;
  env.grounding = grounding;
  env.projectInfo = std::string(grounding.batariBasic ? "batari Basic" : "DASM") + ", " + project.format + ", " + project.tv + ", " + project.main;
  sizeToolEnv(&env, window, limited);
  env.knows = [&](const std::string& word) { return index.knows(word); };
  env.findCode = [&](const std::string& query) {
    index.update(project.dir);
    std::string out;
    for (auto& hit : index.search(query, 4)) {
      std::string piece = hit.file + ":" + std::to_string(hit.firstLine) + "-" + std::to_string(hit.lastLine) + "\n" + utf8Cut(hit.text, 1200) + "\n";
      if (out.size() + piece.size() > 4000) break;
      out += piece + "\n";
    }
    return out;
  };
  ChangeChecks checks;
  checks.kb = &kb;
  checks.batariBasic = grounding.batariBasic;
  checks.inProject = [&](const std::string& word) { return index.knows(word); };
  if (assemble)
    checks.assemble = [&](const std::string& relative, const std::string& text, std::string* errors) {
      AssembleCheck check = assembleWith(project, toolchain, relative, text);
      if (!check.judged) return false;
      *errors = check.ok ? std::string() : check.errors;
      return true;
    };

  // the first message, as the panel's dispatch builds it for a new chat with the file open and the cursor on cursorLine
  Chat chat;
  {
    Attachments attachments;
    attachments.projectInfo = env.projectInfo;
    std::string notes, ignored;
    if (readProjectFile(project.dir, "VCSIDE.md", &notes, &ignored, 8192)) attachments.projectNotes = notes;
    std::string searchText = question + "   ";
    int excerptCount = 0;
    attachments.excerpts = formatExcerpts(index.search(searchText, 4, fileRelative), !attachments.projectNotes.empty(), &excerptCount);
    attachments.projectMap = index.map(searchText, 900);
    std::vector<GroundedEntry> entries = groundText(kb, question, "\n", grounding);
    attachments.grounding = groundingBlock(entries);
    int reserve = replyRoom(provider);
    int fixedTokens = (estimateTokens(systemText) + estimateTokens(attachments.projectInfo + attachments.projectNotes.substr(0, 4000) + attachments.projectMap + attachments.excerpts + attachments.grounding + question)) * 5 / 4;
    size_t chipChars = (size_t)std::clamp((window - reserve - fixedTokens) * 14 / 5, 1200, window * 2);
    std::string fileText = readAll(fs::path(project.dir) / fileRelative);
    ContextSet contextSet;
    ContextSources sources;
    sources.fileRelative = fileRelative;
    contextSet.sync(sources);
    GatheredContext gathered = gatherContext(contextSet.chips("Build errors"), {fileText, "", "", cursorLine}, project.dir, chipChars, 2400);
    attachments.fileName = gathered.fileName, attachments.fileText = gathered.fileText;
    attachments.extraFiles = gathered.extraFiles;
    std::vector<ChatMessage> history;
    std::string fileNow = gathered.fileText.empty() ? std::string() : sanitizeUtf8(fileText);
    int givenFirst = 0, givenLast = 0;
    std::string turn = fitTurn(history, &chat.start, window - reserve - promptTokens(systemText), [&](const std::string& before) {
      Attachments now = attachments;
      now.grounding = groundingBlock(entries, before);
      if (!gathered.fileText.empty()) now.fileText = filePartToSend(before, gathered.fileName, fileNow, cursorLine, gathered.fileText, &givenFirst, &givenLast);
      return userTurn(question, now, before);
    });
    ChatMessage asked{"user", question, {}, ""};
    asked.sent = turn == question ? std::string() : turn;
    chat.messages.push_back(asked);
  }

  AgentRun run;
  run.begin(setup);
  nlohmann::json report = {{"request", question}, {"file", fileRelative}, {"calls", nlohmann::json::array()}, {"answers", nlohmann::json::array()}};
  int requests = 0, promptMax = 0, completionTotal = 0, toolErrors = 0, editsApplied = 0, blocksApplied = 0;
  std::string stop;
  auto started = std::chrono::steady_clock::now();
  auto addResult = [&](const std::string& label, const std::string& text, bool isError) {
    chat.messages.push_back(toolResultMessage(label, text, isError, resultCap(window, limited)));
    if (isError) toolErrors++;
  };
  auto applyEdit = [&](const EditProposal& edit) {
    std::ofstream(edit.path, std::ios::binary) << edit.after;
    index.update(project.dir);
  };
  bool serverFailed = false;
  for (int round = 0; round < 60; round++) {
    // the request: the first one with the question, the next ones with the newest result as the turn
    std::vector<Message> messages;
    if (round == 0) messages = listMessages(systemText, {}, chat.start, chat.messages.back().sent.empty() ? chat.messages.back().content : chat.messages.back().sent);
    else messages = agentRequestMessages(systemText, chat.messages, &chat.start, window, replyRoom(provider));
    ChatRequest request;
    request.start(provider, messages, tools.empty() ? nullptr : &tools);
    std::string answer, failure;
    bool done = false, cut = false, repeated = false;
    int promptTokens = 0, completionTokens = 0;
    auto asked = std::chrono::steady_clock::now();
    while (!done) {
      for (auto& event : request.poll()) {
        if (event.kind == Event::Text) answer += event.text;
        else if (event.kind == Event::Usage) {
          if (event.promptTokens) promptTokens = event.promptTokens;
          if (event.completionTokens) completionTokens = event.completionTokens;
        } else if (event.kind == Event::ToolCall) appendNativeCall(&answer, event.text, event.arguments);
        else if (event.kind == Event::Length) cut = true;
        else if (event.kind == Event::Repeating) {  // the loop goes, as in the panel
          answer.resize(answer.size() - std::min(answer.size(), (size_t)event.promptTokens));
          repeated = true;
        } else if (event.kind == Event::Error) failure = event.text, done = true;
        else if (event.kind == Event::Done) done = true;
      }
      if (!done) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    requests++;
    promptMax = std::max(promptMax, promptTokens), completionTotal += completionTokens;
    report["answers"].push_back({{"seconds", secondsSince(asked)}, {"prompt_tokens", promptTokens}, {"completion_tokens", completionTokens}, {"cut", cut}, {"repeated", repeated}});
    if (!failure.empty()) {
      stop = "server: " + failure, serverFailed = true;
      break;
    }
    if (cut) stop = "answer cut (window full)";
    // what the panel keeps of the answer
    if (!answer.empty()) answer = indentAsmCodeBlocks(answer, kb);
    if (!answer.empty() || repeated) chat.messages.push_back({"assistant", answer + (repeated ? "\n\n[stopped: it kept repeating the same text]" : ""), {}, ""});
    if (run.toolsUsedUp() && !answer.empty() && !run.callsToRun(answer).empty()) {
      chat.messages.back().content = AgentRun::textBeforeCall(answer);
      answer = chat.messages.back().content;
    }
    std::vector<ToolCall> calls = run.toolsUsedUp() || answer.empty() ? std::vector<ToolCall>{} : run.callsToRun(answer);
    if (!calls.empty()) {
      chat.messages.back().kind = "call";
      for (auto& call : calls) {
        if (run.toolsUsedUp()) break;
        report["calls"].push_back(describeCall(call));
        AgentRun::Admission admission = run.admit(call, project.dir);
        if (admission.kind == AgentRun::Admission::Finish) {
          stop = admission.text;
          addResult("tools", run.finish(admission.text), false);
          break;
        }
        if (admission.kind == AgentRun::Admission::Reply) {
          addResult(describeCall(call), admission.text, admission.error);
          continue;
        }
        Tier tier = Tier::Read;
        toolTier(call.name, &tier);
        if (tier == Tier::Read) {
          ToolResult result = runTool(env, call);
          addResult(describeCall(call), run.readResult(call, result), result.error);
        } else if (tier == Tier::Propose) {
          ToolResult result = runTool(env, call);
          if (!result.proposed) {
            addResult(describeCall(call), result.text, true);
            continue;
          }
          std::string problems = run.reviewProposal(result.edit, checks);
          if (!problems.empty()) {
            addResult(describeCall(call), problems, true);
            continue;
          }
          applyEdit(result.edit);  // the user clicks Apply
          editsApplied++;
          addResult((result.edit.tool.empty() ? std::string("edit_file") : result.edit.tool) + " " + result.edit.relative, run.decided(result.edit, true), false);
        } else if (call.name == "build") {  // the user lets it build
          AssembleCheck check = assembleWith(project, toolchain, project.main, readAll(fs::path(project.dir) / project.main));
          addResult("build", !check.judged ? "building is not available here" : check.ok ? "The build finished with no errors." : "Build errors:\n" + check.errors, !check.judged);
        } else {
          addResult(call.name, "not available here", true);
        }
      }
      continue;
    }
    // a final answer: the run sends it back to work, or it is over
    if (repeated && run.toolsUsedUp()) stop = "it kept repeating the same text";
    std::string reminder = repeated ? run.afterRepeating() : run.afterAnswer(answer, env, checks);
    if (repeated && reminder.empty()) stop = "it kept repeating the same text";
    if (!reminder.empty()) {
      ChatMessage message;
      message.role = "user", message.kind = "result", message.content = reminder;
      chat.messages.push_back(message);
      continue;
    }
    // the edit blocks of the last answer that fit the files: the user applies them, one after another
    for (auto& block : splitBlocks(answer)) {
      EditBlock edit;
      std::string why;
      if (!block.code || parseEditBlock(block.language, block.text, &edit, &why) != EditParse::Edit) continue;
      ToolResult found = runTool(env, {"edit_file", editArguments(edit)});
      if (!found.proposed || found.edit.privileged) continue;
      applyEdit(found.edit);
      blocksApplied++;
    }
    report["final"] = answer;
    break;
  }
  report["seconds"] = secondsSince(started);
  report["requests"] = requests, report["prompt_tokens_max"] = promptMax, report["completion_tokens"] = completionTotal;
  report["repeats"] = run.repeats(), report["block_retries"] = run.blockRetries(), report["proposal_rejects"] = run.proposalRejects();
  report["stale_line_edits"] = run.staleLineEdits(), report["idle_stops"] = run.idleStops(), report["runaways"] = run.runaways();
  report["tool_errors"] = toolErrors, report["edits_applied"] = editsApplied, report["blocks_applied"] = blocksApplied;
  report["stop"] = stop;
  report["reasoning"] = provider.reasoning.empty() ? (saved ? "the service's default" : "off") : provider.reasoning;
  if (saved) report["service"] = provider.name, report["model"] = provider.model, report["small_kit"] = setup.small;
  report["outcome"] = serverFailed ? "server error" : (editsApplied + blocksApplied > 0 ? "changed" : "no change");
  nlohmann::json transcript = nlohmann::json::array();
  for (auto& message : chat.messages) transcript.push_back({{"role", message.role}, {"kind", message.kind}, {"content", message.sent.empty() || message.kind == "result" ? message.content : message.sent}});
  report["transcript"] = transcript;
  std::cout << report.dump(1, ' ', false, nlohmann::json::error_handler_t::replace) << "\n";
  return serverFailed ? 1 : 0;
}
