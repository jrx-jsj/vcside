// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Juan Sánchez Jurado
// Talking to a model: the neutral messages and events, and the OpenAI-style chat
// completions dialect (llama.cpp's server, Ollama, LM Studio and many remote services
// speak it). See docs/design-assistant.md.
#pragma once
#include <algorithm>
#include <atomic>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "assistant/http.h"
#include "assistant/sse.h"

namespace vcs::assistant {

struct Message {
  std::string role;  // "system", "user", "assistant"
  std::string content;
};

// A provider is saved configuration, not code.
struct Provider {
  std::string name = "Local";
  std::string dialect = "openai";                 // "openai"; "anthropic" is planned
  std::string baseUrl = "http://127.0.0.1:11434/v1";
  std::string model;
  std::string preset;                             // the id of the known service it was made from ("gemini"), "" for any other
  bool builtin = false;                           // the helper that ships with VCSIDE; model = catalogue id
  bool keyFromEnvironment = false;                // where the key comes from: false = the key saved by VCSIDE, true = the variable keyEnv
  std::string keyEnv;                             // name of an environment variable holding the key
  int contextTokens = 8192;
  bool lockMemory = false;                        // built-in helper: keep the model in RAM, so the system neither swaps nor compresses it
  bool agentAnyway = false;                       // read from settings saved before the Guided mode could be chosen: Agent mode for a small model
  bool trusted = false;                           // a remote server: send to it without asking each session
  // How much the model reasons before it answers, when it can: "" its own default (a built-in model does not reason then), "off",
  // "low", "medium" or "high". Sent only with a turn of Ask or Agent and only when the model offers it (the panel decides).
  std::string reasoning;
  bool isLocal() const;                           // loopback host
};

// The reasoning a model offers, as its service lists it.
struct ReasoningSupport {
  std::vector<std::string> levels;  // which of "low", "medium" and "high" it takes, in that order; empty: it reasons, with no levels
  bool canTurnOff = true;           // false: it always reasons
};
// The tokens a built-in model may reason for at its level: a sixteenth, an eighth or a quarter of its window; 0 when it does not.
int thinkingBudget(const Provider& provider);

// What a model's name or file says of its size ("qwen3-8b", "Qwen3.8-27B-UD-Q4_K_M.gguf"): 1 for 14 billion parameters or fewer,
// 0 for more, -1 when it does not say.
int smallByName(const std::string& model);

// How long a busy service asked to wait before the next try, in seconds: its Retry-After header, Google's "retryDelay": "28s"
// in the error details, or the words "Please retry in 28.9s" / "try again in 250ms" (OpenAI). 0 when it did not say.
double retryDelaySeconds(const HttpResult& result);
// The pause before try number attempt+2 of a request that failed with `result`: -1 when it is not worth trying again (not a
// busy service, already three retries, or a wait longer than two minutes, as for a daily quota), else seconds: what the service asked
// plus a second, or 2, 5 and 10 s when it did not say.
// patient: a service whose free models are often overloaded and come back within minutes (NVIDIA's): ten retries, 5 s doubling up
// to 5 minutes (about half an hour in all), waits of up to 5 minutes asked for, and a lost or timed-out connection counts as busy.
double pauseBeforeRetry(const HttpResult& result, int attempt, bool patient = false);
// Whether the known service a provider was made from says to wait out its overloads ("busy": "wait" in providers.json).
bool patientWhenBusy(const Provider& provider);

// What a worker reports to the UI thread.
struct Event {
  enum Kind { Text, Usage, Error, Done, Length, Retry, ToolCall, NoNativeTools, Repeating, Thinking } kind = Text;  // Thinking: a piece of the model's reasoning, before or between the words of its answer (not part of the answer)  // Repeating: the answer said the same thing again and again and was stopped; promptTokens = the characters to take away from the end of the text streamed so far (0 when the loop was in a tool call, which is dropped)  // ToolCall: the model called a tool through the API (text = its name, arguments = the JSON); NoNativeTools: the service refused the tool definitions and the request went again without them  // Retry: the service was busy; promptTokens = the HTTP status, completionTokens = seconds until the next try  // Length: the answer stopped because the window was full
  std::string text;          // Text: a piece of the answer; Error: the message
  int promptTokens = 0, completionTokens = 0;  // Usage
  std::string arguments = {};
};

// The request body for the chat completions endpoint.
// tools: native tool definitions (tool_schema.h nativeTools) to send with the request, or nullptr.
std::string openAiRequestBody(const Provider& provider, const std::vector<Message>& messages, const nlohmann::json* tools = nullptr);
// Reads one streamed data payload ("[DONE]" included) into events.
// Tool calls arrive in pieces (a name, then the arguments a few characters at a time); this puts them together and says, once a
// call is whole, ToolCall.
class ToolCallAssembler {
 public:
  std::string openArguments() const;                                        // the arguments of the calls still arriving
  void addOpenAi(const nlohmann::json& toolCalls);                         // delta.tool_calls of a chunk
  void startAnthropic(int index, const std::string& name);                  // content_block_start of a tool_use
  void addAnthropic(int index, const std::string& partialJson);            // input_json_delta
  void finish(std::vector<Event>& events);                                  // every call still open becomes a ToolCall event
  void finishAnthropic(int index, std::vector<Event>& events);
 private:
  struct Partial { std::string name, arguments; };
  std::map<int, Partial> open_;
  int nextIndex_ = 0;
};
void parseOpenAiStreamData(const std::string& data, std::vector<Event>& events, ToolCallAssembler* tools = nullptr);
// The body for the provider's dialect (what the request inspector shows: never a key).
std::string chatRequestBody(const Provider& provider, const std::vector<Message>& messages, const nlohmann::json* tools = nullptr);
// The same request with the answer held to a JSON schema (OpenAI's response_format, which llama.cpp's server turns into a grammar:
// the model cannot write anything else). For the questions with closed answers of the guided procedure.
std::string withResponseSchema(const std::string& body, const nlohmann::ordered_json& schema);
constexpr double kLocalTemperature = 0.1;  // for a model that runs on this computer
// Room kept in the window for the answer: a change with its diff takes a couple of thousand tokens. The bundled model is held to
// it (max_tokens), so that an answer that goes on and on stops there and not when the window is full.
inline int answerReserve(int windowTokens) { return std::clamp(windowTokens * 30 / 100, 2048, 4096); }
// The tokens kept for what the model writes: the answer's reserve, and on top of it what a built-in model may reason for (its
// reasoning comes out of the same tokens).
inline int replyRoom(const Provider& provider) { return answerReserve(provider.contextTokens) + thinkingBudget(provider); }
// An answer that says the same thing again and again: a small model at a low temperature can fall into a loop ("\tvia\n\tvld\n"
// for minutes) and write until the window is full. A stretch of at least 1200 characters at the end that is one piece of up to
// 800 characters at least four times over is such a loop. Returns where the repeats start (what comes before, and the piece once,
// are kept), or std::string::npos.
size_t repeatStart(const std::string& text);
// The Anthropic Messages API: the system prompt is its own field, not a message.
std::string anthropicRequestBody(const Provider& provider, const std::vector<Message>& messages, int maxTokens = 4096, const nlohmann::json* tools = nullptr);
void parseAnthropicStreamData(const std::string& data, std::vector<Event>& events, ToolCallAssembler* tools = nullptr);
// The request's address and headers for the provider's dialect, key included (from the secret store, or from the
// environment variable the provider names when it says the key comes from there).
std::string chatUrl(const Provider& provider);
std::vector<std::pair<std::string, std::string>> chatHeaders(const Provider& provider);
std::string keyOf(const Provider& provider);   // "" if there is none
// "http://127.0.0.1:11434/v1" + "/chat/completions", without doubling slashes.
std::string joinUrl(const std::string& base, const std::string& path);

// One streamed answer, on a worker thread. The UI thread calls poll() every frame.
class ChatRequest {
 public:
  ~ChatRequest();
  void start(const Provider& provider, std::vector<Message> messages, const nlohmann::json* tools = nullptr);
  // The next start() asks for an answer of this shape (a JSON schema); only that one.
  void setSchema(const nlohmann::ordered_json& schema) { nextSchema_ = schema; }
  // The next start() is asked with this temperature (negative: the usual one); only that one.
  void setTemperature(double temperature) { nextTemperature_ = temperature; }
  void cancel() { cancel_ = true; }
  bool running() const { return running_; }
  std::vector<Event> poll();  // takes what arrived since the last call

 private:
  void run(Provider provider, std::vector<Message> messages, nlohmann::json tools);
  std::thread thread_;
  std::mutex mutex_;
  std::deque<Event> events_;
  std::atomic<bool> running_{false}, cancel_{false};
  nlohmann::ordered_json schema_, nextSchema_;
  double temperature_ = -1, nextTemperature_ = -1;
  void push(Event event);
};

// The model ids a server offers (GET <base>/models); empty with *error set if it does not answer. reasoning, if given, gets the
// models whose entry says they reason (OpenRouter's "reasoning" object, or "reasoning" in "supported_parameters").
std::vector<std::string> listModels(const Provider& provider, std::string* error, std::map<std::string, ReasoningSupport>* reasoning = nullptr);
// The ids in a /models answer, and what each entry says of its reasoning.
std::vector<std::string> modelIdsFrom(const nlohmann::json& value, std::map<std::string, ReasoningSupport>* reasoning = nullptr);

}  // namespace vcs::assistant

namespace vcs::assistant {
// A service VCSIDE knows (data/assistant/providers.json): choosing it fills the address and the protocol.
struct KnownProvider {
  std::string id, name, dialect, baseUrl, keyPage, note;
  int contextTokens = 32768;
  bool limitedByRequests = false;  // its limit is requests per minute, not tokens: better few requests that carry more
  bool patientWhenBusy = false;    // often overloaded for minutes: busy answers are retried for longer (pauseBeforeRetry)
};
std::vector<KnownProvider> loadKnownProviders(const std::string& jsonPath);
Provider providerFrom(const KnownProvider& known);

// Looks (on loopback only, short timeouts) for the servers local models usually run on:
// llama.cpp's llama-server (8080), Ollama (11434) and LM Studio (1234). One provider per
// server that answers, with its first model.
std::vector<Provider> detectLocalServers();
}  // namespace vcs::assistant
