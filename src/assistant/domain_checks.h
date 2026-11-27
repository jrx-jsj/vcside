// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Juan Sánchez Jurado
// Checks of a proposed change that need no model: mistakes small models make again and again on the 2600 (the fire button read
// from SWCHA, names that exist nowhere). A change with such a mistake is sent back to the model, with what is wrong and the fix,
// before the user is asked to look at it (docs/design-assistant.md, "Checks before a change is shown").
#pragma once
#include <cstdint>
#include <functional>
#include <string>

#include "kb.h"

namespace vcs::assistant {

// The lines `after` has and `before` has not.
std::string addedLines(const std::string& before, const std::string& after);

// Did the user ask for a new file (or folder)?
bool asksForNewFile(const std::string& request);

// What is wrong with the change (empty if nothing the checks can tell): `request` is what the user asked, `before` and `after` the file.
std::string proposalProblems(const std::string& request, const std::string& before, const std::string& after, const KnowledgeBase& kb,
                             const std::function<bool(const std::string& lowerCaseWord)>& inProject, bool batariBasic);

// DASM reads a word at the start of a line as a label, so `include "x.asm"` or `lda #1` there does
// not assemble; small models write them so. The lines from `firstLine` to `lastLine` (0-based, both
// included) whose first word is a directive or an instruction get a tab in front.
std::string indentAsmStatements(const std::string& text, const KnowledgeBase& kb, size_t firstLine = 0, size_t lastLine = SIZE_MAX);

// The same in the assembly code blocks of an answer (```asm, ```dasm...); change blocks are left as
// they are, edit_file indents what they add.
std::string indentAsmCodeBlocks(const std::string& answer, const KnowledgeBase& kb);

}  // namespace vcs::assistant
