// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Juan Sánchez Jurado
// The agent's rules (docs/design-assistant.md, "The agent"): what VCSIDE does with each answer of the model in Agent mode, with no
// interface and no network. The panel drives a run (it streams the answers, asks the user, shows the cards) and so does
// vcside_agent, the command-line driver the benchmark measures (tools/assistant_eval): both take every decision here, so what is
// measured is what the app does. A run is one user message and the tool calls it leads to.
#pragma once
#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "assistant/grounding.h"
#include "assistant/project_index.h"
#include "assistant/prompt.h"
#include "assistant/tools.h"
#include "kb.h"

namespace vcs::assistant {

// How the run is set up: what kind of model, which tools.
struct AgentSetup {
  bool small = false;     // a model of 14 billion parameters or fewer: a short prompt, the small set of tools, one call per answer
  int toolProfile = 2;    // 0 read only, 1 read and edit, 2 all (Settings::toolProfile)
  bool native = false;    // the service's own tool calls, not a text block
  bool creative = false;  // the graphics and music tools are offered too
  std::string openFile;   // the file the user works on, relative to the project ("" none)
  std::string request;    // what the user asked (in English when it was translated)
};

// What the checks of a proposed change need.
struct ChangeChecks {
  const KnowledgeBase* kb = nullptr;
  bool batariBasic = false;
  std::function<bool(const std::string& lowerCaseWord)> inProject;  // a word the project's files have
  // The project built in a temporary copy with one file's proposed text: false if it cannot be judged that way; else *errors is
  // what the assembler said (empty: it assembled). May be empty.
  std::function<bool(const std::string& relative, const std::string& text, std::string* errors)> assemble;
};

// The tool set: 1 small model, 2 large (toolNames' `compact`).
inline int agentToolSet(const AgentSetup& setup) { return setup.small ? 1 : 2; }

// The part of the system prompt Agent mode adds: the tools and how to work. exampleFile is what its example reads and edits.
std::string agentPrompt(const AgentSetup& setup, const std::string& exampleFile);

// The whole system prompt: systemText is data/assistant/system.txt (its [[EDIT BLOCKS]] paragraph stays only in Agent mode),
// then Agent's part or Ask's rule, then the rule for a translated question.
std::string assistantSystemPrompt(const std::string& systemText, bool agentMode, const AgentSetup& setup, const std::string& exampleFile, bool answerInEnglish);

// What a tool may give back, and the most of a result that goes to the model, for a window of this size. A service limited in
// requests, not tokens, gets more at once (reading in pieces would cost a request each).
void sizeToolEnv(ToolEnv* env, int windowTokens, bool limitedByRequests);
size_t resultCap(int windowTokens, bool limitedByRequests);

// A tool's result as the user turn that carries it to the model, cut to `cap` characters.
ChatMessage toolResultMessage(const std::string& label, const std::string& text, bool error, size_t cap);

// The parts of the project that match a question, as the first message carries them ("--- file:first-last" and the code),
// and how many went.
std::string formatExcerpts(const std::vector<IndexHit>& hits, bool notesAttached, int* count);

// A native tool call as the text block it is kept as in the history (one per call, after what the answer said).
void appendNativeCall(std::string* answer, const std::string& name, const std::string& arguments);

// The request that goes on after a tool's result: old results left out for good once they pass a budget, the history fitted to
// the window with the task under way kept whole. messages ends with the newest result; *start is updated.
std::vector<Message> agentRequestMessages(const std::string& systemPrompt, std::vector<ChatMessage>& messages, HistoryStart* start, int windowTokens, int replyReserve);

// In Agent mode a request is a task unless it is plainly a question.
bool asksForChange(const std::string& request);

class AgentRun {
 public:
  static constexpr int kMaxToolCalls = 12;  // per user message, for a small model; a large one gets twice as many
  static constexpr int kMaxSameCall = 3;    // the same call this many times ends the run
  static constexpr int kIdleWarning = 3;    // calls in a row that gave nothing new (errors, repeats): told to use what it has
  static constexpr int kIdleLimit = 5;      // ... and this many end the run
  static constexpr int kMaxProposalRejects = 2;  // changes the checks send back to the model; after that the user sees them

  void begin(const AgentSetup& setup);
  const AgentSetup& setup() const { return setup_; }
  bool toolsUsedUp() const { return noMoreTools_; }
  int steps() const { return steps_; }
  bool edited() const;  // a change was proposed in this run (edit_file, or a graphics or music tool)
  // What happened in the run, for the benchmark: calls answered with their earlier result, edit blocks and proposed changes sent back.
  int repeats() const { return repeats_; }
  int blockRetries() const { return blockRetries_; }
  int proposalRejects() const { return proposalRejects_; }
  int staleLineEdits() const { return staleLineEdits_; }
  int runaways() const { return runaways_; }
  int idleStops() const { return idleStops_; }

  // What makes two calls the same one: the arguments as they are, but a search with the same words in another order or case is the
  // same search, and "./game.asm" is "game.asm".
  static std::string callKey(const ToolCall& call);

  // The calls of an answer that run now, in order (a small model: the first only). Empty: a final answer.
  std::vector<ToolCall> callsToRun(const std::string& answer) const;

  // An answer that asks for a tool when the tools are used up: what it said before the call, which is what the history keeps
  // (empty when that is all it wrote).
  static std::string textBeforeCall(const std::string& answer);

  // Before a call runs.
  struct Admission {
    enum Kind { Run, Reply, Finish } kind = Run;
    std::string text;   // Reply: the result to give without running it; Finish: why the run ends
    bool error = false;
  };
  Admission admit(const ToolCall& call, const std::string& projectDir);

  // The result of a read tool for the model: remembered for a repeat, with a push to make the change when it has looked enough.
  std::string readResult(const ToolCall& call, const ToolResult& result);

  // A change proposed by a tool, before the user sees it: what is wrong with it (the checks, then the assembler) as the result to
  // send back, or "" when it can be shown. Twice at most per run; after that it is shown as it is.
  std::string reviewProposal(const EditProposal& edit, const ChangeChecks& checks);

  // The result after the user decided on a proposed change.
  static std::string decisionText(const EditProposal& edit, bool applied);
  // The same, once the change is decided: an applied change moves the lines below it, so line numbers read before it are old
  // (an edit by line number there is sent back until the file is read again), and reads of the project give new results.
  std::string decided(const EditProposal& edit, bool applied);

  // The run ends with a summary: noMoreTools, and the text of the last result.
  std::string finish(const std::string& why);

  // An answer that kept repeating the same text was stopped (provider.h, repeatStart): the message from VCSIDE that asks again,
  // twice at most in a run; "" when the run is over.
  static constexpr int kMaxRunaways = 2;
  std::string afterRepeating();

  // The model answered with no call: the message from VCSIDE that sends it back to work (its edit blocks cannot be used, or a
  // change was asked for and not made), or "" when the run is over.
  std::string afterAnswer(const std::string& answer, const ToolEnv& env, const ChangeChecks& checks);

 private:
  AgentSetup setup_;
  int steps_ = 0, proposalRejects_ = 0, blockRetries_ = 0, repeats_ = 0, staleLineEdits_ = 0, idle_ = 0, idleStops_ = 0, runaways_ = 0;
  bool nudged_ = false, noMoreTools_ = false;
  std::map<std::string, int> callCounts_;
  std::map<std::string, std::string> lastResults_;
  // The change being proposed (its call), and the calls whose change the checks sent back: sent again once the checks have had
  // their two tries, it goes to the user instead of ending the run.
  std::string proposingKey_;
  std::set<std::string> rejectedCalls_;
  // The new lines of the change being proposed and of the last one applied (file and text, not where): the same lines again,
  // at another line number, would be the same code twice.
  std::string proposingLines_, appliedLines_;
  // A file changed in this run, until it is read again: line numbers below safeBelow moved, but the lines shownFrom to shownTo
  // (numbered as they are now) were in the result that said the change was applied.
  struct MovedLines {
    int safeBelow = 0, shownFrom = 0, shownTo = 0, by = 0;
  };
  std::map<std::string, MovedLines> movedLines_;
  std::string staleLines(const ToolCall& call) const;
};

}  // namespace vcs::assistant
