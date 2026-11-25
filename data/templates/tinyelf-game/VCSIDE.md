# {{NAME}}: notes for the assistant

VCSIDE The Game as a TinyELF Basic program, from VCSIDE's template. TinyELF Basic (Al_Nafuur, built on Stefan Lenz's Basic2, with Omegamatrix's 36-character text kernel) is a BASIC machine that runs as an ELF game on the PlusCart and the UnoCart. VCSIDE puts this program on a SaveKey as `E1:AUTORUN.BAS`, which TinyELF Basic (v0.22 and later) loads and runs at power-on; the ROM is TinyELF as released.

## The game
- A title screen (THE GAME, the hero and two enemies, the song); fire, SPACE or RETURN starts a game.
- The joystick or the cursor keys move the hero (a key keeps it walking, RETURN stops it); fire or SPACE shoots the way it faces. Walls and blocks stop the hero and the shot; the two enemies walk diagonally and bounce off them. A shot enemy scores a point; when both are gone, two more come. Touching one costs a life; after the third, GAME OVER and back to the title.
- The same rules, room, sprites, song and effects as the other VCSIDE The Game templates (`room.vcsgfx`, `hero.vcsgfx`, `enemy.vcsgfx`, `title.vcsgfx`, `theme-tia.vcsmusic`), written into the listing as `DATA`: there are no resource files.

## How it draws (GRAPHICS 8, with its three-row text window for the score and the lives)
- Video RAM: `4096 + line*20 + byte`. Lines 0-131 are the room (11 text rows of 12 lines; the kernel adds a blank line between rows). Bytes 0-17 are 8 pixels each, bit 7 on the left. The kernel draws every other byte column on alternate frames, so sprites flicker at 30 Hz, like its text.
- Byte 18 of a line holds byte 2's left five pixels for the kernel: after writing byte 2, write `PEEK(byte 2) AND 248` into byte 18 (lines 760-762).
- The sprites (`GL`, `GR`) are each frame shifted by 0, 2, 4 and 6 pixels into a left and a right byte; the hero's are also mirrored. A sprite's routine (lines 700-732) writes the new bytes over the old ones and clears only what the move uncovered. Sprites one byte apart overwrite each other's bytes, which is why the hero is redrawn while an enemy is near. The kernel echoes byte 16's pixels beyond the right wall, so `PC` treats pixels from 128 on as wall.
- The walls are the playfield shadow (`128 + row*8`: COLUPF, CTRLPF, PF0-PF2 twice), mirrored (CTRLPF 5). In GRAPHICS 8 the kernel shows the left half's bytes on both sides, so the room has to be symmetric. `WM` is the same room as a grid (40 playfield columns by 11 rows) for the collisions, and `PC(x+1)` the playfield column of pixel x.
- Colours: one per text row (`256 + row`), so actors on the same row share a colour; a background colour per line (`1024 + line`). The enemies are red and the hero yellow; the hero's rows are painted last every frame (line 480), so a row it shares with an enemy is yellow.
- Sound: the song is a row of AUDC/AUDF/AUDV for both channels every 100 ms (`MILLIS(100)`); an effect takes channel 1 for a few 50 ms steps; the lose sound plays with `DELAY`.

## Speed
- TinyELF v0.22 runs the interpreter between two frames for a time budget, measured with the cartridge's timer (microseconds at 656/657). Gopher2600 has no cartridge timer: there a frame comes after a fixed number of statements, so the same listing runs faster on the cartridge.
- So the game moves by time, not by turns: each turn counts the ticks of two frames since the last one (`N`, from `MILLIS(33)`, four at most) and moves that much: the hero 2 pixels and 3 lines a tick, the enemies 1 and 1, the shot a byte every two ticks. In Gopher2600 a turn takes about 80 ms, so the steps are bigger; on the cartridge it should take about a third of that (not yet measured there), with smaller, smoother steps at the same speed.
- A turn draws the hero (only when it moved, turned or an enemy is near) and one of the two enemies; the other moves on the next turn. Most of the time goes to the sprites' `POKE`s.
- The budget also counts the tokens the interpreter reads, four per statement, and it reads tokens it only skips: a false `IF` reads the rest of its line, and a `GOTO` or `GOSUB` to a `REM` line reads the comment. So the hot lines are short, a usually-false `IF` only calls a subroutine (`IF T<>MS THEN GOSUB 610`), and calls land after the comments (`GOSUB 602`, `GOSUB 702`, `GOSUB 902`). The wall test is one look-up in `XB`, worked out at start-up. In Gopher2600 this took the loop from 7-8 to about 19 turns a second while walking.
- `SET 18,1` (line 100) makes the arithmetic whole numbers, as the game's divisions expect: TinyELF starts in floating point. Only the first two letters of a name count (`HX`, `EX`…), and a name must not contain a keyword. Comparisons bind weaker than `AND` and `OR`: write `(A=1) AND (B=2)`.
- Arrays start at 1.

## Build
- F7 needs no compiler: it tokenizes the listing as TinyELF's `ENTER` does into `build/AUTORUN.BAS` (lines without a number or over 255 characters are reported), writes `build/{{NAME}}-savekey.dat`, a 32 KB SaveKey image in TinyELF's filesystem holding it, and copies TinyELF Basic's ROM (v0.22 or later, Al_Nafuur's, GPL-3: a tool in Settings > Tools that VCSIDE asks for when it is missing) to `build/{{NAME}}.bin`.
- F5 runs it in Gopher2600 with `-keyportari ASCII` and the SaveKey in the right port (`-right SAVEKEY`, Project > Emulator options); VCSIDE gives Gopher2600 the image as its SaveKey on every run. The computer's keyboard is the KeyPortari. Stella cannot run it (Cortex-M4 code).
- On a console: TinyELF Basic's ROM on the PlusCart or UnoCart, and the program on a real SaveKey: upload `AUTORUN.BAS` to drive E1 with Al_Nafuur's SaveKey-Manager, or restore the whole image with it (that erases the SaveKey's other saves).
- Size: the listing is about 12.5 KB as `AUTORUN.BAS`, well inside the SaveKey's 32 KB and TinyELF's BASIC memory; the comments take room there too.

## Do not touch
- Nothing is generated: every file is the user's.
