// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Juan Sánchez Jurado
// A service saved in VCSIDE's settings, for the measuring programs (vcside_guided, vcside_agent) to send their requests to it as
// the app does: its address, its model, its key and its reasoning level.
#pragma once

#include <string>

#include "assistant/provider.h"
#include "assistant/settings.h"

// The service called name in VCSIDE's settings (the configuration folder, VCSIDE_CONFIG_DIR to use another), with the assistant's
// settings around it. The system's secret store is the app's own (these programs have no access to it), so the key must be in
// VCSIDE's keys file or in an environment variable. False, with the reason in error, if it is not there or has no key.
bool savedService(const std::string& name, vcs::assistant::Provider* provider, vcs::assistant::Settings* assistant, std::string* error);
