# Project templates: one set for every language and cartridge

Status: approved (2026-11-11); in progress. Done: phase 3's DASM 4K game (`data/templates/dasm-game`, with two enemies and English texts); *New project* chooses the cartridge for DASM (2K, 4K, F8, F6, F4, DPC+, CDFJ) and batari Basic (4K, F8, F6, F4), with an empty banked DASM template (`data/templates/dasm-banked`) for F8, F6 and F4. *Start from* offers VCSIDE The Game on every DASM TIA cartridge: 4K, F8, F6 and F4 with or without the title screen (on the banked ones the game is in bank 0), and 2K without the title screen or the song (switches `TITLE_SCREEN` and `MUSIC`). batari Basic offers, on 4K, F8, F6 and F4, the empty project (the `drawscreen` loop), VCSIDE The Game in the standard kernel with or without the title screen (`data/templates/bb-game`: the cartridge as two players and "THE GAME" as playfield text, the button starts the game; no menu, because batari Basic fixes the TV timing when it compiles; since 2026-11-13 it looks and plays like the DASM game: the same room, colours per row for the hero and the enemies, the shot as the ball), and the square as an example (`data/templates/bb-square`); the banked title variant is not made yet. *Start from* also offers VCSIDE The Game in C for ELF (both cartridges: Chameleon and PlusCart; `data/templates/elf-game`) and for ACE (`data/templates/ace-game`), with the rules, the menu and the drawing shared in `data/templates/shared/game` (2026-11-12); the ELF empty project is still today's rainbow (not yet showing every argument) and the ACE (vcsLib) row still uses the old example. DPC+ and CDFJ have an empty project (`dasm-dpcplus-empty`, `dasm-cdfj-empty`) and VCSIDE The Game (`dasm-dpcplus-game`, `dasm-cdfj-game`, sampled music from the cartridge's voices) besides their examples (2026-11-12). TinyELF Basic offers VCSIDE The Game too (`data/templates/tinyelf-game`, 2026-11-15): the same room, sprites, song and effects as `DATA` in one listing, drawn in `GRAPHICS 8`. Every language and cartridge now offers at least the empty project and the game. VCSIDE does not download the CDFJ driver (no licence found): the user chooses their own copy, see [sources.md](sources.md). What exists today is in [design.md](design.md) (each language's template) and [design-ace.md](design-ace.md#the-ace-template-datatemplatesace-cc0-phase-3); how templates share files (`data/templates/shared`, `shared.json`) is in [design.md](design.md).

## Goal

Every language or cartridge type offers the same kinds of starting point in *New project → Start from*, so that a newcomer can compare them and move from one to another:

1. **Empty project**: only what is needed to start writing and to build: the includes, the build file, and a frame loop that keeps the screen stable (VSYNC, blank lines, overscan; on ARM cartridges, the overblank and an empty kernel). Nothing to delete before starting.
2. **Basic game**: the *same small game* in every type (below): a player character, enemies, a shot, a playfield, music (played by the TIA on cartridges without an ARM, sampled on ARM ones) and sound effects, with a **title screen and a menu**.
3. **Showcase** (optional per type): something that shows what that choice adds.
4. **Banked title variant** (only for formats larger than 2K and 4K): the basic game with its title screen and menu in another bank, to show how bankswitching is used.

The examples that exist today become showcases or are replaced by the basic game (table below), so no current example is lost without a replacement.

## The basic game

One design, written once per language, sharing its graphics and its songs (`data/templates/shared`). Small enough to fit a 4K DASM cartridge with the TIA music player.

- **Title screen**: the game's name (playfield letters, or a 48-pixel text where the kernel allows it) and a **menu** moved with the joystick: up and down choose a row, left and right change its value, the button acts on the row.
  - **PLAY**: the first row and the one selected at start. The game starts only by choosing it (the button on PLAY), because "press the button" alone leaves people lost.
  - **SYSTEM: NTSC / PAL60 / PAL**: the TV system, as in La Abadía del Crimen 2600 (`la-abadia-del-crimen/docs/pal-ntsc.md`): NTSC 262 lines, PAL60 262 lines with PAL colours, PAL 312 lines. It changes the frame's lines and the colour table at run time. Preselected from what the cartridge says where it says something (ELF and ACE below); otherwise from the project's TV standard.
  - **HMOVE: NORMAL / SHORT** (ELF only, if it fits): preselected from `FF_REDUCED_HMOVE`; the consoles with the short HMOVE are explained in the Abadía document above (ZackAttack's measurements, Eckhard Stolberg's note).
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
| batari Basic | `main.bas` with the loop only (done) | standard kernel, TIA music (done: `bb-game`, with or without the title) | the square in a room, with music (done: `bb-square`; proposal: the DPC+ kernel) | `set romsize 8k`, the title in `bank 2` |
| DASM, DPC+ | driver and the loop | sampled music (DPC+'s three voices) | today's DPC+ music example | the title in another 4K bank |
| DASM, CDFJ | Makefile, `main.asm`, `game.c` with the loop | sampled music, logic in C | today's CDFJ example (C and music) | the title in another bank |
| C, ELF | Makefile, vcsLib, `elf_main` and an empty kernel, showing every argument | the game | today's rainbow and bar (or bus stuffing) | — (ELF has no banks) |
| C, ACE | Makefile, `ace.h`, an empty kernel | the game on `ace.h` | what the M4 adds: speed, FPU, 96 KB of RAM | — |
| C, ACE (vcsLib) | — | the ELF game, built with `make ace` (as the ACE example "the ELF game on vcsLib" today) | — | — |

## ELF: `elf_main`'s arguments, shown and used

The empty project and the game both read and comment every argument, with what each cartridge passes (verified for the Abadía, `la-abadia-del-crimen/docs/pal-ntsc.md`, 2026-10-30):

- `args[MP_SYSTEM_TYPE]`: 0, 1 or 2 (NTSC, PAL, PAL60) from Stella's `Display.Format`, the PlusCart's TV menu option, Gopher2600's TV; measured by the Chameleon. Trusted only when it is 1 or 2 (0 may be a cartridge that does not fill it); it preselects the SYSTEM row.
- `args[MP_CLOCK_HZ]`: the ARM's clock in Hz in Stella, Gopher2600 and the PlusCart, but timer ticks on the Chameleon. The template shows why it must not be used to tell the system or to time anything.
- `args[MP_FEATURE_FLAGS]`, read with masks (the Chameleon passes 6): `FF_MULTI_CART` shows EXIT and lets RESET leave; `FF_CHAMELEON_CART` means the 6507 is already in an overblank (`vcsEndOverblank` first); `FF_REDUCED_HMOVE` preselects HMOVE: SHORT.
- What happens if `elf_main` returns, per cartridge (back to the menu on the PlusCart; a fatal error in Stella; a loop on the Chameleon): the template only returns when `FF_MULTI_CART` is set.

ACE has no such arguments: the ACE templates take the system from the project's TV standard (as `{{VISIBLE_LINES}}` does today) and the clock from `ACE_ARGUMENTS->clock_hz`, and keep the same menu.

## ELF: one game for the 2600 and the 7800 (`elf-dual`, 2026-11-15)

*Start from* offers, for ELF, "one game for the 2600 and the 7800 (Chameleon Cart)": a hero walking in a walled room to a TIA song, the same on both consoles. `src/game.c` holds the game in plain C (no bus calls) and fills `game` once a frame; `src/tia_screen.c` draws it with the TIA (the animation example's kernel: playfield walls, player 0, music written after the visible lines); `src/maria_screen.c` draws it with MARIA. `elf_main` picks the screen from `args[MP_SYSTEM_TYPE]` (`ST_NTSC_7800`, `ST_PAL_7800`), and the ELF carries the `.elf2600` and `.elf7800` marks.

MARIA's screen: a DLL with one zone per room line and one display list of three 160B objects (32 + 32 + 16 bytes) shared by every line. The ARM serves each line's 80 bytes with `vcsInjectDmaData` from buffers it packs in the VBLANK (the walls, the floor and one per row of the hero); 160B gives 12 colours, enough for the hero's five, the floor and the walls (`game_colours`). A loop in the 7800's RAM reads 19 served bytes in each VBLANK (background, palettes, the TIA's six sound registers) and then the controllers, which the ARM snoops. The 2600's playfield walls (4 pixels at the sides, 8 lines top and bottom) and the hero's two lines per row are drawn the same way on both, so the pictures match.

The Chameleon image is always made (it is the only cartridge that runs the 7800 side). Build > *Run on the Atari 7800 (Test7800)* runs it in Test7800 without changing the project's emulator. Checked in Test7800 (NTSC, PAL, joystick, button, PAUSE), Stella and Gopher2600; what only real hardware can tell is in [sources.md](sources.md#atari-7800-on-the-chameleon-cart-2026-11-15).

## ELF: VCSIDE The Game for the 2600 and the 7800 (`elf-game-dual`, 2026-11-15)

*Start from* offers, for ELF, "VCSIDE The Game (2600 + 7800, Chameleon Cart)". The 2600 side is VCSIDE The Game as it is: `src/tia_game.c` is `elf-game`'s `main.c` with `elf_main` renamed `tia_game_run` (a test checks the rest is the same). The 7800 side (`src/maria_game.c`) runs the same rules and menu (`game.c`, `menu.c`, the texts of `screen.c`) and the same sampled song, with its own art (`src/art7800.c`, drawn as text, a character a pixel): wooden walls, a floor of bevelled tiles, the hero in four frames (idle, two steps, a blink) and the enemy in two, all 8 pixels wide and twice the 2600's height; the title shows a cartridge with a label, stripes and a connector, THE GAME and the menu's texts with a shadow. The 7800 menu has PLAY and SYSTEM (the colours: NTSC or PAL; the console sets the lines); no HMOVE, no PAL60.

How the 7800 side is drawn: zones of 16 lines in 160B (three objects of 32 + 32 + 16 bytes), line k of a zone read from `GFX + (h - 1 - k) * 256`, so MARIA reads the DLL once a zone and the 6502's loop keeps its line (with one zone a line, it lost one and the ARM then missed every other frame). The ARM waits for MARIA's first read of the DLL, then on each line serves the line's 80 bytes and the two samples (La Abadía del Crimen 2600's loop), and draws the next line in what is left of the line: a word at a time (walls as masks over the floor, the cartridge and the texts copied from rows packed when they change) plus the sprites' pixels. Drawing a text pixel by pixel there was too slow in Test7800 (the ARM at 70 MHz) and lost the frame.

Checked in Test7800 (NTSC and PAL: the title, SYSTEM, the game, moving, shooting, losing lives, back to the title), the 2600 side in Stella and Gopher2600; `make chameleon` (21.8 KB of 36 KB RAM) and `make ace` link.

## What is shared

- **Graphics**: `hero.vcsgfx`, `enemy.vcsgfx`, the title's letters: one copy each in `shared/`, copied by `shared.json`.
- **Songs**: the two that exist (TIA and sampled), with each template's effects as a `change` in its `shared.json`, as now.
- **C game logic**: the rules (movement, collisions with the playfield, enemies, shot, score) in a plain C file with no bus calls, shared by ELF, ACE and CDFJ; each type keeps its own kernel, which is what differs. ELF and ACE-on-vcsLib share the whole game.
- **DASM**: `2600.h`, the TIA music player, and the title/menu code shared by the 4K, banked, DPC+ and CDFJ games where the kernel allows it.

Every created project still gets plain files (CC0) and no reference back to VCSIDE.

## DASM: timing that does not depend on where code sits (2026-12-04)

The change benchmark (`tools/assistant_eval`) builds a project with and without a change and compares every frame. Correct small changes failed it because of where code landed, and a user's would have torn the screen the same way. Three causes:

- **`PosObject`'s loop** takes 5 cycles a turn only within one page. In the game it sat after `GameKernel`, and 18 to 21 bytes added before it put its branch on a page's edge: 6 cycles a turn, and the title's objects 3 pixels to the right.
- **The kernels' first line**: the beam went on and the kernel then set its registers in that line. 18 `nop` at `GameKernel`'s start made every game frame 263 lines; on DPC+, 8 were enough.
- **`TheGame0-5`** were not aligned, and `Text48` writes them on exact cycles.

Now each kernel sets its registers and then calls `BeamOn`, which waits for the vertical blank's timer and turns the beam on, so setup takes the vertical blank's spare time. What the kernels read on counted cycles comes first in the code: `dasm-game`'s room and title tables, `TheGame0-5`, `PosObject` and the sprites; `PosObject` in DPC+ and CDFJ. Code added further on cannot move it, and at the start it needs no padding. The 4K game with its title and music has about 150 bytes free, so an `ALIGN` before each table would cost too much. `SAME_PAGE n` keeps the next n bytes in one page if something is put before them. The generated `.gfx.asm` files have no page guards. CDFJ's kernels call `BeamOn` first thing, so they keep the wait in `StartFrame`.

Measured with `vcsprobe`: everything that fits at `GameKernel`'s start passes (144 `nop` in 4K, 200 on DPC+), in NTSC, PAL and PAL60. So does moving every routine by 0 to 140 bytes, except frame 1 at one boot length; the original does the same, and a delay at `Reset` with no code moved changes it too. The picture, lines and sound match the old templates in every game variant. The cost: DPC+'s frame from the title to the game has about 120 spare cycles in its vertical blank, down from about 220.

**Empty templates** (`dasm`, `dasm-banked`, and `dasm-animation`): they gave 260 lines (311 in PAL), which was not meant. VSYNC started mid-line, and `(LINES*76-14)/64` gave one overscan line too few (and in PAL one vertical blank line too many). Now VSYNC and the overscan timer start at a line's start, and `VBLANK_TIME`/`OVERSCAN_TIME` (measured: 43/36 at 60 Hz, 52/43 at 50 Hz) give 3 + 37 + 192 + 30 and 3 + 45 + 228 + 36 lines, with 22 to 58 cycles to spare before each wait would end a line later. The empty kernel's `adc #1` colour chain starts after a `clc`: before, a harmless `cmp` in the vertical blank shifted every colour by a step.

Not done: the DPC+ music example (`dasm-dpcplus`) still gives 261 lines and has `PosObject` at its end; the CDFJ example and empty template were not run (no CDFJ driver here).

## Checks

Each new template is created and built by `vcside_tests` (NTSC, PAL and, where it applies, AUTO), and checked with Gopher2600 macros (frame count and stability in each SYSTEM choice, a screenshot of the title, the menu and the game, the joystick and the button, a WAV recording for the music and the effects); the ELF ones also in Stella. The banked variants: the bank switch checked in the debugger.

## Phases

1. This document, reviewed.
2. The shared graphics (`enemy.vcsgfx`, title letters) and the C game logic.
3. DASM 4K: empty, game; then the F8 banked variant.
4. ELF: empty (arguments), game; ACE: empty, game on `ace.h`, showcase.
5. batari Basic: empty, game, banked variant.
6. DPC+ and CDFJ: empty, game (done, 2026-11-12), banked variant.
7. Documentation, *New project* texts and translations.

## Open questions

- Menu texts in English only, or bilingual like Mists of Aldar (English by default, a LANGUAGE row)?
- Two or three enemies? Three need flicker or bands in the 4K kernel.
- ~~The banked DASM variant: F8 only, or a choice of size?~~ A choice: *New project* has a Cartridge row (F8, F6 and F4 share one template, with 2, 4 or 8 banks).
- batari Basic's showcase: the DPC+ kernel, or none?
- ELF's showcase: keep today's rainbow, or something that shows the ARM's speed (bus stuffing, many sprites)?

## Credits

The menu with the SYSTEM row and the reading of `elf_main`'s arguments come from La Abadía del Crimen 2600 (this repository's sister project). The short HMOVE: ZackAttack's measurements and Eckhard Stolberg's note (AtariAge, *HMOVE variations*, 2018). These go into [sources.md](sources.md) with the code that uses them.
