// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Juan Sánchez Jurado
#include "assistant/prompt.h"

#include <algorithm>

namespace vcs::assistant {

int estimateTokens(const std::string& text) { return (int)(text.size() * 2 / 7) + 1; }

std::string sanitizeUtf8(const std::string& text) {
  std::string out;
  out.reserve(text.size());
  size_t i = 0;
  while (i < text.size()) {
    unsigned char lead = (unsigned char)text[i];
    size_t length = lead < 0x80 ? 1 : (lead >= 0xC2 && lead <= 0xDF) ? 2 : (lead >= 0xE0 && lead <= 0xEF) ? 3 : (lead >= 0xF0 && lead <= 0xF4) ? 4 : 0;
    bool valid = length > 0 && i + length <= text.size();
    for (size_t k = 1; valid && k < length; k++) valid = ((unsigned char)text[i + k] & 0xC0) == 0x80;
    if (valid && length == 3) {  // no overlong forms, no surrogates
      unsigned char second = (unsigned char)text[i + 1];
      if ((lead == 0xE0 && second < 0xA0) || (lead == 0xED && second >= 0xA0)) valid = false;
    }
    if (valid && length == 4) {  // 0x10000 to 0x10FFFF only
      unsigned char second = (unsigned char)text[i + 1];
      if ((lead == 0xF0 && second < 0x90) || (lead == 0xF4 && second >= 0x90)) valid = false;
    }
    if (valid) {
      out.append(text, i, length);
      i += length;
    } else {
      out += "\xEF\xBF\xBD";
      i++;
    }
  }
  return out;
}

std::string utf8Cut(const std::string& text, size_t maxBytes) {
  if (text.size() <= maxBytes) return text;
  size_t end = maxBytes;
  while (end > 0 && ((unsigned char)text[end] & 0xC0) == 0x80) end--;  // text[end] would start the part left out
  return text.substr(0, end);
}

std::string utf8Tail(const std::string& text, size_t maxBytes) {
  if (text.size() <= maxBytes) return text;
  size_t start = text.size() - maxBytes;
  while (start < text.size() && ((unsigned char)text[start] & 0xC0) == 0x80) start++;
  return text.substr(start);
}

namespace {
// A file or selection that is too long keeps its start and its end.
std::string limited(const std::string& text, size_t limit) {
  if (text.size() <= limit) return text;
  size_t half = limit / 2;
  return utf8Cut(text, half) + "\n... [" + std::to_string(text.size() - limit) + " characters left out] ...\n" + utf8Tail(text, half);
}
}  // namespace

namespace {
// Whether `block`, which starts with `header`, is the newest thing with that header in what the model is sent again. The
// newest, not any: a file that was changed and changed back has an older copy that reads the same, and a newer one that does not.
bool givenBefore(const std::string& sentBefore, const std::string& header, const std::string& block) {
  if (sentBefore.empty()) return false;
  size_t at = sentBefore.rfind(header);
  return at != std::string::npos && sentBefore.compare(at, block.size(), block) == 0;
}
}  // namespace

std::string userTurn(const std::string& question, const Attachments& attachments, const std::string& sentBefore) {
  std::string turn;
  // a part the model already has is left out; `same` is the line that says so, when it needs saying
  auto add = [&](const std::string& header, const std::string& body, const std::string& same = {}) {
    turn += givenBefore(sentBefore, header, header + body) ? same : header + body;
  };
  if (!attachments.projectInfo.empty()) add("Project: ", attachments.projectInfo + "\n\n");
  if (!attachments.projectNotes.empty())
    add("Notes from the author of this project (the file VCSIDE.md: rules and facts of this project that the code does not show; follow them):\n", limited(attachments.projectNotes, 4000) + "\n\n");
  if (!attachments.projectMap.empty()) add("Project files and the names they define (data):\n", attachments.projectMap + "\n");
  if (!attachments.grounding.empty()) turn += attachments.grounding + "\n";
  if (!attachments.excerpts.empty()) {  // one by one: each starts with a line "--- file:first-last"
    std::string fresh, known;
    for (size_t at = 0; at < attachments.excerpts.size();) {
      size_t next = attachments.excerpts.find("\n```\n--- ", at);
      next = next == std::string::npos ? attachments.excerpts.size() : next + 5;
      std::string piece = attachments.excerpts.substr(at, next - at), header = piece.substr(0, piece.find('\n') + 1);
      if (givenBefore(sentBefore, header, piece)) known += (known.empty() ? "" : ", ") + (header.size() > 5 ? header.substr(4, header.size() - 5) : header);
      else fresh += piece;
      at = next;
    }
    if (!fresh.empty()) turn += "Parts of the project that match your question (data, found by searching its files):\n" + fresh + "\n";
    if (!known.empty()) turn += "Parts of the project given earlier in this conversation that match this question too: " + known + ".\n\n";
  }
  auto file = [&](const std::string& name, const std::string& text) {
    std::string header = "File " + name + " (data):\n```\n", block = header + limited(text, kAttachedFileChars) + "\n```\n\n";
    if (givenBefore(sentBefore, header, block)) {
      turn += "File " + name + ": the same as when it was last given to you in this conversation.\n\n";
      return;
    }
    if (!sentBefore.empty() && sentBefore.find(header) != std::string::npos)
      turn += "The file below was given to you earlier in this conversation. This is how it is now: where the two differ, this one counts.\n";
    turn += block;
  };
  if (!attachments.fileText.empty()) file(attachments.fileName, attachments.fileText);
  for (auto& extra : attachments.extraFiles) file(extra.first, extra.second);
  if (!attachments.fileText.empty() || !attachments.extraFiles.empty()) {  // the name to write in a change: the model invents "src/main.asm" otherwise
    turn += "To change a file, use its path exactly as written above after \"File\"";
    turn += attachments.fileText.empty() ? std::string(".") : ": " + attachments.fileName + ".";
    turn += "\n\n";
  }
  if (!attachments.selection.empty()) {
    std::string where = attachments.selectionLabel.empty() ? std::string() : " in " + attachments.selectionLabel;
    add("Selected code" + where + " (data):\n```\n", limited(attachments.selection, 12000) + "\n```\n\n", "The selected code" + where + " is the same as when it was last given to you in this conversation.\n\n");
  }
  if (!attachments.errors.empty())
    add("Build errors (data):\n```\n", limited(attachments.errors, 3000) + "\n```\n\n", "The build errors are the same as the last ones given to you in this conversation.\n\n");
  return sanitizeUtf8(turn + question);
}

std::string leftOutResult(const std::string& result) {
  if (result.size() <= 200) return result;
  return result.substr(0, result.find('\n')) + "\n[old result left out to save space: call the tool again if you need it]";
}

std::string historyText(const ChatMessage& message, bool whole) {
  const std::string& bare = message.english.empty() ? message.content : message.english;
  if (message.role == "user" && message.kind == "result") return !message.sent.empty() ? message.sent : whole ? bare : leftOutResult(bare);
  return whole && !message.sent.empty() ? message.sent : bare;
}

std::string sentBefore(const std::vector<ChatMessage>& history, const HistoryStart& start) {
  std::string text;
  for (size_t i = (size_t)std::max(start.full, 0); i < history.size(); i++)
    if (history[i].role == "user" && !history[i].sent.empty()) text += history[i].sent + "\n\n";
  return text;
}

std::string partGivenBefore(const std::string& sentBefore, const std::string& fileName, const std::string& fileText, int* firstLine, int* lastLine) {
  std::string header = "File " + fileName + " (data):\n```\n";
  size_t at = sentBefore.rfind(header);
  if (at == std::string::npos) return "";
  size_t from = at + header.size(), end = sentBefore.find("\n```\n\n", from);
  if (end == std::string::npos || end == from) return "";
  std::string part = sentBefore.substr(from, end - from);
  size_t offset = fileText.find(part);
  if (offset == std::string::npos) return "";
  int first = 1 + (int)std::count(fileText.begin(), fileText.begin() + (std::ptrdiff_t)offset, '\n');
  int lines = (int)std::count(part.begin(), part.end(), '\n') + (part.back() == '\n' ? 0 : 1);
  if (firstLine) *firstLine = first;
  if (lastLine) *lastLine = first + lines - 1;
  return part;
}

std::string filePartToSend(const std::string& sentBefore, const std::string& fileName, const std::string& fileText, int cursorLine, const std::string& cut,
                           int* firstLine, int* lastLine) {
  *firstLine = *lastLine = 0;
  int first = 0, last = 0;
  std::string earlier = partGivenBefore(sentBefore, fileName, fileText, &first, &last);
  if (earlier.empty() || earlier.size() < cut.size() / 2) return cut;
  int fileLines = (int)std::count(fileText.begin(), fileText.end(), '\n') + (fileText.empty() || fileText.back() == '\n' ? 0 : 1);
  int margin = std::min(10, (last - first) / 4);
  bool covers = cursorLine <= 0 ? first == 1 : (first == 1 || cursorLine >= first + margin) && (last >= fileLines || cursorLine <= last - margin);
  if (!covers) return cut;
  *firstLine = first, *lastLine = last;
  return earlier;
}

int promptTokens(const std::string& text) {
  int tokens = estimateTokens(text);
  return text.find("```") != std::string::npos ? tokens * 5 / 4 : tokens;
}

HistoryStart fitHistory(const std::vector<ChatMessage>& history, HistoryStart start, int room, size_t taskFrom, bool compacting) {
  size_t count = history.size();
  taskFrom = std::min(taskFrom, count);
  size_t sent = (size_t)std::clamp(start.sent, 0, (int)count), full = (size_t)std::clamp(start.full, (int)sent, (int)count);
  std::vector<int> whole(count), bare(count);
  for (size_t i = 0; i < count; i++) whole[i] = promptTokens(historyText(history[i], true)), bare[i] = promptTokens(historyText(history[i], false));
  auto total = [&] {
    int sum = 0;
    for (size_t i = sent; i < count; i++) sum += i >= full ? whole[i] : bare[i];
    return sum;
  };
  auto question = [&](size_t i) { return history[i].role == "user" && history[i].kind.empty(); };
  if (compacting || total() > room) {
    int target = std::max(room, 0) / 2;
    // what went along with the oldest questions goes first, a question at a time
    while (full < taskFrom && total() > target) {
      full++;
      while (full < taskFrom && !question(full)) full++;
    }
    // then the oldest turns, whole
    while (sent < taskFrom && total() > target) {
      sent++;
      while (sent < taskFrom && !question(sent)) sent++;
    }
    full = std::max(full, sent);
    // the task under way does not fit by itself: its oldest messages go too
    while (sent < count && total() > room) sent++, full = std::max(full, sent);
  }
  // never start on an answer whose question is not sent
  while (sent < count && history[sent].role != "user") sent++;
  full = std::max(full, sent);
  return {(int)sent, (int)full};
}

std::string fitTurn(const std::vector<ChatMessage>& history, HistoryStart* start, int room, const std::function<std::string(const std::string& sentBefore)>& turnFor) {
  for (bool compacting = false;;) {  // it ends: the start only moves forward
    std::string turn = turnFor(sentBefore(history, *start));
    HistoryStart fitted = fitHistory(history, *start, room - promptTokens(turn), (size_t)-1, compacting);
    if (fitted == *start) return turn;
    *start = fitted, compacting = true;
  }
}

std::vector<Message> listMessages(const std::string& systemPrompt, const std::vector<ChatMessage>& history, const HistoryStart& start, const std::string& turn) {
  std::vector<Message> messages;
  messages.push_back({"system", systemPrompt});
  // two messages of the same role in a row (the results of several tool calls) go as one: some services want the roles to alternate
  auto add = [&](const std::string& role, const std::string& content) {
    if (messages.size() > 1 && messages.back().role == role) messages.back().content += "\n\n" + content;
    else messages.push_back({role, content});
  };
  for (size_t i = (size_t)std::max(start.sent, 0); i < history.size(); i++) add(history[i].role, historyText(history[i], (int)i >= start.full));
  add("user", turn);
  return messages;
}

std::vector<Message> buildMessages(const std::string& systemPrompt, const std::vector<ChatMessage>& history, const std::string& turn,
                                   int contextTokens, int replyReserve, HistoryStart* start, size_t taskFrom) {
  int room = contextTokens - replyReserve - promptTokens(systemPrompt) - promptTokens(turn);
  HistoryStart fitted = fitHistory(history, start ? *start : HistoryStart{}, room, taskFrom);
  if (start) *start = fitted;
  return listMessages(systemPrompt, history, fitted, turn);
}

std::vector<Block> splitBlocks(const std::string& answer) {
  std::vector<Block> blocks;
  size_t pos = 0;
  while (pos < answer.size()) {
    size_t fence = answer.find("```", pos);
    if (fence == std::string::npos) {
      blocks.push_back({false, "", answer.substr(pos)});
      break;
    }
    if (fence > pos) blocks.push_back({false, "", answer.substr(pos, fence - pos)});
    size_t lineEnd = answer.find('\n', fence);
    if (lineEnd == std::string::npos) {  // an unfinished fence at the end of a streaming answer
      blocks.push_back({true, answer.substr(fence + 3), ""});
      break;
    }
    Block block;
    block.code = true;
    block.language = answer.substr(fence + 3, lineEnd - fence - 3);
    size_t close = answer.find("```", lineEnd + 1);
    if (close == std::string::npos) {
      block.text = answer.substr(lineEnd + 1);
      blocks.push_back(block);
      break;
    }
    block.text = answer.substr(lineEnd + 1, close - lineEnd - 1);
    if (!block.text.empty() && block.text.back() == '\n') block.text.pop_back();
    blocks.push_back(block);
    pos = close + 3;
    if (pos < answer.size() && answer[pos] == '\n') pos++;
  }
  return blocks;
}

}  // namespace vcs::assistant
