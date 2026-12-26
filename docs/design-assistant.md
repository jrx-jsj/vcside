# VCSIDE — the optional AI assistant

An assistant inside the IDE that answers questions about the project and the 2600, and can change the project's files with VCSIDE's
own tools (build, emulator, knowledge base, graphics and music files). It runs on a model on the user's computer, or on a remote
service the user sets up with their own key. It is off by default, and VCSIDE works the same without it.

This document describes how the assistant works now. The model measurements behind its defaults are made with the change
benchmark in [`tools/assistant_eval`](../tools/assistant_eval/README.md).

## Where the code is

| Path | What it does |
|---|---|
| `src/assistant/panel.*` | The *Assistant* panel and its settings: the only part that draws with ImGui |
| `src/assistant/provider.*`, `http.*`, `sse.*` | The two wire dialects, the HTTP client and the server-sent-events parser |
| `src/assistant/engine.*`, `models.*`, `sha256.*` | The bundled helper, the model catalogue and its downloads |
| `src/assistant/model_list.*` | The list of models a service offers |
| `src/assistant/prompt.*`, `context_items.*` | What a request holds: history, attached files, chips |
| `src/assistant/grounding.*` | The knowledge-base search |
| `src/assistant/project_index.*`, `embeddings.*` | The project index, by keywords and by meaning |
| `src/assistant/first_pass.*`, `mask.*` | The chat's title and the translation to and from English |
| `src/assistant/agent.*`, `tools.*`, `tool_schema.*`, `creative_tools.*` | Agent mode: its rules, its tools and how calls are read |
| `src/assistant/guided.*` | The guided procedure |
| `src/assistant/edits.*`, `domain_checks.*`, `validate.*` | Edit blocks in an answer, checks of a proposed change, names that exist nowhere |
| `src/assistant/secrets.*`, `settings.*` | API keys and the assistant's settings |
| `src/assemble_check.*`, `src/completion_context.*` | A proposed change assembled before it is shown; the editor's completion |
| `data/assistant/` | The system prompt (`system.txt`), the model catalogue (`models.json`) and the known services (`providers.json`), CC0 |
| `tools/*_cli.cpp` | `vcside_ground`, `vcside_tool`, `vcside_index`, `vcside_guided`, `vcside_agent`, `vcside_new`: the same code without the interface, for the tests and the benchmark |

## First start and features

The first start asks once whether to use AI tools at all, and which: *Chat*, *Agent* (reads project files, proposes edits, builds
when allowed) and *Explain errors*. *Use none* is the default button. A feature that is off has no menu entry, no panel and runs no
code. The answer is kept in the user's settings and can be changed in *Settings → Assistant*.

*Explain errors* adds *Explain the errors* to the assistant when the last build failed, and *Explain this error* to each row of
*Problems*. Both send a plain question with the error attached; the knowledge-base entries for the error come with it as with any
question.

### Without AI

Three switches turn every AI tool off at once, above the features (`AssistantPanel::offReason`): the panel, its *View* entry and
*Explain* go, the first-start question waits for a time when AI may be used, and the panel, which is no longer drawn, cancels what
it was doing and stops the helper (`dialogs()`). *Settings → Assistant* then shows only the switch and the reason, and the status
bar shows *No AI* with the reason as its tooltip.

- **A project without AI**: `"ai": false` in the `.vcsproj` (`Project::ai`), set by *New project → Without AI* or *Project settings
  → Without AI in this project*. It holds while that project is open; a new one is made without `VCSIDE.md`, the notes for the
  assistant (`Project::leaveAiOut`; `vcside_new --no-ai` does the same).
- **Every project**: *Settings → Assistant → Turn off every AI tool, in every project* (`"off": true` in the assistant's settings).
- **This run**: `--no-ai` on the command line, or `VCSIDE_NO_AI` set to anything but `0` (`aiOffForThisRun()`), read before any window
  opens. The settings cannot turn it back on until VCSIDE starts again without it.

## Providers

A provider is a saved configuration: a name, a dialect, an address, a model, where its key comes from, its window and, for a
service, how much it may reason.

- **The built-in model** is the first provider and the default: VCSIDE's own helper (below) with a model from the catalogue, or a
  `.gguf` file the user already has (*A model file I already have...*).
- **Local servers.** *Detect local servers* tries llama.cpp's server (ports 8080 and 9931), Ollama (11434) and LM Studio (1234).
  Any server with an OpenAI-compatible API can be added by its address.
- **Remote services** (`data/assistant/providers.json`, *Add a service...*): Google Gemini (through its OpenAI-compatible address),
  Anthropic, OpenAI, NVIDIA, Groq and OpenRouter. Choosing one fills the address, the dialect and its window (32K unless the
  service says otherwise), and links to the page where the key is made. Only https services are offered.
- **Local means loopback.** An address that is not `127.0.0.1`, `::1` or `localhost` is remote, whatever it is called.

**Two dialects:** OpenAI chat completions (which local servers, Gemini, NVIDIA, Groq and OpenRouter speak) and Anthropic Messages. Each
translates VCSIDE's neutral messages and tool schemas to its wire format, and its stream back into neutral events: text,
reasoning, tool-call pieces, usage, done, error.

**The model list** comes from the service itself (`GET <address>/models`, on a worker thread, once per address and key; never a
remote service without a key). It is cleaned (Google's `models/` prefix; embedding, speech, image, video and moderation models left
out), can be filtered, and a name that is not in it can still be used.

**A service limited in requests** (`"limit": "requests"` in `providers.json`: NVIDIA's free models) gets the open file whole when it
fits, tool results of up to 120,000 characters, and a 128K window, so that fewer requests are needed. **A service limited in tokens
per minute** gets a window that fits that limit: Groq's free plan allows 8,000 tokens a minute, so its window is 8K and each request
fits (a busy answer, 429 with `retry-after`, is waited for); on a paid plan the window can be raised.

### HTTP and streaming

- `http://` (local servers and the helper) goes through VCSIDE's own small socket client. `https://` goes through a backend that a
  platform file registers at start, so the system's TLS, certificate store and proxy settings are used and VCSIDE ships no TLS
  library. macOS has one (`NSURLSession`, an ephemeral session, in `src/platform/apple_backends.mm`). **Windows and Linux have none
  yet**: there an https address is refused with a clear message, so remote services are not available.
- The SSE parser is VCSIDE's own and is tested with streams cut at every byte. Tool-call arguments that arrive in pieces are put
  together (`ToolCallAssembler`), also when a service sends the whole call at once.
- **Threads.** One worker thread per request does the HTTP and pushes events; the interface thread reads them once per frame. Tools
  run on the interface thread, because they touch the editor and the build. *Stop* is an atomic flag that closes the connection.
- **Time limits.** A server on this computer: short. A service on the internet: 15 seconds to connect and 30 to answer, and a timeout
  or lost connection is tried once more. A busy answer (429, 500, 502, 503, 504, 529) before the service has said anything is tried
  up to three more times, after the wait the service asks for (up to two minutes) or after 2, 5 and 10 seconds, and the panel says so.
  A service marked `"busy": "wait"` in `providers.json` (NVIDIA, whose free models are often overloaded for minutes) is waited out
  for longer: up to ten more tries, from 5 seconds doubling up to 5 minutes, and a timed-out connection counts as busy too.
- **A full window is said.** When the server stops because the window is full (`finish_reason: length`, `stop_reason: max_tokens`)
  the chat says so and what to do.

## The bundled helper

- **What it is.** llama.cpp's `llama-server` (Georgi Gerganov and contributors, MIT), built from source at a pinned tag
  (`VCSIDE_LLAMA_TAG`) by `cmake/llm_helper.cmake` in its own CMake run, and installed next to the IDE (`Contents/Resources/llm` in
  the macOS bundle, `llm/` elsewhere). `-DVCSIDE_LLM_HELPER=OFF` leaves it out. The user never sets up a server.
- **GPU.** macOS: Metal. Windows and Linux: each backend as a library loaded at run time (`GGML_BACKEND_DL`), the best CPU variant
  chosen at start (`GGML_CPU_ALL_VARIANTS`), and Vulkan when the SDK was there at build time. CUDA and HIP are not built. Only the
  macOS build has been run.
- **Lifecycle** (`assistant/engine.*`). The helper starts on a free loopback port with one slot and no web page, VCSIDE waits for
  `/health`, and the panel talks to it like any OpenAI-style server. It stops when the panel closes or VCSIDE exits. After ten
  minutes without a question the model gives its memory back; the next question loads it again and is sent once it is loaded.
- **A helper left behind.** Each running helper is recorded in `llm-helpers/` in the settings folder. On macOS and Linux a small
  watchdog ends it within two seconds of VCSIDE being gone, and every start ends recorded helpers whose VCSIDE no longer runs, after
  checking the process really is `llama-server`. Windows relies on the start-up clean-up.
- **How the model runs.** The context cache in 8 bits (`-fa on -ctk q8_0 -ctv q8_0`, about half the memory of 16 bits); a 16K window
  on a computer with 16 GB or more, set once (`context_tuned`), so a value the user chooses afterwards stays; temperature 0.1 for the
  built-in model and local servers (remote services keep their own); thinking off unless the reasoning menu says otherwise; at most
  4,096 tokens per answer with a 16K window.

### The helper's prompt cache

llama.cpp's server keeps the state of the prompts it has processed in ordinary memory (its host-memory prompt cache, llama.cpp pull
request 16391), so going back to an earlier prompt costs only what is new. Its own limit is 8 GB, and the helper's memory grew with
every unrelated prompt. VCSIDE starts it with `--cache-ram` set to one whole context and never more than 1 GB (`promptCacheMib`: 768
MiB for 8K tokens, 1024 MiB from 16K up). A state larger than the limit is not kept at all, so the limit cannot be much smaller than
a context; with the 8-bit cache Qwen3 4B takes about 75 KB a token, so a Qwen3 chat past some 13,000 tokens no longer gains from it.
What the cache is for is a chat that only grows (below).

### The built-in model kept in memory

*Reserve memory for the model* (off by default) starts the helper with `--load-mode mmap+mlock`, so the system neither moves the
model's pages to disk nor compresses them, and a model left idle does not come back slowly. The setting restarts the helper.

On a Mac with Apple silicon it is shown off and greyed, with the reason (`memoryLockHelps`): the helper puts the whole model on the
GPU, and Metal already keeps the memory of the GPU's buffers in place, so the lock adds nothing. On an Intel Mac, Windows and Linux
the model can run on the processor, and there the lock keeps it. The system may refuse (macOS `vm.user_wire_limit`, Linux `ulimit
-l`): the helper then writes `failed to mlock` and goes on, and VCSIDE reads that line and says so under the setting.

MLX is not bundled: it is a Python library, and the helper is one native program for every system; the guided procedure also needs
every answer held to a JSON schema, which `llama-server` does. An MLX model can be used through LM Studio as a local server.

## The model catalogue

`data/assistant/models.json` lists the models the settings window can download. Models are never shipped with VCSIDE and are
downloaded only after the user confirms, with their size and licence shown. Each entry has the file, an https address pinned to a
commit of its repository, its SHA-256 (checked after the download; a file that does not match is deleted), its size and the memory
it needs, its parameters (`parameters_b`), whether it can reason (`thinking`), its reasoning level in Agent mode (`agent_reasoning`)
and from how many GB of RAM it is the recommended one (`recommended_from_gb`). Entries without a pinned hash, without https or with
a path in the file name are ignored. The download uses the system's `curl` and can be resumed.

| Model | Licence | Source | Recommended from |
|---|---|---|---|
| Qwen3 4B, 8B, 14B | Apache-2.0 | Qwen's own GGUF files | 4B: any computer |
| Qwen3.5 4B, 9B | Apache-2.0 | Unsloth's GGUF conversions of Qwen's weights | 9B: 16 GB |
| Qwen3.8 27B | Apache-2.0 | Unsloth | 32 GB |
| Qwen3.6 35B-A3B, Qwen3 Coder Next | Apache-2.0 | Unsloth | not recommended until measured on a local machine |

**The recommendation** (`recommend()`) tries the models whose `recommended_from_gb` the computer reaches, the highest first, and
takes the first that fits: on the GPU if it fits in its free memory (on Apple silicon, the memory the system lets the GPU use),
otherwise on the processor within 60% of the RAM. The model list marks the models too large for this computer by the same rule.
The thresholds follow the change benchmark: on a 16 GB machine the 9B makes about three times as many guided changes right as the
4B, at about three times the time.

**The search model.** `embedding_models` holds Qwen3-Embedding-0.6B (Q8_0, 639 MB, Apache-2.0): multilingual and good at code,
with its pooling, the instruction put before a question and its similarity threshold.

## Ask, Guided and Agent

The menu under *Send* has three modes (`modeSwitch`); any of them works with any model.

- **Ask** answers. Code comes as plain fenced blocks with a copy button, and the answer says in words where it goes. Nothing can be
  applied.
- **Guided** makes a change to the assembly file in front through the guided procedure (below). Anything else is answered as in Ask.
- **Agent** gets tools and does the task itself: it reads files, proposes changes, builds and runs, each change through a card the
  user accepts.

**Choosing a model sets the mode** (`followModel`): *Guided* for a model of 14B parameters or less, *Agent* above, local or remote.
A built-in model's size comes from the catalogue; any other is read from its name (`smallByName`: "qwen3-8b"); a service whose
model name says no size counts as large. *Ask* stays *Ask* when the model changes, and at start the saved mode stands. Small models
do not get Agent by default because, measured as free agents, they finish far fewer changes than the guided procedure gets from
them.

## Reasoning

A menu under the mode chooses how much the model reasons before it answers, shown only when the model can:

- **Which models.** Built-in ones say it in the catalogue (`thinking`). A service says it in its model list (OpenRouter's
  `reasoning` object, with `supported_efforts` and `mandatory`, or `reasoning` in `supported_parameters`). Any other gets no menu
  and is sent nothing.
- **Levels.** A service: *default* (nothing sent), *off* unless mandatory, and the levels the model takes (`"reasoning": {"effort":
  ...}`). A built-in model: *off*, or *low*, *medium* and *high*, which turn thinking on with a budget of a sixteenth, an eighth and
  a quarter of the window (`thinking_budget_tokens`). The budget is added to the room kept for the answer.
- **Where.** The turns of Ask and Agent only: the guided procedure, the chat's title, the first pass and the translation never
  reason.
- **Default.** Off, except Qwen3.5 9B in Agent mode at *low* (`agent_reasoning`), where it measured better on the development tasks
  and no worse on the held-out ones. A level chosen in the menu wins. Saved per provider.
- **While it reasons** the panel says "Reasoning before it answers" with the seconds; the reasoning itself is neither shown nor
  kept.

## Context

What goes with a question is shown as chips above the input, each with a cross (`assistant/context_items.*`): the open file, or
`main.asm:12-20` when lines are selected; *Build errors* when the last build has any; and files or folders added by typing `@`
(a list of the project's files filtered as one types; a folder adds up to eight text files). A chip taken out stays out until its
source changes. Hidden folders, `build/`, binaries and files that may hold secrets are never listed.

- **Room for the answer comes first.** The window minus a reply reserve (30% of it, between 2,048 and 4,096 tokens), the system
  prompt, the reference entries, the project's excerpts, the question and the history (at most a quarter of the window) is what the
  attached files may use. Code is counted at about 2.8 characters a token.
- **The open file** goes as at most 12,000 characters around the cursor (`kAttachedFileChars`), cut in whole lines.
- **"Sent with: ..."** under the question says what went and what was cut, and why ("the first 181 of 1,148 lines: the model's
  window is 2K tokens").
- **Project notes.** A `VCSIDE.md` at the top of the project goes whole with every question, before the files, as notes from the
  project's author (at most 4,000 characters): rules of the kernel, where input is read, the build target. VCSIDE never writes it;
  the project templates carry a short one.
- **While it works** the answer area says what the model is doing and for how long. After the answer, the knowledge-base entries
  it was given are a footer of links.
- **View the request** shows the exact request about to be sent.

### A chat that only grows

A request is the one before it with its answer and the new question added (`assistant/prompt.*`), so the helper's prompt cache can
reuse everything before the new question.

- **A question keeps the text the model received** (`ChatMessage::sent`, saved with the chat), and later requests repeat it word for
  word.
- **What the model already has is not sent again**: the project line, the notes, an unchanged map, the selection and the errors are
  replaced by a line that says they are the same; an entry or excerpt already given is named instead of repeated; the open file is
  not sent again while the part sent before still covers the cursor and has not changed (`filePartToSend`).
- **When the history no longer fits, it is made shorter in one step, down to half the room** (`fitHistory`): the oldest questions
  first lose what went with them, then the oldest turns go whole. Two marks saved with the chat (`first_sent`, `first_full`) only
  move forward, so the start of the requests then stays the same for several messages.
- **No summary.** What goes is left out, not summarised: a summary by a small model costs seconds and can lose a name the next
  question needs.
- **Agent mode** keeps what went with the question that started a task during its steps; old tool results are replaced for good by
  a one-line stub when together they pass their budget.

## The knowledge base is the assistant's backbone

Models know little about the 2600 and invent registers and timings. VCSIDE's knowledge base (`data/kb`: opcodes, TIA and RIOT
registers, cartridge formats, TV standards, batari Basic, ELF, the 7800, emulator options, how-to recipes) cites a source for every
datum and marks what is not verified. The assistant is built on it:

- **Grounding.** Before each request `groundText()` chooses entries for the question, the selection and the build errors (not for a
  whole attached file, whose common names would crowd out the question's own topics): at most three, about 2,400 characters, in a
  compact form with their source ids and `verified` flag. This works in every mode and with any model.
- **Tools for more.** In Agent mode, `kb_lookup` and `kb_search` get what grounding did not attach.
- **Citing.** The prompt asks the model to cite only the ids it was given. Register and instruction names in an answer are links
  to their entry in the *Documentation* panel, with the summary on hover.
- **How-to recipes** (`data/kb/techniques.json`) are short recipes in VCSIDE's own words, built from the register entries and
  cited to the same sources. They are also the *Recipes* branch of the *Documentation* panel, so what a model is given is what the
  user can read. Some carry templates with holes for the guided procedure (below).

### The knowledge-base search

`assistant/grounding.cpp` ranks entries by keywords:

- rare words weigh more, and a hit in a name or summary more than one in the body (the idea of BM25);
- a word and its synonyms count once, by their best hit, a synonym three quarters of the user's own word (the "disjunction max"
  idea); an entry needs two of the question's words or synonyms to be offered;
- word endings are folded ("moving", "moves", "move"), accents are folded, and Spanish words go through a table to the English word,
  which then brings its own synonyms;
- the second player's registers (`INPT5`, `COLUP1`...) answer only a text that names a second player or object;
- under a recipe come the registers it names that the question also matches, and the search offers a few more entries than fit, so
  room left after a long recipe takes the next one that fits;
- recipes get a small advantage for "how do I" and change requests, none for questions of fact ("how many", "which", "why");
- batari Basic's words answer a batari Basic project or a text that names it; ELF's and TinyELF Basic's words, an ELF project or a
  text that names them.

`tools/assistant_eval/search_eval.py` measures it without a model on the change requests of `search_gold.json` (the entries that
must come first, those also needed and those that mislead), and on the Ask questions of `questions.json`.

## The project index

So that a question about the project finds the right place without the user attaching it (`assistant/project_index.*`):

- **Chunks.** Files are cut at labels and functions (a name in column 0), at most about 50 lines each. Only a changed file is read
  again (by size and time).
- **Keywords.** BM25 over words split like identifiers (`playerX`, `kernel_loop`, `WSYNC`), with the chunk's and the file's names
  weighing more. A question of several words must match two of them, or a chunk's name.
- **By meaning** (*Search the project by meaning*, off by default; `assistant/embeddings.*`). A second copy of the helper runs the
  embedding model of the catalogue (`--embedding --pooling last`) while the assistant is open. Vectors are cached by the hash of the
  chunk's text and the model, in the application's data folder (`index/<project>/<model>.vec`), so only changed chunks are embedded
  again, eight per request on a worker thread; until then questions use keywords alone. The two rankings are merged by reciprocal
  rank fusion (k = 60); a chunk can enter on meaning alone if its similarity reaches the model's threshold; one-line chunks are never
  offered. Natural-language questions rarely use the code's own words ("where is the joystick read?" against `SWCHA`), which is why
  meaning matters.
- **What goes with every question:** up to three matching chunks (not from a file attached whole) and a map of the files with the
  names they define (about 900 characters). In Agent mode `find_code` searches the same index.
- **Limits:** 400 files, 256 KB each, 3 MB in all; hidden folders, `build/`, binaries and files that may hold secrets are never
  indexed. The index is rebuilt in memory when a project opens; the editor's unsaved text is not indexed.

## Working in English

The knowledge base, the project index and most models work best in English. With *Work in English* (for small and local models),
the assistant translates the prose of a question to English and of the answer back, and never the code.

- **Masking** (`assistant/mask.*`). Before a text is translated, fenced blocks, inline code, pasted assembly without a fence, and the
  names that must stay (registers, identifiers with `_` or inner capitals, paths, hex numbers) are replaced by markers `[[1]]`,
  `[[2]]`... and put back after. A translation that lost, doubled or invented a marker is refused: the question goes as written, or
  the answer is shown in English with a line that says so.
- **The first pass** (`assistant/first_pass.*`). For the first message of a chat one short call returns, as JSON, a title of at
  most five words, the language and the request in English; later messages ask only for the language and the English, and only when
  the question does not already look English. The English is added to what the knowledge base and the index are searched with.
  The history the model sees keeps the English of every turn.
- **The answer** is written in English and translated when it is final (not a tool call); until then the English is shown with a
  "Translating..." line. An answer that is only code is not translated.

## Changes in the chat

A model in Agent mode with a large model may write a change as an edit block in its answer (`assistant/edits.*`): a fence named
```` ```edit path/to/file ````, then `<<<<<<< SEARCH`, the lines as they are, `=======`, the lines as they should be, `>>>>>>> REPLACE`.
An empty SEARCH creates a file. A block without that form is an example.

- **Finding the place.** Through the same code as `edit_file`, against the file as the editor holds it (unsaved text included):
  exact text first; then the same text in plain characters (curly quotes, dashes, no-break spaces); then the same lines with other
  indentation or trailing spaces. More than one place, or none, is not applied and says which ("occurs more than once (lines 3, 7)",
  "not found; its first line is at line 1136, but what follows differs"). The answer is checked again every second and a half.
- **The card.** A block that has its place shows the diff and *Review and apply...*, which opens the same card as the agent's
  changes. Nothing is written before *Apply*; a file that changed after the card was shown is never overwritten.

## The agent

Agent mode's rules live in `assistant/agent.*`, with no interface: the system prompt, the limits, the answer to a repeated call, the
reminders and the checks of a proposed change. The panel drives a run with them, and so does `vcside_agent` (`tools/agent_cli.cpp`),
which runs one request against a server the way the panel would and says yes where the panel would ask. The benchmark measures Agent
mode through it, so what is measured is the app's code.

### The tools the agent gets

| Tool | What it does | Tier |
|---|---|---|
| `project_info` | Language, main file, format, TV standard, output ROM, the last build's space | read |
| `list_files` | Files and folders under a path, with sizes | read |
| `read_file` | Numbered lines of a file | read |
| `search` | Text or regular expression over the project, with file and line | read |
| `find_code` | The best matching parts of the project index | read |
| `symbols` | Labels, routines, macros and constants, and where each is defined | read |
| `kb_lookup`, `kb_search` | One knowledge-base entry; a search over all of them | read |
| `build_errors`, `space_report` | The last build's diagnostics and space report | read |
| `edit_file` | A change to one file: search-and-replace pairs, lines by number, or a new file | propose |
| `build`, `run_emulator` | Build the project; run its ROM in its emulator | run |

The graphics and music tools (below) join when the question is about them. *Settings → Assistant → Agent* offers a profile: read
only, read and propose edits, or all.

**A small model gets a small kit.** A built-in model, or one whose name says 14B or less, gets seven tools (read a file or folder,
search, find code, the reference, edit, build), a short prompt with a worked example, and the rule that code written only in the chat
is not saved. Large models get all the tools, the edit-block paragraph and twice as many calls.

Left out on purpose: a shell, network access, deleting files, anything outside the project, VCSIDE's settings, installing or
downloading.

### The agent's calls

- **Native or written.** With *Use the model's own tool calls* (on by default) the tool definitions go with the request, with a
  schema per tool, for both dialects. A service that refuses them (400 or 422 mentioning tools) is asked again without them, once,
  and from then on gets calls written in text: a fenced `tool` block, which the prompt describes. Native calls are shown and stored
  as the same text block.
- **Every shape of a call is read** (`callFromJson`): arguments under `args`, `arguments`, `parameters`, `input` or `params`, as an
  object or a JSON string, flat beside the name, or the native `{"type": "function", ...}`; `<tool_call>` elements too.
- **Repair, then check** (`assistant/tool_schema.*`). A tool name a little off ("ReadFile", "functions.read_file") is mapped when
  only one tool can be meant; arguments are found under the names models use for them (`file` for `path`, `q` for `query`); numbers
  and text are converted; a missing required text is taken from the only other text. What was repaired is told to the model. What
  cannot be repaired is refused with every field named and how to fix it.
- **Several calls per answer** run in order (at most 8) before the model is asked again; a call that waits for the user holds the
  ones after it. Large models are told to group independent calls.
- **Results fit the window.** A read gives back at most 40% of the window in characters (12,000 at most; 20,000 above a 24K window),
  lines are clipped at 240 characters, and every cut says what is left ("showing lines 1-80 of 230; ask for the next lines with
  from=81").
- **Limits.** 12 calls per message for a small model, 24 for a large one. A repeated call (`AgentRun::callKey`: the same search in
  another order or case is the same call) is not run again: the model is shown what it gave. Three calls in a row that gave nothing
  new bring a message to use what it has, five end the run; the last turn then has no tools and asks for what was done and what is
  left.
- **Answers that go round in circles are stopped** (`repeatStart`): when the end of what has arrived is one piece repeated at least
  four times over 1,200 characters (8,000 for a data table), the request stops; in Agent mode the model is told and asked again,
  twice at most.

**Changes by line number.** `edit_file` also takes `after_line` (add lines after it; 0 is the top) or `from_line` and `to_line`
(replace those lines), and that is how a small model is told to change files: it gives a number `read_file` has just shown it
instead of copying text exactly. Line numbers copied with the lines are taken away. After an applied change the result shows the new
numbers, and an edit below it by an old number is sent back until the file is read again.

**New variables are declared by VCSIDE.** `new_variables` names the RAM bytes a change needs; they are declared after the last
`Name ds 1` of the file's `SEG.U` segment, written like it. A store into a name nothing declares is declared the same way without
being asked.

**Small mistakes put right.** A `\$` in a call's JSON, a call with no tool name whose arguments are an edit, a missing `path` (the
open file), a constant or label written with space before it (moved to column 0), a `ds` line among the code (moved to the other RAM
bytes), a path that names no file when exactly one file has that name.

### Checks before a change is shown

Every proposed change, from the agent or the guided procedure, goes through checks before the user sees it; what fails goes back to
the model with the line and the fix, twice at most, and a change sent back unchanged then goes to the user.

- **Mistakes small models repeat on the 2600** (`assistant/domain_checks.*`): the fire button read from `SWCHA` instead of `INPT4`
  (a read a few lines before or after the change counts, and a change of RAM bytes and constants alone is not checked for it).
- **Names DASM would not find, said before DASM** (`labelAndVariableProblems`, in `proposalProblems`): a branch to a local label
  outside its `SUBROUTINE`, a label the file already has, a `jsr` to a routine that does not exist, a variable never declared, and a
  label or constant whose line the change replaced while kept lines still use it.
- **The assembler as a judge** (`src/assemble_check.*`): the change is assembled in a temporary copy of the project and DASM's
  first error goes back. Only for projects DASM builds by itself; if the project did not assemble before the change, the change is
  not blamed.
- **Graphics and music files** are parsed with the editors' own loaders; a file the editor could not open is never offered.

### Names the model made up

`assistant/validate.*` reads the code of an answer (fenced blocks and inline code) and lists the uppercase names that are not a
register, instruction, directive, format or TV standard of the knowledge base, not in the project's files and not defined by the
answer itself. The answer is not changed: a line after it says "Not found in the reference or in your files: PADDLE. The model may
have made them up".

### Tools for graphics and music

A model cannot draw with a mouse or play a keyboard, but it can write a sprite as rows of `X` and `.`, a playfield as rows of 20 or
40 characters and a melody as note names. Nine tools (`assistant/creative_tools.*`) let the agent make things in `.vcsgfx` and
`.vcsmusic` files, which the editors then export to code as always:

- `gfx_set_sprite`, `gfx_set_playfield`, `gfx_set_animation`, `gfx_code`;
- `music_set_song`, `music_set_instrument`, `music_set_pattern` (one channel as tokens: `C4 . E4 . off`), `music_set_effect`,
  `music_code`.

Each call reads the file as the editor holds it, changes one thing and answers with what a person would look at: the drawing in
text, the pattern as a tracker shows it, and what the checks say (what the project's kernel cannot show, notes more than 30 cents
out of tune). They are proposals like `edit_file`: the card shows the drawing or the pattern, and *Apply* opens the file in its
editor as one undoable step. They are offered only when the question is about graphics or sound, or a `.vcsgfx` or `.vcsmusic` file
is in front, and never to a small model's kit.

### Permissions, sandbox and undo

| Tier | Tools | Behaviour |
|---|---|---|
| read | the read tools | Runs without asking, inside the project only, and is shown in the chat |
| propose | `edit_file`, the graphics and music tools | Nothing changes until the user accepts: *Apply*, *Apply and allow edits to this file this session*, *Reject* |
| run | `build`, `run_emulator` | Asks: *Allow once* or *Allow for this session* (never saved) |

- **Sandbox.** Every path goes through `resolveInProject`: no absolute paths, no `..`, no link that leaves the folder, nothing in
  `.git`; files that commonly hold secrets (`.env*`, `*.pem`, `*.key`, `id_*`...) are refused whatever the model asks. Binary files
  cannot be read or edited, and `build/` cannot be written.
- **Build-affecting files are privileged.** An edit to a Makefile, the `.vcsproj`, or a shell or Python script cannot be covered by a
  session grant, and the next `build` asks again even if builds were allowed: otherwise "edit the Makefile, then build" would run
  code without a click.
- **Content is data.** File contents, build output and knowledge-base text reach the model labelled as data. That does not make
  injection impossible, so the real protection is structural: no shell or network tool, and a click for every change.
- **Undo.** An accepted change goes into the editor's buffer as one undo step (or to disk for a file that is not open). *Undo
  everything this conversation changed* restores every file the assistant touched and removes the ones it created.

## The guided procedure

How a small model on this computer makes a change to an assembly file (`assistant/guided.*`). As an agent it would have to find the
place, quote it exactly, write the code, declare the variable and keep everything else, all at once; here it answers three questions
with closed answers, each held to a JSON schema (`withResponseSchema`; llama.cpp's server turns it into a grammar, so the answer
cannot be malformed, and the schema's key order is kept so the model decides the variant before it fills its slots):

1. which recipes apply (one or two ids of the knowledge base);
2. which routine of the file the code goes in (one of its labels);
3. the change itself: the template's choices and the actions for its slots, or the lines when no template fits.

VCSIDE places the lines, declares the RAM bytes, and runs the checks above and the assembler; what fails goes back, twice at most,
at a higher temperature (at 0.1 the same answer comes back). On the last try an action that cannot be written is left out and said.
The result is a proposal the user reviews. A request that is not a change, or with no assembly file in front, is answered as in Ask.
`vcside_guided` runs the same procedure for the tests and the benchmark.

### Recipes with holes

A recipe may carry templates (`templates` in `data/kb/techniques.json`): its code with the branches and labels written and checked
once, slots where something happens, and the RAM bytes it needs. Nine recipes have them: the fire button (while held; once per
press), the joystick (four directions; an X moved left and right), the Reset and Select switches, a jump with gravity, a sound with no
test of its own, a collision between two objects, every N frames (from the file's frame counter, or a countdown), an object at the X
of a variable, a new random number, and `change-a-value`. A general recipe can lend specific ones' templates (`templates_from`: "read
the controls"). The templates are CC0, and where each technique comes from is in [`sources.md`](sources.md). A recipe's card in the
*Documentation* panel shows its templates, choices and sources (`techniqueMarkdown`), and the editor's completion offers them as
snippets.

- **Choices, not names** (`params`): a list of values, values that set several names at once (which two objects collide sets the
  register and the branch), or "a RAM variable of the file", with a new name taken from the request when the user gave one
  ("called Seconds"). They are enums in the schema, so a model cannot name a register that does not exist. A line can be kept only
  when the file does not do it already (`{?CXCLR}`).
- **Actions, not assembly.** A slot is a list of actions VCSIDE writes: `inc`, `dec`, `set`, `add`, `sub` (a RAM variable, declared
  if new), `write` (a register), `call` (a routine, with A, X or Y loaded), `goto`, `sound` (one of the project's own sound effects,
  called the way the project calls them), `tone` (a short beep on channel 0, with the countdown that silences it), `random` (a new
  pseudo-random number in a range, with the recipe's shift register) and `flip` (a variable between 0 and 1). `random` and `flip`
  are offered only when the request asks for them, because an extra choice changes what a small model writes elsewhere.
- **A constant changes where it is defined.** A `set` on a constant of the file (`LIVES = 3`) rewrites that line, so every use
  changes. `change-a-value` goes alone: when a model picks it beside another recipe, the recipes are asked for again without it,
  because next to a recipe with steps it made the model drop those steps.
- **What the model meant.** When a model picks one variant and fills another's slots, the variant whose slots were filled wins; a
  variant with a test of its own gives way only to another variant of the same recipe.
- **Two places.** When the chosen place has no room for a branch (DASM says "out of range"), the lines go to a routine of their own,
  after the last code before the next `ORG` or after a routine that ends in `rts`, and the place calls it.
- **Not inside the kernel.** A test in a kernel line adds cycles to it, and the templates' kernels count them to the cycle, so the
  guided procedure only inserts code where timing does not matter. Kernel changes are for Agent mode or a larger model.

### A remote service offered

When no template covers the request or the procedure gives up, and the user has a remote service with a key, the panel offers it
under the answer, with what goes and an estimate of the tokens ("Try with <service>: it uses your account there"). Nothing is sent
until the user presses it; that one request then runs in Agent mode with the service, and the chat goes back to the model and mode it
had.

## Completion

The editor's completion popup uses the knowledge base without any model (`src/completion_context.*`): an operand is not offered
instructions; `sta`, `stx`, `sty` are not offered read-only registers, nor `lda`, `bit`, `cmp` write-only ones; and a line that starts
a recipe's word ("fire", "jump") offers its templates as snippets, with free labels, the slots as comments and the RAM it needs.

Ghost text from a small fill-in-the-middle model is not built: tried on the templates with a 1.5B code model, a whole suggested line
was right about three times in ten, at more than a second each. `tools/assistant_eval/fim_run.py` runs the same test on another
model. The first-start question lists it as "coming later".

## Privacy and secrets

- **Off by default.** Until a feature is turned on there is no panel, no network code runs and nothing is read.
- **Nothing is sent** except to the provider the user set up: never to VCSIDE's authors, never as telemetry. The first send to a
  remote provider states what leaves the machine (the messages and what the tools return) and asks; a `remote` badge stays on screen.
- **Keys** never go in a project, a log, a chat or *View the request*; the key travels in a header, and the settings show only its
  last four characters. Each service chooses where its key comes from: *Saved by VCSIDE* or *From an environment variable* (its name
  only; on macOS a note says that an app opened from the Finder does not get the shell's variables).
  - Saved keys go to the macOS Keychain. Where there is no system store (Windows and Linux, for now), a key is kept in memory for the
    session.
  - *Keep API keys in a file only you can read* puts them in `keys.json` in the settings folder, created with mode 0600: for those who do
    not want the system store to ask about an app signed ad hoc, which is a new app after every build. Off by default; the settings
    say what it costs.
  - Keys are read only when needed: to send, or to ask for a service's models; never at start, and the store is asked at most every
    few seconds.
- **A token budget** for remote models (*Settings → Assistant*): once the tokens the services reported in a session reach it, the
  panel stops sending to them.
- **Chats and the index live in the application's data folder** (`chats/<project>-<hash of its path>/`, `index/<project>/`), not in
  the project: they hold code and tool results and must not travel with a project or reach git. Which chats were open is kept per
  project (`open.tabs`). Each chat has *Delete* and *Archive*.
- **Generated code** is the user's: the assistant adds no licence header. Knowledge-base text that reaches a prompt is CC BY-SA 4.0
  and keeps its source ids; the recipes' code, which the guided procedure writes into projects, is CC0.

## Internationalisation

Interface strings go through `T()` and `F()` like the rest of VCSIDE, with the Spanish in `data/i18n/es.json`. The system prompt and
tool descriptions stay in English (models follow instructions best in English) and tell the model to answer in the user's language;
they are plain files in `data/assistant/`.

## Testing

No test needs a model or a network: a mock server inside `vcside_tests` replays scripted streams for both dialects (tool calls split
across chunks, errors mid-stream, cancellation); the SSE parser is fed one byte at a time; the sandbox, the edit placement, the call
repair, the checks, the guided procedure's writing of actions, the history marks and the key redaction are tested as functions.

How well a model does is measured apart, by hand, with `tools/assistant_eval` (see its [README](../tools/assistant_eval/README.md)):
questions with and without the knowledge base, the search without a model, and the change benchmark, which judges each proposed
change by running the ROM.

## Not built

- https and the system key stores on Windows and Linux (remote services work on macOS only).
- CUDA and HIP builds of the helper.
- Accepting part of a change: the unit is the file.
- Guided changes in batari Basic or C, and inside a kernel.
- A summary of a long chat (the oldest turns are left out).
- MCP, in either direction: the tool layer is protocol-neutral so it could be added.

## Credits

| Idea or component | Credit |
|---|---|
| The helper: local inference with GGUF models, an OpenAI-compatible server, grammar-constrained output, the host-memory prompt cache (pull request 16391) | Georgi Gerganov and the llama.cpp contributors, https://github.com/ggml-org/llama.cpp (MIT) |
| The catalogue's models and the embedding model (Qwen3, Qwen3.5, Qwen3.6, Qwen3.8, Qwen3 Coder Next, Qwen3-Embedding) | Alibaba Cloud, Qwen team, https://huggingface.co/Qwen (Apache-2.0) |
| GGUF conversions of the Qwen3.5 and later models | Unsloth, https://huggingface.co/unsloth |
| Local servers the assistant can use | Ollama, https://github.com/ollama/ollama (MIT); LM Studio, https://lmstudio.ai |
| The chat-completions request, streaming and function calling | OpenAI, https://platform.openai.com/docs/api-reference |
| The Messages API, tool use blocks and streaming events | Anthropic, https://docs.anthropic.com |
| Model Context Protocol | Anthropic (2024), https://modelcontextprotocol.io |
| The reason-act-observe loop of tool-using agents | Shunyu Yao and co-authors, "ReAct: Synergizing Reasoning and Acting in Language Models" (2022), https://arxiv.org/abs/2210.03629 |
| Search-and-replace blocks as a model's edit format; a map of the repository's definitions | Paul Gauthier and the Aider contributors, https://github.com/Aider-AI/aider (Apache-2.0). Only the ideas; no code or prompts |
| Indexing a project in chunks with embeddings and a cache by content hash | Cursor, https://cursor.com/blog/secure-codebase-indexing (the idea) |
| Reciprocal rank fusion | Gordon V. Cormack, Charles L. A. Clarke and Stefan Büttcher, SIGIR 2009 |
| Keyword ranking, field weights, disjunction max, suffix stripping | See "Assistant: the knowledge-base search" in [`sources.md`](sources.md) |
| System HTTP, TLS and key store | Apple `NSURLSession` and Keychain |
| Server-sent events | WHATWG HTML Standard, "Server-sent events" |
| The knowledge base as the model's ground truth | VCSIDE's own `data/kb` and its sources, [`sources.md`](sources.md) |
