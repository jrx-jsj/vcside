// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Juan Sánchez Jurado
// Creates a project from a template, as New project does, for checking templates by hand:
//   vcside_new [--no-ai] <folder> <name> <language: dasm, batari-basic, elf-c, ace-c> <tv: NTSC, PAL, PAL60, AUTO> [example] [format]
// example "-" is the empty template; format is the cartridge (2K, 4K, F8, F6, F4...). --no-ai makes it a project
// without AI, as New project's "Without AI" does.
// It takes the templates from the data folder next to the executable (or the source tree's).
#include <cstdio>
#include <string>
#include <vector>

#include "project.h"

int main(int argc, char** argv) {
  std::vector<std::string> arguments;
  bool withoutAi = false;
  for (int i = 1; i < argc; i++) {
    if (std::string(argv[i]) == "--no-ai") withoutAi = true;
    else arguments.push_back(argv[i]);
  }
  if (arguments.size() < 4) {
    std::fprintf(stderr, "usage: vcside_new [--no-ai] <folder> <name> <dasm|batari-basic|elf-c|ace-c|tinyelf-basic> <NTSC|PAL|PAL60|AUTO> [example|-] [format]\n");
    return 2;
  }
  vcs::Language language = vcs::languageFromId(arguments[2]);
  if (language == vcs::Language::Unknown) {
    std::fprintf(stderr, "vcside_new: unknown language %s\n", arguments[2].c_str());
    return 2;
  }
  vcs::Project project;
  std::string error;
  std::string example = arguments.size() > 4 && arguments[4] != "-" ? arguments[4] : "";
  std::string format = arguments.size() > 5 ? arguments[5] : "";
  if (!vcs::Project::create(arguments[0], arguments[1], language, arguments[3], &project, &error, example, format) ||
      (withoutAi && !project.leaveAiOut(&error))) {
    std::fprintf(stderr, "vcside_new: %s\n", error.c_str());
    return 1;
  }
  std::printf("%s\n", project.file.c_str());
  return 0;
}
