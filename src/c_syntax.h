// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Juan Sánchez Jurado
// C and C++ in the editor (ELF, ACE, CDFJ and DPC+ projects): colouring.
//
// Keywords, types, the preprocessor, strings, character constants, numbers and comments,
// plus the 2600's register names (vcsLib writes them, e.g. vcsWrite5(COLUBK, ...)) and calls.
// A /* */ comment can run over several lines, so each line starts in a state the line
// before leaves: CLineCode or CLineBlockComment.
#pragma once
#include <string>
#include <utility>
#include <vector>

#include "editor/text_editor.h"
#include "kb.h"

namespace vcs {

enum CLineState : int { CLineCode = 0, CLineBlockComment = 1 };

// The state at the end of the line, from the state at its start.
int cLineEndState(const std::string& line, int startState);
std::vector<Token> tokenizeC(const KnowledgeBase& kb, const std::string& line, int startState);

// Whether `line` defines `word` (go to definition): 2 = a definition (a function with its
// body, a variable, #define, struct/enum/typedef), 1 = only a declaration (a prototype,
// extern, an enum constant), 0 = neither. Reads one line, as written in the templates.
int cDefinitionRank(const std::string& line, const std::string& word);

// C's keywords and usual types, for completion, with the kind they are coloured as:
// Mnemonic (control: if, return, sizeof...) or Directive (types and qualifiers).
const std::vector<std::pair<std::string, TokenKind>>& cKeywordList();
bool isCKeyword(const std::string& word);

// A name a file's C code uses (not in comments, strings or #include lines), for completion.
struct CName {
  std::string name;
  std::string declaration;  // the line that declares it, without comments and cut short; empty if the file only uses it
  int rank = 0;             // of that line: 2 a definition, 1 a declaration (cDefinitionRank), 0 only used
  bool function = false;    // declared with "(" after it: a function or its prototype
  bool macro = false;       // #define
  bool member = false;      // a field: declared in a struct or union, or used after "." or "->"
  bool plain = false;       // used or declared other than as a field: offered for a word on its own
};

// The names of a file, in the order they first appear; keywords left out.
std::vector<CName> scanCNames(const std::vector<std::string>& lines);

}  // namespace vcs
