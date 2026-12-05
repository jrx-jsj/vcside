// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Juan Sánchez Jurado
#include "saved_service.h"

#include <filesystem>
#include <fstream>
#include <sstream>

#include <nlohmann/json.hpp>

#include "assistant/secrets.h"
#include "paths.h"

using namespace vcs;
using namespace vcs::assistant;
namespace fs = std::filesystem;

bool savedService(const std::string& name, Provider* provider, Settings* assistant, std::string* error) {
  std::ifstream in(fs::path(configDir()) / "settings.json", std::ios::binary);
  std::stringstream text;
  text << in.rdbuf();
  nlohmann::json settings = nlohmann::json::parse(text.str(), nullptr, false);
  if (!settings.is_object() || !settings.contains("assistant")) return *error = "no assistant settings in " + configDir(), false;
  *assistant = Settings::fromJson(settings["assistant"]);
  for (const Provider& saved : assistant->providers) {
    if (saved.name != name) continue;
    if (saved.builtin) return *error = name + " is the built-in model: give --url", false;
    if (!saved.keyFromEnvironment && !assistant->keysInFile)
      return *error = name + "'s key is in the system's secret store, which only VCSIDE reads: keep keys in a file (settings) or in a variable", false;
    setSecretFile((fs::path(configDir()) / "keys.json").string());
    useSecretFile(assistant->keysInFile);
    *provider = saved;
    if (keyOf(*provider).empty()) return *error = "no key saved for " + name, false;
    return true;
  }
  return *error = "no service called " + name + " in VCSIDE's settings", false;
}
