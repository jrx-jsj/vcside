// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Juan Sánchez Jurado
// Checks of a proposed change that need no model: mistakes small models make again and again on the 2600 (the fire button read
// from SWCHA, names that exist nowhere). A change with such a mistake is sent back to the model, with what is wrong and the fix,
// before the user is asked to look at it (docs/design-assistant.md, "Checks before a change is shown").
#pragma once
#include <cstdint>
#include <functional>
#include <set>
#include <vector>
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

// The labels and variables of a change that DASM would refuse, each with what to do: a branch, jmp or jsr to a label that does not
// exist (a .local one must be in the same SUBROUTINE), a label the routine or the file already has, a name nothing defines.
// `named` gets the names it reported.
std::string labelAndVariableProblems(const std::string& before, const std::string& after, const KnowledgeBase& kb,
                                     const std::function<bool(const std::string& lowerCaseWord)>& inProject, std::set<std::string>* named = nullptr);

// Where the file declares its RAM bytes: the 1-based number of the last line "Name ds n" in a SEG.U segment (or, in a file without
// segments, before its code), 0 if it has none.
int ramDeclarationLine(const std::string& text);

// The text with a line "Name ds 1" for each name it does not define yet, after that line and written like it. *declared lists
// the names added ("A, B"). False with *error when a name is not one, or the file declares no RAM.
bool declareRamBytes(const std::string& text, const std::vector<std::string>& names, const KnowledgeBase& kb, std::string* result, std::string* declared, std::string* error);

// Names the change's new lines store into (sta, stx, sty, inc, dec) that nothing defines: not the text, not the project, not a
// register. They are new RAM bytes the model forgot to declare.
// The lines firstLine to lastLine (0-based) that define a name with space before them ("  LIVES = 5", "\tFireWas ds 1", "  Done:"),
// moved to column 0 where DASM needs them (the other way round from indentAsmStatements).
std::string dedentAsmDefinitions(const std::string& text, const KnowledgeBase& kb, size_t firstLine, size_t lastLine);

// One-byte RAM declarations ("Name ds 1") that a change put among the code, outside the SEG.U segment of the variables, taken
// out of `after`, with their names added to *names to be declared where the file declares its RAM (declareRamBytes). `after` as
// it is when the file has no such place.
std::string strayRamDeclarations(const std::string& before, const std::string& after, std::vector<std::string>* names);

std::vector<std::string> undeclaredStores(const std::string& before, const std::string& after, const KnowledgeBase& kb,
                                          const std::function<bool(const std::string& lowerCaseWord)>& inProject);

// DASM reads a word at the start of a line as a label, so `include "x.asm"` or `lda #1` there does
// not assemble; small models write them so. The lines from `firstLine` to `lastLine` (0-based, both
// included) whose first word is a directive or an instruction get a tab in front.
std::string indentAsmStatements(const std::string& text, const KnowledgeBase& kb, size_t firstLine = 0, size_t lastLine = SIZE_MAX);

// The same in the assembly code blocks of an answer (```asm, ```dasm...); change blocks are left as
// they are, edit_file indents what they add.
std::string indentAsmCodeBlocks(const std::string& answer, const KnowledgeBase& kb);

}  // namespace vcs::assistant
