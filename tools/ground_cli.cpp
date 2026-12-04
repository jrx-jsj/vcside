// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Juan Sánchez Jurado
// Prints what the assistant would add to a question from the knowledge base, as JSON:
//   vcside_ground <data dir> "<question>"  ->  {"entries":["WSYNC",...],"block":"..."}
//   vcside_ground <data dir> "<question>" --rank 10  ->  the same, plus "ranked": the first 10 entries in order, with no
//                                                        limit of characters (to see where an entry that did not fit stands)
// Used by tools/assistant_eval/run.py to measure how much the knowledge base helps a model, and by
// tools/assistant_eval/search_eval.py to measure the ranking.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <nlohmann/json.hpp>

#include "assistant/grounding.h"
#include "kb.h"

int main(int argc, char** argv) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: vcside_ground <data dir> <question> [--rank N]\n");
    return 2;
  }
  size_t rank = 0;
  for (int i = 3; i + 1 < argc; i++)
    if (std::strcmp(argv[i], "--rank") == 0) rank = (size_t)std::atoi(argv[i + 1]);
  vcs::KnowledgeBase kb;
  std::string error;
  kb.load(std::string(argv[1]) + "/kb", &error);
  vcs::assistant::GroundingContext context;
  auto entries = vcs::assistant::groundText(kb, argv[2], "", context);
  nlohmann::json out;
  out["entries"] = nlohmann::json::array();
  for (auto& entry : entries) out["entries"].push_back(entry.id);
  out["block"] = vcs::assistant::groundingBlock(entries);
  if (rank > 0) {
    out["ranked"] = nlohmann::json::array();
    for (auto& entry : vcs::assistant::groundText(kb, argv[2], "", context, rank, (size_t)-1)) out["ranked"].push_back(entry.id);
  }
  std::printf("%s\n", out.dump().c_str());
  return 0;
}
