# Project templates: one set for every language and cartridge

*New project → Start from* offers the same kinds of starting point for every language and cartridge: at least the empty project and VCSIDE The Game.

- **DASM:** *New project* chooses the cartridge (2K, 4K, F8, F6, F4, DPC+, CDFJ). The empty banked template is `data/templates/dasm-banked` (F8, F6 and F4). VCSIDE The Game (`data/templates/dasm-game`, two enemies, English texts) is offered on 4K, F8, F6 and F4 with or without the title screen (on the banked ones the game is in bank 0), and on 2K without the title screen or the song (switches `TITLE_SCREEN` and `MUSIC`). DPC+ and CDFJ have an empty project (`dasm-dpcplus-empty`, `dasm-cdfj-empty`) and the game (`dasm-dpcplus-game`, `dasm-cdfj-game`, sampled music from the cartridge's voices) besides their examples.
- **batari Basic** (4K, F8, F6, F4): the empty project (the `drawscreen` loop), VCSIDE The Game in the standard kernel with or without the title screen (`data/templates/bb-game`), and the square as an example (`data/templates/bb-square`). The game has the cartridge as two players and "THE GAME" as playfield text, and the button starts it; there is no menu, because batari Basic fixes the TV timing when it compiles. It looks and plays like the DASM game: the same room, colours per row for the hero and the enemies, the shot as the ball. The banked title variant is not made.
- **C for ELF** (Chameleon and PlusCart, `data/templates/elf-game`) and **C for ACE** (`data/templates/ace-game`): the rules, the menu and the drawing are shared in `data/templates/shared/game`. The ELF empty project is the rainbow and does not yet show every argument; the ACE (vcsLib) row uses the older example.
- **TinyELF Basic:** VCSIDE The Game (`data/templates/tinyelf-game`): the same room, sprites, song and effects as `DATA` in one listing, drawn in `GRAPHICS 8`.

VCSIDE does not download the CDFJ driver (no licence found): the user chooses their own copy, see [sources.md](sources.md). Each language's template is described in [design.md](design.md), which also explains how templates share files (`data/templates/shared`, `shared.json`); the ACE template is in [design-ace.md](design-ace.md#the-ace-template-datatemplatesace-cc0).

## Goal

Every language or cartridge type offers the same kinds of starting point in *New project → Start from*, so that a newcomer can compare them and move from one to another:

1. **Empty project**: only what is needed to start writing and to build: the includes, the build file, and a frame loop that keeps the screen stable (VSYNC, blank lines, overscan; on ARM cartridges, the overblank and an empty kernel). Nothing to delete before starting.
2. **Basic game**: the *same small game* in every type (below): a player character, enemies, a shot, a playfield, music (played by the TIA on cartridges without an ARM, sampled on ARM ones) and sound effects, with a **title screen and a menu**.
3. **Showcase** (optional per type): something that shows what that choice adds.
4. **Banked title variant** (only for formats larger than 2K and 4K): the basic game with its title screen and menu in another bank, to show how bankswitching is used.

## The basic game

One design, written once per language, sharing its graphics and its songs (`data/templates/shared`). Small enough to fit a 4K DASM cartridge with the TIA music player.

- **Title screen**: the game's name (playfield letters, or a 48-pixel text where the kernel allows it) and a **menu** moved with the joystick: up and down choose a row, left and right change its value, the button acts on the row.
  - **PLAY**: the first row and the one selected at start. The game starts only by choosing it (the button on PLAY), because "press the button" alone leaves people lost.
  - **SYSTEM: NTSC / PAL60 / PAL**: the TV system, as in La Abadía del Crimen 2600: NTSC 262 lines, PAL60 262 lines with PAL colours, PAL 312 lines. It changes the frame's lines and the colour table at run time. Preselected from what the cartridge says where it says something (ELF and ACE below); otherwise from the project's TV standard.
  - **HMOVE: NORMAL / SHORT** (ELF only, if it fits): preselected from `FF_REDUCED_HMOVE`; see Credits for the consoles with the short HMOVE.
  - **EXIT** (only when the cartridge has a menu to go back to: `FF_MULTI_CART` on ELF, always on ACE): back to the PlusCart's or UnoCart's menu, as RESET does in today's templates.
  - Texts in English, like the rest of the templates.
- **Playfield**: a room with walls and a few blocks, which stop the character and the shot.
- **Player**: `hero.vcsgfx` (today's `idle` and `walk` animations), moved in four directions and mirrored when it turns.
- **Enemies**: two or three that walk and bounce off the walls (one sprite, flickered or repositioned on different bands, depending on the kernel), in a new `enemy.vcsgfx`.
- **Shot**: a missile in the direction the character faces; hitting an enemy removes it and scores.
- **Score and lives**: a score at the top or bottom; touching an enemy costs a life; after the last one, back to the title screen.
- **Sound**: the theme on the title screen and during play; effects for the shot, a hit and a lost life. TIA cartridges use `shared/theme-tia.vcsmusic` (two channels, effects that take a channel); ARM cartridges use `shared/theme.vcsmusic` (sampled voices on AUDV0, one TIA effect on channel 1), as now.

## Per type

| Type | Empty | Basic game | Showcase | Banked title |
|---|---|---|---|---|
| DASM, 2K/4K | today's `dasm` template, trimmed to the loop | 4K, TIA music | today's animated sprite (`dasm-animation`) | — |
| DASM, F8/F6/F4 | 8K skeleton with the bank switch code | — (it is the banked variant) | — | the basic game in bank 0, the title screen in bank 1 (F8; the Makefile/size notes say how to grow to F6 and F4) |
| batari Basic | `main.bas` with the loop only | standard kernel, TIA music (`bb-game`, with or without the title) | the square in a room, with music (`bb-square`) | `set romsize 8k`, the title in `bank 2` |
| DASM, DPC+ | driver and the loop | sampled music (DPC+'s three voices) | today's DPC+ music example | the title in another 4K bank |
| DASM, CDFJ | Makefile, `main.asm`, `game.c` with the loop | sampled music, logic in C | today's CDFJ example (C and music) | the title in another bank |
| C, ELF | Makefile, vcsLib, `elf_main` and an empty kernel, showing every argument | the game | today's rainbow and bar (or bus stuffing) | — (ELF has no banks) |
| C, ACE | Makefile, `ace.h`, an empty kernel | the game on `ace.h` | what the M4 adds: speed, FPU, 96 KB of RAM | — |
| C, ACE (vcsLib) | — | the ELF game, built with `make ace` (as the ACE example "the ELF game on vcsLib" today) | — | — |

## ELF: `elf_main`'s arguments, shown and used

The empty project and the game both read and comment every argument, with what each cartridge passes (verified in La Abadía del Crimen 2600):

- `args[MP_SYSTEM_TYPE]`: 0, 1 or 2 (NTSC, PAL, PAL60) from Stella's `Display.Format`, the PlusCart's TV menu option, Gopher2600's TV; measured by the Chameleon. Trusted only when it is 1 or 2 (0 may be a cartridge that does not fill it); it preselects the SYSTEM row.
- `args[MP_CLOCK_HZ]`: the ARM's clock in Hz in Stella, Gopher2600 and the PlusCart, but timer ticks on the Chameleon. The template shows why it must not be used to tell the system or to time anything.
- `args[MP_FEATURE_FLAGS]`, read with masks (the Chameleon passes 6): `FF_MULTI_CART` shows EXIT and lets RESET leave; `FF_CHAMELEON_CART` means the 6507 is already in an overblank (`vcsEndOverblank` first); `FF_REDUCED_HMOVE` preselects HMOVE: SHORT.
- What happens if `elf_main` returns, per cartridge (back to the menu on the PlusCart; a fatal error in Stella; a loop on the Chameleon): the template only returns when `FF_MULTI_CART` is set.

ACE has no such arguments: the ACE templates take the system from the project's TV standard (as `{{VISIBLE_LINES}}` does today) and the clock from `ACE_ARGUMENTS->clock_hz`, and keep the same menu.

## ELF: one game for the 2600 and the 7800 (`elf-dual`)

*Start from* offers, for ELF, "one game for the 2600 and the 7800 (Chameleon Cart)": a hero walking in a walled room to a TIA song, the same on both consoles. `src/game.c` holds the game in plain C (no bus calls) and fills `game` once a frame; `src/tia_screen.c` draws it with the TIA (the animation example's kernel: playfield walls, player 0, music written after the visible lines); `src/maria_screen.c` draws it with MARIA. `elf_main` picks the screen from `args[MP_SYSTEM_TYPE]` (`ST_NTSC_7800`, `ST_PAL_7800`), and the ELF carries the `.elf2600` and `.elf7800` marks.

MARIA's screen: a DLL with one zone per room line and one display list of three 160B objects (32 + 32 + 16 bytes) shared by every line. The ARM serves each line's 80 bytes with `vcsInjectDmaData` from buffers it packs in the VBLANK (the walls, the floor and one per row of the hero); 160B gives 12 colours, enough for the hero's five, the floor and the walls (`game_colours`). A loop in the 7800's RAM reads 19 served bytes in each VBLANK (background, palettes, the TIA's six sound registers) and then the controllers, which the ARM snoops. The 2600's playfield walls (4 pixels at the sides, 8 lines top and bottom) and the hero's two lines per row are drawn the same way on both, so the pictures match.

The Chameleon image is always made (it is the only cartridge that runs the 7800 side). Build > *Run on the Atari 7800 (Test7800)* runs it in Test7800 without changing the project's emulator. What only real hardware can tell is in [sources.md](sources.md#atari-7800-on-the-chameleon-cart-2026-11-15).

## ELF: VCSIDE The Game for the 2600 and the 7800 (`elf-game-dual`)

*Start from* offers, for ELF, "VCSIDE The Game (2600 + 7800, Chameleon Cart)". The 2600 side is VCSIDE The Game as it is: `src/tia_game.c` is `elf-game`'s `main.c` with `elf_main` renamed `tia_game_run` (a test checks the rest is the same). The 7800 side (`src/maria_game.c`) runs the same rules and menu (`game.c`, `menu.c`, the texts of `screen.c`) and the same sampled song, with its own art (`src/art7800.c`, drawn as text, a character a pixel): wooden walls, a floor of bevelled tiles, the hero in four frames (idle, two steps, a blink) and the enemy in two, all 8 pixels wide and twice the 2600's height; the title shows a cartridge with a label, stripes and a connector, THE GAME and the menu's texts with a shadow. The 7800 menu has PLAY and SYSTEM (the colours: NTSC or PAL; the console sets the lines); no HMOVE, no PAL60.

How the 7800 side is drawn: zones of 16 lines in 160B (three objects of 32 + 32 + 16 bytes), line k of a zone read from `GFX + (h - 1 - k) * 256`, so MARIA reads the DLL once a zone and the 6502's loop keeps its line. The ARM waits for MARIA's first read of the DLL, then on each line serves the line's 80 bytes and the two samples (La Abadía del Crimen 2600's loop), and draws the next line in what is left of the line: a word at a time (walls as masks over the floor, the cartridge and the texts copied from rows packed when they change) plus the sprites' pixels. It does not draw text pixel by pixel there: that is too slow for the line.

`make chameleon` and `make ace` link it.

## What is shared

- **Graphics**: `hero.vcsgfx`, `enemy.vcsgfx`, the title's letters: one copy each in `shared/`, copied by `shared.json`.
- **Songs**: the two that exist (TIA and sampled), with each template's effects as a `change` in its `shared.json`, as now.
- **C game logic**: the rules (movement, collisions with the playfield, enemies, shot, score) in a plain C file with no bus calls, shared by ELF, ACE and CDFJ; each type keeps its own kernel, which is what differs. ELF and ACE-on-vcsLib share the whole game.
- **DASM**: `2600.h`, the TIA music player, and the title/menu code shared by the 4K, banked, DPC+ and CDFJ games where the kernel allows it.

Every created project still gets plain files (CC0) and no reference back to VCSIDE.

## DASM: timing that does not depend on where code sits

The change benchmark (`tools/assistant_eval`) builds a project with and without a change and compares every frame, so a template's timing must not depend on where its code lands. Three things could break it: `PosObject`'s loop takes 5 cycles a turn only within one page; a kernel that turns the beam on and then sets its registers in the same line shifts when code is added before it; and `TheGame0-5`, which `Text48` writes on exact cycles, must be aligned.

So each kernel sets its registers and then calls `BeamOn`, which waits for the vertical blank's timer and turns the beam on: setup takes the vertical blank's spare time. What the kernels read on counted cycles comes first in the code: `dasm-game`'s room and title tables, `TheGame0-5`, `PosObject` and the sprites; `PosObject` in DPC+ and CDFJ. Code added further on cannot move it, and at the start it needs no padding. `SAME_PAGE n` keeps the next n bytes in one page if something is put before them. The generated `.gfx.asm` files have no page guards. CDFJ's kernels call `BeamOn` first thing, so they keep the wait in `StartFrame`.

The empty templates (`dasm`, `dasm-banked`, `dasm-animation`) start VSYNC and the overscan timer at a line's start, and `VBLANK_TIME`/`OVERSCAN_TIME` (43/36 at 60 Hz, 52/43 at 50 Hz) give 3 + 37 + 192 + 30 and 3 + 45 + 228 + 36 lines. The empty kernel's `adc #1` colour chain starts after a `clc`.

Limitations: the DPC+ music example (`dasm-dpcplus`) still gives 261 lines and has `PosObject` at its end; the CDFJ example and empty template have not been run (no CDFJ driver here).

## Checks

Each new template is created and built by `vcside_tests` (NTSC, PAL and, where it applies, AUTO), and checked with Gopher2600 macros (frame count and stability in each SYSTEM choice, a screenshot of the title, the menu and the game, the joystick and the button, a WAV recording for the music and the effects); the ELF ones also in Stella, and the 7800 side in Test7800. The banked variants: the bank switch checked in the debugger.

## Credits

The menu with the SYSTEM row and the reading of `elf_main`'s arguments come from La Abadía del Crimen 2600. The short HMOVE: ZackAttack's measurements and Eckhard Stolberg's note (AtariAge, *HMOVE variations*, 2018). These go into [sources.md](sources.md) with the code that uses them.
