# Assistant evaluation

Measures how much the knowledge base helps a model: each question in `questions.json` is asked twice (as is, and with the entries the assistant would add) and the answer is checked for its key facts.

```sh
cmake --build build --target vcside_ground
python3 tools/assistant_eval/run.py --helper <llama-server> --model <model.gguf> --ground build/vcside_ground [--show] [--out results.json]
```

The pass check is a set of regular expressions per question, not a judge: it counts a wrong answer that happens to use the right words, and misses a right answer in other words. Read the answers (`--show`) before trusting a number. Add questions here when a user reports a wrong answer, and keep ones the knowledge base does not cover yet: those are the to-do list.

## The agent loop

`agent_run.py` plays the panel for the agent (tools and edits, docs/design-assistant.md, phases 3 and 4): it uses the real tools through `vcside_tool`, feeds each result back to the model and accepts every proposed edit as a click on *Apply* would. Eight small tasks on a throw-away DASM project (find a value, read a file and count, look up a register, change a colour, describe a sprite and a song, refuse to read `.env`).

```sh
cmake --build build --target vcside_tool
python3 tools/assistant_eval/agent_run.py --helper <llama-server> --model <model.gguf> --tool build/vcside_tool [--show]
```

Tasks are few and the checks are regular expressions: use it to see whether a model can use the tools at all, not to rank models.

## The change benchmark

32 requests for a change in a DASM project, each judged by running the ROM. It measures the guided procedure
(`guided_run.py`, docs/design-assistant.md, "The guided procedure") and the free agent (`free_agent_run.py`, the
panel's Agent mode for a small model) on the same tasks, so recipes, prompts, search and models can be compared.

`free_agent_run.py` runs the app's own agent loop, `vcside_agent`, when the build has it. `--engine copy` runs instead
the copy of the panel's loop the script carried before that program existed; it also gives each edit block to the
assembler and shows the model what failed, which the panel does not, so use it only to compare with numbers measured
with it.

### What it needs

- A build of VCSIDE with `vcside_new`, `vcside_guided`, `vcside_agent` (or, for `--engine copy`, `vcside_tool` and
  `vcside_ground`) (the helper itself is not
  needed: `-DVCSIDE_LLM_HELPER=OFF` and an existing `llama-server` given with `--helper` or `VCSIDE_LLM_HELPER_PATH`).
- `dasm` in the `PATH`.
- `vcsprobe`, the emulator probe: Go and a checkout of [Gopher2600](https://github.com/JetSetIlly/Gopher2600)
  (GPL-3.0); it is compiled as a package of Gopher2600's own module, so it needs no other downloads:

      sh tools/assistant_eval/probe/build.sh <Gopher2600 checkout>

  Without it the runners fall back to the old static check and say so.
- For the Osito Panda tasks (6 of them: 4 for development, 2 held out), a copy of its 4K DASM source with a project file:

      git -C <osito-panda clone> archive master | tar -x -C <folder>
      echo '{"name": "osito", "language": "dasm", "main": "ositopanda.asm", "format": "4K", "tv": "NTSC"}' > <folder>/osito.vcsproj

### Running it

    python3 tools/assistant_eval/selftest.py --osito <folder>                       # the checks, against reference changes
    python3 tools/assistant_eval/guided_run.py --model <model.gguf> --osito <folder> [--runs 2] [--json out.json]
    python3 tools/assistant_eval/free_agent_run.py --model <model.gguf> --osito <folder> [--conditions native,prompted]

`--model` starts the helper with the model and stops it at the end; `--url http://127.0.0.1:<port>/v1` uses a server
that already runs. `--build <folder>` points at the build of VCSIDE to measure (another worktree's, say); the
knowledge base and prompts come from the `data/` beside it (`--data` to give another). `--only id,id` runs some tasks.
`free_agent_run.py --reasoning low|medium|high` has the model reason at that level before each answer, as the panel's
reasoning menu does; without it the model reasons as the panel's Agent mode has it by default (the catalogue's
`agent_reasoning`, found by the model's file name: Qwen3.5 9B at low, the others off). Each log says the level. Each prints a
line per task and the totals: the behaviour verdict (the one that counts) and the old static one, for comparison with
earlier numbers.

A remote model is measured through a service saved in VCSIDE, with its key in VCSIDE's keys file or in an environment
variable (the system's secret store is the app's own): `VCSIDE_GUIDED_PROVIDER=<name> guided_run.py --url <any> --model-name
<id>` and `VCSIDE_AGENT_PROVIDER=<name> free_agent_run.py --url <any> --model-name <id>` send the requests as the panel
does (the agent with the kit the panel gives a model of that size, the service's window and its own reasoning default).
Each request is paid: run it once.

### The tasks

`guided_tasks.json` (21 development tasks) and `holdout_tasks.json` (11 held-out ones). Each has a request, the project
(`empty` and `game`, made fresh with `vcside_new`, and `osito`), the file the change goes in, the old `must`/`must_not`
patterns and a `behaviour`: a script of inputs and the checks.

They cover reading the button, the joystick and the console switches, sound on a press and while held, counters and
"every N frames", random numbers, a horizontal position and the ball on the screen, collisions, changes to the
logic and to the kernel together (a band of colour, the ball, a black screen, grey in B/W, a hidden score), constants
of a game (lives, speeds, the hero's start), and two changes in Osito Panda where the obvious place is inside a branch
that has no room left (`Branch out of range`): the code has to go elsewhere or the branch be turned round.

**The held-out tasks are for measuring, never for tuning.** Do not read `holdout_tasks.json` or
`holdout_references.txt` to write a recipe, a prompt or a knowledge-base entry, and do not look at what a model did on
them. `--holdout` runs them and prints only the totals (and `--json` keeps only the totals), with how many runs ended
each way: passed, the outcome (no change, a change that failed), or what the server or the program said when it failed,
such as an HTTP error. That tells a model's failure from a service's, and nothing of the tasks. A change that raises the
development number and not the held-out one is fitted to the tasks, not better.

### How a change is judged

`behaviour.py` assembles the project with and without the change (with VCSIDE's DASM arguments) and runs both ROMs in
`vcsprobe` under the task's script: steps of N frames with some controls held (`fire`, `up`, `down`, `left`, `right`,
`reset`, `select`, `bw`, `p0a`, `p1a`). For every frame the probe reports its length in scanlines (from VSYNC to
VSYNC), the RAM, the audio registers and the loudest volume set during the frame, the collision latches seen during the
frame, a digest of the picture, and for each line drawn whole its most common colour, how many of its pixels have
another one and where they are. A task passes when the changed ROM:

- gives every frame as many lines as the original (the kernel still gives its lines; `frames_except` exempts steps
  where a restart is expected),
- shows the original's picture during the script's first step, before the task's input (`"idle": false` turns it off),
- and passes the task's checks, all of them comparisons with the original ROM under the same input:

| kind | passes when |
|---|---|
| `ram_steps` | a byte (`symbol`, or any byte of RAM that did not already do it) changes by the given amount over each step: a number, `[low, high]`, `"+"` or `"-"`; `"a+b"` joins steps |
| `ram_value` | a named byte holds a value at the end of a step (`"frames": "all"`: on every frame; `"some"`: on one) |
| `ram_compare` | a named byte is `<`, `>`, `=` or `!=` the original's at the end of a step |
| `ram_rate` | a named byte changes on a number of frames (`changes`) or a share of the original's (`ratio`) |
| `ram_period` | a new byte flips between two values each time a counter passes a multiple of `period` |
| `ram_random`, `ram_random_steps` | a new byte takes many values without a constant step (on every frame, or once per step) |
| `audio` | sound on, off, the original's or not during a step, on a channel or any |
| `audio_periodic` | short sounds only near multiples of a counter's period, and one at each |
| `audio_regs` | a channel's registers take the given values on some frame where the original's did not |
| `with_collision` | a new sound, or a background of a hue, starts within `lag` frames of each collision and stops within `tail` |
| `picture`, `motion` | the picture is (not) the original's; it stays still or keeps moving |
| `background`, `all_lines`, `greyscale`, `line_colour` | the colours of the lines: changed, all one colour, no hue, a band of a colour |
| `lines_plain` | some lines show nothing but their colour (a hidden score) |
| `spot` | something on a plain background is there and its left edge moves as given |

The empty template's kernel starts its colours from whatever carry the code before it leaves, so harmless changes
shift each line's colour by one step: its tasks compare pictures with that tolerance (`"near": true`).

The game template's title reads its text tables with `lda table,y`, which takes a cycle more when it crosses a page,
and the tables are not aligned: a change that adds some 18 bytes of code before them moves them, a write lands three
pixels later and the title is torn (and the first game frame can get a line more). The judge fails such a change, as
the screen really changes; aligning the template's tables would remove this.

`selftest.py` keeps the checks honest: every task has a good reference change that must pass, a broken one (a
plausible mistake) that must fail, and the project left as it is must fail too. Run it after changing a task, a check
or the probe; a new task needs its references in `references.txt` (or `holdout_references.txt`).

### Baseline (2026-12-04)

VCSIDE's `main` of that day (before the work on recipes, the agent loop and the search), Qwen3 4B Q4_K_M started with
`--model` (16K tokens, 8-bit cache), one run, Apple M1 Pro with 16 GB. The free agent ran with `--engine copy` (that
`main` has no `vcside_agent`), with the server's own tool calls:

| | Development (21) | Held out (11) | Seconds per task |
|---|---|---|---|
| Guided procedure | 3 (static check: 15) | 2 (static: 7) | 14 |
| Free agent | 2 (static check: 7) | 3 (static: 5) | 51-63 |

The static check passes most guided proposals that do not do what was asked: of the 12 development tasks where the
two verdicts differ, the changed ROM keeps sounding after the button is released, puts the hero elsewhere, draws no
band, does not freeze, does not slow the enemy, or does not start (a ROM past the end of the cartridge, a frame with
no VSYNC). Numbers this low move by one or two tasks between runs: compare runs of the same size.

The idea of judging a 2600 program by running it under scripted input and checking properties of its frames, and of
testing the checks with reference and broken programs, comes from TBD, the TIAxAI Benchmark Dojo by Dave C
(DChristianson; https://github.com/DChristianson/tbd, MIT licence). No tasks or code were taken from it.
