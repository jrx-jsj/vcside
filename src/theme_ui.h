// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Juan Sánchez Jurado
// Themes in ImGui: the current colours as ImU32/ImVec4, the ImGui style that follows
// from a theme, and the window that edits themes.
#pragma once
#include <functional>
#include <string>

#include "imgui.h"
#include "theme.h"

namespace vcs::theme {

// A size in pixels at 100 % zoom, scaled like the current font (the IDE's zoom).
inline float em(float px) { return px * ImGui::GetFontSize() / 15.0f; }

inline ImU32 u32(Rgba colour) { return IM_COL32(colour >> 24, (colour >> 16) & 255, (colour >> 8) & 255, colour & 255); }
inline ImVec4 vec(Rgba colour) { return ImVec4((colour >> 24) / 255.0f, ((colour >> 16) & 255) / 255.0f, ((colour >> 8) & 255) / 255.0f, (colour & 255) / 255.0f); }
inline ImU32 col(Role role) { return u32(colour(role)); }
inline ImVec4 colv(Role role) { return vec(colour(role)); }

// The name to show: built-in themes are translated.
std::string displayName(const Theme& theme);

// Sets every ImGui colour from the roles, then the theme's own "imgui" ones.
void applyImGui(const Resolved& resolved);

// A dialog: BeginPopupModal with the dialog look (a dark title band over three stripes,
// a thick border, room around the content). Ends with ImGui::EndPopup, like it.
bool beginModal(const char* name, bool* open = nullptr, ImGuiWindowFlags flags = 0);
// A panel or tool window: ImGui::Begin with the IDE's look, the three stripes beside its
// title (after the dock's tabs when docked). Floating, its title band is a dialog's (dark, taller).
// Always ends with endPanel, whatever beginPanel returned (as ImGui::Begin and End).
bool beginPanel(const char* name, bool* open = nullptr, ImGuiWindowFlags flags = 0);
void endPanel();
// The three stripes (dialog.stripe1-3) filling a rectangle, top to bottom, and the height
// they take at the top of the window.
void drawStripes(ImDrawList* drawList, const ImVec2& min, const ImVec2& max);
float stripesHeight();
// The dialog's main button (Create, Save, OK...), and the others (small: narrower, as tall).
bool primaryButton(const char* label, const ImVec2& size = ImVec2(0, 0));
bool dialogButton(const char* label, const ImVec2& size = ImVec2(0, 0), bool small = false);
// A button for tight rows (lists, toolbars inside a panel): ImGui's SmallButton has no padding above and below its
// text, which then touches its edges; this one keeps a little.
bool compactButton(const char* label);
// A progress bar with its text centred; the text reads on both parts: over the fill it is
// black or white, whichever contrasts more with the fill (fill.w == 0: the theme's accent),
// and over the rest the theme's text colour. size.x <= 0: the width left, minus -size.x.
void progressBar(float fraction, const ImVec2& size, const char* label, const ImVec4& fill = ImVec4(0, 0, 0, 0));
// Esc pressed in the dialog being drawn (not in a popup over it): every dialog closes with it.
bool dialogEscape();
// A heading inside a dialog: a dark band as wide as the content, with a line under it.
void dialogHeading(const char* text);
// A menu that pops up (right click on the last item, or opened with OpenPopup): roomy rows,
// rounded corners and a margin around the separators. End it with endMenuPopup when true.
bool beginContextMenu(const char* id);
bool beginMenuPopup(const char* id);
void endMenuPopup();

class Editor {
 public:
  struct Hooks {
    std::function<void(const std::string& id)> use;     // make it the current theme
    std::function<void()> importFile;                   // File → open dialog
    std::function<void(const std::string& id)> exportFile;
    std::function<void(const std::string& dir)> openFolder;
  };
  bool open = false;
  // `current` is the theme in use; editing a theme makes it the current one.
  void draw(Library& library, const std::string& current, const Hooks& hooks);

 private:
  std::string selected_, message_, filter_;
  bool dirty_ = false;
  char newPalette_[64] = "";
  char newName_[128] = "";
  bool duplicate_ = false, focusName_ = false;
};

}  // namespace vcs::theme
