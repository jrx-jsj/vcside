// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Juan Sánchez Jurado
// Assembling what is sent to the model: the system prompt, the history trimmed to the
// model's window, and the attached context (file, selection, errors, knowledge-base entries).
#pragma once
#include <functional>
#include <string>
#include <vector>

#include "assistant/provider.h"
#include "assistant/settings.h"

namespace vcs::assistant {

// Text that goes into JSON must be valid UTF-8 (nlohmann::json throws when it dumps anything else,
// and an uncaught throw ends the program). sanitizeUtf8 replaces every invalid byte with U+FFFD;
// utf8Cut is the longest start of the text of at most maxBytes that does not split a character;
// utf8Tail the end, from a character boundary.
std::string sanitizeUtf8(const std::string& text);
std::string utf8Cut(const std::string& text, size_t maxBytes);
std::string utf8Tail(const std::string& text, size_t maxBytes);

// Rough token count (characters / 3.5): enough to trim; a server's own usage report wins when shown.
int estimateTokens(const std::string& text);

// The most of one file that goes with a question. The open file is cut to it around the cursor (gatherContext), so what is
// sent is one piece of the file as it is, which a later message can recognise as already given.
inline constexpr size_t kAttachedFileChars = 12000;

struct Attachments {
  std::string projectInfo;   // a few lines: language, format, TV, main file
  std::string projectNotes;  // VCSIDE.md of the project: what its author knows and the model cannot see in the code
  std::string fileName, fileText;  // the open file (empty = not attached)
  std::string selection, selectionLabel;  // the selected code and where it is ("main.asm:12-20")
  std::vector<std::pair<std::string, std::string>> extraFiles;  // files added by hand: path, text
  std::string errors;
  std::string grounding;     // groundingBlock()
  std::string projectMap;    // the files and the names they define
  std::string excerpts;      // chunks of the project that match the question (already formatted)
};

// The text of the user's turn with the attachments in front of it, each labelled as data.
// sentBefore is what the model is sent again of the chat's earlier messages (sentBefore() below). A part that is in it word for
// word, as the newest thing of its kind, is not sent a second time: a line says the model has it. Empty: everything is sent.
std::string userTurn(const std::string& question, const Attachments& attachments, const std::string& sentBefore = {});

// ---- the history: a chat only grows ----
// A request repeats the earlier messages exactly as they were sent, with what went along with each question, and adds the new
// one at the end. Two requests of a chat then start the same, and a server that keeps the prompt it has processed (llama.cpp's
// slot and prompt cache, Claude's prompt caching) only works on what is new. When the history no longer fits the window it is
// made shorter in one step that leaves room for several messages, not a little on every request: each cut changes the start of
// the request and the server has to read all of it again.

// A message of the history as the model is sent it. whole: with what went along with it (ChatMessage::sent); otherwise the
// question alone, and a tool's result as the line that says which one it was.
std::string historyText(const ChatMessage& message, bool whole);

// What replaces a tool's result that is no longer sent: its first line (which call it answers) and a note. A short one stays.
std::string leftOutResult(const std::string& result);

// The earlier messages that are sent whole, as one text to look attachments up in.
std::string sentBefore(const std::vector<ChatMessage>& history, const HistoryStart& start);

// The part of a file the model was last given in this chat (in sentBefore), if the file still holds it word for word, and the
// lines it takes in the file now. Empty when it was not given, or the file has changed there.
std::string partGivenBefore(const std::string& sentBefore, const std::string& fileName, const std::string& fileText, int* firstLine, int* lastLine);

// The part of the open file that goes with a question: `cut`, what fits of it now around the cursor, or the part the model was
// last given, when that still does: the file has not changed there, the cursor is inside it (not at its very edge) and it is not
// much smaller than `cut`. Cut around every new cursor position it would be a different text each time, and the file would
// travel with every message. firstLine is 0 when it is `cut` that goes, and otherwise the lines the model has.
std::string filePartToSend(const std::string& sentBefore, const std::string& fileName, const std::string& fileText, int cursorLine, const std::string& cut,
                           int* firstLine, int* lastLine);

// estimateTokens, raised by a quarter for a text with code in it (code and hex take about 2.8 characters a token, not 3.5).
int promptTokens(const std::string& text);

// Where the history starts so that it fits in `room` tokens. While it fits from `start`, nothing moves. When it does not, or
// `compacting` (an earlier call for this same request already moved it, and the turn grew because of it), it is brought down
// to half the room: first the oldest questions lose what went along with them, then the oldest turns go whole. The messages
// from taskFrom on are the task under way (a question and the tool calls it led to): they stay as they are, unless they alone
// do not fit.
HistoryStart fitHistory(const std::vector<ChatMessage>& history, HistoryStart start, int room, size_t taskFrom = (size_t)-1, bool compacting = false);

// The text of a new question and where the history starts for it. turnFor writes the turn given what the model is sent again
// (it leaves out what is already there); room is what the history and the turn may take together. When the history has to
// start later, what was only in the part that went has to be sent again, so the turn is written once more: until both agree.
std::string fitTurn(const std::vector<ChatMessage>& history, HistoryStart* start, int room, const std::function<std::string(const std::string& sentBefore)>& turnFor);

// System prompt + the history from `start` + this turn. Messages of the same role in a row go as one.
std::vector<Message> listMessages(const std::string& systemPrompt, const std::vector<ChatMessage>& history, const HistoryStart& start, const std::string& turn);

// fitHistory for this turn, then listMessages. replyReserve tokens are kept for the answer. *start is where the history
// started for the request before, and is updated; nullptr: from the first message.
std::vector<Message> buildMessages(const std::string& systemPrompt, const std::vector<ChatMessage>& history,
                                   const std::string& turn, int contextTokens, int replyReserve = 1024,
                                   HistoryStart* start = nullptr, size_t taskFrom = (size_t)-1);

// Code blocks of a Markdown-ish answer, in order; text between them is "prose".
struct Block {
  bool code = false;
  std::string language, text;
};
std::vector<Block> splitBlocks(const std::string& answer);

}  // namespace vcs::assistant
