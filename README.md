<p align="center">
  <img src="assets/icon/vcside-256.png" alt="VCSIDE" width="160" height="160">
</p>

<h1 align="center">VCSIDE</h1>

<p align="center">
  <strong>A small native IDE for making Atari 2600 games.</strong><br>
  DASM, batari Basic and C for ELF cartridges, with graphics and music editors, a built-in reference and optional local AI.<br>
  macOS, Windows and Linux. One executable. Not based on VS Code.
</p>

<p align="center">
  <a href="#highlights">Highlights</a> ·
  <a href="#what-it-does-today">Everything it does</a> ·
  <a href="#building">Building</a> ·
  <a href="docs/design.md">Design</a> ·
  <a href="#licences">Licences</a> ·
  <a href="#acknowledgements">Acknowledgements</a>
</p>

<p align="center">
  <img alt="License: GPL-3.0-or-later" src="https://img.shields.io/badge/code-GPL--3.0--or--later-blue">
  <img alt="Knowledge base: CC BY-SA 4.0" src="https://img.shields.io/badge/knowledge%20base-CC%20BY--SA%204.0-lightgrey">
  <img alt="Templates: CC0" src="https://img.shields.io/badge/templates-CC0-brightgreen">
  <img alt="Platforms" src="https://img.shields.io/badge/platforms-macOS%20%C2%B7%20Windows%20%C2%B7%20Linux-orange">
  <img alt="Status: 0.3.0" src="https://img.shields.io/badge/status-0.3.0-yellow">
</p>

---

## Highlights

- **Write, build and run in one place.** DASM (F7), batari Basic 1.9 and C for ELF and ACE cartridges (ARM, with your own `make`); run in Gopher2600 or Stella (F5) or debug with your breakpoints (F6).
- **An editor that knows the 2600.** Cycle counts on every instruction, 6502 page separators, hover help for every opcode and TIA/RIOT register, completion, and a space report per ROM bank.
- **Draw and compose without leaving the IDE.** A graphics editor for sprites and playfields (TIA objects as layers, flicker, kernel-aware warnings) and a tracker for TIA music and for sampled music on ELF cartridges, both generating the code your game includes.
- **A reference built in.** The Documentation panel (F1) holds all 256 opcodes, the TIA and RIOT registers with their known issues, cartridge formats and TV standards; every fact cites its source.
- **Optional AI that stays on your computer.** An assistant with a language model that runs locally through a helper that ships with VCSIDE (or any server you already run). It looks things up in the reference, can read your project, proposes edits you accept or reject, and explains build errors. Off until you turn it on; nothing leaves your machine unless you set up a remote model.
- **Yours to theme and translate.** Every colour is a named role in a theme file; the interface is available in English and Spanish, with a catalogue format for more.

> Status: 0.3.0 ([what is new](docs/releases/0.3.0.md)). Design and phases in [`docs/design.md`](docs/design.md).

## What it does today

- **Projects**: `.vcsproj` files (JSON) with language, main file, ROM, cartridge format, TV standard, emulator and illegal-opcode policy. New projects keep their programs in `src/`, their graphics and music in `resources/gfx/` and `resources/music/`, what the editors export from them in `generated/gfx/` and `generated/music/`, and what the build writes in `build/`; the `.vcsproj` names those folders (`source_dir`, `resources_dir`, `generated_dir`, `build_dir`, also in *Project settings*), DASM looks for includes in them, a Makefile gets them as `SRC_DIR`, `GENERATED_DIR` and `BUILD_DIR`, and a `.gitignore` leaves out `build/` and each person's `.vcsproj.user`. Older projects without them keep every file where it is. *New project* chooses the language and, for DASM and batari Basic, the cartridge (2K, 4K, F8, F6, F4, DPC+, CDFJ; PXE for batari Basic), and starts every one either empty or from *VCSIDE The Game*: a small complete game (title screen with a menu, a room, a hero, enemies, a shot, score, lives, music and effects) written for each language and cartridge, with or without the title screen. *Start from* also has the examples: an animated sprite drawn in the graphics editor, music on a DPC+ cartridge (its ARM driver is copied from the batari Basic that VCSIDE installs) and C and music on a CDFJ cartridge. The CDFJ driver has no licence that lets VCSIDE ship it, so a CDFJ project asks for your own copy, in *New project* or later from *Problems*, and keeps it as `cdfj_driver.bin`. The dialog remembers the folder where the last project was made.
- **Build** with DASM (F7). Errors and unresolved symbols go to *Problems*, and clicking one opens the line. ELF projects use their own `build_command` (e.g. `make`). Any project can build with a command of its own (`build_command`: `make`, `sh build.sh`, or a line with `&&` run by the shell), use a DASM or batari Basic of its own instead of the one in *Settings → Tools* (`tool_paths`) and pass more arguments to DASM (`build_flags`, e.g. `-DPAL=1`). The project's settings are in *Build → Project settings...* (or clicking the `.vcsproj` in the tree): a form, or the JSON as text with a switch between both; keys VCSIDE does not use are kept. Opening a folder that has a Makefile or a build script and no project offers to create one for it, with the main source and the ROM read from the folder.
- **ELF cartridges** (C on the cartridge's ARM, with arm-none-eabi-gcc): the new-project template has a Makefile, its own `vcsLib.h`, the long calls to the loader and the checks of the ELF rules. `make` gives the ROM (`build/<name>.bin`, a relocatable object for Stella, Gopher2600, PlusCart and UnoCart); `make chameleon CHAMELEON_FW=<folder>` links it with the Chameleon Cart firmware (its template is not included). The new-project dialog asks for which cartridges (the ELF ROM always; the Chameleon image and the ACE file if ticked: only those get their folder and their Makefile target) and which build F7 makes. gcc and ld errors, undefined symbols with the file that uses them and make's own errors go to *Problems*.
- **ACE cartridges** (C on the PlusCart's or UnoCart's Cortex-M4, run from its RAM): *New project → C for ACE* has a Makefile, `ace.h` with a bus library of its own and the ACE header; `make` gives `build/<name>.ace`, which runs in Gopher2600 with source debugging. A new ELF project with the ACE file ticked also builds as an ACE file with `make ace`. `.ace` files open as ROMs (a double click in the project tree runs one), and the space report shows the file against the cart's flash and the program against its RAM.
- **Emulated cartridge** (*Build → Emulated cartridge*, ELF, ACE and TinyELF Basic): UnoCart, PlusCart (216 MHz), Chameleon Cart (64 MHz, ELF only) or one of your own (*Cartridges...*: name, clock, memory, flash and RAM, kept for every project). Gopher2600 and Stella run the ARM at that cartridge's clock, which the program also gets in `MP_CLOCK_HZ`, so a game runs in the emulator about as fast as on the cart; for ELF, the space report measures against it.
- **Serve to the PlusCart** (*Build → Serve to the PlusCart (Wi-Fi)*): VCSIDE answers as the cart's API host on the local network, so its menu lists the project's ROM, read again after each build. Not tried on a real cart yet.
- **TinyELF Basic** (Al_Nafuur's BASIC machine for the PlusCart and the UnoCart, GPL-3, not shipped): *New project → TinyELF Basic* holds one numbered BASIC listing; F7 puts it on a SaveKey image as `E1:AUTORUN.BAS`, which TinyELF Basic (v0.22 or later, downloaded as a tool) loads and runs at power-on, and F5 runs it in Gopher2600 with the SaveKey and the computer's keyboard as a KeyPortari. *Build → Write to the SaveKey (PicoBridge)* puts it on a real SaveKey through Al_Nafuur's PicoBridge (a Raspberry Pi Pico as a USB-to-I²C bridge), for the PlusCart or UnoCart. No compiler needed.
- **batari Basic** (1.9, the official WebAssembly build, with [wasmtime](https://wasmtime.dev/)): F7 runs its `2600basic.sh`/`2600bas.bat` next to the `.bas` (in the project's folder when it has a `generated_dir`, so that an `asm` block can `include "generated/music/music.asm"`: `inline` takes no folders; its files then go to `build/`). Its own errors and DASM's errors in the generated assembly go to *Problems* on the line of the `.bas` (through the `;;line N;;` marks of the `.asm`). The ROM, listing and symbols are left as `main.bas.bin`, `.lst` and `.sym`, so breakpoints, *Go to address* and the emulators' symbols work as in DASM. The space report takes the bytes left per bank from its output. The editor colours its keywords, the registers and the labels, with hover help and completion; F12 goes to a label. PXE projects (`set kernel PXE`, ZackAttack's ELF kernel) build with the PXE beta of batari Basic, unpacked into the `bb-pxe` folder of VCSIDE's tools folder; a `pxe.c` next to the program is then compiled and linked into the kernel's ELF with the Arm GNU toolchain (its `vcsEndOverblank` wrapped, once per frame), which is how *VCSIDE The Game* plays its TIA music from C.
- **Run** in Gopher2600 (the default for new projects) or Stella (F5 build and run, F6 debug). The cartridge format and TV standard are passed on the command line, and both emulators load the `.sym` symbols of the build.
- **Breakpoints**: click in the left margin or press F9. F6 places each one on its instruction's address and bank (from the listing, following `RORG`) and passes them to the emulator:
  - Gopher2600 gets them all in a script (`-script`);
  - Stella gets them all in `build/<rom>.script`, which its debugger runs when it opens (VCSIDE points its user folder at `build/`, which Stella 7.0 follows on Linux and Windows; the macOS app ignores it and reads the script from its `HOME`, so a copy goes there too).
  - They are kept in `<project>.vcsproj.user` (add it to `.gitignore` if you don't want to share it), with the files that were open and where the cursor was in each.
- **Emulator options** (*Build → Emulator options...*): how each emulator starts, per project. Sound, debug colours, the TV switches and difficulty switches, controllers, palette and TV effects, random RAM/CPU/TIA on reset, breaks on bad port accesses, TIA revisions, ARM checks for DPC+/CDFJ/ELF... (54 Stella options, 21 Gopher2600 ones, with their help on hover), plus free extra arguments. TV standards: NTSC, PAL, PAL60, SECAM, NTSC50 and SECAM60 (Stella), PAL-M (Gopher2600), or *Multiple (in the code)* for a program that handles several systems itself (the DASM template then chooses with `-DPAL=1`); a new project offers the ones its language can build for.
  - The emulators start with a private copy of your own settings (Stella: `-basedir`, or `HOME` for the macOS app; Gopher2600: portable mode), because Stella saves every command-line option when it quits. So these options never end up in your settings, and changes made inside an emulator started from VCSIDE are not kept.
- **Go to address** (Ctrl+Shift+G): from an address the emulator shows (PC, a break) to its source line, in every bank where it exists.
- **Tools** are found in `PATH` and the usual install folders, or set by hand in *Settings → Tools*. Before building or running, VCSIDE checks what the project needs; if something is missing, a window says what it is and how to install it, with its official download page, *Choose the file...* and *Search again*, and then carries on:
  - DASM projects: DASM;
  - batari Basic: its `2600basic.sh` / `2600bas.bat` (which brings its own DASM) and, for 1.9, wasmtime; for PXE projects, the PXE beta of batari Basic (`bb-pxe`);
  - ELF: the Arm GNU toolchain and GNU Make (their folders are put first in `make`'s `PATH`, since an app opened from the desktop does not have the shell's);
  - running: the project's emulator.
- **Editor**:
  - DASM syntax colouring, with illegal opcodes in their own colours (purple for stable ones, red for unstable ones).
  - A cycle column for every instruction (e.g. `4/5` when crossing a page, `2/4` for a branch). Symbols from the last build are used to tell zero page from absolute.
  - Select lines to see their total cycles, bytes and fraction of a scanline in the status bar.
  - Click the cycle column to switch every editor between cycles and each line's address and size in the last build (*View → Addresses instead of cycles*); resting the mouse on it shows the cycles, the addressing mode, the bank, the place in the ROM file and whether it crosses a page. A red rule marks where each 256-byte page of the 6502 starts and a blue one where a new bank starts (*View → Show 6502 page separators*), above the `ORG` that places it; when a page starts inside an instruction, an arrow points at that line.
  - *View → Tab size* (4 by default); space indentation is shaded by the file's own step.
  - Hover help for instructions, registers and symbols, plus completion (Ctrl+Space; Control+Space on macOS, where Cmd+Space is Spotlight). It matches in any case and puts the word as it is defined (`colubk` becomes `COLUBK`); instructions and directives keep the case you type. Labels, constants and macros count as soon as they are written, in the open files and in the project's other sources, before any build; constants show their value and the cycle counts use it. A symbol of the last build that its sources no longer define (deleted or renamed) is no longer offered. In C, completion offers the names in the project's code (functions, variables, `#define`s and types, from the open files and the rest of the project, with the line that declares them), vcsLib's functions and constants in an ELF project, the registers and C's keywords; after `.` or `->`, the fields of the project's structs. Nothing is offered inside a comment or a string.
  - Ctrl/Cmd+click on a file a line names opens it: DASM's `include` and `incbin`, C's `#include`, batari Basic's `include`, `inline` and `incgraphic`, and the `.vcsgfx` of a `rem vcsgfx` block. It is looked for next to the file, in the project, in its include folders and in `include/`.
  - Indentation as the file has it: Tab, Shift+Tab, Backspace and Enter go by its levels, of a tab or of the spaces most of its lines use. In C, Enter after `{` or a braceless `if (...)` goes one level in, and adds the `}` when the block is not closed yet; a `{` or `}` typed on a line of its own goes where its block says; Enter in a block comment goes on with ` * `.
  - Folding (arrows in the gutter, Ctrl/Cmd+Alt+Up and Down, *Edit → Fold all*): regions found from the text. DASM: `MAC`/`ENDM`, `IF`/`ENDIF`, `REPEAT`/`REPEND`, `SEG` and `SUBROUTINE` sections, each global label to the next one and runs of comments. batari Basic: `function`, `data`, `asm`, blocks such as `player0:` up to `end`, the `rem vcsgfx` blocks, labels and runs of `rem`. C: braces, `#if`/`#endif` and comments.
- **Documentation panel** (F1 on a word):
  - all 256 6502 opcodes, grouped as legal, stable illegal and unstable illegal;
  - TIA and RIOT registers with their known issues;
  - cartridge formats and TV standards.
- **Space report** after each DASM or batari Basic build:
  - bytes used and free per ROM bank, in the 2600's RAM (with room left for the stack) and in the cartridge's RAM (Superchip, FA, CV);
  - warnings for full banks, wrong ROM sizes and code on bank-switch hotspots, with the source line when possible;
  - thresholds per project: `space_warn_percent` and `stack_reserve` in the `.vcsproj`;
  - ELF projects: code, code in RAM (`.RamFunc`), constants and variables read from the ROM's sections, measured against the cartridge chosen in the new-project dialog or the project settings:
    - Chameleon Cart: flash (128 KB) and RAM (36 KB), or the sizes set in the project (512 KB and 144 KB on its 512 KB model). Exact when the Chameleon image is built, otherwise estimated with the firmware's measured share.
    - PlusCart or UnoCart (firmware 2.3.32 or later): the loader's 96 KB RAM buffer (a file that fits is read whole into it; a bigger one goes to flash and only the code, the variables with a value and the constants with relocations are copied) and the 64 KB of CCM RAM for the zeroed variables. The buffer size can be set in the project.
- **Graphics editor** (`.vcsgfx`, *File → New graphics...*):
  - Sprites built from the TIA's five movable objects (P0, P1, M0, M1, BL) as layers, each with its position, width, reflection and colour per row and frame, in animation frames. A multicolour sprite is any mix of them.
  - Flicker phases: layers in different phases are drawn on alternate frames, so an object can be used more than once; the preview shows the flicker.
  - Playfields of 40 columns whose rows each have their own mode (mirror or repeat), colours and, if drawn, their own right half (asymmetric): changes in the middle of the screen and of the line.
  - Kernel profiles: the graphics know what draws them, a kernel of one's own or one of batari Basic's (standard with its `kernel_options` and `pfres`, multisprite, DPC+, PXE), taken from the project's main program unless the file chooses another. The editor offers only the objects the kernel draws (P0-P16 where it has them), hides the row colours it cannot change, hatches the playfield columns it does not show and mirrors multisprite rows.
  - Drawn as the TIA and the kernel would (object priority, a missile in its player's colour, one colour where the kernel has one), with warnings for that kernel.
  - Named animations: steps that show a frame for a number of video frames, looping or not, played in the preview. DASM gets frame pointer tables and per-animation step tables (frame, duration); batari Basic gets a subroutine to `gosub` once per frame, which can also be kept up to date in the program.
  - batari Basic programs keep the graphics up to date: the lines between `rem vcsgfx <file>.vcsgfx <name> [frame N | animation NAME] [as playerN]` and `rem vcsgfx end` are rewritten with the current blocks every time the graphics are saved (*Copy as → batari Basic, kept up to date* gives them ready to paste).
  - The tables can go to one file, one file per sprite and playfield (`<name>.<item>.gfx.asm`) or one per group (`<name>.<group>.gfx.asm`), chosen in the editor's toolbar; files an earlier choice generated are removed.
  - ELF projects get `<name>.gfx.h` on save: `const uint8_t` arrays per frame, `#define`s, the animations as step arrays and `vcsgfx_animate()` to play them from C.
  - Projects with a kernel of their own get `<name>.gfx.asm` on save (in `generated/gfx/`, or next to the `.vcsgfx` in older projects); *Copy as...* gives DASM tables or the kernel's batari Basic blocks (row order, `playerNcolor:`, 32- or 16-column playfields, `DFnFRACINC` for DPC+ and PXE). *Import* reads those, PlayerPal's assembly tables, batari Basic's blocks and the playfields of masswerk's Tiny VCS Playfield Editor (with its mode and line height) from the clipboard.
- **Music editor** (`.vcsmusic`, *File → New music...*), for the TIA's own two channels, or as samples on an ELF cartridge:
  - A tracker grid (notes from the computer keyboard, laid out as a piano) and a piano roll of the same pattern; patterns played in an order list with a loop point; speed and swing.
  - Instruments: melodic ones choose among the tonal sounds of AUDC (square, square ÷6, ÷31, 5 bits, ÷93...), drums give AUDC and AUDF frame by frame; volume with a held loop, release after a note off, and a pitch envelope in cents (the closest AUDF for every note and frame) or in AUDF steps.
  - Variants: an instrument can have several volume envelopes and releases, picked per cell in the effect column (`V1`, `R2`...).
  - Note by note: what each note writes with an instrument and how far off every frame is; any note can be tuned by hand, with its own AUDC and AUDF list.
  - *Registers* view: what the player writes to AUDC, AUDF and AUDV on every frame of the pattern, which values change (each change is a write) and, under the mouse, why.
  - How out of tune each note is: every note, key of the piano and bar of the piano roll is coloured by its cents against A440; the *Tuning* tab lists the AUDC and AUDF of each note, the worst and the average, and *Tune the song* finds the transposition and the A4 that suit the song best (for its worst note or for the average).
  - Played as the TIA plays it, counter by counter (checked against Gopher2600), on NTSC or PAL as the project says; *Save as WAV* writes the song once through.
  - Sound effects for the game (a jump, a shot), each an instrument and a note on a channel; while one sounds, the song waits on that channel (usually channel 1). In a song of samples, an effect can play on the TIA's channel 1 instead, as a TIA sound (noise included), while the song keeps all its voices on AUDV0.
  - *Export...*: on every save, `<name>.music.asm` with VCSIDE's own player (CC0, about 400 bytes, 19 bytes of zero page) and the song, for DASM or batari Basic, or `music.h` with a TIA player in C for ELF games and the PXE kernel. The player writes exactly what the editor plays (checked on a 6502 emulator). The DASM example and the batari Basic template play a song with two effects.
  - *File → Import TIATracker song...* (or opening a `.ttt`): the song as a `.vcsmusic`, instruments, percussion, patterns, speeds and loops included, playing as TIATracker plays it.
  - Patterns can have a speed and swing of their own.
  - *Samples (ELF)*: 1 to 4 voices with waveforms (square with any duty, triangle, sawtooth, sine, noise, or drawn by hand) and exact pitch, mixed by the cartridge's ARM into one AUDV0 sample per scanline, overblank included. Exported as `<name>.music.h`, a C player (CC0) that plays exactly what the editor plays; the ELF template and its example play a 3-voice song with two effects, one of them on the TIA's channel 1. Songs of up to 3 voices also export for DPC+ (`<name>.music.asm` for DASM, included three times: the player, the waveforms in the display data and the frequency table; checked in Stella) and for CDFJ (`<name>.music.h` for the ARM code, which gives each voice its waveform and note through two hooks; checked in Stella with the CDFJ example).
- **Find in files** (*Edit → Find in files...*, Ctrl+Shift+F): a panel docked with the project's files that searches the whole project in the background, with match case, whole word and regular expressions, files to include and exclude (globs), and the unsaved text of open editors. Results are grouped by file with the matches marked; a click opens the line with the match selected. It leaves out what the project tree shows faded (build output, what Git ignores), dot folders and binaries, and stops at 2,000 matches. Replace previews each change and works on all the files or one; open files change in their editor, where Undo brings them back.
- **Illegal-opcode policy** per project: allow, stable only, warn or forbid.
- **Menus** in the system menu bar on macOS (application menu with About, Tools and Language; Window menu), and in the window on Windows and Linux. Ctrl shortcuts are Cmd on macOS; Replace is Cmd+Option+F there, since Cmd+H hides the app, and completion is Control+Space, since Cmd+Space is Spotlight.
- **Assistant** (optional, off until you turn it on at the first-start question or in *Settings → Assistant*): a chat panel that runs a language model on your computer with a helper (llama.cpp) that ships with VCSIDE: pick a model (or one you already have as a `.gguf` file), confirm the download once, and ask. Ollama, LM Studio, a llama.cpp server you already run (ports 8080 and 9931 are looked for) or any OpenAI-compatible address work as advanced options; on macOS an HTTPS endpoint (including Anthropic's API and NVIDIA's hosted models, with the key kept in the Keychain and an optional token budget) can be used too. Names it knows in your question, the selection and the build errors are looked up in the knowledge base, and the parts of the whole project that match the question (found with an index of its files built on your computer: by keywords and, if you turn it on and download a small embedding model, by meaning) go along with a map of the files, so it can answer about code that is not open; answers are formatted, and any code block can be applied to the editor as one undoable step. With *Agent* on, the assistant can also read the project's files, look things up, describe a graphics or music file, propose edits (each one waits for your click, and everything it changed can be undone) and, if you allow it each time, build and run. *Explain errors* adds a button to the panel and to *Problems*. Nothing is sent anywhere unless you set up a model; files that may hold secrets are never read. Chats are kept in VCSIDE's data folder, as tabs that open again with their service and model, and so is the project's search index: nothing is written in the project. A `VCSIDE.md` in the project holds notes the assistant reads first. Design in [`docs/design-assistant.md`](docs/design-assistant.md).
- **Without AI**, for contests and classes that do not allow it: *New project → Without AI* (or *Without AI in this project* in its settings) writes `"ai": false` in the `.vcsproj`, and while that project is open no AI tool runs; *Settings → Assistant → Turn off every AI tool* does it for every project; and `--no-ai` on the command line, or the environment variable `VCSIDE_NO_AI=1`, does it for that run whatever the settings and the project say. The status bar shows *No AI* with the reason.
- **About** (*VCSIDE → About* on macOS, *Help → About* elsewhere): the system's About panel on macOS, a window of its own on Windows and Linux. Both show the icon, the version, VCSIDE's licences, the libraries built in, the tools it works with by group (compilers and assemblers, emulators, build helpers) with the versions it was tested with and their licences, the sources of the knowledge base, the Solarized palette and the fonts.
- **Themes** (*View → Theme*): Dark, Light, Solarized Light and Solarized Dark, plus your own. Every colour of the IDE is a named role (interface, dialogs, code editor, syntax, messages, space report, graphics editor), and the code editor can shade each indentation level. *Edit themes...* changes them live: a theme can build on another one and keep only its differences, use a palette of named colours, refer to other roles and set alpha. Themes are `.vcstheme` files (JSON) that can be exported, imported, copied as text and pasted.
- **Several windows**, one project each: *File → New window* (Ctrl+Shift+N, Cmd on macOS) opens one on the welcome page; *Close project* takes a window back to it; closing a window (Ctrl+Shift+W) removes it, and the last one goes back to the welcome page before the program quits. A project already open in another window brings that window forward. Settings (theme, zoom, recent projects) are shared.
- **Project panel**: every file and folder of the project, hidden ones too (only Git's own `.git` folder is left out). What Git ignores, and the `build` folder, show dimmed. A right click opens, makes a new file or folder, renames, duplicates, deletes, copies the path or shows the file in the file manager.
- **Sessions**: VCSIDE opens again with the windows it had when it quit (or when its last window was closed): each one with its project or folder, where it was on the screen and its size, and in each project the files that were open, the cursor in each and the breakpoints. Started with a file or folder to open, it opens just that.
- **Welcome page** when nothing is open: the icon, *New project*, *Open project*, *Open folder* (any folder, with or without a project; F7 in a folder without one recognises a Makefile or build script, a DASM source with its `processor` line or a batari Basic one, in it or in `src/`, and offers to build it as found or to write the project file first) and the recent projects and folders, one click away.
- **Images**: PNG and BMP files open in a viewer with sharp pixels. A click zooms in (Alt+click or the right button zooms out), the wheel zooms at the pointer, dragging moves the image; the bottom line gives the pixel and its colour. The view follows the file when it changes on disk.
- **Zoom** of the whole IDE: Ctrl+`+`/`-`/`0` (Cmd on macOS), Ctrl + mouse wheel in the editor, or *View*. The fonts are drawn again at each size, so they stay sharp; the zoom is remembered. Shortcuts go by the character of the key, so they work on any keyboard layout (Ctrl+`/` is Ctrl+Shift+7 on a Spanish one).
- **Interface languages**: English, plus catalogs in `data/i18n/` (Spanish included). Catalogs can be partial, and anything missing falls back to English.

## Building

You need CMake 3.24+, a C++17 compiler and, optionally, SDL3 installed (otherwise it is downloaded and built).

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build
```

- macOS: `build/VCSIDE.app`
- Windows / Linux: `build/vcside[.exe]`, with `data/` next to it.

Linux and Windows builds can also be made from any machine with Docker (`tools/docker/`):

```sh
docker build -t vcside-linux -f tools/docker/linux.Dockerfile tools/docker
docker run --rm -v "$PWD":/src -w /src vcside-linux sh tools/docker/build-linux.sh      # build-linux/, runs the tests
docker build -t vcside-windows -f tools/docker/windows.Dockerfile tools/docker
docker run --rm -v "$PWD":/src -w /src vcside-windows sh tools/docker/build-windows.sh  # build-windows/vcside.exe
```

The Windows one is cross-compiled with MinGW-w64 and linked statically (SDL3 included): `vcside.exe` and `data/` are the whole program. Its tests run in Wine with `VCSIDE_TEST_DATA=Z:<repository>/data wine64 build-windows/vcside_tests.exe`. `VCSIDE_CONFIG_DIR=<folder>` makes VCSIDE keep its settings there instead of the user's (for tests). VCSIDE needs OpenGL 2.1 or later; it tries 3.0, 3.2 core and 2.1, and says so in a message box if none works.

## Releases

`tools/release.sh X.Y.Z` publishes a version from a Mac with Docker and `gh`: it builds and tests macOS (universal), Linux and Windows, tags `vX.Y.Z`, creates the GitHub release with the packages, checksums and notes, and updates the download page of the website (`vcside-web`). What is new in each version goes in `docs/releases/X.Y.Z.md`. It signs the macOS app with Developer ID and notarises it, and signs the Windows executables, when the credentials are there (`tools/sign.sh status`). The whole process, and how to set up signing, is in [`docs/releases/README.md`](docs/releases/README.md).

## Translations

```sh
python3 tools/i18n_check.py                 # what is missing in each catalog
python3 tools/i18n_check.py --update        # add new keys (empty = English)
python3 tools/i18n_check.py --new fr Français
```

UI strings go through `T("...")`, or `F("... {0} ...", {...})` when they have values. Translations may reorder the placeholders.

## Knowledge base

`data/kb/*.json`: `6502.json` is generated by `tools/gen_6502.py`, and the TIA, RIOT, cartridge-format and TV data is written by hand. The sources for each fact are listed in [`docs/sources.md`](docs/sources.md).

## Icon

`assets/icon/vcside.svg` is the source (plus `vcside-16.svg` and `vcside-32.svg`, pixel versions for the smallest sizes). `python3 tools/make_icons.py` rebuilds the PNGs, `vcside.ico`, `vcside.icns` and `data/vcside.png` (needs `rsvg-convert`; `iconutil` on macOS). It is an original drawing, with no trademarks.

## Licences

- Code and icon (`assets/icon/`): **GPL-3.0-or-later** ([`LICENSE`](LICENSE)).
- Knowledge base (`data/kb/`): **CC BY-SA 4.0**; the code its recipes and examples put into your games, **CC0** ([`data/kb/LICENSE.md`](data/kb/LICENSE.md)).
- Project templates (`data/templates/`): **CC0** (public domain), so the games you make are yours to license as you like.
- Themes (`data/themes/`): **CC0**, except the Solarized palette (MIT, Ethan Schoonover).

Third-party licences are in [`licenses/`](licenses/README.md). External tools (DASM, Stella, Gopher2600…) are not bundled.

## Acknowledgements

VCSIDE stands on the work of the Atari 2600 community: the authors of DASM, batari Basic, Stella and Gopher2600, whose tools it drives, and everyone credited in [`docs/sources.md`](docs/sources.md) and in the editors' own help. Thanks to every one of these people and teams for their contribution to the community.

Thanks to Stephen Illingworth, author of [Gopher2600](https://github.com/JetSetIlly/Gopher2600), for his support and his feedback on VCSIDE.
