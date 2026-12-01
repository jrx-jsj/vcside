// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Juan Sánchez Jurado
// Which of the IDE's windows an action that belongs to no window (the system menu bar, About) acts on.
#pragma once
#include <memory>
#include <vector>

namespace vcs {

// The window the system says has the keyboard (on macOS, the key window): it is up to date as soon as the system
// switches windows, before the focus event reaches the main loop. Without one (another application is in front),
// the last window that gained the focus; without that, the last one opened.
template <typename IdeWindow, typename SystemWindow>
IdeWindow* windowWithFocus(const std::vector<std::unique_ptr<IdeWindow>>& windows, SystemWindow* keyboardFocus, IdeWindow* lastFocused) {
  if (keyboardFocus)
    for (auto& window : windows)
      if (window->sdlWindow == keyboardFocus) return window.get();
  for (auto& window : windows)
    if (window.get() == lastFocused) return lastFocused;
  return windows.empty() ? nullptr : windows.back().get();
}

}  // namespace vcs
