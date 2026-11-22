# {{NAME}}: notes for the assistant

A TinyELF Basic program, from VCSIDE's template. TinyELF Basic (Al_Nafuur, built on Stefan Lenz's Basic2, with Omegamatrix's 36-character text kernel) is a BASIC machine that runs as an ELF game on the PlusCart and the UnoCart. VCSIDE puts this program on a SaveKey as `E1:AUTORUN.BAS`, which TinyELF Basic (v0.22 and later) loads and runs at power-on; the ROM is TinyELF as released.

## Kernel rules
- TinyELF Basic draws the screen itself: its ARM code feeds the TIA every frame and runs the BASIC program in between. The program never writes the TIA; `POKE` reaches TinyELF's own memory.
- The interpreter runs between two frames for a time budget (microseconds at 656/657; the frames it overran are counted at 655). Gopher2600 has no cartridge timer: there a frame comes after a fixed number of statements and `MILLIS` counts frames.

## The program
- `src/main.lst` is a plain TinyELF listing (the format of TinyELF's `.lst` examples): every line starts with its line number, keywords in capitals. It is the text that `LIST` shows and `ENTER` reads. The build tokenizes it but does not check its syntax: an error shows up when the line runs, on the 2600's screen.
- The screen: 36 columns of text (`PRINT`, `LOCATE`, `CLS`); `GRAPHICS` switches to a playfield bitmap with `PLOT`, `DRAWTO` and a text window below it.
- Input: `GET K` reads a key from a KeyPortari keyboard (0: none; cursor keys up 11, down 10, left 8, right 21, RETURN 13, ESC 27); `INPUT` reads a line. `STICK(0)` and `STRIG(0)` read the joystick (bits 0-3 clear: up, down, left, right; `STRIG(0)=0`: fire). A held key also shows in `STICK`, as left and right at once.
- `DELAY ms` waits; `POKE` reaches TinyELF's own memory (sound registers, colours, the time budget): see TinyELF's manual (`MANUAL.md` in its repository).
- Numbers are floating point; `SET 18,1` as the first statement switches to whole numbers (`7/2` is 3), as programs written for an integer BASIC expect. Only the first two letters of a name count.
- The end of the program (`END`, the last line, an error, or ESC) leaves TinyELF at `READY`, with the program still in memory; the sound is switched off then.

## Build
- F7 needs no compiler: it tokenizes the listing as TinyELF's `ENTER` does into `build/AUTORUN.BAS` (lines without a number or over 255 characters are reported), writes `build/{{NAME}}-savekey.dat`, a 32 KB SaveKey image in TinyELF's filesystem holding it, and copies TinyELF Basic's ROM (v0.22 or later, Al_Nafuur's, GPL-3: a tool in Settings > Tools that VCSIDE asks for when it is missing) to `build/{{NAME}}.bin`.
- F5 runs it in Gopher2600 with `-keyportari ASCII` and the SaveKey in the right port (`-right SAVEKEY`, Project > Emulator options); VCSIDE gives Gopher2600 the image as its SaveKey on every run. The computer's keyboard is the KeyPortari. Stella cannot run it (Cortex-M4 code).
- On a console: TinyELF Basic's ROM on the PlusCart or UnoCart, and the program on a real SaveKey: upload `AUTORUN.BAS` to drive E1 with Al_Nafuur's SaveKey-Manager, or restore the whole image with it (that erases the SaveKey's other saves).
- Memory: the program takes the bytes of `AUTORUN.BAS` (a little more than its text) plus its variables, of TinyELF's 48 KB in Gopher2600 and 64 KB on the carts.

## Do not touch
- Nothing is generated: every file is the user's.
