# VCSIDE — music editor

The editor writes songs for the TIA, for sampled music on ARM cartridges, and for DPC+ and CDFJ, and exports players and tables for DASM, batari Basic and C projects. Every technique it uses is credited to whoever devised or spread it, here and in the editor's own help: see [Credits](#credits).

## Related tools

| Tool | What it is | Licence |
|---|---|---|
| TIATracker (Andre "Kylearan" Wichmann, 2016-2017) | A tracker for TIA music with its own player routine; exports to DASM, K65 and CSV. Its songs are `.ttt` files (JSON). VCSIDE imports `.ttt` and reuses none of its code or interface. | Program: GPL-2.0-or-later. Player: Apache-2.0 |
| Furnace (tildearrow) | A multi-system tracker with a TIA mode; exports to TIunA. Its `.fur` files are not imported. | GPL-2.0-or-later |
| Star Bars (Aleksi Eeben, 2023) | A sequencer whose "Tiatonic Tuning" switches the AUDF value every 8 or 16 scanlines for 8 times the pitch resolution. | None stated |
| TIunA (Natt, AYCE, in "Twin", 2024) | A driver that switches between two AUDF values at a fast rate to get pitches in between. | MIT |
| TIAtune (utz, 2017; updated with Thomas Jentzsch, 2022) | A driver that generates the waves in software with 16-bit dividers: pitch within 0.15 %, at the cost of all the CPU time. | MIT |
| TIA Music Explorer (pizzatari, 2025) | A web table of TIA pitches against piano keys, with A4 and transposition settings. | None stated |
| Paul Slocum's *Atari 2600 Music and Sound Programming Guide* (2003) | Three non-tempered setups: sets of AUDF values tuned against each other, some shifted from A440. | None stated |
| Eckhard Stolberg's frequency and waveform guide | The tuning of every note the TIA can play, for every distortion. | None stated |
| Ron Fries' TIASOUND (1996) | The first TIA sound emulation: the distortions' bit patterns and the frequency formula. | LGPL-2 |
| DPC, DPC+, CDF, CDFJ music drivers | The cartridge mixes 3 voices into one TIA channel. DPC (David Crane, Pitfall II, Activision 1984) plays square waves. DPC+ (Darrell Spice Jr. and Fred Quimby; first heard in Stay Frosty 2) plays 32-sample waveforms. CDF and CDFJ reuse its music routines. | Varies |

VCSIDE exports data for the cartridge drivers, not the drivers themselves. What the editor adds inside an IDE: tuning shown and solved for the whole song, samples for ELF and other ARM cartridges, and export straight into DASM, batari Basic and C projects, kept up to date on save as `.vcsgfx` is.

## The TIA's pitches

The TIA (designed at Atari by Jay Miner and Joe Decuir) has two audio clocks per scanline: 31,399.5 Hz on NTSC (3,579,545 / 114) and 31,113.1 Hz on PAL (3,546,894 / 114). A tone's frequency is, as Ron Fries' TIASOUND documents it:

```
frequency = audio clock / ((AUDF + 1) × period of the distortion)
```

| AUDC | Sound | Period (audio clocks) | Range with AUDF 31..0, NTSC |
|---|---|---|---|
| 4, 5 | square | 2 | 491 – 15,700 Hz |
| 12, 13 | square, ÷6 | 6 | 164 – 5,233 Hz |
| 1 | 4-bit poly (buzzy) | 15 | 65 – 2,093 Hz |
| 6, 10 | pulse, ÷31 | 31 | 32 – 1,013 Hz |
| 7, 9 | 5-bit poly | 31 | 32 – 1,013 Hz |
| 14 | ÷93 | 93 | 11 – 338 Hz |
| 15 | 5-bit poly ÷6 | 93 | 11 – 338 Hz |
| 2, 3 | 465-step poly (rumble) | 465 | low noise |
| 8 | 9-bit poly | 511 | white noise |
| 0, 11 | constant: AUDV becomes the output level | — | used for samples |

TIASOUND gives AUDC 15 a period of 186, but at the counter level (Chris Brenner's model, which the emulators follow) it repeats every 93 clocks, like AUDC 14 with a different waveform; VCSIDE uses 93. The dividers are integers, so only some AUDF values land near equal-tempered notes. For example, with a ÷6 square on NTSC, only 5 of the 32 values are within 10 cents of an A440 note. PAL is a little worse.

### How the editor shows it

- **Absolute.** Each note shows the closest TIA pitch for every distortion, and how many cents it is off A440. The piano keyboard and the note grid colour each key and note by how far off it is: in tune, slightly off, clearly off, out of range.
- **Relative.** Paul Slocum's setups already tuned against the song rather than A440. What the ear notices in a song is mostly the intervals between its notes, not the distance to A440. The editor measures every note against the song's own reference. It shows the error of each note and the spread: worst note, and the mean of the errors.
- **Automatic tuning.** "Tune the song" tries every transposition (TIA Music Explorer offers the same two settings to explore by hand) (0–11 semitones) and every reference from −50 to +50 cents. For each note it may use any of the distortions the instrument allows. It keeps the choice with the smallest worst-note error, or the smallest mean error (the user picks which). In a C major melody over two octaves with only ÷6 and square:

  Neither criterion is right for every song, so both are offered. In a two-octave C major melody with only ÷6 and square, minimising the worst note picks a reference of +14 cents (worst note 32 cents, against 46 at A440) and minimising the mean keeps A440; more distortions lower the worst note further.
- **NTSC and PAL** have different clocks. The song is tuned for the project's standard. With "Multiple (in the code)", two AUDF tables are written, and the editor shows the errors of both.

## Samples: ELF and the ARM cartridges

With AUDC = 0 the TIA outputs AUDV as a level, so a program that writes AUDV0 on every scanline plays a 4-bit sample. This has been used since the 1980s for digitised speech. NTSC gives 15,700 samples per second, PAL 15,600. On an ELF cartridge the ARM can compute that sample itself, which means **real synthesis**:
- **Voices:** several voices, each with a 32-bit phase accumulator (direct digital synthesis, the usual technique, with no single author), so pitch is exact. Out-of-tune notes become a TIA-only problem.
- **Waveforms:**
  - square with adjustable duty;
  - triangle;
  - sawtooth;
  - sine;
  - noise, from an LFSR with a choice of lengths, including the TIA's own 4-, 5- and 9-bit sequences;
  - user-drawn waveforms of 32 samples.
- **Shaping:** volume envelopes (attack, decay, sustain, release) and pitch effects (vibrato, slide, arpeggio). The Stay Frosty 2 driver (Darrell Spice Jr.) already shaped its waveforms on the fly to get ADSR envelopes.
- **Mixing:** the voices are added, scaled and limited to 16 levels, with dithering as an option. Two channels (AUDV0 + AUDV1) give more levels. The TIA mixes the channels non-linearly: out = 2 × sum / (30 + sum), for a sum of levels from 0 to 30 (Chris Brenner, simplified by Thomas Jentzsch). Players that keep one channel free for sound effects use only one.
- **Cost:** the ARM code is a generated C player for the project, with its CPU time per scanline estimated, so it fits next to the kernel. On the Chameleon Cart (Cortex-M0+) that matters more than on the PlusCart.

**DPC+ and CDFJ** (batari Basic DPC+ and assembly projects) have 3 hardware voices with 32-sample waveforms and 32-bit frequencies. The same song, limited to 3 voices and to waveforms of that size, can be exported for them. **DPC** (Pitfall II) has 3 square voices.

## The editor

- **File:** `.vcsmusic`, JSON, readable and diffable. It holds:
  - the instruments;
  - the song's patterns and order;
  - the tuning chosen;
  - the target: TIA, samples (ELF), DPC+ or CDFJ.

  It opens in a tab, as `.vcsgfx` does. *File → New music...*. The file is version 2 (`src/music/song.*`); version 1 files are read with their pitch in AUDF steps.
- **Instruments:**
  - **TIA:** an AUDC (or a list of allowed ones, for the tuning) and envelopes per video frame for volume, AUDC and pitch offset.
    The instrument panel names the register each part writes: *Volume (AUDV)* and *Release (AUDV)*; a melodic instrument's *Sounds it may use (AUDC)* and *Pitch (AUDF)*; a drum's *Waveform (AUDC)* and *Pitch (AUDF)*, frame by frame whatever the note. A sample voice has no register of its own (the ARM mixes the voices into AUDV0), so its titles name none.
  - **Samples:** a waveform, an envelope and effects.
- **Composition:** a tracker grid to write in and a piano roll of the same pattern. Both have:
  - two channels on the TIA, or N voices with samples;
  - patterns reused in an order list;
  - speed in video frames per row, with swing (alternating speeds, as in TIATracker);
  - a piano keyboard coloured by tuning;
  - input from the computer keyboard.
- **Listening:**
  - VCSIDE synthesises the sound itself (`src/music/tia_audio.cpp`), counter by counter as Chris Brenner described the TIA, mixing the two channels as he measured them, through SDL3's audio. The code is VCSIDE's; a test checks it gives exactly what Gopher2600 gives for every AUDC.
  - The sample target goes through the same path as the console: 4-bit levels at the scanline rate.
  - Playback follows the cursor, and one channel can be heard alone.
  - Export to WAV.
- **Sound effects:** sounds the game plays when something happens (a jump, a shot): an instrument and a note on a channel, with a name. While one sounds, the song's notes on that channel wait.
  - **TIA songs:** an effect takes one of the two channels, usually channel 1, and the song's notes there wait until it ends.
  - **Songs of samples (ELF, DPC+, CDFJ):** the voices all go to AUDV0, so the TIA's channel 1 is free. An effect marked *TIA channel 1* plays there as a TIA instrument (drum or melodic, noise included) and the song keeps all its voices. It is exported as a table, one AUDC1/AUDF1/AUDV1 triplet per frame, made by the editor's own player, so it sounds the same; its volume envelope must end on 0 (at most 254 frames). The C player leaves the frame's values in `music_tia[3]` for the game to write once per frame; the DPC+ 6502 player writes them itself in `MusicFrame` (3 more bytes of zero page).
- **Output on save** (*Export...* chooses where; the song remembers it). The export is one file per folder, with every song of the folder exported the same way and one player for all of them: a song added to a game's folder is in the game at once (see *Several songs* under Exporting).
  - **DASM:** `music.asm` with VCSIDE's player (CC0) and the songs' tables, in one file. The program defines `MUSIC_RAM` (19 bytes of zero page) before including it.
  - **batari Basic:** the same file, with `MUSIC_RAM` set to a variable (`h` uses h to z), put in with `inline` and called from `asm` blocks.
  - **C (ELF):** `music.h` with the songs and the synthesis player, ready to call once per scanline from the kernel and once per frame.
  - **DPC+ (DASM):** `music.asm`, included three times with `MUSIC_PART` 1 (the 6502 player and the song, in a bank), 2 (the waveforms, in the display data) and 3 (the frequency table).
  - **CDFJ (C):** `music.h` for the cartridge's ARM code: the C player without the mixing, calling two hooks the game defines.
  - Each file states its size in ROM and RAM, so the space report can show it.
- **Import:**
  - TIATracker `.ttt`: its instruments, percussion and patterns.
- **Example projects:** the DASM example and the batari Basic square example play a short song, with a sound effect on the fire button and another when the hero (or the square) reaches an edge or a wall; VCSIDE The Game (DASM and batari Basic) plays it with three effects: shot, hit and lose. The C (ELF) template and its example play a 3-voice song as samples, with the same two effects: "fire" on a voice and "bump" on the TIA's channel 1. The DASM example "music on a DPC+ cartridge" plays that song on DPC+'s three voices, with the same effects ("bump" on the TIA's channel 1); each scanline's luminance is the amplitude written to AUDV0. The example "C and music on a CDFJ cartridge" does the same on CDFJ, with the game logic and the player in C on the cartridge's ARM.

## Credits

Each technique, with whoever devised or spread it. The editor's help shows the same credits next to each feature.

| Technique | Credit |
|---|---|
| The TIA's sound: dividers, distortions, polynomial counters | Jay Miner and Joe Decuir, Atari (1977) |
| Frequency formula and bit patterns of the distortions | Ron Fries, TIASOUND (1996) |
| The TIA's audio counter by counter, and how its two channels mix | Chris Brenner, "TIA Sounding Off in the Digital Domain" (AtariAge); the mixing formula in Thomas Jentzsch's simplified form. Implemented in Stella, 6502.ts and Gopher2600 |
| Tables of every TIA note and its tuning | Eckhard Stolberg; Paul Slocum (2003) |
| Tuning against the song, not A440 (non-tempered setups) | Paul Slocum, *Atari 2600 Music and Sound Programming Guide* (2003) |
| Exploring A4 and transposition against TIA pitches | pizzatari, TIA Music Explorer |
| Instruments with per-frame envelopes, swing, a tracker for the TIA | Andre "Kylearan" Wichmann, TIATracker (2016) |
| The tracker itself: patterns, an order list and an effect column per cell | Karsten Obarski, Ultimate Soundtracker (Amiga, 1987) |
| Finer pitch by switching AUDF values (fractional bits) | Aleksi Eeben, Tiatonic Tuning in Star Bars (2023); Natt (AYCE), TIunA (2024) |
| Exact pitch by software dividers | utz, TIAtune (2017), with Thomas Jentzsch (2022) |
| 3 voices mixed by the cartridge into one channel | David Crane, DPC in Pitfall II (Activision, 1984) |
| Waveforms in the cartridge's music; ADSR by shaping them | Darrell Spice Jr. and Fred Quimby, DPC+ (Stay Frosty 2); reused in CDF and CDFJ |
| 4-bit samples by writing AUDV with AUDC = 0 | Still to be found |
| More than 4 bits by sampling the volume between audio clocks | Discussed in AtariAge's "8-bit digital audio from 2600" thread; authors still to be credited |
| Direct digital synthesis (phase accumulator) | A general technique with no single author |
| Samples on the overblank's lines of an ELF game | The ELF loader's own overblank program (United Carts of Atari firmware, Stella, Gopher2600) plays a nibble per line from RIOT RAM to $2D; VCSIDE's templates change that write to AUDV0. Who designed the program's sample slot is still to be found |
| Sound effects that take a music channel while they sound | Common in 2600 games; who did it first is still to be found |
| Sound effects on the TIA's free channel while the cartridge plays the music on the other | Done in DPC+ and CDFJ games; who did it first is still to be found |

## The player's rules

The editor's player (`src/music/player.*`, frame by frame) and every exported player follow the same rules:

- A row lasts `speed` frames (`swing` on odd rows if set). A pattern may have its own speed and swing; exported with `MUSIC_PATTERN_SPEEDS` (a speed and a swing byte per order entry).
- A note starts its instrument's envelopes at frame 0, with volume envelope 0 and release 0.
- While held, the volume repeats from `loop` to its end, or stays on its last value; an envelope that ends on 0 with no loop ends the note.
- A note off (`===`) plays the release once and silences the channel.
- The effect column, applied after the cell's note and before its note off: `Vn` switches to volume envelope n (on a cell with no note, the held note goes on at its frame with envelope n); `Rn` sets the release a later note off uses. A variant the instrument does not have is its first one.
- Melodic pitch, frame by frame (`Song::pitchSequence`): a note tuned by hand (by the note heard, after the transposition) plays its own AUDC and AUDF list; otherwise the note gets the closest AUDC and AUDF, and the pitch envelope moves it, in cents (the AUDF of the same AUDC closest to the note plus those cents) or in AUDF steps (added to AUDF, clamped to 0-31). The last value is held.
- A note no allowed AUDC reaches is silent.
- At the song's end every voice is released, and the song loops to `loop_to` or stops.
- A cell's instrument becomes the channel's for later notes; the volume index goes on frame by frame and the `V` effect switches envelope keeping it; the release is chosen at the note off; a voice that stops writes AUDC, AUDF and AUDV = 0; the pitch stays on its last step.
- A sound effect starts its sound on its channel and locks it: the song's events there are skipped, and the song's end does not release it. The lock ends when the effect's voice stops (an envelope that ends on 0, or its release).

Exporting turns every combination a song uses (instrument, note tuned by hand, variant) into tables of its own, so the players on the console only read tables frame by frame: the extra cost is ROM, not cycles. A cell that would play differently depending on what came before (a note with no instrument after different instruments) is reported, so the editor and the console never disagree silently. The tests run each export on a 6502 emulator against `Player` write by write.

## Exporting

`src/music/export.*`, the *Export...* window and the sound effects. VCSIDE exports only its own players (CC0), so games carry no licence notice; TIATracker songs are imported, not exported.

### DASM and batari Basic

- **The player** (CC0): `MusicInit` starts the song, `MusicFrame` plays a frame, `MusicEffect` plays the effect whose number is in A (`MUSIC_EFFECT_<NAME>` constants). It is about 400 bytes; the example's song adds 326 bytes of tables.
- **RAM:** 19 bytes of zero page from `MUSIC_RAM`. The song: order entry, row, frames left, pointer to the next row. Per channel: the volume (or release) table and its index, the pitch table and its index (bit 7: an effect has the channel), and a state byte (bit 7 sounding, bit 6 released, bits 0-5 the release).
- **Tables:** every combination the song uses (instrument, note, tuning by hand, variant) is a *sound*: a volume envelope, a pitch table of AUDC and AUDF pairs frame by frame (at most 120), and the releases it may use. Identical tables are shared. Rows store, per channel, an event code: nothing, note off, volume envelope, release, note off with release, silence, or a sound to start. At most 250 sounds, 64 releases, 256 envelopes and 254 order entries; more is reported as a problem.
- **Cost:** at most 190 instructions a frame, about 800 cycles.
- **Several songs:** the folder's `.vcsmusic` files exported the same way go into one `music.asm` (or `music.h`) with one player, sorted by file name and numbered from 0: `MUSIC_SONG_<FILE NAME>`. `MusicInit` (power on) clears the player's RAM and plays song 0; `MusicPlay` with a song in A (`music_play(song)` in C) starts it from its first entry, silencing the voices of the last song but not a sound effect that plays; `MusicStop` (`music_stop()`) lets the notes go as at a song's end. The order lists go one after another, each song closed by an entry of 0 rows whose low byte is the entry it loops to (its own index: it stops); the player needs no more RAM, and each song costs 3 bytes (5 with pattern speeds) beyond its own entries, plus a byte in `MusicSongStart`. The tables are shared, so what two songs both play is stored once. Songs with different speeds turn on the per-pattern speeds. Effects of every song go together; one with the same name and the same sound in two songs is kept once, another with the same name is reported. Songs of samples go together only with the same voices and loudness. A new song made next to an exported one takes its export, sound and voices, so it joins the game; one that stops exporting leaves the others in the file.

### The TIA track

A song of samples can have one more column, *TIA channel 1*, played on the TIA's channel 1, which the voices leave free. Its instruments play as TIA instruments (AUDC, AUDF and AUDV once per frame, melodic ones tuned by the song's transposition and A4, drums with their lists), with the same rules as a channel of a TIA song. It is the voice the sound effects on the TIA's channel 1 use: an effect there takes it (the track's events are skipped, and its note is gone) until the effect ends, and the next note gets it back. Its cells are `cells[kTiaTrack]` (column 4, whatever the voices). The C player (ELF, ACE and CDFJ) has `MUSIC_TIA_TRACK`: a voice of its own with the same envelopes and releases, its sounds in `music_tia_sound_*` and its AUDC and AUDF pairs in `music_tia_pitch_data`, read after the voices' events in each row; `music_frame` leaves its AUDC1, AUDF1 and AUDV1 in `music_tia` when no effect sounds there. `music_tia` is always defined. DPC+ does not play the TIA track (reported, and left out).

### Samples for ELF and ACE

- **The song:** *Sound* chooses *TIA* or *Samples (ELF)*, 1 to 4 voices and the loudness (`gain`, in sixteenths: 16 means every voice at full volume together reaches AUDV 15; more is louder and clips). An instrument has a waveform (square with a duty of 1 to 31 of 32, triangle, sawtooth, sine, noise from a 4-, 5-, 9- or 15-bit register, or 32 levels drawn by hand), the same volume envelopes and releases, and a pitch envelope in cents. Pitch is exact, so there is no tuning, only the transposition and A4.
- **The mix, line by line (`SampleMixer`):** each voice adds a 32-bit phase step per scanline (`Song::phaseSteps`: the note's frequency over half the audio clock, which is the line rate); the top 5 bits pick one of the wave's 32 levels. Noise moves its Galois register each time those 5 bits change, so the note sets how bright it is. The voices' levels times their volumes are added, scaled by `gain` and the voice count into quarters of an AUDV level, and a 64-entry table turns that into the AUDV whose output (through the TIA's non-linear mix) is closest. A new note restarts its voice's phase.
- **The C player** (`<name>.music.h`, CC0, the same rules as the 6502 player): `music_init()`, `music_effect(n)` and `music_frame(lines)`, which plays the frame's row and fills `music_level[]` (one AUDV0 value per line of the kernel) and `music_nibbles[31]` (the 63 lines of the overblank, two per byte). The tests compile it with the system's C compiler (`-Wall -Wextra`, warnings fail) and compare it line by line with the editor's mixer.
- **The ELF templates:** `start_6507` changes the overblank program's `sta $2d` (at $86-$87) into `sta AUDV0`, only if those bytes are there; AUDC0 is already 0. The kernel writes `music_level[line]` to AUDV0 right after each WSYNC and spreads the 31 bytes of `music_nibbles` over its first lines ($E0-$FE); the overblank then plays them. Every one of the 262 lines gets exactly one write. The tuning is the project's TV standard at export; a game that switches to PAL at run time keeps the NTSC pitches.
- Not yet tried on a PlusCart or a Chameleon Cart.

### DPC+

For songs played as samples with up to 3 voices. DPC+ adds its 3 voices' samples with no volume of its own, and AUDV0 takes 4 bits, so each voice's volume becomes one of 15 / voices levels (5 with 3 voices; scaled by the song's gain) and every waveform is stored once per level, 32 bytes each, in the display data; a voice changes volume by pointing `WAVEFORMx` at another copy. Frequencies go to the frequency table (2^32 x Hz / 20000; entry 0 is silence) and `NOTEx` picks one. The player is the 6502 one with `MUSIC_CHANNELS` 3 and `MUSIC_DPC`: its pitch pairs become (the waveform's first slot, the frequency's index), and its RAM grows to 5 + 7 per voice (26 bytes). Limits, reported: 255 frequencies (batari Basic's DPC+ keeps only 128 when it has ARM code of its own), 128 waveform slots. Noise repeats every 32 steps of its register, and notes do not restart the waveform's phase.

### CDFJ

The C player with `MUSIC_CDFJ` 1, for the ARM code of a CDFJ game: it mixes nothing and calls `MUSIC_CDFJ_WAVE(voice, samples)` when a voice's 32 samples change (its waveform at its level, as in DPC+) and `MUSIC_CDFJ_NOTE(voice, frequency, restart)` every frame a voice sounds (the frequency for `setNote`, and whether a note started, for `resetWave`). The game copies the samples to the voice's wave in display RAM. Each sample is scaled with a multiplication (x 547 >> 14 is / 30 for these values): the ARM7 has no divide instruction, and libgcc's division for it is ARM code, which Stella's ARM emulator does not run. Not tried on a Harmony or Melody cartridge.

## TIATracker import

*File → Import TIATracker song...*, or opening a `.ttt`, writes a `.vcsmusic` next to it (`src/music/import_tiatracker.*`). The two channels' sequences are laid side by side and cut into VCSIDE patterns wherever either starts one; when both loop, the song is as long as their loops take to meet again (at most 8192 rows). Each AUDF a melodic instrument plays becomes the closest note, tuned by hand to that AUDC and AUDF list (with the envelope's AUDF offsets), so it sounds the same; percussion becomes drums. Patterns keep their speeds. Kept approximately, with a warning: slides (a new note), overlay percussion (a plain one), pitch bends in a release (the release keeps the note's pitch), and pitch bends in a held loop (written out for 120 frames). The tests play a song through a small model of TIATracker's playback and through VCSIDE's player after the import, frame by frame.

## Limitations

- Finer pitch (switching between two AUDF values within a frame, as Star Bars and TIunA do, or per scanline on an ARM cartridge) is not implemented.
- There is no MIDI import.
