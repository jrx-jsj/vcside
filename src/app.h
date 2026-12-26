// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Juan Sánchez Jurado
// VCSIDE main window: menus, docked panels and the build/run cycle.
#pragma once
#include <SDL3/SDL.h>
#include <imgui.h>

#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "about.h"
#include "assistant/panel.h"
#include "basic_syntax.h"
#include "builder_parse.h"
#include "c_syntax.h"
#include "debugmap.h"
#include "editor/text_editor.h"
#include "gfx_editor.h"
#include "music/music_editor.h"
#include "kb.h"
#include "menu.h"
#include "child_process.h"
#include "cycles.h"
#include "project.h"
#include "project_form.h"
#include "elf_space.h"
#include "find_in_files.h"
#include "pluscart_server.h"
#include "plusstore.h"
#include "picobridge.h"
#include "image_viewer.h"
#include "space.h"
#include "theme_ui.h"
#include "toolchain.h"

struct ImFont;

namespace vcs {

struct OpenFile {
  std::string path;
  TextEditor editor;
  std::unique_ptr<GfxEditor> gfx;  // a .vcsgfx: the graphics editor instead of the text
  std::unique_ptr<music::MusicEditor> music;  // a .vcsmusic: the music editor
  std::unique_ptr<ImageViewer> image;  // a PNG or BMP: shown, not edited
  std::unique_ptr<ProjectForm> form;   // a .vcsproj: a form, or its text in the editor
  bool asmSyntax = true;
  std::string docLanguage;  // whose words F1 looks up first: "dasm", "bb", "tinyelf", "elf" or none
  bool requestFocus = false;
  // C: the compiler checks the editor's text a moment after each change (see c_check.h)
  bool cCheck = false;
  double checkDueAt = -1;                    // when to check next (ImGui time; -1 = nothing to check)
  std::unique_ptr<Job> checkJob;
  std::string checkCopy;                     // the temporary copy being checked
  bool checked = false;                      // liveDiagnostics are this text's (they replace the last build's)
  std::vector<Diagnostic> liveDiagnostics;
  bool dirty() const { return gfx ? gfx->dirty() : music ? music->dirty() : form ? form->dirty(editor) : editor.dirty(); }
  // The file on disk as it was when opened, saved or reloaded: another program's change shows as a new date or size.
  long long diskTime = 0, diskSize = -1;  // -1: not read yet
  bool diskConflict = false;              // changed on disk while it had unsaved changes: a bar above it asks what to keep
};

class App;

// What an App asks of the program that holds its windows (main.cpp).
struct WindowHooks {
  std::function<void()> newWindow;                         // an empty window, on the welcome page
  std::function<bool(const std::string& folder, App* from)> raiseIfOpen;  // already in another window: bring it up
  std::function<void()> quitAll;                           // File → Quit: every window
};

class App {
 public:
  static WindowHooks hooks;
  // imguiMenu: draw the menus with ImGui even where the system has a menu bar (tests)
  bool init(SDL_Window* window, ImFont* mono, bool imguiMenu = false);
  // Zoom of the whole IDE: the fonts are rasterised again at each size so they stay
  // sharp. main() rebuilds them between frames when zoomWanted() gives a new zoom.
  float zoomWanted() const { return zoom_ != builtZoom_ ? zoom_ : 0; }
  void setFonts(ImFont* mono, float zoom) { mono_ = mono, builtZoom_ = zoom; }
  float zoom() const { return zoom_; }
  void refreshMenus() { if (nativeMenu_) nativeMenuRefresh(); }
  void frame();  // draws one frame of UI
  bool wantsQuit() const { return quit_; }
  void requestQuit();       // this window: asks about unsaved files, then wantsQuit()
  void cancelQuit() { quit_ = false; }
  void closeProject();      // back to the welcome page (asks about unsaved files)
  bool hasProject() const { return !folder_.empty() || !files_.empty(); }
  const std::string& folder() const { return folder_; }
  // What a window reopens with next time: the project file, else the folder ("" = welcome).
  std::string sessionPath() const;
  SDL_Window* window() const { return window_; }
  // An action chosen in the system menu for this window: it runs in this window's next frame.
  void queueMenuAction(std::function<void()> action) { menuActions_.push_back(std::move(action)); }
  void syncSettings();      // another window saved the settings: take the shared ones
  MenuBar menuBarForSystem() { return buildMenuBar(true); }
  void showAbout() { showAbout_ = true; }
  void shutdown();
  void openPath(const std::string& path);  // project file, folder or source file

  // Scripted actions for automatic tests (--build, --select, --doc).
  void testBuild() { build(0); }
  bool testBusy() const { return building_ || spaceRunning_ || dryRunning_ || dryDueAt_ || externalEditPending_; }
  void testSelect(int firstLine, int lastLine);
  // "WORD", or "language/WORD" as F1 in a file of that language (tinyelf/PRINT)
  void testDoc(const std::string& word) {
    size_t slash = word.find('/');
    if (slash == std::string::npos || slash == 0) showDoc(word);
    else showDoc(word.substr(slash + 1), word.substr(0, slash));
  }
  std::string testMenuDump() { return nativeMenu_ ? nativeMenuDump() : std::string(); }
  bool testMenu(const std::string& path);  // "File/Save": the system menu, or the ImGui one
  void testGoToAddress(const std::string& address) { showGoToAddress_ = true, pendingAddress_ = address; }
  void testFocus(const std::string& panel) { ImGui::SetWindowFocus(("###" + panel).c_str()); }
  bool testAssistantSettingsOpen() const { return assistant_.settingsDialogOpen(); }
  // what a file dialog of that kind would answer (cdfjdriver, npcdfj...), without the system dialog
  void testDialogResult(const std::string& kind, const std::string& path) { pushDialogResult(kind, path); }
  // What completion offers for a prefix and the tooltip of a word, in the active file.
  std::string testComplete(const std::string& prefix);
  void testDefinition(const std::string& word) {
    if (activeFile_ >= 0) gotoDefinition(word, files_[activeFile_]->path, files_[activeFile_]->editor.cursor().line);
  }
  // Another program writes `addition` at the end of the open file; with `ownChange`, the editor has a change of its own first.
  void testExternalEdit(const std::string& addition, bool ownChange);
  void testFind(const std::string& query, bool replace) {
    if (activeFile_ < 0) return;
    auto& textEditor = files_[activeFile_]->editor;
    textEditor.openFind(replace);
    textEditor.setFindQuery(query);
    textEditor.findNext();
  }

  void zoomEditor(int steps);  // 0 = back to 100 %

 private:
  // panels
  void menuBar();
  MenuBar buildMenuBar(bool native);
  void dockspace();
  void projectPanel();
  void welcome();
  void emptyEditor();
  void welcomeScreen();
  unsigned iconTexture();
  void editorsPanel();
  void outputPanel();
  void problemsPanel();
  void findInFilesPanel();  // find_in_files_panel.cpp
  void spacePanel();
  void docsPanel();
  void statusBar();
  void newProjectDialog();
  void toolsDialog();
  // F7/F5 in a folder without a .vcsproj that Project::detect recognises: build it as found,
  // with or without writing the project file.
  void noProjectDialog();
  bool createProjectFile();  // saves project_ (detected, not saved yet) and opens it as a project
  void aboutDialog();
  void missingToolDialog();
  void askForTool(const std::string& id, const std::string& why, std::function<void()> then);
  void closeDialogs();

  // actions
  void openProject(const std::string& vcsproj);
  // A file a source names (include "x"), looked for next to it, in the project and its
  // include folders; "" if not there or not something to open (a ROM).
  std::string linkedFile(const std::string& name, const std::string& fromFile) const;
  void projectSettings();     // the project's .vcsproj in a tab, as a form
  void projectFileSaved();    // the .vcsproj changed: the project takes it again
  void openFolder(const std::string& dir);
  OpenFile* openFile(const std::string& path, int line = 0);
  std::string importTiaTrackerFile(const std::string& path);
  bool saveFile(OpenFile& file);          // writes it, and remembers the file's date so the change is not taken for another program's
  bool saveFileContents(OpenFile& file);
  // Files changed by another program: an open file without changes of its own takes the new contents (Ctrl+Z goes back);
  // one with unsaved changes gets a bar to reload it or keep the editor's version. Only the open files are looked at, by
  // date and size, about once a second: a few system calls, nothing read until something changed.
  void checkDiskChanges();
  bool reloadFromDisk(OpenFile& file);
  void diskConflictBar(OpenFile& file);
  static void rememberDiskState(OpenFile& file);
  double diskCheckAt_ = 0;
  bool externalEditPending_ = false;  // a test's external edit, until the next check has seen it
  // What the graphics editor checks against: a kernel of one's own for assembly, or the
  // kernel and options the main .bas sets (read again when the file changes).
  gfx::Profile gfxProfile();
  void updateBasicRegions(OpenFile& gfxFile);
  std::string gfxProfileFile_;
  std::filesystem::file_time_type gfxProfileTime_{};
  gfx::Profile gfxProfile_;
  gfx::Tv gfxTv() const;
  void saveAll();
  void build(int thenRun);  // 0 = no, 1 = run, 2 = debug
  void run(bool debug);
  void runRom(const std::string& rom);  // a ROM of the project tree, in the project's emulator
  void runOn(const std::string& emulatorId);  // the project's ROM in another emulator (Test7800)
  void launchEmulator(const Project& project, std::vector<std::string> args, std::string error);
  void pollBuild();
  void startSpace();
  void pollSpace();
  void loadSymbols(const std::string& stem = "");  // the build's listing and symbols, or those of another stem
  std::string resolveSource(const std::string& listingName) const;  // file name in the listing -> absolute path
  // From the last build's listing: what clicking a line's cycles shows (its address) and
  // the rules where a new 6502 page starts.
  std::string addressInfo(const std::string& path, int line) const;
  // The cycle column's tooltip: the line's cycles, then where its bytes are.
  std::string lineDetails(const OpenFile& file, int line) const;
  // "$F6F0 2": where a line's bytes start and how many there are; empty if it has none.
  std::string addressColumn(const std::string& path, int line);
  int gutterChars(const OpenFile& file) const;
  void switchCycleColumn();
  std::map<std::string, std::map<int, const ListedLine*>> addressColumns_;  // by file, first listed line of each line
  void updatePageSeparators(OpenFile& file);
  // breakpoints: per file (absolute path, 0-based lines), kept in <project>.vcsproj.user
  void loadUserState();
  void saveUserState();
  // The files open in the project when it was last closed: path, cursor (0-based); and the one in front.
  std::vector<std::pair<std::string, Coord>> savedFiles_;
  std::string savedActiveFile_;
  std::vector<std::string> debugArgs(const std::string& emulator);  // writes the scripts, returns extra arguments
  void goToAddressDialog();
  void emulatorOptionsDialog();
  void cartridgesDialog();
  std::string findProjectFile(const std::string& name) const;
  void lint(OpenFile& file);
  // Opens the documentation at a word: first among the words of languageId (KnowledgeBase::languageIds, or "dasm").
  void showDoc(const std::string& word, const std::string& languageId = "");
  bool gotoDefinition(const std::string& word, const std::string& fromFile, int fromLine);
  std::string resourceFolder(const std::string& kind);
  // Where a symbol is defined: the open file first, then the project's sources.
  bool findDefinition(const std::string& word, const std::string& fromFile, int fromLine, std::string& path, int& line);

  // editor hooks
  EditorHooks asmHooks();
  EditorHooks basicHooks();
  EditorHooks cHooks();
  EditorHooks tinyBasicHooks();
  std::string registerHelp(const Register& reg) const;
  std::vector<Token> tokenizeAsm(const std::string& line) const;
  std::optional<int> lookupSymbol(const std::string& name) const;

  // settings
  void loadSettings();
  void saveSettings();
  void addRecent(const std::string& path);

  // file dialogs (SDL3 calls back on another thread)
  void pushDialogResult(const std::string& kind, const std::string& path);
  static void SDLCALL dialogCallback(void* userdata, const char* const* files, int filter);

  SDL_Window* window_ = nullptr;
  ImFont* mono_ = nullptr;
  float zoom_ = 1.0f, builtZoom_ = 1.0f;
  ImFont* editorFont() const;
  bool quit_ = false, quitConfirm_ = false;
  bool closeProjectAfterConfirm_ = false;  // the "unsaved changes" dialog closes the project, not the window
  std::string openAfterClose_;           // and then opens this project or folder
  std::vector<std::function<void()>> menuActions_;  // chosen in the system menu, waiting for this window's frame
  int settingsSeen_ = 0;
  void doCloseProject();
  bool leaveProject(const std::string& next);
  KnowledgeBase kb_;
  std::string kbError_;
  Toolchain tools_;
  std::optional<Project> project_;
  std::string folder_;  // folder shown in the project panel
  std::string detectedFor_;          // the folder detected_ was looked for in
  std::optional<Project> detected_;  // how that folder builds, when it has no project
  std::optional<Project> buildCandidate_;  // what the no-project dialog offers to build
  int candidateRun_ = 0;                   // and what to do after (as build's thenRun)
  bool showNoProject_ = false;
  bool projectUnsaved_ = false;  // project_ is a folder's detection, with no .vcsproj written yet
  std::vector<std::unique_ptr<OpenFile>> files_;
  int activeFile_ = -1;
  int closeRequest_ = -1;
  // what the project explorer's context menu is doing: a dialog asks for a name or a confirmation
  struct FileOp {
    enum Kind { None, NewFile, NewFolder, Rename, Delete, Message } kind = None;
    std::string target;  // the folder to create in, or the file or folder renamed or deleted
    std::string name, error;
    bool opened = false;
  } fileOp_;
  void startFileOp(FileOp::Kind kind, const std::string& target, const std::string& name = "");
  void fileDialogs();
  void pathsMoved(const std::string& from, const std::string& to);  // open files and folders follow a rename
  void pathsGone(const std::string& path);                          // open files under a deleted path are closed

  // build state
  Job job_;
  // An assembly of the saved sources into a temporary folder (DASM projects): after a save or
  // when a file opens, so that addresses, page rules and symbols follow without a build.
  Job dryJob_;
  bool dryRunning_ = false;
  uint64_t dryDueAt_ = 0;  // SDL ticks; 0 = nothing waiting
  std::string dryFolder_;
  void scheduleDryBuild(const std::string& path);
  void pollDryBuild();
  bool building_ = false;
  // a PXE project's pxe.c, linked after batari Basic: its output and problems so far
  bool linkingPxe_ = false;
  std::string earlierOutput_;
  std::vector<Diagnostic> earlierDiagnostics_;
  int runAfterBuild_ = 0;
  std::string output_;
  bool outputScroll_ = false;
  std::vector<Diagnostic> diagnostics_;
  // the last build's problems, with those of each checked C file replaced by its check
  std::vector<Diagnostic> shownDiagnostics() const;
  bool sameFile(const Diagnostic& diagnostic, const std::string& path) const;
  // checking C files as they are edited: the Makefile's commands (make -n -B), then each file
  void updateCChecks();
  std::unique_ptr<Job> dryRunJob_;
  std::string dryRunOutput_, dryRunFor_;  // its output, and the project and Makefile time it is for
  std::string dryRunStartedFor_, dryRunWorkDir_, dryRunMakeDir_;  // dryRunMakeDir_: where make reads the Makefile (-C)
  EnvVars dryRunEnv_;  // the build's environment (PATH with the toolchain), also for the checks
  std::map<std::string, int> symbols_;
  // What the sources define now, before building: the open files as they are in the
  // editor and the project's other .asm files on disk (rescanned when they change).
  struct LiveSymbol {
    SourceSymbol symbol;
    std::string file;  // absolute path
  };
  struct ScannedFile {
    long long mtime = 0;
    std::vector<SourceSymbol> symbols;
  };
  std::map<std::string, LiveSymbol> liveSymbols_;  // global names (not .local)
  std::map<std::string, int> liveValues_;          // the constants that evaluate
  std::map<std::string, ScannedFile> diskSymbols_;
  uint64_t liveTicks_ = 0, diskTicks_ = 0;
  // The sources of the last build (from its listing): they are scanned too, even outside
  // the folder, so a built symbol none of them defines now was deleted or renamed, and the
  // last build's table no longer offers it.
  std::vector<std::string> builtFiles_;
  bool liveReady_ = false;  // the scan includes the last build's sources
  bool builtGone(const std::string& name) const {
    return liveReady_ && !builtFiles_.empty() && !liveSymbols_.count(name);
  }
  void refreshLiveSymbols(bool force = false);
  std::string liveSymbolText(const LiveSymbol& liveSymbol, bool full) const;
  // C completion: the names in the folder's C files on disk, read again when their date changes (an open file is read
  // from its editor instead), and what to offer for a word being typed in a C file.
  struct ScannedCFile {
    long long mtime = 0;
    std::vector<CName> names;
  };
  std::map<std::string, ScannedCFile> diskCNames_;
  std::string cDiskFolder_;  // the folder diskCNames_ is from
  uint64_t cDiskTicks_ = 0;
  void refreshDiskCNames();
  std::vector<Completion> completeC(const std::string& prefix, const std::string& line);
  AddressMap addresses_;
  std::map<std::string, std::set<int>> breakpoints_;
  std::set<std::string> treeToggled_;  // project tree folders opened or closed against their default
  // What Git ignores in the folder (shown dimmed in the tree), asked again every few seconds.
  std::set<std::string> gitIgnored_;  // absolute paths, folders without the final separator
  std::unique_ptr<Job> gitJob_;
  std::string gitFolder_;
  double gitAskedAt_ = -100;
  void updateGitIgnored();
  bool showGoToAddress_ = false;
  bool showEmuOptions_ = false;
  bool showCartridges_ = false;  // Build > Emulated cartridge > Cartridges...
  std::string cartridgeSelected_;
  std::string emuOptionsTab_;  // emulator whose tab to select when the dialog opens
  char goToAddress_[64] = "";
  std::string pendingAddress_;  // tests
  std::string lastStatus_;
  Job spaceJob_;               // second DASM run (-f2) for the space report
  bool spaceRunning_ = false;
  unsigned bottomDock_ = 0;    // dock node of the output panel (the space panel joins it)
  std::optional<SpaceReport> space_;
  std::optional<ElfSpace> elfSpace_;  // ELF projects
  // TinyELF Basic: the program memory AUTORUN.BAS takes and its share of the SaveKey
  struct TinyElfSpace {
    long programMemory = 0, saveKeyBytes = 0;
  };
  std::optional<TinyElfSpace> tinyElfSpace_;
  void measureElf();
  void measureAce();
  // The PlusCart on the local network: the project's ROMs served as its API host.
  PlusCartServer plusCart_;
  void togglePlusCart();
  void updatePlusCartRoms();
  // Or the ROM uploaded to the user's PlusStore account (Build > Upload to the PlusStore).
  PlusStoreUploader plusStore_;
  PlusStoreSettings plusStoreSettings_;  // global (settings.json), Settings > PlusStore...
  bool showPlusStore_ = false;
  void uploadToPlusStore();
  void pollPlusStore();
  void plusStoreDialog();
  bool finishBasicBuild();
  void measureBasic(long romSize);
  void buildTinyElf(int thenRun);
  // Build > Write to the SaveKey: builds, then writes AUTORUN.BAS onto a real SaveKey through
  // a PicoBridge (picobridge.h); a SaveKey without TinyELF's drive is formatted only after asking
  SaveKeyWriter saveKey_;
  bool writeSaveKeyAfterBuild_ = false, showSaveKeyFormat_ = false;
  void writeToSaveKey();
  void startSaveKeyWrite(bool mayFormat);
  void pollSaveKey();
  void saveKeyFormatDialog();
  void measureTinyElf(long programBytes);
  std::string spaceNote_;      // why there is no report (ELF, custom build...)

  // Find in files (find_in_files_panel.cpp): a panel docked with the Project panel
  struct FindInFiles {
    std::string query, replacement, include, exclude;
    bool matchCase = false, wholeWord = false, regex = false;
    bool showReplace = false, showFilters = false;
    fif::Search search;
    std::vector<fif::FileResult> results;
    std::unique_ptr<fif::Matcher> matcher;  // the results' query (replace previews)
    std::set<std::string> collapsed;        // files whose lines are hidden
    std::string error;                      // the regular expression does not compile
    bool searched = false;                  // results are for the query as it is
    std::string folder;                     // the project they are from
    double changedAt = -1;                  // the query changed: search a moment later
    int focusQuery = 0;                     // frames left to put the keyboard in the search box
    bool confirmReplaceAll = false;
  } find_;
  void openFindInFiles();   // Ctrl/Cmd+Shift+F: the panel, its box focused, the selection in it
  void startFindInFiles();
  // Replaces the matches of the results' files (fileIndex -1: all of them); open editors
  // change their text (it can be undone), other files are written.
  void replaceInFiles(int fileIndex);
  void findResultClicked(const fif::FileResult& result, const fif::ResultLine& line, const fif::Span& span);

  // docs
  std::string docQuery_;
  std::string docTopic_;  // instruction / register / format id currently shown
  bool docSearchText_ = false;
  bool docReveal_ = false;  // F1 opened a word: the list opens its branch and scrolls to it once  // the search looks in the entries' text too, not only their titles
  // Which languages' words the list shows: DASM (the 6502 instructions), batari Basic, ELF, TinyELF Basic.
  static constexpr const char* kDocLanguages[4] = {"dasm", "bb", "elf", "tinyelf"};
  bool docLanguageShown_[4] = {true, true, true, true};
  bool focusDocs_ = false;

  // the optional AI assistant (docs/design-assistant.md)
  assistant::AssistantPanel assistant_;
  bool showAssistant_ = true;
  bool showDocs_ = true;  // the Documentation panel (F1 opens it again)
  void assistantPanel();

  // dialogs
  bool showNewProject_ = false, showTools_ = false, showAbout_ = false;
  std::optional<AboutInfo> about_;  // while the About window is open (not on macOS)
  unsigned aboutTexture_ = 0;       // the icon, as an OpenGL texture
  // a tool the build or the run needs and is missing; missingThen_ retries
  std::string missingTool_, missingWhy_;
  std::function<void()> missingThen_;
  bool showMissingTool_ = false;
  char npName_[64] = "mygame";
  std::string npDir_;
  int npLang_ = 0, npExample_ = 0;
  std::string npTvId_ = "NTSC";  // 0 = empty, then Project::examples()
  std::string npError_;                       // why the last "Create" failed, shown in this window's New project dialog
  std::string npFormat_ = "4K";                // DASM and batari Basic: the cartridge (formats.json id)
  std::string npCdfjDriver_, npCdfjError_;    // CDFJ: the user's own driver, chosen before Create
  std::string npElfCartridge_ = "chameleon";  // ELF: the emulated cartridge's id
  bool npChameleonBuild_ = true;  // ELF: the Chameleon image besides the ROM
  bool npWithoutAi_ = false;      // the new project is made without AI (Project::ai)

  // settings
  std::vector<std::string> recent_;
  bool showCycles_ = true;
  int tabSize_ = 4;  // columns per tab in the editor (View > Tab size)
  bool columnAddresses_ = false;  // the cycle column shows each line's address and bytes instead
  bool showPages_ = true;  // 6502 page separators in assembly files
  std::string projectsDir_;  // where New project makes them: the folder of the last one made
  bool resetLayout_ = false;
  // themes
  theme::Library themes_;
  std::string themeId_ = "dark";
  theme::Editor themeEditor_;
  void useTheme(const std::string& id, bool save = true);
  bool nativeMenu_ = false;  // menus in the system menu bar (macOS)

  std::mutex dialogMutex_;
  std::deque<std::pair<std::string, std::string>> dialogResults_;
  std::string pendingDialogKind_;
};

}  // namespace vcs
