# VCSIDE — optional AI assistant (proposal)

An agentic assistant inside the IDE that can work with the project's files and with VCSIDE's own tools (build, emulator, knowledge base, graphics and music files). It runs on a small **local** model or, if the user chooses, on a **remote** model through its API. It is off by default, VCSIDE asks once at first start whether you want AI tools at all and which ones (see [First start](#first-start-and-features)), and it works exactly the same without them.

This is a proposal. The decisions the user has already taken (2026-11-10) are listed near the end; what is still open follows them. Nothing here has been implemented. The facts about other projects (APIs, licences, model sizes) come from general knowledge and have **not** yet been checked against their primary sources for this document; each one is marked "to verify" in [Credits](#credits) and must be checked, and recorded in `docs/sources.md`, before the code that depends on it is written.

## What already exists

### Runtimes for local models

| Tool | What it is | Licence | Use for VCSIDE |
|---|---|---|---|
| llama.cpp (Georgi Gerganov and contributors) | C/C++ inference engine for GGUF models. Its `llama-server` serves an OpenAI-compatible HTTP API with streaming and, with a chat template that supports it, tool calls. It can also constrain the output to a grammar or JSON schema. | MIT | The reference local runtime. VCSIDE talks to it over HTTP. |
| Ollama | A runner and model manager built around llama.cpp, with a local server (default port 11434), its own API and an OpenAI-compatible one. | MIT | Same HTTP path. The easiest start for most people: one installer, one command to fetch a model. |
| LM Studio | A desktop app that runs models and offers a local OpenAI-compatible server (default port 1234). | Proprietary, free to use | Same HTTP path. Not redistributable, never bundled. |
| Others (vLLM, KoboldCpp, Jan…) | Also expose an OpenAI-compatible server. | Varies | Work without extra code if the base URL is configurable. |

### Remote APIs

- **OpenAI-style "chat completions"** with `tools` (function calling) and server-sent-event streaming. It has become the common dialect: the three local runtimes above, many hosting services and several vendors' own APIs offer it. One client covers all of them.
- **Anthropic Messages API**: its own request shape, `tool_use` and `tool_result` content blocks and its own streaming events. Different enough to need a second client.
- Both are plain HTTPS with a bearer-style key.

### Tool protocol

**MCP (Model Context Protocol)**, published by Anthropic in 2024: JSON-RPC between a *client* (the agent host) and *servers* that expose tools, resources and prompts, over stdio or HTTP. It is a way to plug tools into an agent, not a way to talk to a model. It matters here in two directions, and neither is needed for a first version:
- VCSIDE as an **MCP server**: external agents could drive the IDE's tools. Cheap if VCSIDE's own tool layer is protocol-neutral (it will be).
- VCSIDE as an **MCP client**: the assistant could use the user's other MCP servers. This runs arbitrary third-party programs with the agent's reach, so it is a bigger security surface and is left for much later.

### Do small local models call tools?

Partly. Models in the 7–9B range and up, trained or fine-tuned for it, usually produce valid single tool calls when the runtime applies the right chat template; below about 4B, calls are unreliable. Whether it works depends on the model *and* the runtime's template, so VCSIDE must **test it**, not assume it (see [Small local models](#small-local-models)).

### Integrate or build?

| Piece | Decision | Why |
|---|---|---|
| Inference engine | **Revised 2026-11-10: ship a helper, still a separate process.** VCSIDE builds llama.cpp's server from source with the IDE, installs it next to the executable, starts it on demand on a loopback port and stops it when the assistant is closed; the user never sets up a server. Ollama, LM Studio and any other server stay as advanced options. (Original decision, kept for the reasons: *do not bundle, do not link; talk to a separate process over HTTP.*) | llama.cpp and Ollama are MIT, so bundling would be legal. But: builds differ per GPU backend (Metal, CUDA, Vulkan), the Windows build here is a static MinGW cross-build, the binary is large, and models and engines change monthly. A separate process also isolates crashes and out-of-memory, and uses the same code path for local and remote. It follows the rule already in `design.md`: tools are found, not redistributed. |
| Models | **Never bundled; downloaded only after the user confirms.** The settings window and the panel offer a catalogue (`data/assistant/models.json`) with each file's size, licence, source host and a pinned SHA-256, checked after every download. | 2–20 GB each, with licences that differ per model (some permissive, some with use restrictions). The user picks and installs them. |
| Agent loop, tool layer, permissions, panel | **Build.** | It is the part that knows VCSIDE: project, editor buffers, build, emulator, knowledge base, `.vcsgfx` and `.vcsmusic`. No existing agent framework is C++17, small and embeddable, and a framework would bring its own interface and ideas into a tool that is meant to look and behave as one thing. The loop itself is simple (see ReAct in the credits). |
| HTTP client | **Build a thin layer on a small library** (below). | |
| MCP | **Server first, if ever; client much later.** | See above. |

## Architecture

New code goes in `src/assistant/`; the panel is the only part that touches ImGui.

```
src/assistant/
  assistant.*        state of the conversation, the agent loop, limits
  provider.*         the Provider interface and its two wire dialects
  http.*             HTTP/SSE client (worker threads only)
  tools.*            the tool registry (name, JSON schema, handler, permission tier)
  tools_project.cpp  read / search / edit files
  tools_build.cpp    build, errors, space report, emulator
  tools_kb.cpp       knowledge base lookup
  permissions.*      what needs approval, path sandbox, session grants
  context.*          prompt assembly, truncation, token estimates
  secrets.*          API keys (platform backends)
  assistant_panel.*  the dockable ImGui panel
data/assistant/      system prompt and tool descriptions (plain text, CC0)
```

A CMake option `VCSIDE_ASSISTANT` (on by default) leaves the whole directory out of the build, for people who want an IDE with no network code at all.

### Provider abstraction

A *provider* is a saved configuration, not code:

| Field | Meaning |
|---|---|
| `name` | Shown to the user. |
| `dialect` | `openai` (chat completions) or `anthropic` (Messages). |
| `base_url` | `http://127.0.0.1:11434/v1`, `https://…`, any compatible endpoint. |
| `model` | Free text, plus a list fetched from the endpoint when it offers one. |
| `key` | A *reference* to a secret (see [Privacy](#privacy-and-secrets)), never the key. |
| `context_tokens` | The model's window; used to trim. Read from the server when it reports it, else asked. |
| `tools` | `auto` (probe), `native`, `prompted` or `none`. |
| `local` | Derived from the host: loopback is *local*, anything else is *remote*. Drives the privacy badge. |

C++ side: one `Provider` interface (`stream(Request, EventSink&, CancelFlag&)`), two implementations (`OpenAiProvider`, `AnthropicProvider`) that translate VCSIDE's neutral messages and tool schemas to their wire format and back. Everything above that layer sees only neutral events: *text delta*, *tool call started / argument fragment / complete*, *usage*, *done*, *error*. A third dialect is one more class.

**Recommendation:** two dialects, no per-vendor code. Ollama's own API is not needed: it speaks the OpenAI dialect too. Google and others that offer a compatible endpoint work through the first dialect.

### HTTP and streaming

Both dialects stream with server-sent events (`data: {json}` lines; the OpenAI one ends with `data: [DONE]`; tool-call arguments arrive as JSON fragments to be concatenated). Options:

| Library | Licence | Notes |
|---|---|---|
| cpp-httplib (yhirose) | MIT | One header, blocking client, content-receiver callback fits SSE and cancellation. TLS only through OpenSSL or mbedTLS, which would be a new dependency. |
| libcurl | curl licence (MIT-style) | Mature, has TLS through the system on macOS and Windows, proxies, redirects. Heavier to build in the static MinGW Docker build. |
| Platform APIs (NSURLSession, WinHTTP, libcurl or OpenSSL on Linux) | System | No TLS library to ship on two systems, but three backends to write and test. |

**Decision:** each system's own TLS, so no crypto library is shipped, updated or audited by VCSIDE and the operating system's certificate store and proxy settings are used. One small `HttpClient` interface, three backends, all streaming with a callback and all cancellable:
- **macOS:** `NSURLSession` (VCSIDE already has an Objective-C++ file for the menu bar).
- **Windows:** WinHTTP, which also works in the static MinGW build.
- **Linux:** the system's **OpenSSL**, loaded with `dlopen` (libssl 3 only, by its soname; the few function prototypes needed are declared in one VCSIDE header, so OpenSSL's headers are not needed to build) only when the feature is enabled and a remote provider is used (local loopback needs no TLS); the distribution keeps it patched and supplies the certificate bundle. OpenSSL 3 is Apache-2.0, compatible with GPL-3.0-or-later. **Why `dlopen` and not a normal link:** a normal link would make VCSIDE refuse to start on a machine without libssl 3, for a feature most users keep off; with `dlopen` the IDE always starts, and a missing library is reported only when a remote provider is used ("install OpenSSL 3 or use a local model"). The price is a thin wrapper to write and test; libssl 1.1 systems are not supported.
- **Plain HTTP to loopback** (the local runtimes) goes through the same interface, so phase 1 needs only the simplest backend path. cpp-httplib (MIT) stays an option for that plain-HTTP path and for the test mock server, where it is already enough.

The cost is writing and testing three backends instead of one; the mock server in the tests exercises all three against the same scripted streams, and TLS itself is tried by hand against a real endpoint on each system (the Windows one only in Wine, like the rest of the Windows build).

The parser for SSE is VCSIDE's own and is tested against chunks cut at every byte.

### Threading

The UI thread must never wait on a network.

- **One worker thread per request**, started like `Job` (`std::thread`, atomics, a mutex-guarded queue). It does the HTTP, parses SSE and pushes neutral events.
- **The UI thread drains the queue once per frame** (the main loop already wakes every 50 ms while something runs) and updates the panel.
- **Tools run on the UI thread**, because they touch `App` state: editor buffers, the open files, the build `Job`. The worker never reads or writes a project file. A tool call becomes an event; the UI thread runs it, or shows an approval card and waits for the click, then posts the result back and the loop continues with a new request. A long tool (a build) is asynchronous: its result is posted when the `Job` finishes.
- **Cancel** is an atomic flag. The HTTP receiver returns `false` when it is set, which closes the connection; a running build is not killed by Stop unless the user also stops it in the Output panel.
- Timeouts: connect 5 s; no data for 120 s (a local model can take long to read a large prompt before the first token).

### The panel

A dockable *Assistant* panel beside *Output* and *Problems*, in VCSIDE's usual look (theme roles, dialog style for approval cards). It does not exist until the feature is enabled in *Settings → Assistant*.

- **Conversation:** user and assistant messages, with fenced code blocks drawn in the editor font with *Copy* and *Apply…* buttons (no full Markdown renderer: headings, lists, code blocks and inline code are enough).
- **Tool calls** appear as one-line rows ("read `main.asm` lines 1–120", "build → 2 errors"), expandable to the exact arguments and result. Nothing the agent does is hidden.
- **Approval cards** for anything that changes something (see [Permissions](#permissions-sandbox-and-undo)).
- **Context as chips (2026-11-10, replaces the switches and the line that named what was sent).** A row above the input shows what goes along with the question, and each chip has a cross. The **open file** is there by itself, or **`main.asm:12-20`** when lines are selected (the selection stands for the file, and brings its own name and lines to the model); **Build errors** appears when the last build has any. A chip taken out stays out until its source changes: another file, another selection or other errors bring it back. Typing **`@`** at the start of a word opens a list of the project's files and folders, filtered as you type (names that start with it first, then names that contain it, then paths, then the letters in order; shallow paths first), with Up, Down and Enter, or the mouse; the choice becomes a chip and the `@name` leaves the text. A folder adds its text files, up to eight, and says so when there are more. Hidden folders, `build/`, binaries and files that may hold secrets are never listed. What the chips come to is cut to the model's window (about two characters per token of it, selection or file first, then errors, then the added files), and the sent message keeps a line, "Sent with: ...", with what was cut. The project index (below) still adds its own excerpts and the map of files; the chips are what the user chose, the index is what the assistant found.
- **Context without switches (first version, replaced by the chips above).**
- **A badge that is always visible:** `local` (loopback) or `remote: <provider>`, because whether the code leaves the machine is the first thing to know.
- **Request inspector:** a button that shows the exact JSON about to be sent (system prompt, tool schemas, messages, attached text), so nobody has to trust a description of what is sent.
- **Stop**, a token counter (estimated, or the server's if it reports usage) and *New conversation*.
- **Conversations are saved per project in the application's data folder** (`chats/<project>/`, see "Where chats live" at the end; before 2026-11-11 they were in the project's `.vcsai/chats/`), one file each, with *Delete* and *Archive* buttons (archived ones move to `archive/` and leave the list). A conversation holds code and tool results, so VCSIDE writes `.vcsai/.gitignore` ignoring `chats/` when it creates the folder; the entry is rewritten if removed, since conversations must not reach git. Keys and approvals are never written there.

## First start and features

Many people will not want AI in their editor, so the choice is theirs and it is asked **once, at the first start after the version that has the feature**, before any assistant code does anything:

> *VCSIDE can include optional AI tools. Nothing is sent anywhere and nothing is installed unless you turn them on and set up a model.*  
> ☐ Chat (ask questions about your project and the 2600)  
> ☐ Agent (the chat can read files, propose edits, build and run, always asking you first)  
> ☐ Extra code completion (suggestions as you type, from a small local model)  
> ☐ Explain errors (a button on build errors)  
> **[ Use none ]**  **[ Use the selected ]**  — you can change this at any time in *Settings → Assistant*.

*Use none* is the default button. Features are independent switches: *Agent* includes *Chat*, the other two work alone. A feature that is off has no menu entry, no panel and runs no code; choosing *none* also hides the *Assistant* settings page behind a single line, "AI tools are off — turn on". The answer is stored in the user settings (not in any project), and a project can only ever turn things **off** for itself (`.vcsproj` key), never on.

*Extra code completion* is a different kind of use from chat: it needs a model trained to fill in the middle of code, small and fast (the 1–7 B class, local), and sends the code around the cursor on every pause. Because of that, it is allowed only with a **local** provider unless the user explicitly picks a remote one for it, and it is the last phase of this proposal.

## The knowledge base is the assistant's backbone

Models know little about the 2600 and invent registers, bits and cycle counts. VCSIDE has something most assistants lack: a knowledge base (`data/kb`: 6502 opcodes, TIA and RIOT registers, cartridge formats, TV standards, batari Basic, emulator options) in which every datum cites its source and carries a `verified` flag. The assistant is built around it, in three layers:

1. **Automatic grounding.** Before each request VCSIDE looks for names it knows in what the model will see (the user's message, the selection, the open file around the cursor, the build errors): `RESP0`, `LDA`, `F8`, `pfcolors`, `$F000`… Each hit that matches a knowledge-base id is attached, in a compact form (id, summary, bits or cycles, `issues`, `verified`, source ids), up to a budget (default 3 entries, about 600 tokens), most specific first. This works in every mode, **including plain chat with a model that cannot call tools** and with 3 B models, which is where it matters most. The attached entries are visible in the panel as chips ("TIA: RESP0") and in the request inspector.
2. **Tools for more.** `kb_lookup` and `kb_search` let an agent ask for what grounding did not attach. The system prompt says: for any fact about the hardware, the cartridge formats, an instruction's cycles or a batari Basic word, **look it up; if it is not in the knowledge base, say so instead of guessing**.
3. **Answers that cite and admit doubt.** The prompt asks the model to cite the entry it used, and the panel turns a cited id into a link that opens it in the *Docs* panel (the same `showDoc` the editor's hover help uses). An entry with `verified: false`, and the list of unverified facts in `docs/sources.md`, are passed through so the model says "this is not confirmed" rather than stating it as fact.

Details:
- **No vector database.** The knowledge base is a few hundred entries in JSON: an in-memory index on ids, names and words (a simple ranked keyword match) is enough, adds no dependency and works offline. Embeddings could come later if the keyword search proves weak; that would be a separate decision.
- **Project-aware.** Entries are chosen with the project in mind: its cartridge format and TV standard are in `project_info`, so a question about "the bankswitching" or "the frame" is answered for that project's format and standard.
- **Language.** The knowledge base is English; the model answers in the user's language and keeps ids and register names untouched. When `data/kb/<code>/` layers arrive (see `design.md`), the grounding uses the user's language with the same fallback.
- **Licence.** The texts of `data/kb` are CC BY-SA 4.0 and the code of its recipes and examples CC0 (`data/kb/LICENSE.md`). Entries that reach a prompt keep their ids and source ids; the *About* credit already covers them.
- **Updated for free.** The assistant reads the same files as the editor's completion and hover help, so a corrected datum improves all three.
- **Testing.** A test checks that grounding finds the right entries for a set of questions and error messages, and that no entry is attached twice; the manual evaluation (below) scores answers *with* and *without* grounding on the same models, which also measures how much the knowledge base is worth.

## The tools the agent gets

A tool is a name, a JSON schema, a handler and a permission tier. The registry is protocol-neutral, so the same definitions go out as OpenAI `tools`, Anthropic `tools`, text in a prompted-tools prompt, and later MCP.

| Tool | What it does | Tier |
|---|---|---|
| `project_info` | Language, main file, format, TV, output ROM, tools in use, size of the last build's space report. Small. | read |
| `list_files` | Files and folders under a path (depth-limited), with sizes. | read |
| `read_file` | Lines `from..to` of a file (default the first 200, hard cap per call). | read |
| `search` | Text or regex over project sources, with file, line and one line of context; capped results. | read |
| `symbols` | Labels, subroutines, macros, constants from VCSIDE's existing source scan (`liveSymbols_`), and where each is defined. Cheaper than reading files. | read |
| `kb_lookup` | One entry of the knowledge base by kind and id: opcode, TIA or RIOT register, cartridge format, TV standard, batari Basic word, emulator option. | read |
| `kb_search` | Free-text search over the whole knowledge base (names, descriptions, bits, notes); returns ids and one-line summaries. | read |
| `build_errors` | The diagnostics of the last build (file, line, message), as *Problems* shows them. | read |
| `space_report` | ROM and RAM left per bank, as the *Space* panel shows them. | read |
| `edit_file` | A set of search-and-replace edits to one file, lines added or replaced by number, or a new file. **Proposed, never applied directly**: see below. | propose |
| `build` | Builds the project with the configured tools, returns the errors. | run |
| `run_emulator` | Launches the project's ROM in the emulator the project uses. | run |

The graphics and music files need no special first version: `.vcsgfx` and `.vcsmusic` are readable JSON, so `read_file` and `edit_file` work on them. What VCSIDE adds is **validation**: an edit to either is parsed with the real loader before the user sees it, and a file the editor could not open is returned to the model as an error instead of being offered. Later (phase 5) higher-level tools may help small models, for example `gfx_describe` (the rows of a sprite as the editor draws them, with the kernel profile's warnings) and `music_describe` (the registers per frame, as the *Registers* view shows them).

Left out on purpose: a general shell, arbitrary network access, deleting files, reading anything outside the project, changing VCSIDE's settings, and installing or downloading anything.

### How edits are expressed

Small models are poor at writing unified diffs. `edit_file` takes one or more `{search, replace}` pairs: the text to find (which must match exactly once; if not, the tool returns an error saying why and what is near) and its replacement. This is the approach the Aider project popularised. VCSIDE shows the result as a diff for the user to accept, per file and per hunk. (2026-12-04: measured, small local models copy the search text wrong more often than they misread a line number that `read_file` has just shown them, so `edit_file` also takes `after_line` or `from_line`/`to_line` with the new lines, and that is what a small model in Agent mode is told to use; see "Agent mode made easier for a medium local model".)

## Permissions, sandbox and undo

| Tier | Examples | Behaviour |
|---|---|---|
| read | list, read, search, symbols, kb, errors | Runs without asking, **inside the project folder only**, and is shown in the conversation. |
| propose | `edit_file` | Nothing changes until the user accepts. A diff card with *Apply once*, *Apply and allow edits to this file this session* and *Reject*. A session grant covers only the files named, and never a privileged file (below). |
| run | `build`, `run_emulator` | Asks, with two buttons: **Allow once** and **Allow for this session** (this conversation and this tool). The session grant is never saved and ends when the conversation is closed or archived. |
| never | shell, network, delete, outside the project | Not offered to the model at all. |

**Sandbox.** Every path is resolved to a real path and must be inside the project folder: `..`, absolute paths, symlinks that leave the folder and, on Windows and macOS, case and reserved-name tricks are rejected, and tests cover each. Files that commonly hold secrets (`.env*`, `*.pem`, `*.key`, `id_*`, anything the user lists in the project's settings) are never read or sent, whatever the model asks. Writes outside the project's source files (`build/`, ROMs and other binaries) are refused.

**Build-affecting files are privileged.** The `.vcsproj` can set `build_command`, which runs through the shell, and a `Makefile` or build script runs whatever it contains. An edit to any of them is flagged "this changes what *Build* runs", cannot be covered by a session grant, and the next `build` asks again even if builds were allowed for the session. Without this rule, "edit the Makefile, then build" would be arbitrary code execution that skipped the approval card.

**Content is data.** File contents, build output and knowledge-base text are passed to the model labelled as data, and the system prompt tells it so. This does not make injection impossible (a small model can be fooled by a comment in a source file), so the real protection is structural: the agent has no shell or network tool, every change needs a click, and a remote provider only receives what a tool returned.

**Limits per turn:** at most N tool calls (default 12), a cap on bytes returned by each tool, and the loop stops when the same call repeats three times. With a remote provider an optional session budget (estimated tokens) can be set.

**Undo.** An accepted edit is applied to the file's **editor buffer**, so it is one undoable step in the editor like any other change, and the file is saved by the normal rules (a saved `.vcsgfx` regenerates its `.gfx.asm`, as it does today). Before the first change of a conversation, VCSIDE keeps the original text of each touched file in memory, and the panel has *Undo everything this conversation changed* that restores them. Git is recommended but not required.

## Small local models

What to expect, as rough guidance to be checked with real runs in phase 6 (sizes are for 4-bit quantisation; model names change quickly, so the documentation will name the *classes*, not a leaderboard):

| Size | Memory (about) | What it does reasonably | What it does not |
|---|---|---|---|
| 1–4 B | 1–3 GB | Explain an error, explain a register when the knowledge base text is in the prompt, short snippets. | Reliable tool calls; multi-step work. Plain-chat mode only. |
| 7–9 B | 5–7 GB | Single tool calls in sequence (read, search, propose a small edit), fixing a clear assembler or compiler error. | Long plans; staying on task for many steps; remembering TIA timing without help. |
| 14–32 B (including mixture-of-experts models with few active parameters) | 10–24 GB | Multi-step fixes, writing a routine in batari Basic or C for ELF, following the project's conventions. | Cycle-exact 6502 kernels without checking: models know little about the 2600 and invent registers and timings. |

Two consequences shape the design:

1. **Ground the model in `data/kb`, don't trust its memory of the 2600** (see [The knowledge base is the assistant's backbone](#the-knowledge-base-is-the-assistants-backbone)): automatic attachment of the relevant entries, `kb_lookup` and `kb_search`, and the `verified` flag passed through.
2. **Everything is checked by a build.** The most useful loop for a small model is *edit → build → read errors → fix*, because the assembler is an oracle the model does not have to be right about.

### Keeping prompts and schemas small

- **System prompt ≤ ~500 tokens**, plain text in `data/assistant/`, readable and editable by the user.
- **Tool schemas ≤ ~1,000 tokens in total**: short names, one-sentence descriptions, no optional parameters that are rarely used. A *profile* setting offers fewer tools (*read-only*, *read + edit*, *all*) for models that get confused by many.
- **Context is fetched, not preloaded.** The prompt carries `project_info` in a few lines; the model asks for files, symbols and knowledge-base entries as needed.
- **Hard caps:** `read_file` returns at most 200 lines by default; `search` at most 20 results; a build's errors at most 30.
- **Trimming** when the window fills: first old tool results are replaced by a one-line stub ("read `main.asm` 1–120, 4 KB, dropped"), then old assistant turns; the system prompt and the latest turns are never dropped. Token counts are estimated (characters / 3.5) unless the server reports usage.

### Falling back: three levels

The first time a model is used, VCSIDE sends a tiny test ("call `ping` with `x=1`") and records the result for that provider and model. Then:

1. **Native tools:** the dialect's `tools` field. Used when the probe passes.
2. **Prompted tools:** the tools are described in the prompt and the model answers with one fenced JSON block, which VCSIDE parses. Where the runtime supports it (llama.cpp's grammar or JSON-schema constraint), the answer is constrained so it is always valid. Used when native calls fail the probe but the model follows instructions.
3. **Plain chat:** no agent at all. The attached context (selection, errors, open file) is the text, and any code block in the answer has *Apply…*, which opens the same diff card. Always available, and already useful.

The user can force a level per provider.

## A catalogue of local models

**Status: published as provisional.** It is coherent (one recommended default per machine size, below) but unmeasured. Until phase 6, the documentation and website show it with the date and this label.

Models change every few months, so this is a catalogue of **families and classes**, not a ranking; it is dated 2026-11-10, comes from general knowledge (nothing here has been downloaded or run for this proposal), and the phase 6 evaluation replaces it with measurements. The licence column is what each family has been published under as far as known, **to verify before listing any model in the documentation**; VCSIDE never bundles a model, so the licence binds only the user, but the documentation should say which are permissive.

Sizes are for 4-bit GGUF files; add 1–4 GB for a long context. "MoE" = mixture of experts: the file is big but only a few billion parameters are active per token, so they run faster than their size suggests if the memory is there.

| Class | Memory | Families worth trying | Licence (to verify) | Good for |
|---|---|---|---|---|
| **Tiny, 1–4 B** (any laptop) | 1–3 GB | Qwen small sizes, Gemma small sizes, Llama 3.2 1B/3B, Phi mini | Apache-2.0 (Qwen, some sizes differ); Gemma and Llama have their own terms; Phi MIT | Plain chat with grounding; explaining an error. |
| **Small, 7–9 B** (8 GB RAM machines, or a modest GPU) | 5–7 GB | Qwen coder and general 7–8 B, Llama 3.1 8B, Gemma 9B, Granite 8B, DeepSeek-Coder-class 7B | as above; Granite Apache-2.0 | Chat with grounding, single tool calls, fixing clear build errors. The **minimum for the agent**. |
| **Medium, 12–15 B** | 8–11 GB | Mistral Nemo 12B, Phi-4 14B, Qwen 14B | Apache-2.0 (Mistral); MIT (Phi) | Multi-step edits with a build loop. |
| **Large, 20–35 B** (16–32 GB machines, Apple Silicon with 32 GB+) | 14–24 GB | gpt-oss 20B (MoE), Qwen 30B-A3B-class (MoE) and 32B coder, Mistral Small 24B, Devstral-class, Gemma 27B | Apache-2.0 (gpt-oss, Mistral Small, Qwen mostly); Gemma own terms | The best local experience: reliable tool use, writing a routine in C for ELF or batari Basic. |
| **Very large, 70 B+ or big MoE** (64 GB+ or a workstation) | 40 GB+ | gpt-oss 120B, Llama 70B, Qwen 72B-class | as above | Mostly for people who already own the hardware. |
| **Code-completion (fill-in-the-middle), 1–7 B** | 1–5 GB | Qwen coder base models, StarCoder2, DeepSeek-Coder base, Codestral-class (check licence: some are non-commercial) | varies; check | Only for the *Extra code completion* feature. |

**Recommended defaults, by the memory the user can give the model** (a family and a class, not a version; the settings window shows the runtime's installed models and marks the nearest fit):

| Machine | Chat with grounding | Agent | Code completion |
|---|---|---|---|
| 8 GB RAM, no GPU | Small 7–9 B, or Tiny 3–4 B if slow | Small 7–9 B, expect single steps only | Tiny coder base, 1–3 B |
| 16 GB, or a GPU with 8–12 GB | Medium 12–15 B | Medium 12–15 B | Coder base, 3–7 B |
| 32 GB+, or Apple Silicon with 32 GB+ | Large 20–35 B (MoE if available) | Large 20–35 B | Coder base, 7 B |
| 64 GB+ | Large 20–35 B; Very large only if already owned | Very large or Large | Coder base, 7 B |

The same family should be used across a row when possible (one download, one licence to read). The documentation names **permissive licences first** (Apache-2.0, MIT) and says plainly when a family has its own terms.

What each class means in practice:
- The **agent** is offered by default only from the 7–9 B class up; below it the probe usually fails and VCSIDE falls back to plain chat with grounding (level 3 above), which is still useful.
- For a first-time user the documentation recommends **one default per memory size** (what fits in 8, 16 and 32 GB), picked from the evaluation, and the settings window lists the runtime's installed models with a small "fits this machine" hint from the memory VCSIDE can see.
- Specifically for the 2600, **coder-tuned models are better at C and assembly syntax, general models at explaining hardware**; with grounding the difference narrows, which is another thing the evaluation should measure.
- Quantisation below 4 bits and tiny contexts (under 8 K tokens) break tool calling first; the settings window warns when `context_tokens` is under 8 K with the agent on.

### How the catalogue is chosen

A web search on 2026-11-10 for "best local models for coding agents" returned mostly SEO-style roundups that contradict each other on versions and rankings (the same Qwen model under three version numbers, one site's top pick missing from its own other page). They are **not** used as evidence. What they agree on loosely, and what matches earlier knowledge, is the shortlist of families below; which one is best *for VCSIDE* is decided by measuring.

**Shortlist to evaluate** (family level; the exact current version of each is looked up on its official model card when the evaluation is run):

| Tier | Candidates |
|---|---|
| Tiny, 1–4 B | a small Qwen, a small Gemma, Llama 3.2 3B |
| Small, 7–9 B | a Qwen 8–9 B, Granite 8 B, Gemma 9–12 B, LFM-class small MoE |
| Medium, 12–15 B | Mistral Nemo 12 B, Phi-4 14 B, a Qwen 14 B |
| Large, 20–35 B | gpt-oss 20 B, a Qwen 27–32 B (dense), a Qwen 30 B-A3B-class MoE, Devstral Small (24 B), Mistral Small |
| Very large | gpt-oss 120 B, Devstral 2-class, Qwen Coder large MoE |
| Completion | small Qwen coder base, StarCoder2 |

**Method (phase 6).** The same ten or so tasks (fix a DASM error, fix a batari Basic error, explain RESP0's timing, add a joystick move to the template, edit a `.vcsgfx` sprite, answer from the knowledge base, refuse to invent an unknown register…) are run on every candidate, each in four conditions: plain chat or agent, with and without knowledge-base grounding, at 4-bit quantisation and 8 K / 16 K context. Scores: build passes, answer matches the knowledge base, tool calls valid, steps used, time to answer on stated hardware. The results table, with model file names, quantisations, hardware and date, is committed to the repository and replaces the provisional defaults. Tool-call reliability depends on the runtime's chat template as much as on the model (one report says a runtime's parser dropped parallel calls often), so the same models are tried on llama-server, Ollama and LM Studio and the weakest runtime/model pairs are listed. Results are re-run when a major new family appears; nothing is run in CI.

Principles already visible: Qwen-lineage and gpt-oss models are the most likely agent defaults; coder-tuned models need the edit format to be search-and-replace blocks, which small models handle better than diffs; and the agent harness must stay quiet (few tools, short results), because over-calling tools burns a small model's context.

## Privacy and secrets

- **Off by default.** Until *Settings → Assistant → Enable* is turned on there is no panel, no network code runs and nothing is read. Enabling it does not configure a provider.
- **Nothing is sent unless a provider is configured**, and it is sent to that provider only, never to VCSIDE's authors, never as telemetry, crash data or "improvement" data. The first time a **remote** provider is used, a dialog states what leaves the machine (the messages, and whatever the tools return: file contents, build output) and asks for confirmation; the badge stays on screen afterwards.
- **Local means loopback.** A base URL that is not `127.0.0.1`, `::1` or `localhost` counts as remote, whatever the user calls it.
- **API keys never go in the project, in logs, in conversations or in the request inspector.** The safest option that works everywhere is the operating system's secret store, and it is the only place a key is saved:
  1. **macOS Keychain** and **Windows Credential Manager**, through the system APIs (no dependency).
  2. **Linux Secret Service** (GNOME Keyring, KWallet) through `libsecret`, loaded at run time only when a remote key is saved. If there is no keyring, VCSIDE does **not** fall back to a plain file: the key can be given by an **environment variable** (the setting stores only the variable's name) or kept **for the session only**, in memory, asked again next time.
  3. In every case an environment variable name is accepted instead of a saved key.
  4. **A file only the user can read, by choice (2026-11-11).** The system store asks the user before an app it does not recognise reads a key, and an app signed ad hoc is a new app after every build. For those who would rather not be asked, a setting keeps every key in `keys.json` in VCSIDE's settings folder, created with mode 0600 (on Windows, in the user's own profile folder). Choosing it moves the saved keys there, and going back moves them to the system store. It is off by default and the settings window says what it costs: any program run by that account can read the file.
- **Keys are read when they are needed:** to send a message, or when the list of a service's models is asked for (its combo opens, the refresh button, the settings window), never at start-up.

  The `.vcsproj` can say *which* provider a project prefers, never a key or a URL with credentials in it. Keys are redacted from any text VCSIDE logs, and the settings window shows only the last four characters.
- **Excluded files** are never sent (see the sandbox). A project-level list lets the user add more.
- **The `.vcsai/` folder.** Everything the assistant keeps for a project lives in one subfolder of the project, so it is easy to see, commit or delete:
  - `.vcsai/STATE.md`: a plain-text file about the project's state and goals that both the user and the assistant read and edit (what the game is, what is done, what is next, conventions, things to avoid). It is added to the prompt, kept short (a size cap, shown in the panel), and changes the assistant makes to it go through the same diff card as any other edit. Because it is part of what a **remote** provider receives, the settings window says so.
  - (Conversations and the search index no longer live in `.vcsai/`: they are in the application's data folder, see the end of this file.)
  - `.vcsai/ignore`: extra files and patterns never to read or send, in addition to the built-in secret patterns.
  - Nothing in `.vcsai/` ever holds a key.
- **Generated code and licences.** What a model writes into a project is the user's responsibility; the assistant does not add licence headers or claim authorship. The texts of VCSIDE's knowledge base are CC BY-SA 4.0, and passages of them that reach a prompt keep their source ids; the code of its recipes and examples, which the guided procedure writes into projects, is CC0, like the project templates.

## Internationalisation

- All interface strings are English source strings through the existing `T()` and `F()`; the Spanish translations go in `data/i18n/es.json` and `tools/i18n_check.py` lists what is missing, as for every other panel.
- **The system prompt and tool descriptions stay in English** (models follow instructions best in English) and tell the model to answer in the user's language. VCSIDE passes the interface language as a hint. They are plain files in `data/assistant/`, so they are not translated and not hidden.
- The knowledge base is English-only today; `kb_lookup` returns English, and the model translates in its answer.

## Testing

No test needs a model or a network:
- a **mock provider**, a tiny loopback HTTP server inside the tests that replays scripted SSE streams for both dialects, including tool calls split across chunks, errors mid-stream and cancellation;
- the SSE parser fed one byte at a time;
- the path sandbox (`..`, symlinks, absolute paths, case folding, Windows names);
- `edit_file`: no match, several matches, overlapping edits, CRLF files, a `.vcsgfx` the loader rejects;
- the agent loop's limits and repeat detection;
- that no key ever appears in a log or in the inspector's output.

A manual evaluation set (a handful of tasks such as *fix this DASM error*, *make the sprite follow the joystick*, *explain what RESP0 does at cycle 23*) is run by hand against candidate models in phase 6 to write the "what to expect" table from measurements, not from this document. It is not run in CI: the project has no GitHub Actions.

## Phases

> **Status (2026-11-10):** phases 1 and 2 are implemented in `src/assistant/` (chat panel, first-start question, settings, detection of local servers, knowledge-base grounding, request inspector, *Apply…*, chats in `.vcsai/chats` with archive and delete). One difference from the text above: the HTTP client is VCSIDE's own small socket client (plain `http://` to a local server, about 300 lines), so no HTTP library was added; `https://` and the per-system TLS backends are phase 5. Phases 3 and 4 were added afterwards (see [The agent loop](#the-agent-loop-phases-3-and-4-2026-11-10)).

1. **Spike and plumbing.** `HttpClient` with the loopback path, SSE parser, `OpenAiProvider`, mock-server tests, the first-start dialog and *Settings → Assistant*, endpoint detection for llama-server, Ollama and LM Studio on their default ports (a connection to loopback only when the feature is on and the user presses *Detect*). Checked against a real local model.
2. **Plain chat with the knowledge base.** The panel, attached context, **automatic grounding**, the request inspector, code blocks with *Apply…* and the diff card, undo, `.vcsai/chats` with delete and archive. Already useful with any model.
3. **Read tools and the loop.** `project_info`, `list_files`, `read_file`, `search`, `symbols`, `kb_lookup`, `kb_search`, `build_errors`, `space_report`; the capability probe and the three levels; trimming.
4. **Edit and run tools.** `edit_file` with *once / this session* approvals, the privileged-file rule, `build`, `run_emulator`, per-turn limits, `.vcsai/STATE.md`.
5. **Remote.** The macOS, Windows and Linux TLS backends, `AnthropicProvider`, the secret stores, the first-use dialog and the `remote` badge, optional budget.
6. **Evaluation and the graphics and music files.** The manual evaluation set, with and without grounding; `gfx_describe` and `music_describe`; the written model guidance replacing the catalogue's guesses.
7. **Extra code completion and *Explain errors*.** A fill-in-the-middle request on a pause, ghost text in the editor, local by default; the error explainer is plain chat with the error and its grounding already attached.

The release number is not set; this looks like a 0.3.0 feature once phases 1–5 are done.

## Decisions (2026-11-10)

1. **Local models first.** No remote vendor is preferred; the two dialects stay.
2. **TLS: each system's own** (NSURLSession, WinHTTP, the system OpenSSL on Linux), no TLS library shipped.
3. **Secrets: the safest option by default.** OS secret stores; no silent plain-file fallback; environment variable or session-only where there is no keyring; a 0600 file only when the user chooses it.
4. **Approvals like a coding agent's:** allow once, or allow for this session. Build-affecting files are never covered by a session grant.
5. **Conversations are saved per project, with Delete and Archive**, in `.vcsai/chats/`.
6. **A project state file and everything else in `.vcsai/`** (`STATE.md`, chats, ignore list).
7. **MCP: not now.** It adds nothing yet; the tool layer stays protocol-neutral so it can be added.
8. **A catalogue of local models** instead of naming one; to be replaced by measurements.
9. **Asked at first start, and optional by feature:** chat, agent, extra completion, explain errors; none by default.
10. **The knowledge base is built in** to every mode, not only the agent.
11. **Extra code completion stays in this proposal** (phase 7). **`VCSIDE_ASSISTANT=OFF` stays** as a build option.
12. **First release = phases 1–2** (chat with the knowledge base and *Apply…*); the tool loop follows in the next release.
13. **`.vcsai/STATE.md`** is in English and meant to be committed; **`.vcsai/chats/` never goes to git** (VCSIDE writes the `.gitignore` entry and keeps it).

## Open questions for the user

None blocking. The final defaults of the catalogue are fixed by phase 6 (see [How the catalogue is chosen](#how-the-catalogue-is-chosen)).

## Credits

Each idea or technique, with whoever devised or spread it. The assistant's help and About window will credit the same. "To verify" means the entry comes from general knowledge and must be checked in a primary source and recorded in `docs/sources.md` before it is relied on.

| Idea or component | Credit | Status |
|---|---|---|
| Local inference with GGUF models, an OpenAI-compatible server, grammar-constrained output | Georgi Gerganov and the llama.cpp contributors, https://github.com/ggml-org/llama.cpp (MIT) | Licence checked 2026-11-10 (the MIT text ships with the source). The helper is built from it and run as a separate program. Still to verify: tool-call template support |
| The default catalogue's models: Qwen3 4B, 8B and 14B (GGUF) | Alibaba Cloud, Qwen team, https://huggingface.co/Qwen (Apache-2.0 according to each model card, read 2026-11-10) | Downloaded by the user only; the licence is shown before the download |
| Local model runner and server | Ollama, https://github.com/ollama/ollama (MIT) | To verify |
| Local model app with an OpenAI-compatible server | LM Studio, https://lmstudio.ai (proprietary, free to use) | To verify: terms, default port |
| The chat-completions request and streaming shape, and function calling | OpenAI, https://platform.openai.com/docs/api-reference | To verify |
| The Messages API, tool use blocks and streaming events | Anthropic, https://docs.anthropic.com | To verify |
| Model Context Protocol | Anthropic (2024), https://modelcontextprotocol.io | To verify: current governance and transports |
| The reason-act-observe loop that tool-using agents follow | Shunyu Yao and co-authors, "ReAct: Synergizing Reasoning and Acting in Language Models" (2022), https://arxiv.org/abs/2210.03629 | To verify |
| Search-and-replace edit blocks as the edit format for models | Paul Gauthier and the Aider contributors, https://github.com/Aider-AI/aider (Apache-2.0). Only the idea; no code or prompts. | To verify |
| Plain-HTTP server for tests (optional) | Yuji Hirose, cpp-httplib, https://github.com/yhirose/cpp-httplib (MIT) | To verify |
| Edit format degrading gracefully on small models (reported in a 2026 roundup, to be confirmed by our own evaluation) | Paul Gauthier and the Aider contributors, as above | To verify |
| System HTTP and TLS | Apple NSURLSession, Microsoft WinHTTP, OpenSSL (the OpenSSL Project, Apache-2.0 from 3.0) | To verify: OpenSSL licence and the run-time loading approach |
| Secret stores | macOS Keychain, Windows Credential Manager, freedesktop.org Secret Service via libsecret (LGPL-2.1-or-later) | To verify: libsecret licence, loaded at run time only |
| Model families in the catalogue | Alibaba Qwen, Google Gemma, Meta Llama, Mistral AI, Microsoft Phi, IBM Granite, OpenAI gpt-oss, DeepSeek, BigCode StarCoder2 | To verify: each licence and size before it is listed |
| Server-sent events | WHATWG HTML Standard, "Server-sent events" | To verify |
| Direct use of the knowledge base as the model's ground truth | VCSIDE's own `data/kb` and its sources, see `docs/sources.md` | — |

## The bundled helper (decided 2026-11-10, implemented)

The first version asked the user to run a model server. That was too much to ask, so VCSIDE now ships its own.

- **What it is.** `llama-server` from llama.cpp (MIT, Georgi Gerganov and contributors), built from source by `cmake/llm_helper.cmake` in its own CMake run, so its options never touch the rest of the build, and copied next to the IDE (`Contents/Resources/llm` in the macOS bundle, `llm/` elsewhere). `-DVCSIDE_LLM_HELPER=OFF` leaves it out. The tag is pinned (`VCSIDE_LLAMA_TAG`).
- **Lifecycle.** `assistant/engine.*` picks a free loopback port, starts the helper with one chat slot and no web page, waits for `/health`, and stops it when the panel closes or VCSIDE exits. The panel then talks to it with the same OpenAI-style client as for any other server. Chats ask the model not to "think" first (`enable_thinking: false`) so answers start quickly; the phase 6 evaluation will revisit it.
- **GPU.** macOS: Metal, built in. Windows and Linux: one install with each backend as a library loaded at run time (`GGML_BACKEND_DL`), the best CPU variant chosen at start (`GGML_CPU_ALL_VARIANTS`) and Vulkan when the SDK was found at build time, which covers NVIDIA, AMD and Intel GPUs. CUDA and HIP are left out of the first version: they need each vendor's toolkit and Vulkan is close for models of this size. Only macOS has been built and run so far; the Windows and Linux paths are written but **not yet tested**.
- **Models.** `assistant/models.*`: the catalogue, the models folder (inside the settings folder), and the download. It uses the system `curl` (https only, resumable), then checks the SHA-256 (`assistant/sha256.*`) and deletes a file that does not match. Entries without a pinned hash, without https or with a path in the file name are ignored. The first catalogue is the Qwen3 4B, 8B and 14B files (Apache-2.0) from the publisher's Hugging Face repository; sizes and hashes were read from its file listing on 2026-11-10. The model that fits the machine's memory (needing at most 60% of it) is preselected.
- **A helper left behind.** If VCSIDE ends without stopping the helper (a crash, a forced quit), the helper would keep the model in memory. Each running helper is recorded in `llm-helpers/` in the settings folder (a file named after its process id, holding VCSIDE's); on macOS and Linux a small `sh` watchdog started with it ends it within two seconds of VCSIDE being gone, and at every start VCSIDE ends the recorded helpers whose VCSIDE no longer runs. Both check that the process really is `llama-server` first, since a process id can be reused. Windows relies on the start-up clean-up only.
- **Known limits.** There is no download resume across a changed file on the server, and no mirror.

## Measuring the knowledge base (2026-11-10)

`tools/assistant_eval` asks 32 questions of a model twice, without and with the knowledge-base entries the assistant adds, and checks each answer for its key facts (regular expressions; see its README). 18 questions name a register, instruction or format; 14 only describe what the user wants ("how do I make a tone?").

Qwen3 4B (Q4_K_M, temperature 0, no thinking), same prompt as the panel:

| | No knowledge base | Names only (before) | With topic search (now) |
|---|---|---|---|
| Questions that name something (18) | 5 | 18 | 18 |
| Questions that describe a goal (14) | 2 | 1 | 11 |
| All (32) | 7 | 17 | 29 |

What it showed:

- **Without help the 4B model is wrong about the 2600** (it explained WSYNC as "Wave Sync" for audio, and named a register that does not exist), and it cited an entry it had not been given. The prompt now says to cite only the ids it was given.
- **Matching names was not enough.** 14 of 32 questions named nothing, so nothing was added. A small keyword ranking over the registers, formats, TV standards, batari Basic words and the knowledge base's own notes (the idea of BM25, Robertson and Spärck Jones; plus a short list of the manuals' words for what people say: sprite = player, tone = audio) fixed most of them.
- **Remaining misses:** touching the playfield (collision registers not found), "my game is bigger than 4 KB" (no cartridge format found), and one positioning question. These stay in the set as the to-do list.

Read these numbers with care: one model, one run; the questions were written by the author of the knowledge base; the word list was extended after the first run, so part of the improvement is tuning to this set. A held-out set from real users is the next measurement. Some topic hits are noise (a related note that does not answer the question); the minimum score keeps most of them out but not all.

### Default provider and the recommended model (2026-11-10)

- **The built-in model is the default.** It is always the first provider and the active one for a new install and for settings saved before it existed. Other servers (Ollama, LM Studio, remote APIs) are added by the user and chosen explicitly.
- **The model is preselected from what the computer offers.** The first time the panel opens with no model chosen, VCSIDE reads the memory and CPU count at once and asks the helper for its devices (`llama-server --list-devices`, so the answer is what the helper will really use: Metal, Vulkan, CUDA...). Then `recommend()` picks:
  1. if a GPU has room, the largest catalogue model whose `memory_gb` fits in that GPU's free memory (on Apple Silicon this is the unified memory the system lets the GPU use, about 75% of the RAM);
  2. otherwise the largest that fits in 60% of the RAM and needs at most 8 GB, because larger models are too slow on a CPU;
  3. if none fits, the smallest is preselected and the panel warns that it may be slow.
  The choice is saved, shown as "recommended" in the model list and explained in the download card ("It fits in the 11.8 GB free on the GPU Apple M1 Pro"); the user can pick any other model. The thresholds are a first guess, to be replaced by measurements in the phase 6 evaluation.
- **Since 2026-11-16 the recommended model is Qwen3 4B, whatever the machine.** The built-in models only answer (Ask mode: a small model never gets the agent), and for answering with the knowledge base and the project the 4B did well in use, in half the memory of the 8B. The catalogue marks it (`"recommended": true`) and `recommend()` offers that one, on the GPU if it fits there, otherwise on the CPU within 60% of the RAM; the 8B and 14B stay in the list. Its known weak spot is the translation of answers: it sometimes loses a code marker, and then the answer is shown in English.
- **Since 2026-12-05 the recommended model follows the computer's memory.** Each catalogue entry may say from how many GB of RAM
  it is the one recommended (`recommended_from_gb`): Qwen3 4B from 0, Qwen3.5 9B from 16, Qwen3.8 27B from 32. `recommend()` tries
  those the computer reaches, the highest threshold first, and takes the first that fits (on the GPU if it fits in its free memory,
  otherwise on the CPU within 60% of the RAM), so a model that does not fit gives way to the next one down. The reasons, from the
  change benchmark (the guided procedure on the 21 development tasks, two passes, Apple M1 Pro with 16 GB): the 9B got 21 of 42
  right against the 4B's 7, at about three times the time (34 against 12 seconds a task); on the 46 Ask questions it does as well as
  the 4B (45 of 46 each, with the knowledge base, measured again on 2026-12-05). The 27B got 31 of 42 through a remote service with
  thinking on (34 of 42, and 11 of 22 held out, in the full benchmark of 2026-12-05: see the last section); it was not measured
  on a local machine (this one has 16 GB) nor with thinking off, as the built-in model runs.
- **The models above the 27B are offered and not recommended (2026-12-05)**, until they are measured: Qwen3.6 35B-A3B (4 bits,
  about 26 GB in use: 48 GB machines) and Qwen3 Coder Next (80B with about 3B active, 4 bits, 48.5 GB, about 51 GB in use: 128 GB
  machines, or Macs with 96 GB). Both are mixtures of experts: once loaded they write about as fast as a model of their active size.
  They were chosen on Hugging Face: Apache-2.0, not gated, one file each (the catalogue takes one file per model, which left out
  Qwen3.5 122B-A10B at 4 bits, three files, and gpt-oss-120b, two), and an architecture the bundled llama.cpp (b12200) reads. See
  "Larger models in the catalogue" below. A known risk: llama.cpp issue #30118, where models of the Qwen3.5 family sometimes write a
  tool call into the text. A 27B at 20 GB is not recommended on a 32 GB computer without a GPU (it is over 60% of the RAM, and a dense
  27B on the CPU alone is slow): there the 9B is.
- **The context's cache is in 8 bits** (`-fa on -ctk q8_0 -ctv q8_0`). With the default 16 bits, the cache of a 4B or 8B Qwen3 with 16K tokens is about 2.3 GB, as much as the 4B model itself; in 8 bits it is about half, with hardly any loss in the answers.
- **Qwen3 1.7B was tried as an even smaller default and left out (2026-11-16).** Same 46 questions (`run.py`, with the knowledge base, 8-bit cache), then each grounded answer translated to Spanish with the panel's masked prompt: the 1.7B (Q8_0, the only file Qwen publishes, 1.8 GB) passed 41/46 and kept every code marker in 37/46 translations; the 4B (Q4_K_M) passed 42/46 and 45/46. The regular expressions flatter the 1.7B: read side by side, its answers are vaguer, it missed the 76 cycles per line that the entry states, and its code to wait for the end of a line was wrong (`lda WSYNC` in a loop). One Spanish answer in five would come out in English, to save under 1 GB.

## Tutor mode (idea for later)

Asked for by the user on 2026-11-10; nothing is designed or built yet. A mode of the assistant that guides someone who wants to make a game, instead of only answering questions:

- **Starts from the goal.** "I want to make a game like X" or "a shooter with a scrolling playfield": it breaks the goal into steps (screen and frame, a sprite that moves, input, collisions, sound, score, levels) and proposes the next one.
- **Adapts to the level.** A few questions at the start and what the user does along the way (the code in the project, the errors, what they ask) tell it whether to explain what a scanline is or to go straight to a kernel. The level is remembered in `.vcsai/` with the project, and the user can correct it.
- **Recommends readings.** For each step it points to the knowledge-base entries, the Docs panel pages and, where the licence allows linking, external material that fits what the user wants to achieve now, with a one-line reason. It links and cites; it does not copy other people's text.
- **Works with the project.** The example projects can be the stepping stones (each new feature of VCSIDE already goes into them), and the tutor can suggest the next small change in the user's own code, shown as a proposed edit like any other.
- **Needs first:** the how-to entries of the knowledge base (started, see below), the agent's read and edit tools (phases 3 and 4), a record of progress per project, and a list of readings with sources and licences checked.
- **To decide later:** whether it is a separate panel or a mode of the chat, how the level is kept (a few labels, not a score), and which readings are listed. Credit every technique and every reading to its author.

## How-to entries and a Spanish search (2026-11-10)

The measurement above showed that most misses were questions that describe a goal. Two changes:

- **`data/kb/techniques.json`**: 19 how-to entries (position an object horizontally, frame structure, fix a rolling picture, read the controls, detect collisions, make sound, set colours, playfield patterns, wait a precise time, bankswitching, the 48-pixel sprite, and the everyday ones: act on the fire button once per press, jump with gravity, move with the joystick, a sprite at a vertical position, random numbers, the console switches, the clean start, paddles). The same entries are the Recipes branch of the Documentation panel, so what the model is given is also what the user can read. Each is a short recipe in our own words built from the register, format and TV entries already in the knowledge base and cited to the same sources; `verified: false` marks the two that include a routine that was not run (positioning, 48-pixel). They are found by topic search like the notes, with a small weight in their favour. The register entries carry an optional bit table (`fields`) and a `see_also` list; the Documentation panel draws the cards as Markdown (headings, tables, fenced code) with a See also section.
- **Spanish questions.** The topic search folds accents and has a short list of Spanish words for the same ideas ("posicionar", "disparo", "tono"...). The question that showed the problem was written in Spanish and found almost nothing.

Qwen3 4B, 46 questions (18 naming something, 14 describing a goal in English, 14 in Spanish):

| | No knowledge base | With name matching | With topic search | With how-to entries and Spanish |
|---|---|---|---|---|
| Spanish, goal (14) | 2 | not measured | 10 | 14 |
| English, goal (14) | 2 | 1 | 11 | 14 |
| Naming something (18) | 5 | 18 | 18 | 18 |
| All | 9 | - | 39 | 46 |

All 46 pass now, **but** these are the same questions the words and entries were tuned against, so the number is optimistic: it shows the mechanism works, not that every question will. The next measurement needs questions the author did not see. Noise remains: related entries sometimes ride along (a how-to about rolling pictures on a question about NTSC lines).

## The agent loop (phases 3 and 4, 2026-11-10)

Implemented in `src/assistant/tools.*` (the tools and the sandbox, no UI, all tested without a model) and in the panel (the loop and the approval cards).

- **How a call is made.** *Prompted tools* only, for now: the system prompt describes the tools (about 700 tokens, inside the 1,000 budget) and asks for one fenced block ```` ```tool {"tool": ..., "args": {...}} ``` ````. The parser also accepts `<tool_call>` elements (what Qwen models were trained to write) and a bare JSON object at the start of the answer, and ignores a call to a tool that does not exist. Native OpenAI `tools` calls and the capability probe of the design are **not** built: the prompted form works with every model and runtime, including the built-in helper, which does not need `--jinja` for it.
- **The loop.** An answer with a call is stored as a message of kind `call`, the tool runs (or waits for a click), its result is stored as kind `result` and sent back as the next turn, and the model answers again, until it gives an answer without a call. The first turn's attachments and reference entries stay in every request of the loop. Limits: 12 calls per user message, and the same call three times stops it.
- **Tools.** `project_info`, `list_files`, `read_file` (numbered lines, 200 per call), `search`, `symbols`, `kb_lookup`, `kb_search`, `build_errors`, `space_report` (read); `edit_file` (propose); `build`, `run_emulator` (run). *Settings → Assistant → Agent* has a profile: read only, read and propose edits, or all.
- **Sandbox.** Every path goes through `resolveInProject`: no absolute paths, no `..`, no link that leaves the folder, nothing in `.git` or `.vcsai`, and files that commonly hold secrets (`.env*`, `*.pem`, `*.key`, `id_*`...) are refused whatever the model asks. Binary files cannot be read or edited, and `build/` cannot be written.
- **Edits.** `edit_file` takes search-and-replace pairs that must each match exactly once (the error says how many times, or where the first line was found), or `content` for a new file. Nothing is written: the panel shows the changed lines with *Apply*, *Apply and allow edits to this file this session* and *Reject*. An accepted edit goes into the editor's buffer (one undo step) or, for a file that is not open, to disk. *Undo everything this conversation changed* restores every file the assistant touched and removes the ones it created. Per-hunk acceptance is not built: the unit is the file.
- **Privileged files.** An edit to a Makefile, `.vcsproj`, shell or Python script cannot be covered by a session grant, and after one the `build` tool asks again even if builds were allowed for the session.
- **Run tools.** `build` and `run_emulator` ask each time (*Allow once* / *Allow for this session*); `build` waits for the build to end and returns its errors.
- **What is not built.** `.vcsai/STATE.md`, the per-turn byte caps beyond the fixed ones, the optional token budget, MCP.

**First measurement (Qwen3, prompted tools, temperature 0, `tools/assistant_eval/agent_run.py`, five small tasks).** The loop, the sandbox and the edit path work with a real model: it reads files, proposes an edit that is applied as a click would, and refuses `.env` (the tool says why and the model relays it). Qwen3 4B passes 3 of 5 and Qwen3 8B 3 of 5, with different misses: the 4B counted `WSYNC` lines wrongly and gave up after guessing a symbol name; the 8B sometimes explains how to do a change instead of calling the tools (the prompt now tells it not to, not re-measured) and guessed a symbol name too. Five tasks and one run each say only that the mechanism works; they do not rank the models. Small models copy the examples in the tool list, so the prompt uses placeholders such as `<file>`.

## Explain errors (phase 7, first half, 2026-11-10)

An option of its own in the first-start question and in the settings. When on, the assistant window shows *Explain the errors* whenever the last build has errors, and each row of *Problems* has *Explain this error* in its right-click menu (it opens the assistant). Both send plain chat with the error attached; the knowledge-base grounding of the error text is already part of every request. Nothing new is needed from the model, so it works with any provider. Extra code completion (the other half of phase 7) is not built.

## Graphics and music files (phase 6, 2026-11-10)

- **`gfx_describe`** reads a `.vcsgfx` with the editor's own loader and answers the way the sprite editor shows it: each layer as rows of `#` and `.` with the row's TIA colour, each playfield as 40 columns, and the warnings `gfx::check` gives for the file's kernel profile. **`music_describe`** does the same for a `.vcsmusic`: target, speed, instruments, order, and the notes of one pattern as a tracker grid (`C-4 0 .` = note, instrument, effect). Both are read tools; small models need them because a table of `$3C` bytes in JSON says little.
- **Edits are validated.** An `edit_file` on a `.vcsgfx` or `.vcsmusic` is parsed with the real loader before the user sees it; a file the editor could not open is returned to the model as an error ("would not load in the editor: ..."), never offered as a diff.
- **Evaluation.** `agent_run.py` has two tasks for them (frames of a sprite, instruments of a song). The model guidance that was to replace the catalogue's guesses is **not** written: five to seven tasks and two models are not enough to rank anything, and the knowledge-base measurement above was run on one model. What the runs do show is stated where they are reported; the catalogue stays marked provisional.

First run with the two new tasks (Qwen3 4B): 4 of 7. `gfx_describe` worked (the model answered "4 frames" from it). The song task failed because the model wrote its call as `` ```tool music_describe {...}``` `` (name in front of the arguments, on one line), a shape the parser did not know; it does now, with tests, but the task was not run again.

## Remote models (phase 5, 2026-11-10; macOS only so far)

- **HTTPS through the system's TLS.** `assistant/http.h` has a hook for an HTTPS backend that a platform file registers at start; without one an `https://` address is refused with a clear message and never tried in the clear. On macOS `src/platform/apple_backends.mm` registers an `NSURLSession` backend (an ephemeral session: no cookies or cache on disk; streaming through the delegate; cancellable; the system's certificate store and proxy settings). Tried by hand against a real server: `https://example.com` answers 200, and `https://expired.badssl.com` is refused with the system's certificate error. **Windows (WinHTTP) and Linux (OpenSSL loaded at run time) are not written**; there remote models are unavailable and the settings window says so through the error message.
- **Keys.** `assistant/secrets.*`: the macOS Keychain (service "VCSIDE assistant", one item per provider name; save, read, remove tried by hand). Where there is no system store the key is kept in memory for the session. The settings window shows only the last four characters; the key is sent in a header, never in the request inspector's body, and `redactKey` exists for any text that could carry it. An environment variable name is still accepted instead of a saved key. Linux Secret Service and the Windows Credential Manager are not written.
- **Anthropic dialect.** `anthropicRequestBody` (the system prompt as its own field, `max_tokens`, `stream`), `parseAnthropicStreamData` (`content_block_delta` with `text_delta`, `message_start` and `message_delta` usage, `message_stop`, `error`; `ping` and thinking deltas ignored) and the headers `x-api-key` and `anthropic-version: 2023-06-01`. The event names, header names and version were read in Anthropic's streaming documentation on 2026-11-10; the usage fields (input tokens in `message_start`, output tokens in `message_delta`) are from memory and **still to verify** against it. **Not tried against the real service** (no key was used); the tests cover the parsing with sample events.
- **Budget.** *Settings → Assistant → Token budget for remote models*: once the tokens the server reported in this session reach it, the panel stops sending to a remote provider and says why. 0 means no limit. Local and built-in models are never counted.
- **Already there from phase 2:** the *remote* badge, the confirmation before the first send to a server, and local meaning loopback.

## Local servers and models already on the machine (2026-11-10)

- **Port 9931.** llama.cpp's release notes for build b10240 announce that `llama-server`'s default port changes from 8080 to 9931 (https://newreleases.io/project/github/ggml-org/llama.cpp/release/b10240; other pages disagree on whether the change is already in effect, so both ports are tried). *Detect local servers* tries 8080, 9931, Ollama's 11434 and LM Studio's 1234.
- **A model that is already downloaded.** The built-in provider's model list has *A model file I already have...*, which opens a file dialog for a `.gguf`; the helper then runs on that file (the provider's model is `file:<path>`). The context size is the one in the settings; the memory recommendation does not apply.

## How the chat sees the project (2026-11-10)

**What it did before.** A question went to the model with: the project's one-line description, the knowledge-base entries for the names it recognised, the selection, the build errors and, with no selection, the open file. Nothing about the rest of the project unless the agent was on and asked for it by reading files.

**How other tools do it** (read 2026-11-10, secondary sources; Cursor's own security post is the primary one for the first point):
- *Cursor* indexes the project in the background: a Merkle tree of file hashes finds what changed, the code is cut into chunks along its syntax tree (tree-sitter), each chunk becomes an embedding vector stored in a vector database with its path and line range, and a question is turned into a vector and matched against them. Source: https://cursor.com/blog/secure-codebase-indexing, with write-ups such as https://read.engineerscodex.com/p/how-cursor-indexes-codebases-fast.
- *Aider* does not use embeddings: it builds a "repo map", the files with their definitions found by tree-sitter, ranks them with a PageRank over who references whom, personalised by the names mentioned in the chat, and fits the result to a token budget. Source: Aider's documentation and `aider/repomap.py` (https://github.com/Aider-AI/aider; only the idea is used, no code).

**What VCSIDE does** (`assistant/project_index.*`). Projects here are tens of files, and the models are small, so the machinery is smaller and needs no model:
- **Change detection:** a list of files with size and time; only a changed file is read again. (A Merkle tree pays off with tens of thousands of files, not with these.)
- **Chunks:** a file is cut at labels and functions (a name in column 0), at most about 50 lines each; the name of the chunk and of the file weigh more than the body.
- **Ranking:** BM25, a keyword ranking, over words split like identifiers (`playerX`, `kernel_loop`, `WSYNC`), with each whole identifier kept too. A question of several words must match at least two of them, or a chunk's name, so one common word is not enough; a question that matches nothing adds nothing. This was the first version; embeddings were added the same day (next section) because keywords alone found the right place for only a quarter of natural-language questions.
- **What goes to the model, for every question:** up to three matching chunks (with file and lines, the open file left out when it is attached whole) and a map of the files with the names they define (names the question mentions first, about 900 characters). The panel says "Sent with your question: ... the parts of the project that match" and *View the request* shows them.
- **For the agent:** a `find_code` tool returns the best matching parts of the whole project when it does not know which file to read.
- **Limits:** 400 files, 256 KB each and 3 MB in all; hidden folders, `build/`, binaries and files that may hold secrets are never indexed. The index lives in memory and is rebuilt when a project is opened; nothing is written to disk. With a remote model, the excerpts leave the machine like any attached text, and the confirmation dialog says so.
- **Not done:** indexing symbols of C by their syntax (chunks are cut by layout, which works for assembly and C written in the usual style), following who calls whom (the Aider ranking), embeddings, keeping the index between runs, and the open editor's unsaved text (the open file is attached from the editor, the index reads the disk).

**First measurement (Qwen3 4B, `agent_run.py`, now with the excerpts and the map put in front of each question as the panel does, and a task that asks which file reads the joystick in a three-file project).** With the index the model named the right file (`src/input.asm`) without calling any tool, and answered the sprite and song questions from the excerpts alone; it picked a nearby label instead of the one the check expected, so the task counts as failed. The run passed 5 of 8 tasks against 6 of 8 on the run before the index, with the other misses in tasks the index does not touch (counting lines, guessing a symbol): one run each of a small model, so the difference is noise, not a result. What it does show is that the mechanism works end to end; a held-out set of questions about real projects is still needed to say how much it helps.

## Search by meaning: embeddings (2026-11-10)

Asked for by the user, following Cursor's model. Each chunk of the project becomes a vector, a question becomes a vector, and the closest chunks are found by cosine similarity.

- **The model runs in the helper that is already built in.** A second copy of `llama-server` is started with `--embedding --pooling last` on its own loopback port when the option is on, the model is downloaded and the assistant is open, and stopped with it. No new runtime, no new dependency: the helper serves `POST /v1/embeddings`.
- **Which model.** Two candidates were downloaded and checked against the publisher's SHA-256 (both Apache-2.0, Hugging Face): `nomic-embed-text-v1.5` Q8_0 (146 MB, English) and `Qwen3-Embedding-0.6B` Q8_0 (639 MB, multilingual). On three assembly routines and five questions in English and Spanish, Qwen3 ranked the right routine first every time, with a clear margin; nomic was wrong on three of five and near chance in Spanish. On twenty questions about a real 2,000-line project (below) Qwen3 found the place in 13 and nomic in 12 but with more noise, so **Qwen3-Embedding-0.6B is the one in the catalogue** (`embedding_models` in `data/assistant/models.json`: file, size, hash, pooling, the instruction that goes in front of a question, and the similarity threshold). It is not the lightest possible, and it is the lightest of the two that works for code and for Spanish.
- **Vectors are cached by the hash of the chunk's text** (and the model), in the application's data folder (`index/<project>/<model>.vec`, since 2026-11-11; before, in `<project>/.vcsai/index/`), so only chunks that changed are embedded again; the first indexing of the 136 chunks of the test project took about 9 seconds on an M1 Pro. Embedding runs on a worker thread, eight chunks per request, with a progress line in the panel; until it finishes, questions use the keywords alone.
- **Both rankings are merged** with reciprocal rank fusion (k = 60), which needs no tuning of the two scales. A chunk can enter on meaning alone if its cosine similarity reaches the model's threshold (0.5); one-line chunks are never offered. Questions that match nothing in the project add nothing.
- **Consent and privacy.** *Settings → Assistant → Search the project by meaning* is off by default. Turning it on shows the model's name and size and a *Download* button; nothing is downloaded without the click, and the hash is checked. The text of the chunks goes only to the helper on this computer.

**Measurement** (`tools/assistant_eval/index_run.py` and `vcside_index`; twenty questions, ten in English and ten in Spanish, about a 2,000-line DASM project with six source files, each with the file and line range that answers it; a question counts as found if one of the top three chunks overlaps it; the questions are not in the repository because the project is not public):

| | found in the top 3 | best chunk right | nothing returned |
|---|---|---|---|
| keywords (BM25) | 5 / 20 | 4 / 20 | 8 / 20 |
| meaning (Qwen3-Embedding-0.6B) | 12 / 20 | 8 / 20 | 1 / 20 |
| both | 13 / 20 | 9 / 20 | 1 / 20 |

The keyword-only result is poor because questions are written in words the code never uses ("¿dónde se lee el mando?" against `SWCHA`). Misses are mostly near ones: the chunk next to the right one. A threshold of 0.5 leaves a little noise on greetings (two chunks for "hello"); 0.55 lost two correct answers. One project and twenty questions written by the author are a first measurement, not a result.

**Credits.** Qwen3-Embedding: Alibaba Cloud, Qwen team (https://huggingface.co/Qwen/Qwen3-Embedding-0.6B-GGUF, Apache-2.0). The way Cursor indexes (chunks, embeddings, a cache by content hash): see above. Reciprocal rank fusion: Gordon V. Cormack, Charles L. A. Clarke and Stefan Büttcher, "Reciprocal Rank Fusion outperforms Condorcet and individual rank learning methods", SIGIR 2009 (to verify).

## Saying what is going on (2026-11-10)

- **Before the first word** the answer area shows what the model is doing and for how long ("Reading your question, 1 file(s) and 3 part(s) of the project... 4 s", with moving dots) instead of "...". After a tool call it says it is reading the tool's result.
- **The knowledge-base entries** the answer was given are a footer after it, "From the knowledge base: LDA, STA, read-controls", with a tooltip that says what they are; not a line before the answer.
- **When something does not go whole** the "Sent with: ..." line of the question says how much and why: "ositopanda.asm: the first 181 of 1,148 lines - the model's window is 2K tokens". A long open file is cut in whole lines **around the cursor** (alternating below and above, so the cursor stays near the middle), not at its start; a selection, the errors and the files added with @ are cut from their start. A file the sandbox refuses, or one that found no room left, is named with the reason.

## Changes in the chat (2026-11-10)

The first *Apply...* put a code block at the cursor or over the selection without knowing where it belonged. It is gone. A change now says its place, is found in the real file and is shown as a diff before anything is written.

- **The format.** The system prompt asks for one block per file, named with the file's path (the paths the chips show), holding search-and-replace sections: a fence named ```` ```edit path/to/file ````, then `<<<<<<< SEARCH`, the lines as they are, `=======`, the lines as they should be, `>>>>>>> REPLACE`. The SEARCH text must be unique in the file; an empty one creates a new file. Search-and-replace blocks as the edit format for models: the idea Aider popularised (Paul Gauthier and the Aider contributors, https://github.com/Aider-AI/aider, Apache-2.0); the markers and the code here are VCSIDE's own.
- **A block without that form is an example.** It gets the copy icon and nothing else. One that was meant as a change but is cut off or names no file says why it cannot be applied.
- **Finding the place.** The block's sections go through the same `edit_file` tool the agent uses, against the file as the editor holds it (unsaved text included) or, if it is not open, as it is on disk. Exact text first; if it is not there, the same lines with other indentation or spaces at their ends (a model turns tabs into spaces), when there is exactly one such place. More than one place, or none, is not applied and says which: "occurs more than once (lines 3, 7)", "not found; its first line is at line 1136, but what follows differs". The answer is rechecked every second and a half, so a block that could not be placed starts working when the file changes. After an Apply, a block whose new text is already in the file says "Already in the file" and not "not found".
- **What the user sees.** The block shows its lines as a diff (removed in the error colour, added in the info colour of the theme), then "In main.asm, lines 1137 to 1137" and *Review and apply...* only when the place is certain. That opens the same card the agent uses: the real file's lines around the change, the diff and *Apply* or *Discard*. Nothing is written before the click, and a file that changed after the card was shown is never overwritten ("changed after the change was shown, so nothing was written"). An applied change goes into the editor's buffer as one undo step and into *Undo everything this conversation changed*.
- **Tests:** the parser (markers with other lengths, CRLF, several sections, no file, cut off), and the placement (exact, with other indentation, twice, not there, new file, outside the project, a secrets file, nothing written, the lines it touches).

## Round of fixes after a real use (2026-11-10)

A question about making a character jump when the fire button is pressed, asked with the file attached, gave a generic list of steps with an invented `PADDLE` register and the same reference entries as every other question. What changed:

- **The reference entries come from what the question asks.** The names found in a whole attached file (STA, LDA and VSYNC are in every file) were crowding out the question's own topics. Now the entries come from the question, the selection and the errors; for that question the first three are the how-to on reading the controls, INPT4 and INPT5.
- **Names the model made up are listed.** `assistant/validate.*` reads the code of the answer (fenced blocks and `inline code`) and lists the UPPERCASE names that are not a register, an instruction, a directive, a cartridge format or a TV standard of the knowledge base (batari Basic words only in a batari Basic project, where `paddle` is a word), not a name that occurs in the project's files, and not defined by the answer itself (`NAME = x`, `EQU`, `SET`, `DS`, a label). The answer is not changed: a line after it says "Not found in the reference or in your files: PADDLE, JUMP_COUNTER. The model may have made them up". The system prompt also says never to invent a register, label or constant, and to define any new one in the code.
- **What the user types is a bubble:** rounded, tinted with the accent colour and set off to the right; what was sent with it stays under it in small text.
- **Ask and Agent.** A selector under the Send button. *Ask* answers and proposes changes as blocks the user reviews; *Agent* gets the tools and is told to do the task itself, reading the files and changing them with `edit_file`, every change through the same card with the place and the diff. The choice is kept in the settings (it is the old *Agent* option, now one click away).
- **Registers and instructions in the text of an answer are links** to their entry in the Documentation panel, with their one-line summary on hover. In prose only UPPERCASE names count ("and" is not AND); in `inline code` any case. Never inside a code block or a diff.
- **The first pass.** For the first message of a chat the model is asked first, in a short call that returns JSON, for a title of at most five words in the user's language, the language, and the request in English. The title names the tab (the first words of the question stand until it arrives); the English text is added to what the knowledge base and the project index are searched with, since both are English. The message goes out when that comes back, a second or two later; if it fails, the question goes out as it was. Stop during that wait takes the question back into the box.
- **Working in English, both ways** (built after the first version of this round, at the user's request). See the next section.

## Working in English, both ways (2026-11-10)

The reference, the project index and most models work best in English, and the user may write in another language and may paste code. The assistant translates only the prose, in both directions, and never the code.

- **Masking** (`assistant/mask.*`). Before a text goes to be translated, the code and the names in it are replaced by markers `[[1]]`, `[[2]]`...: fenced blocks, `inline code`, runs of two or more lines of assembly pasted without a fence (told from prose by the 6502 mnemonics of the knowledge base), and in the prose that is left the names that must stay (UPPERCASE registers, names with `_` or an inner capital, paths and file names, hex numbers). After the translation each marker is replaced by what it stood for. A translation that lost, doubled or invented a marker is refused and the text is used as it was: the question goes as written, the answer is shown in English with a line that says so. Text that already contains `[[` is not masked.
- **The question.** In the first message of a chat, the model is asked for a title, the language and the English text in one short call (JSON); in later messages only for the language and the English text, and only if the question does not already look English (no accents and more English than Spanish, French, German or Italian function words). The model receives the English text; the history it sees keeps the English of every turn (`english` in each saved message), while the user sees what was written and, for answers, the translation.
- **The answer.** The model is told the user's messages were translated and to answer in English. When it finishes with a final answer (not a tool call) the prose goes back to the user's language, with the code and the names untouched; until then the English is shown with a "Translating the answer to Spanish... 4 s" line, and Stop keeps the English. An answer that is only code is not translated.
- **Measured with the user's model** (Qwen3 8B, Q4_K_M, this machine, no thinking): the four marker styles tried (`[[1]]`, `<c1/>`, `⟦1⟧`, `@@1@@`) all survived a Spanish-to-English question and an English-to-Spanish answer; `[[1]]` was kept. A short question took about 2 seconds to translate and a short answer about 4 (the time grows with the length: roughly what the model takes to write the answer once more). So the setting costs a few seconds before the answer starts and about as long as the answer again at the end.
- **Setting:** *Settings → Assistant → Work in English*, on by default; a question that already looks English is not translated.

## The window and the answer (2026-11-11)

A change was cut off in the middle ("the block is cut off before its last REPLACE marker") because the prompt took 6,500 of the 8,192 tokens of the window and the answer, a change with its diff, did not fit in what was left.

- **Room for the answer is kept first.** The context is no longer a fixed 16,000 characters: the window minus the reply reserve (30% of it, between 2,048 and 4,096 tokens), the system prompt, the reference entries, the excerpts and the map, the question and the history (at most a quarter of the window) is what the file, the selection, the errors and the added files may use. The estimates for code are raised by a quarter (code and hex take about 2.8 characters a token, not 3.5). With the same case the prompt went from 6,698 to 5,299 tokens and the answer, which now fits, from 1,042 to 2,035. The "Sent with" line says when the window is what cut a file.
- **A window that is too short is said.** If the server stops an answer because the window is full (`finish_reason: length`; `stop_reason: max_tokens` in the Anthropic dialect) the chat says so and what to do: ask it to go on, or raise the context size.
- **The built-in model's window goes to 16K on a computer with 16 GB or more**, once (`context_tuned` in the settings records it, so a value the user sets afterwards is kept).
- **A path a little off is fixed when it is certain.** The model writes `src/ositopanda.asm` for the `ositopanda.asm` it was shown; if the path names no file and exactly one file of the project has that name, that is the one (for `edit_file` and `read_file`). Two files with the name are not guessed.
- **The edit markers are not "invented names":** `SEARCH` and `REPLACE` no longer appear in the warning about names that exist nowhere.

## Known services and their models (2026-11-11)

- **Services VCSIDE knows** (`data/assistant/providers.json`, *Settings → Assistant → Add a service...*): Google Gemini, Anthropic, OpenAI, NVIDIA and OpenRouter. Choosing one adds a provider with its address, its protocol and a larger window (32K), and shows where to make the key (*Open* goes to the page). Gemini goes through Google's OpenAI-compatible address, `https://generativelanguage.googleapis.com/v1beta/openai`, with the key as the bearer token; that address and its `GET .../models` list are from Google's "OpenAI compatibility" page (https://ai.google.dev/gemini-api/docs/openai, read 2026-11-11). NVIDIA's hosted models (build.nvidia.com) go through `https://integrate.api.nvidia.com/v1`, OpenAI chat completions with the key as the bearer token, checked on its API reference and with `GET .../models` on 2026-12-01; some models have a free endpoint, limited in requests per minute (NVIDIA does not publish the figure; it shows it on the account's page), and its list also holds embedders, guard, safety, CLIP, PII, detector, translation and calibration models, which are left out of the model list. The addresses and key pages of Anthropic, OpenAI and OpenRouter are from general knowledge and **to verify**. Only https services are offered. Each service says where its key comes from, chosen first with two radio buttons: *Saved by VCSIDE* (the system's secret store, the Keychain on macOS, or the file only the user can read) or *From an environment variable* (its name, then whether it is set where VCSIDE runs; on macOS a note says that an app opened from the Finder or the Dock does not get the shell's variables). Only that way's fields are shown, and only that way is used: the variable is no longer a fallback for a missing saved key. Settings from before the choice use the variable when they name one.
- **The model is a list that the service itself gives** (`assistant/model_list.*`). Once a key is saved, VCSIDE asks the service for its models (`GET <address>/models`, on a worker thread), once per address and key; the model box in the settings and the one in the panel are the same combo, with a box to filter it (OpenRouter has hundreds) and, when the name typed is not in the list, *Use "name"*. Nothing is asked of a remote service without a key. The list is cleaned: Google's `models/` prefix is taken off and entries that are not for chatting (embeddings, speech, images, video, moderation) are left out. A refresh icon asks again. If the list cannot be had (the key is wrong, the address has none) the message says so and the name can still be typed.
- **Privacy** is the same as for any remote model: the first send to it asks for confirmation, the *remote* badge stays, and the optional token budget applies.
- **Tested** with a server that answers like the service (the bearer header, the cleaned list, a refused key, nothing asked without a key); **not tried against Google's real service**, which needs a key.

**The list of models did not load for Gemini (found 2026-11-11).** The request for the list had a 5-second limit. The first HTTPS request of a run to Google took about 4 seconds on this machine (the next ones 0.1 s), so the first one timed out and the list never came. Now a service on the internet has 15 seconds to connect and 30 to answer (a server on this computer keeps the short limits), a timeout or a lost connection is tried once more by itself, and the answers that are not a list say so. Two more things found on the way: the list was only collected while the chat panel itself was drawn, not when only the settings window was open, and the secret store was asked about a key on every frame (the Keychain can be slow or ask the user); it is now asked at most every few seconds, and at once after a key is saved or removed. The lists of the OpenAI shape (`data[].id`) and of Google's own (`models[].name`) are both read. Every explanatory text and long checkbox label in the settings window wraps to the same width.

**A busy service, and tool calls that failed without saying why (2026-11-11).** With Gemini in Agent mode the chat showed "Tool find_code failed" and "Tool read_file failed" with no reason, and then a raw `[{ "error": {...} }]` for an HTTP 503 ("This model is currently experiencing high demand"). What changed: a failed tool line now says why in the chat ("find_code needs a query..."); Google's list-shaped errors are read like any other (`HTTP 503: This model is currently experiencing high demand...`); a 429, 500, 502, 503 or 504 before the service has said anything is tried again twice, after 2 and 5 seconds, with "The service is busy (503). Trying again in 2 s..." in place of the waiting line; and the tools accept their argument under the other names models use (`q`, `text`, `search`, `file`, `register`...) or under none when the call has a single text. The reason the two failed calls failed is not known: it was not reproduced without the service and a key.

**NVIDIA's "overloaded" (2026-12-01).** NVIDIA's hosted models answer HTTP 529 (`{"message":"Service temporarily overloaded","type":"Overloaded"}`) when they are busy, as Anthropic's API does. It showed as an error at once; 529 is now one of the busy answers that are tried again after a pause.

**Fewer requests for a service limited in requests (2026-12-02).** NVIDIA's free models are limited in requests per minute, not in tokens, and the agent spent requests it did not need: the open file went as 2,400 characters around the cursor and the rest was read with `read_file` a piece at a time (each tool result was cut at 6,000 characters), and only the first tool call of an answer ran, so a model that asked for three files at once got one and had to ask again. Now:
- **Several calls per answer.** Every call of an answer runs, in order, before the model is asked again (`findToolCalls`, at most 8; the native calls of a streamed answer are all kept). A call that waits for the user (an edit to review, a build to allow) holds the ones after it until the user decides. The prompt for a large model says that calls that do not depend on each other go together; a small model keeps to one at a time. The results go back as one message (two messages of the same role in a row are joined, which also keeps the roles alternating for the services that want it).
- **Whole files for a service limited in requests.** `data/assistant/providers.json` says it with `"limit": "requests"` (NVIDIA). For such a service the open file goes whole when it fits the window, and tool results may be up to 120,000 characters (twice the window in tokens, at most) instead of 6,000. NVIDIA's services are created with a 128K window (its free models take that or more); one made before keeps the window it had, which can be raised in the settings.

## The agent's calls (2026-11-11)

A run in Agent mode went badly: `find_code` failed with "needs a query", `read_file` failed twice with "a path is needed", and a repeated call stopped everything. The cause was that a call written flat, `{"tool": "read_file", "path": "main.asm"}`, arrived with no arguments (only `args`, `arguments`, `parameters` and `input` were read). The agent was reworked around one table of what each tool takes.

- **Every shape of a call is read** (`callFromJson`): arguments under any of `args`, `arguments`, `parameters`, `input` or `params`, as an object or as a JSON string; flat, beside the name; and the native shape `{"type": "function", "function": {"name", "arguments"}}`. The name may be `tool`, `name`, `tool_name` or `function`.
- **Repair, then check** (`assistant/tool_schema.*`, used by `runTool`). Before a call is run: the tool's name is mapped from what was written ("ReadFile", "read-file", "functions.read_file", a letter off) when only one tool can be meant; each argument is found under its name or under the names models use for it (`file` for `path`, `q` for `query`); numbers written as text and text written as numbers are converted; `null` and keys that mean nothing are dropped; a required text that is missing is taken from the one other text in the call, if there is only one; the pairs of `edit_file` are read under other names (`old_text`/`new_text`) and as a single pair. What was repaired is said to the model in a note. What cannot be repaired is refused with every field named and how to fix it: `invalid arguments for read_file: missing "path" (string: ...). Received: {...}. Fix the arguments and call the tool again.`
- **Native tool calls.** In Agent mode the tool definitions go with the request, with a schema per tool (`tools` for the OpenAI shape, which is also Gemini's and llama.cpp's, and for Anthropic's), and the calls come back in the stream in pieces that are put together (`ToolCallAssembler`; the case where Google sends the whole call at once, with no index, is handled). A call made this way is turned into the same text block as before, so the chat shows and stores it the same. If a service refuses the definitions (400 or 422 that mentions tools or functions) the request is sent again without them, once, and from then on that service gets the text block. *Settings → Assistant → Use the model's own tool calls* turns it off. The system prompt for native calls is short: the schemas say the rest.
- **A search that does not match says what is near.** Exact text first; then the same text in plain characters (curly quotes, long dashes, no-break spaces, the ellipsis); then the same lines with other indentation or spaces at their ends; a file with Windows line ends gets new lines with Windows line ends. When none of that finds it, each line of the search votes for the place where it equals a line of the file, and the numbered lines there are returned ("The closest lines in the file are 5-8 ... copy the search text from them, exactly"); if the new text is already in the file, that is said.
- **A repeated call is not a stop.** The second identical call is not run: the model is told it already made it and shown what it gave. At the third, or at 12 calls in a message, the last turn has no tools and asks the model to say what it did, what is left and which files it changed.
- **Small models get a small kit.** A model that runs here, or whose name says 14 billion parameters or fewer, gets seven tools (read a file or a folder, search, find code, the reference, edit, build), a short prompt with a worked example and the rule that code written only in the chat is not saved, and a request that could be a question or a task is a task. Large models keep all the tools and a one-line rule. The mode ("Agent" or "Ask") is said in every request, so nothing that shortens the history can lose it.
- **Answers are sized to the window.** A read gives back at most 40% of the window in characters (12,000 at the most), lines longer than 240 characters are clipped, a search 20 lines on an 8K window, and every cut says what is left: `[showing lines 1-80 of 230; ask for the next lines with from=81]`.
- **Not built:** compaction of a long conversation into a summary when the window fills (the oldest turns are still dropped whole), and a permission layer for modes beyond the tools that are offered (in Ask there are no tools).

## Project notes: VCSIDE.md (2026-11-11)

- A file named `VCSIDE.md` at the top of the project is read for every question and put at the start of the first message, before the
  files, as "notes from the author of this project" (at most 4,000 characters; the file may be up to 8 KB). It is for what the code does not
  show and a model cannot guess: rules of the kernel (for example "HMOVE on every line"), which routine plays sound, where the input is read,
  what the build target is. The author writes it; VCSIDE never writes it.
- Why: in a real test a frontier model made the jump work in 5 tool calls and then broke a rule of the kernel it had read only in part. A rule
  written once in the project is cheaper and surer than the model finding it each time.
- The templates of new projects carry a short `VCSIDE.md` to fill in.

## Where chats live, and what opens again (2026-11-11)

- Chats are kept in the application's own data folder, `<data folder>/chats/<project name>-<hash of its path>/` (the folder that also holds
  `settings.json`: the platform's own place, `~/Library/Application Support/vcside/VCSIDE/` on macOS), not in the project: they hold code and tool
  results and should not travel with a project folder or reach git. Chats that an older version left in a project's `.vcsai/chats` are not brought across (beta). The project's search index is there too (`index/<project>/`): VCSIDE no longer creates a `.vcsai` folder in projects.
- Which chats were open, and which one was in front, is kept per project in `open.tabs` in that folder; opening the project shows them again, as it does the files.
- In Ask mode the assistant gives code as plain blocks and no diff; the chat's reference entries ("From the knowledge base: ...") are links to their cards.

## Tools for graphics and music (2026-11-20)

- **Why.** A model cannot use a mouse on a pixel grid or play notes on a keyboard, but it can write a sprite as rows of `X` and `.`, a
  playfield as rows of 20 or 40 characters and a melody as note names. Nine tools (`src/assistant/creative_tools.*`) let the agent make
  things in `.vcsgfx` and `.vcsmusic` files, which the editors then export to code as they always do.
- **The tools.** `gfx_set_sprite` (one frame of one TIA object: rows, a colour per row, size, offsets for a figure made of two objects),
  `gfx_set_playfield` (rows of 20 or 40 blocks, mirrored or repeated, colours, line height), `gfx_set_animation` (frames in order and their
  time), `gfx_code` (the tables the editor exports: DASM, batari Basic or C). `music_set_song` (speed, order, loop, export),
  `music_set_instrument` (volume and release envelopes, AUDC waveforms, pitch envelope, drums), `music_set_pattern` (one channel of a
  pattern as tokens: `C4 . E4 . off`), `music_set_effect` (a sound the game starts), `music_code` (the exported player and tables).
- **One thing per call, checked.** Each call reads the file as the editor holds it (unsaved changes included), changes one thing and
  answers with what a person would look at: the drawing in text, the pattern as a tracker shows it, plus what the checks say: what the
  project's kernel cannot show (`gfx::check`), rows whose two halves differ (the kernel pays for them), notes the TIA plays more than 30
  cents out of tune with their instrument. Mistakes a model makes are answered with the way out (a 12-pixel row for a player: "8 pixels
  wide; split it in two objects, P1 with dx 8").
- **Nothing is written without the user.** The tools are proposals like `edit_file`: the card shows the drawing or the pattern (not a
  diff of the JSON); *Apply* opens the file in its editor and replaces its content as one step that Undo takes back. Saving there writes
  the tables for the program, so the export is the editor's own.
- **Offered when asked for.** Nine more descriptions in every request cost tokens, so they are in the tool list only when the question is
  about graphics or sound or is asked with a `.vcsgfx` or `.vcsmusic` file in front (`wantsCreativeTools`), then for the rest of the chat;
  never for a small model, which works in Ask mode.
- **Not tried with a model yet.** The tools are tested as functions (a model's sloppy arguments included); how well a model draws with
  them is not measured.

## AI completion: evaluation (2026-11-20, not built)

What exists: the popup of the editor, from the knowledge base (instructions, registers, directives) and the project's symbols. It is exact
and costs nothing. What is evaluated here is *ghost text*: a suggestion of the rest of the line, or of a few lines, in grey, taken with Tab.

- **How it is done in general.** A small code model trained to *fill in the middle* gets the text before the cursor, the text after it and
  some extra pieces of other files; it answers with what goes between. The request is sent after a short pause in typing, cancelled if the
  user types on, limited in time and length, cached by what surrounds the cursor, and the answer is trimmed against the text that follows.
  A chat model (the built-in Qwen3) cannot do this: it has no fill-in-the-middle tokens. It needs a second, smaller model.
- **What is particular here: the knowledge base is the main source.** A 1-2B code model has seen little 6502 and less DASM for the 2600.
  It would be given, as the extra pieces: the reference entries of the registers and instructions named in the lines around the cursor
  (address, direction, bits), the recipe whose words match the nearest comment or label (its code is a pattern to continue), the
  definitions of the project's symbols used nearby, and `VCSIDE.md`. And its answer would be *checked before it is shown* with what the
  editor already knows: every mnemonic is a 6502 one (no 65C02), every operand is a register, a symbol of the project or a local label, a
  read-only register is not written, the fire button is not looked for in SWCHA. A suggestion that fails is not shown. No general editor
  can do that filter; it is what could make a small model useful in this niche.
- **Three steps, the first two without a model.**
  1. *A better popup* (cheap, certain): after `sta`/`stx`/`sty` only registers that can be written, after `lda`/`bit`/`cmp` the readable
     ones; after a register and `#`, its bit fields as constants; the cycles of the line beside the candidate.
  2. *Recipes as snippets*: a comment or label that matches a recipe ("; read the fire button") offers its code as ghost text, with the
     names to change marked. Exact, instant, and the same content the assistant uses.
  3. *Fill-in-the-middle with a small model*, behind the "extra completion" option that already exists and is off: a second helper process
     (as the search model has), one line by default (assembly is a language of lines) and several only after a comment or a label, the
     filter above, the popup taking precedence when it is open.
- **Cost of step 3.** A model of about 1.5B parameters: 1 to 1.6 GB on disk and in memory besides the chat model; with a licence that
  allows shipping it (to be checked model by model: sizes of the same family have different licences). On an Apple Silicon laptop the
  figures published for that size are around one second per suggestion with a warm cache; nothing is published for plain CPUs.
- **The risk, and how to decide.** Nobody has measured a model that small on 2600 assembly. Before building the interface: a test set made
  from the templates and examples (hide a line or a block, ask for it, count suggestions that are identical, that pass the filter, that
  assemble). If fewer than about a third of the shown suggestions are right, step 3 is not worth its gigabyte and steps 1 and 2 are the
  feature.
- **Recommendation.** Do 1 and 2; build the test set; decide 3 with numbers.

## Small local models in Agent mode: what can still be gained (evaluation, 2026-11-20)

Where it stands: eight runs of "the bear must jump when the button is pressed" with the built-in 8B model. The harness now catches its
typical mistakes, and it still did not produce a whole, correct change; a frontier model did it in five calls. Small models are therefore
kept to Ask mode. What follows is what could change that at little cost, in the order of expected gain per effort.

1. **Sampling (an hour).** The helper runs with its default temperature (0.8), which is for prose. Tool calls and code want 0.1-0.3. The
   runs varied a lot from one to the next; part of that is this.
2. **Constrained output (a day).** The helper can force an answer to follow a grammar or a JSON schema. Three kinds of failure seen in the
   runs cannot happen then: tabs and line ends inside JSON, the tool's name inside the arguments, `edit_file` called with the arguments
   of `read_file`. The same for edit blocks.
3. **Selection instead of invention (the main bet, a week).** Today the model is asked to find the place, quote it exactly, write the code,
   declare the variable and keep everything else: five things at once. A harness can lead it through small questions with closed answers:
   which recipe applies (one of a list), which routine it goes in (one of the project's), after which of these numbered lines (a number),
   then only the new lines. VCSIDE places them, declares the RAM byte among the variables, and runs the checks. The model chooses and
   fills in; it does not navigate. This is the difference between an agent and a guided procedure, and small models do the second well.
4. **The assembler as a judge (two days).** A proposed change can be assembled in a copy of the project before it is shown. DASM takes
   milliseconds; its first error goes back to the model with the line. It catches what the text checks cannot (a branch out of range, a
   label defined twice).
5. **Recipes with holes (with 3).** The recipes of the knowledge base become templates: the names to bind to the project (the variable, the
   routine to call) are marked, and the model only binds them. "Jump with gravity" would no longer be written from memory.
6. **Several tries, the checks pick (cheap to build, costs time).** Three answers at a low temperature, the first that passes the checks
   and assembles is shown. Tripling the time is acceptable only if 1-5 leave a pass rate worth multiplying.
7. **Another model of the same size (a day to measure).** A model trained for code may do better than a general one at equal size; a
   larger quantisation of the same model too. It is a download and a run of the test tasks, no code.
8. **Training a model for the 2600 (not cheap).** A fine-tune needs a corpus of verified examples that does not exist; the knowledge base
   could seed one. Not before 1-7 are exhausted.

A set of ten tasks with known answers (the jump, a sound on a pickup, a second player, a score digit...) run across models after each
step is what turns this from opinion into numbers; without it, each of these is a guess. **Recommendation:** 1 and 2 now, then the test
set, then 3 with 4 and 5, measuring whether the built-in model can leave Ask mode for the tasks the recipes cover.

## What was built from the two evaluations above (2026-11-20)

**Local models**
- *Temperature 0.1* for the built-in model and for local servers (`kLocalTemperature`); remote services keep their own.
- *Answers held to a schema.* A request can carry a JSON schema (`withResponseSchema`, `ChatRequest::setSchema`); llama.cpp's server
  turns it into a grammar, so the answer cannot be malformed. The schema is kept ordered end to end: the grammar asks for the keys in the
  schema's order, and a model must decide the variant before it fills its slots (with sorted keys it wrote RIGHT and could then not write LEFT).
- *The assembler as a judge* (`src/assemble_check.*`): a change that `edit_file` or the guided procedure proposes is built in a temporary
  copy of the project before the user sees it; what DASM says goes back to the model. Only projects DASM builds by itself. If the project
  did not assemble before the change either, the change is not blamed.

**The guided procedure** (`src/assistant/guided.*`; in the panel, the mode *Guided*, one of three since 2026-12-05: see [Ask, Guided and Agent](#ask-guided-and-agent-in-the-panels-menu-2026-12-05))
- For a change to the assembly file in front, VCSIDE asks three questions with closed answers: which recipes apply (one or two ids of the
  knowledge base), which routine of the file the code goes in (one of its labels), and then the change itself.
- *Recipes with holes.* A recipe may carry templates (`templates` in `data/kb/techniques.json`): its code with the branches and labels
  written and checked once, slots where something happens, and the RAM bytes it needs. Since 2026-12-04 nine recipes have them (14
  templates): the fire button (while held; once per press), the joystick (four directions; an X moved left and right inside the screen),
  the Reset and Select switches (while pressed; Select once per press), a jump with gravity (a height; or moving the Y the kernel draws
  from), a sound with no test of its own, a collision between any two objects, something every N frames (from the file's frame counter;
  or a countdown of its own), an object placed at the X of a variable, and a new random number. A general recipe can lend the templates
  of specific ones (`templates_from`: "read the controls" offers the fire button's, the joystick's and the switches').
- *Choices, not names.* A template can have closed choices (`params`): a list of values, or values that set several names at once (which
  two objects collide sets the register and the branch), or "a RAM variable of the file" (with a name to declare if the model gives a new
  one, or the user named one in the request: `PlayerX`, "called Seconds"). They are asked for in the schema of the third question as
  enums, so the model cannot write a register that does not exist. A
  line can be kept only when the file does not do it already (`{?CXCLR}`: the clear of the collision latches).
- *Actions, not assembly.* What goes in a slot is a list of actions that VCSIDE writes: `inc`, `dec`, `set`, `add`, `sub` (a RAM variable; a
  new name is declared where the file declares its own), `write` (a register), `call` (a routine, with A, X or Y loaded), `goto`, and two
  sounds: `sound` plays one of the project's own effects, called the way the project calls them (VCSIDE finds the routine and the effect
  names in the project's calls, `ld[axy] #NAME` then `jsr ROUTINE`, and in the files it includes), and `tone` a short beep on channel 0
  (high, middle, low or noise, for N frames; VCSIDE adds once the countdown that silences it). `random` puts a new pseudo-random number
  (0 to 1, 3, 7... 255) in a variable, with the recipe's shift register as straight code (`bcc *+4`), so a press or a collision can
  roll one; it is offered when the request or the recipes are about randomness. `set` on a register is taken as `write`, and `write`
  on a variable as `set`. The model chooses and names; it writes no control flow. With no template for the chosen recipes, it writes
  the lines itself, as before.
- *Two places.* When the place the model chose has no room for a branch (the assembler says "out of range"), the lines go to a routine of
  their own, placed after the last code before the next `ORG` or after a routine that ends in `rts`, and the place calls it; the answer
  says so. A jump drawn by the kernel is a template that moves the kernel's own Y variable, rather than a second change in the kernel.
- *What the model meant.* Small models often pick the plain variant (a sound with no test) while filling the slots of another (the press);
  the variant whose slots or choices were filled wins. A variant with a test of its own only gives way to another variant of the same
  recipe (while held, once per press): the recipe it names is what was meant, and a slot of another recipe goes to the empty slot the
  request names ("while Select is held": SELECT), or else the first.
- *Consultable.* A recipe's card in the *Documentation* panel shows its templates: the code with its holes and choices, what is left to
  the user and each template's sources (`techniqueMarkdown`). Where each technique comes from is in `docs/sources.md`.
- Then the checks of any proposed change and the assembler; what fails goes back, twice at most, at a higher temperature (at 0.1 the same
  answer came back). On the last try an action that cannot be written is left out and said. The result is a proposal the user reviews.
- A request that is not a change, or with no assembly file in front, is answered as in Ask mode.

**Measured** (`tools/assistant_eval/guided_run.py`, ten tasks on the two DASM templates and a real game; a task passes if the proposal
assembles and its lines have what the task needs). With the built-in Qwen3 4B, on an Apple M1 Pro:

| Step | Passed |
|---|---|
| free code in the third question | 0 of 10 |
| recipes with holes, the slots as assembly lines | 1 of 10 |
| the slots as actions | 4 of 10 |
| fixes to the procedure (slot names, a check that blamed the template) | 7 of 10 |
| ordered schema, every slot asked for | 16 of 20 (two runs), about 6 seconds a task |

The two tasks that still fail are the ones with no template for them ("every 64th frame") or where the model picks the wrong action. The
criteria are loose: they look for registers and instructions in the added lines, not for behaviour in an emulator. As a free agent the 8B
model passed none of these in the runs of 2026-11-11.

**Completion** (`src/completion_context.*`; steps 1 and 2 of the evaluation, no model)
- The popup knows where the word is: an operand is not offered instructions or directives; `sta`, `stx`, `sty` are not offered registers
  that can only be read, nor `lda`, `bit`, `cmp`... the ones that can only be written; a register shows its address and access.
- Recipes as snippets: when the first word of a line starts a recipe's word ("fire", "jump", "joystick"), the popup offers its templates;
  accepting one inserts the code, with free labels, the slots as comments to replace and the RAM it needs in a first comment.

**Fill-in-the-middle, measured** (`tools/assistant_eval/fim_run.py`, 2026-11-20). A 1.5B code model with fill-in-the-middle tokens
(8-bit quantisation, 1.6 GB), llama.cpp's `/infill`, 150 instruction lines hidden in the DASM templates, on an Apple M1 Pro:

| Cursor | Context | Identical to the hidden line | Pass the editor's filter | Right, of those that pass | Seconds each |
|---|---|---|---|---|---|
| start of the line | the file | 27% | 82% | 30% | 1.5 |
| start of the line | the file and the knowledge base | 27% | 82% | 29% | 1.4 |
| after the mnemonic | the file | 43% | 87% | 46% | 1.5 |
| after the mnemonic | the file and the knowledge base | 47% | 88% | 50% | 1.3 |

- A whole line is right three times in ten: at the line set as the bar (a third of what is shown), no better. After the mnemonic it is
  right half the time, but there the popup already offers the names that exist, with certainty and at once.
- The knowledge base as extra context adds little (four points after the mnemonic, nothing for whole lines): what decides the next line of a
  kernel is the program's own logic, not what a register is. And the filter lets most wrong suggestions through, because they are valid
  assembly that uses real names: it removes nonsense, not wrong guesses.
- **Decision:** not shipped. A gigabyte and a half and more than a second per suggestion for a line that is wrong seven times in ten is worse
  than no suggestion. The popup and the recipes as snippets are the completion. To look at again if a better small model appears: the test
  is one command.
- Limits of the measure: "identical" is strict (another line that would also work counts as wrong); one model, one machine; the requests
  alternated two contexts, which a real editor's cache would not (the time per suggestion would be lower).

**Not done**
- Trying other local models of the same size as the built-in one in the guided procedure (a download each). *Done on 2026-12-04 with the
  next generation of the same family: see the last section.*
- Guided changes in batari Basic or C. A general second change in another routine (the procedure asks for one place; the routine of its
  own and the jump that moves the kernel's Y cover the two cases measured). *Templates for sound, collisions and timers: done on
  2026-12-04.*

## Qwen3.5 4B and 9B in the catalogue (measured 2026-12-03 and 2026-12-04)

Two more models can be downloaded from the settings: **Qwen3.5 4B** (2.74 GB) and **Qwen3.5 9B** (5.68 GB), the generation after the
built-in family, Apache-2.0 like it. Qwen publishes no GGUF file for them, so the catalogue points at Unsloth's conversions of Qwen's
weights (Q4_K_M). Each address names a commit of the repository, not its `main` branch: the file behind it cannot change, and the
checksum is checked after the download as for the others. Nothing else changed: the helper (llama.cpp `b12200`) loads both, turns their
thinking off when asked (`enable_thinking`; these models think by default), holds an answer to a JSON schema and returns their tool calls.

**Measured** on an Apple M1 Pro with 16 GB, with the helper as VCSIDE starts it (16K tokens, 8-bit cache, thinking off, temperature 0.1):

| | Qwen3 4B | Qwen3.5 4B | Qwen3.5 9B |
|---|---|---|---|
| The 46 questions, without the knowledge base (`run.py`) | 13 | 14 | 15 |
| The 46 questions, with it | 42 | 43 | 44 |
| Guided procedure, ten tasks twice (`guided_run.py --runs 2`) | 16 of 20 | 13 of 20 | 18 of 20 |
| Seconds per guided task | 9 | 26 | 20 |
| Free agent, calls written as text, the same ten tasks twice | 2 of 20 | 7 of 20 | 10 of 20 |
| Free agent, the server's own tool calls | 3 of 20 | 8 of 20 | 13 of 20 |
| Seconds per free-agent task (own tool calls) | 39 | 50 | 81 |
| Tokens per second while answering | 28-31 | 26 | 17-19 |

The free agent is what the panel's *Agent* mode would do with a small model if it were let: the small set of tools, one call at a time,
one search/replace block as the change, the reminder when no change was made, two more tries for a block that cannot be placed, DASM as
the judge. It was run with a script that copies that loop by hand, kept with the research notes and not in this repository (a copy of
the panel's loop would drift from it). The tasks and the pass check are those of `guided_tasks.json`.

What it showed:

- **The 4B as a free agent fails at building the change, not at calling tools or knowing the machine.** None of the 60 calls of Qwen3 4B
  was malformed, and in nine tasks of ten the register the task needs was in what it had been given. Of its 35 failures, 17 are half a
  change (the variable without the code, the sound without reading the button), 11 are the right idea that could not be placed or did not
  assemble (a jump to a label that does not exist, a variable never declared, a search text that is not in the file), 6 use another
  register and one has no change at all. Thinking did not help: with a budget of 1024 tokens it passed 2 of 10, at over two minutes a task,
  and made no call.
- **Qwen3.5 4B is a better free agent and a worse guided one.** It passes three times as many tasks on its own, which is still under half.
  In the guided procedure it loses three tasks and takes longer: it copies keys of the answer's schema into the lines of code, runs on
  until the answer is no longer the object asked for (three tries, a minute and a half), names a new variable like a register. Half its
  guided tasks take under 14 seconds; the rest are those retries.
- **Qwen3.5 9B is the best of the three in everything, at twice the time and the memory.** 18 of 20 guided, nine in each run: it also
  does the task no recipe covers ("every 64th frame"), writing the lines itself, and only misses the sound in the real game, where it
  does not use the game's own sound routine. As a free agent it passes about half; none of its 57 calls was malformed. What still fails
  is the same half-made change, less often: the colour that changes with the button, in the template game, never passed, and the three
  tasks in the real game passed twice in twelve tries. One free-agent task took eight minutes.

**Decisions**, by rules written down before the runs:

- **Qwen3 4B stays the recommended model.** The rule asked the newer 4B not to lose guided tasks or take more than half as long again.
- **The built-in models stay in Ask and Guided; none gets the free agent.** The rule asked for 14 of 20 as a free agent, and no fewer
  than the guided procedure gives with the same model: the 9B reached 13, against 18 guided in a quarter of the time. It is the first
  model measured here to pass more than half on its own, so the question is open again for the next generation, or after the agent loop
  takes work off the model the way the guided procedure does (numbered lines in place of quoted text, declaring the new variables).
- **Both models are offered, with what was measured in their notes.** The 9B is the one to choose on a 16 GB machine for guided changes.

Limits of the measure: ten tasks, two runs, one machine; a pass is the proposal assembling and its lines containing what the task needs,
not behaviour in an emulator. With ten tasks a difference of one or two is noise (two runs of the same model gave 1 and 2 of 10). The
guided procedure and its templates were tuned with Qwen3 4B, so part of what the newer 4B loses may be that. Qwen3 8B and 14B were not
run this time.

**Seen on the way.** The helper's memory grew while it was used, whatever the model: after the twenty guided tasks it was at 6.5-6.9 GB
with either Qwen3.5 model (as `top` counts it). The next section is what was done about it.

## The helper's prompt cache has a limit (2026-12-04)

llama.cpp's server keeps in ordinary memory the state of the prompts it has processed (its host-memory prompt cache: Georgi Gerganov,
llama.cpp pull request 16391). When a request arrives it puts away the state the model holds and takes back the saved one that starts
most like the request, so going back to an earlier prompt costs only what is new. Its own limit is 8192 MiB. VCSIDE now starts the
helper with `--cache-ram` set to **one whole context and never more than 1 GB** (`promptCacheMib`: 768 MiB for 8K tokens, 1024 MiB from
16K up).

**Measured** on an Apple M1 Pro with 16 GB, 16K tokens, the helper's other options as VCSIDE sets them; memory is the helper's, as `top`
counts it; tokens processed and seconds are the server's own figures for reading the prompt.

*Unrelated prompts.* A chat of six messages, then eight prompts of about 3000 tokens with nothing in common (what a run of guided
changes looks like), Qwen3 4B:

| Limit | Memory at the end |
|---|---|
| the server's own (8192 MiB) | 3.9 GB, and 300 MB more with each prompt |
| 2048 MiB | 3.2 GB |
| 1024 MiB | 2.4 GB |
| 512 MiB | 1.7 GB |
| off | 1.4 GB |

*A chat as the panel builds it.* Six messages about one file, the translation of each answer in between, prompts of 5200 to 6000 tokens:

| Model, limit | Tokens processed per message | Seconds reading the prompt | Memory after six |
|---|---|---|---|
| Qwen3 4B, the server's own | all in messages 1-3, then about 4180 | 14-16, then 13-14 | 2.8 GB |
| Qwen3 4B, 1024 MiB | all in messages 1-3, then about 4180 | 14-18, then 13 | 2.4 GB |
| Qwen3 4B, off | all | 14-19 | 1.4 GB |
| Qwen3.5 9B, 1024 MiB | all in messages 1-3, then about 4200 | 23-24, then 19 | 1.6 GB |
| Qwen3.5 9B, off | all | 22-26 | 0.6 GB |

*A chat that only grows.* The same six messages, the file sent once with the first and every later message added after what was sent
before, the same two short requests in between:

| Model, limit | Tokens processed per message, from the second | Seconds reading the prompt |
|---|---|---|
| Qwen3 4B, 512 MiB or more | 60-170 of 4500-5000 | 0.3-0.7 |
| Qwen3 4B, 256 MiB or off | all | 12-25 |
| Qwen3.5 9B, 1536 MiB | 45-55 of 4500-4700 | 0.5-0.7 |

What it showed:

- **The limit holds**: the helper's memory is what it had with the cache off plus about the limit. `top` goes over it for a moment
  now and then; the server's own count stayed under it.
- **A state larger than the limit is not kept at all** (the server says so in its log). With 256 MiB the chat's state, 335 MiB for
  4500 tokens, was skipped every time and each message was read whole. So the limit cannot be much smaller than a context: with the
  8-bit cache Qwen3 4B takes 75 KB a token, 1224 MiB for 16K tokens. With 1 GB a Qwen3 chat past some 13 000 tokens loses the saving.
  The Qwen3.5 models keep much less (they attend in 8 of their 32 layers: 272 MiB for 16K tokens, plus the checkpoints the server
  takes for them).
- **What the cache saves in the panel today is little.** The panel sends the open file and the reference entries with the current
  message only; an earlier message is in the history as the bare question. Two messages of a chat therefore start alike only as far
  as the system prompt, about 1500 tokens of 5700. That is what the server reuses, and only from the fourth message: two or three
  seconds of fifteen with the 4B, six of twenty-five with the 9B.
- **In a chat that only grows, the next message costs half a second of reading in place of a quarter of a minute.** That is what
  this cache is for, and the panel does not use it.

**Decision.** The limit, as above: it takes the gigabytes away and keeps what the cache saves today. Turning the cache off would give
back up to another gigabyte for those few seconds a message; it stays on because of the next point.

**A chat that only grows, with compaction:** built the same day, next section.

## A chat that only grows (2026-12-04)

Before, a request held the history as bare questions and answers and everything attached (the open file, the reference entries,
the excerpts) went with the newest question only; the next request had the same history plus one turn, but the attachments had moved
to the end, so it started like the one before only as far as the end of the history before the previous question. Once the window
was full, the oldest turn went on every request, so not even that stayed the same. Now (`assistant/prompt.*`):

- **A question keeps the text the model received** (`ChatMessage::sent`, saved with the chat), and later requests repeat it word
  for word: a request is the one before with its answer and the new question added. Old chats, which have no such text, go on as
  bare questions.
- **What the model already has is not sent again** (`userTurn` with the text it is sent again): the project line, the VCSIDE.md
  notes, the map when it has not changed, the selection and the errors are left out or replaced by a line that says they are the
  same; a reference entry or an excerpt that was given is named instead of repeated. The open file is not sent again while the part
  given before still does: the file has not changed there, the cursor is inside it and not at its very edge, and it is not much
  smaller than what would go now (`filePartToSend`). A file that changed goes again, with a line saying this copy is the one that
  counts. What is compared is always the newest copy in what is sent: a file changed and changed back goes again.
  The search no longer offers parts of VCSIDE.md as excerpts: the file goes whole with every question as the project's notes.
- **The open file goes as at most 12,000 characters around the cursor** (`kAttachedFileChars`, in `gatherContext`). Before, a file
  longer than that kept its start and its end and lost the middle, where the cursor was; now it is one piece of the file as it is,
  which a later message can recognise. The "Sent with" line says when that is what cut it.
- **When the history no longer fits, it is made shorter in one step, down to half the room** (`fitHistory`): first the oldest
  questions lose what went along with them and stay as the bare question, then the oldest turns go whole. Two marks per chat say
  where (`HistoryStart`: from which message the history is sent, and from which it is sent whole); they only move forward and are
  saved with the chat (`first_sent`, `first_full`). After a step the start of the request stays the same for several messages.
  When the marks move, what the model had only in the part that went is sent again with the new question (`fitTurn`).
- **No summary.** The part that goes is left out, not summarised. A summary by the built-in 4B model would take seconds of its own
  and can lose a name or a number that the next question needs; the turns that stay are the recent ones, which is what a question
  usually refers to. A summary for large remote models is possible later; it needs measuring with a paid service.
- **Agent mode.** The question that started a task keeps what went with it during the task's steps (it did before too, by putting
  the text back on every step), and when the history has to be shorter it is what came before the task that goes. Old tool results
  are left out all at once when together they pass the budget, as before, but now for good: the line that replaces each one is kept
  (`sent` of the result), so the start of the requests does not change again on the next step.

**Measured** (Apple M1 Pro with 16 GB; Qwen3 4B started as VCSIDE starts it, `--cache-ram` included). One chat of ten questions
about a game source of 2,856 lines: six with the cursor in one place, then four 1,200 lines further down. Before each question the
short request for its English text and after each answer its translation, as the panel does for a user who writes in Spanish. The
requests were built by the panel's own functions (a small program linked with `assistant/prompt.cpp` and what it needs), with the
system prompt of a small model in Agent mode and the attachments of Ask mode; answers of at most 400 tokens, not graded.

| Window, requests | Tokens read in ten messages | Seconds reading them | Seconds for the ten answers, read and written |
|---|---|---|---|
| 16K, as before | 67,491 | 238 | 394 |
| 16K, a chat that only grows | 27,690 | 103 | 269 |

- A question that only adds to the request before it reads 430 to 800 tokens, two or three seconds, where it read 4,450 to 9,600,
  17 to 34 seconds.
- The history was made shorter twice in ten messages. On the sixth everything was read again (10,177 tokens, 37 seconds). On the
  seventh the cursor had moved 1,200 lines: the new part of the file went with the question and only the end of the history was
  read again (4,800 tokens); the three questions after it read under 500 tokens each.
- The answers use the code given in earlier messages: asked about a routine that was in the part of the file sent two messages
  before, the model described it from there.
- The prompt stayed under 11,400 tokens, so with the 1 GB limit above the chat's state was always kept (the server never said it
  was too large).
- **With an 8K window** (fourteen messages) it gains little: 47,004 tokens read against 51,327 (and the requests as before were
  already made shorter in one step there; a turn at a time would have read more). The open file takes most of what is
  left after the reply reserve, so nearly every message makes the history shorter and sends the file again. A smaller part of the
  file would leave room for the history, at the cost of showing the model less code; not done.

Limits: a change of the system prompt (a chat that switches between English and another language, the graphics and music tools
turned on) makes the next request be read whole once. The project map follows the question and so is usually sent again (up to
about 900 characters). A history made shorter does not grow back if the chat moves to a model with a larger window.


## Agent mode made easier for a medium local model (2026-12-04)

The free-agent runs above failed on the same few things: half-made changes, search texts not found in the file (29 edit blocks),
DASM rejecting the change for a name it did not know (49 times: variables never declared, labels that do not exist), the same
call again and again, and answers that went on repeating the same lines until the window was full. What changed:

- **The agent's rules left the panel** (`assistant/agent.*`, no interface): the system prompt of Agent mode, the limits, the
  answer to a repeated call, the reminders, the checks of a proposed change. The panel drives a run with them and so does
  **`vcside_agent`** (`tools/agent_cli.cpp`), which runs one request against a server the way the panel would and says yes where
  the panel would ask the user. The benchmark measures the free agent through it (`free_agent_run.py`, engine `app`), so what is
  measured is the app's code, not a copy of its loop.
- **Changes by line number.** `edit_file` takes `after_line` (add the `lines` after that line; 0 is the top) or `from_line` and
  `to_line` (replace those lines; empty `lines` removes them), flat in the call or as items of `edits`, beside the search/replace
  items. `read_file` already numbers the lines, so the model gives a number it has just read instead of copying text exactly.
  The numbers `read_file` puts before each line are taken away if the model copies them. A small model in Agent mode now changes
  files this way, with `edit_file`; the paragraph on edit blocks is left out of its system prompt (blocks in an answer are still
  accepted), and its `edit_file` is described without `edits` (still accepted if it writes them): in Qwen3.5 9B's first runs 3 of
  its 26 search-and-replace edits applied (16 repeated the old text as the new one, 5 searched for text that is not there),
  against 18 of 44 by line number, most of the rest sent back by a check that was wrong (below). The result of an applied change shows the changed lines with their new numbers and says how far the lines below
  moved; an edit by line number below the change is sent back until the file is read again (`AgentRun::decided`).
- **New variables are declared by VCSIDE.** `new_variables` names the RAM bytes the change needs; they are declared after the
  last `Name ds 1` of the file's `SEG.U` segment (with several, the one that declares the most), written like it (spaces or tabs, `ds` or `DS`, CRLF kept). A store (`sta`,
  `stx`, `sty`, `inc`, `dec`) into a name nothing declares, in the project or the knowledge base, is declared the same way
  without being asked; when the file has no such segment, only an explicit `new_variables` is an error.
- **Names DASM would not find, said before DASM** (`labelAndVariableProblems`, in `proposalProblems`): a branch to a local label
  (`.loop`) outside the `SUBROUTINE` that has it, a label the file already has, a `jsr` to a routine that does not exist, a
  variable used and never declared, and a label, RAM byte or constant whose line the change replaced while lines it keeps still
  use it (lines replaced where they were meant to be added). Each comes back to the model with the line and the fix. The guided
  procedure uses the same checks.
- **A change made in steps is checked as a step.** The 9B declares the RAM byte first and writes the code after; the check that
  the fire button is read from INPT4 (not SWCHA) refused that first step, and a routine rewritten around a read of INPT4 it
  kept. Now a change of RAM bytes and constants alone is not checked for it, and a read a few lines before or after the change
  counts. The checks send a change back twice at most; sent again as it was, it goes to the user instead of ending the run as a
  repeated call.
- **Calls that go nowhere.** A search with the same words in another order or case is the same call (`AgentRun::callKey`); three
  calls in a row that gave nothing new (errors, repeats, no matches) bring a message to use what it has, and five end the run.
  After an applied change a read is not a repeat; the lines it added, sent again at another line number, are sent back (Qwen3
  4B once added the same block eight times, each a line further down).
- **Answers that go round in circles are stopped** (`repeatStart`, in the request's thread): when the end of what has arrived is
  one piece said at least four times over, 1,200 characters or more, the request stops, in the text or in a tool call being
  written; a table of one data row many times (`.byte $00,…`, a blank sprite) counts only past 8,000 characters. The text before
  the loop is the answer; in Agent mode the model is told and asked again, twice at most. Replayed over
  the earlier measurements it stops every answer that looped (eight) and none of the other 785 texts, nor any prefix of 38 real
  source files. The bundled model is also held to the room kept for its answer (`max_tokens`, 4,096 tokens with a 16K window).
- **What a small model writes wrong and VCSIDE can put right** (seen in Qwen3 4B's runs through `vcside_agent`): a call written
  as text with `\$` in its JSON (a dollar escaped as in a shell) is read with the backslash dropped; a call with no tool name
  whose arguments are an edit by line number is taken as `edit_file`, and one with no `path` is for the file open in the editor;
  line numbers copied with the spaces `find_code` puts before them are taken away too; a constant, a RAM byte or a label written
  with space before it goes to column 0 (macros keep their place); a `Name ds 1` written among the code is moved to the other RAM
  bytes; a change that replaces a line with a label still used by lines it keeps is sent back with `after_line` as the way to add
  lines; and a name that is the target of a `jsr`, `jmp` or branch is never declared as a RAM byte.
- The native tool prompt said two paragraphs twice; now once.

### Measured

The change benchmark (`tools/assistant_eval/`, "The change benchmark" in its README): each task is a request on a project,
judged by running the ROM with and without the change in `vcsprobe` (Gopher2600) with scripted input. The free agent runs
through `vcside_agent`, with native tool calls, one pass per task; "before" is `50d76e9` (the loop moved out of the panel,
nothing else changed), "after" the code named. Development tasks (21; these were used to find what to change):

| Model | Code | Passes | Static check | Seconds per task (mean / median / longest) | Over 5 min | Answers cut by a full window |
|---|---|---|---|---|---|---|
| Qwen3 4B | before | 0 | 1 | 146.5 / 39.7 / 605 | 4 | 4 |
| Qwen3 4B | after (`d2be231`) | 1 | 6 | 46.8 / 41.3 / 110 | 0 | 0 |
| Qwen3.5 9B | before | 3 | 12 | 176.0 / 96.1 / 890 | 3 | 2 |
| Qwen3.5 9B | after (`af22808`) | 3 | 7 | 104.9 / 89.8 / 306 | 1 | 0 |
| Qwen3.5 9B | after (`715bf15`) | 2 | 14 | 83.1 / 69.1 / 189 | 0 | 0 |

"Static check" is the benchmark's older verdict (the change assembles and has the expected shape); a pass needs the ROM to
behave as asked. What changed is what VCSIDE could change: no answer fills the window any more, no task takes five minutes,
the 9B's runs ending with no change at all went from 11 (`af22808`, mostly the check that refused a first step) to 1, and
its changes assemble and look right in 14 of 21. What did not change is whether they do what was asked: the failures left
are the model's 2600 code (a frame left without VSYNC or with too few lines, a sound that never plays, a RAM byte that never
changes as asked), and with two or three passes in 21, one task more or less is noise.

**The decision, on the held-out tasks** (11, twice; only their totals were looked at). The rule, set before measuring: the 9B
gets Agent mode if, as a free agent with native calls through `vcside_agent`, it passes at least 16 of the 22, with a median
of 2 minutes or less per task and at most one over 5 minutes. With `715bf15` it passed **6 of 22** (static check 16), 95.6 s
per task (median 91, none over 5 minutes); the guided procedure, same model and code, passed 3 of 22 (static check 18) in
23 s per task. The rule is not met, so the bundled 9B keeps Ask and Guided. The free agent did better than the guided
procedure on these tasks, but three tasks in 22 is not a difference to build on. (The last change, `875d966`, that sends back
lines already added, came after this measurement.)

## Search for change requests (2026-12-04)

The reference entries are chosen by `groundText()` (`assistant/grounding.cpp`) for every message in Ask and Agent mode and for the
agent's `kb_search`. It was tuned on questions; a study of the free agent on ten change requests found it picked badly when the user
asks for a change: "count in a new variable how many times the fire button is pressed" brought the fire-button recipe and the entry of
`INPT5`, the second player's button, and the model then used `INPT5` twice; "keep a horizontal position in a new variable and move it
left and right with the joystick" brought the recipe for positioning an object, not the one for moving it with the joystick.

**The measure.** `tools/assistant_eval/search_gold.json` has 76 change requests, each with the entries that are right at the top
(recipes, or registers when no recipe covers it), the ones the model also needs (`also`) and the ones that mislead (`avoid`). 18 are
in Spanish with the English the panel adds when it translates. 61 were written before the ranking was changed and used to change it
(`tune`); 15 were written afterwards and only measured (`fresh`). `search_eval.py` runs `vcside_ground` (no model) and prints top-1
(the first entry is right), top-3 (a right one is among those the panel sends: at most three and 2,400 characters), the mean rank of
the best right one with no limit of characters (11 when not in the first 10), and the `also` and `avoid` counts. `--untranslated`
searches the requests as written, as for a model that is not sent translations. With `--questions` it scores the 46 Ask questions of
`questions.json` without a model: whether the facts each answer must have are in the entries sent.

**What changed:**

- **A word and its synonyms count once**, by their best hit, and a synonym counts three quarters of the user's own word. Before,
  every synonym was a separate hit: "wall" scored PF0, PF1 and PF2 for the playfield recipe, and "position" three times for the
  positioning recipe, so one word outweighed the rest of the request. Entries still need two of the question's words or synonyms
  to be offered at all, as before.
- **Player 0 by default.** The second player's registers (`INPT5` and the "1" twins of a "0" register: `COLUP1`, `NUSIZ1`,
  `RESP1`...) answer only a text that names a second player, joystick or object ("the second player", "player 2", "missile 1"; a
  number counts next to what it numbers, not "add 1 to the score").
- **Under a recipe come the registers it names** (`related`) that the question also matches, before a second recipe that only
  shares a word with it; and the search offers a few more entries than fit, so the room left after a long recipe takes the next one
  that fits (`INPT4` after the fire-button recipe, `AUDC0` after the sound recipe).
- **Recipes are not favoured for facts**: "how many", "what does", "which", "why" (and the Spanish forms) are answered by a register
  or a note; "how do I" and change requests keep the recipes' small advantage. A larger advantage for change requests (×1.3, ×1.5
  instead of ×1.15) was measured and changed nothing, so there is none.
- **Words**: "moving" and "move", "touches" and "touch", "horizontally" and "horizontal", "verticalmente" and "vertical" are the
  same word; X and Y count as coordinates (Y only as "Y" or next to "position": in Spanish it is "and"); "each time" is not a timer
  and "vertical delay" is `VDELPx`. Spanish words now go through a table to the English word, which then counts as the user's own
  and brings its synonyms (before, most Spanish words went straight to register names). A few synonyms for change requests
  (stick, restart, flip, centre, colour names, noise, screen).
- **batari Basic's words** ("playfield", "paddle", "background"...) answer a batari Basic project or a text that names batari
  Basic; in an assembly program they only fill a place nothing else takes. **ELF's vcsLib and TinyELF Basic's words** answer an
  ELF project or a text that names ELF, the ARM, vcsLib or TinyELF (`vcsLda2` and `vcsSta4` used to come with questions about
  the cycles of `LDA` and `STA`).

**Measured** (`search_eval.py`; before = `main` at `c94f1be`):

| Requests | | top-1 | top-3 | mean rank | `also` sent | `avoid` sent |
|---|---|---|---|---|---|---|
| tune (61) | before | 36 (59 %) | 48 (79 %) | 1.89 | 2 of 28 | 3 |
| | after | 52 (85 %) | 56 (92 %) | 1.21 | 14 of 28 | 0 |
| fresh (15) | before | 10 (67 %) | 12 (80 %) | 2.00 | 1 of 7 | 0 |
| | after | 13 (87 %) | 13 (87 %) | 1.27 | 4 of 7 | 0 |
| all, untranslated (76) | before | 42 (55 %) | 54 (71 %) | 2.55 | 3 of 35 | 4 |
| | after | 65 (86 %) | 68 (89 %) | 1.34 | 16 of 35 | 0 |
| Spanish, untranslated (18) | before | 9 (50 %) | 10 (56 %) | 4.11 | 1 of 6 | 1 |
| | after | 15 (83 %) | 15 (83 %) | 1.72 | 2 of 6 | 0 |

The two requests of the study now get `fire-button-action` with `INPT4`, and `move-with-joystick`. The 46 Ask questions: the facts
the answer must have are in the entries for 44 (42 before). The one that lost them, "how many cycles does LDA #imm take", has the
`LDA` entry with `imm 2B 2cy`, which the check's `\b2\b` does not match; before it matched an ELF entry about `vcsLda2` that had
nothing to do with the question. Not re-run with a model.

**What is left.** The misses are requests with two aims ("change the background colour while the button is held down": the colour
recipe comes first), requests that a register answers and no recipe does ("make player 0 twice as wide" gets the 48-pixel recipe
before `NUSIZ0`), and `read-controls`, whose keywords (joystick, fire, reset, pressed, direction) make it beat the specific recipe
in three requests. That one is in the knowledge base, not the ranking. Search by meaning (embeddings) was not tried: the misses
are of these kinds, not words the search does not know, and it needs a model loaded for every message.

## The guided procedure's new recipes, measured (2026-12-04)

The templates of 2026-12-04 ("The guided procedure" above: nine recipes with 14 templates, the `random` action, choices taken from
the request, the variant the model meant), measured with `guided_run.py` as it was before the change benchmark: ten tasks, each
twice, and a task passes if the proposal assembles and its lines have what the task needs. Five more tasks were written for the new
templates. Qwen3 4B and Qwen3.5 9B (Q4_K_M), the helper (llama.cpp b12200) started as VCSIDE starts it (16K tokens, thinking off,
`--cache-ram 1024`), on an Apple M1 Pro with 16 GB. Before is `c94f1be`, after `218c274`.

| Model | Tasks | Before | After | Seconds per task |
|---|---|---|---|---|
| Qwen3 4B | the ten | 16 of 20 | 20 of 20 | 12.9 → 14.2 |
| Qwen3.5 9B | the ten | 17 of 20 | 20 of 20 | 32.3 → 34.2 |
| Qwen3 4B | the five new | 0 of 10 | 8 of 10 | 14.2 → 11.4 |
| Qwen3.5 9B | the five new | 6 of 10 | 10 of 10 | 26.1 → 24.1 |

What the ten tasks gained: "every N frames" from the file's own counter (`empty-tick`), one of the project's own sound effects in
Osito Panda (`osito-sound`) and the Reset switch while held (`empty-reset`). The five new tasks (on the empty template, the last one
on the game template):

- "when player 0 touches the playfield, set the background colour to red"
- "every 32 frames, add 1 to a new variable called Seconds"
- "when the fire button is pressed, keep a new random number from 0 to 7 in a variable"
- "put player 0 at the horizontal position kept in a new variable PlayerX"
- "play the hit sound effect when the hero touches the playfield"

They were written with the templates and used to correct them, so their figure is the most favourable: the first "after" was 6 of 10
for both models (the random number came with no press, `PlayerX` was not taken from the request), which led to the `random` action,
the names from the request and the rule that a variant with a test of its own only gives way to one of the same recipe. The 4B's two
failures left are the random number rolled with no press.

**On the change benchmark** (`tools/assistant_eval/`, the behaviour verdict: the ROM is run with and without the change). Before is
`main` at `c01c42e`, after is `recetas` merged with it (`a50483a`); two runs of each task, the helper started by the benchmark's
`--model` (16K tokens, thinking off), same machine. Qwen3.8 27B is a larger model run remotely through OpenRouter, for reference
(`VCSIDE_GUIDED_PROVIDER=OpenRouter`: the service as saved in VCSIDE, thinking as the service does it):

| Model | Tasks | Before | After | Static check | Seconds per task |
|---|---|---|---|---|---|
| Qwen3 4B | development (21) | 6 of 42 | 10 of 42 | 29 → 40 | 11.3 → 10.6 |
| Qwen3 4B | held out (11) | 4 of 22 | 2 of 22 | 14 → 12 | 11.1 → 9.7 |
| Qwen3.5 9B | development | 6 of 42 | 19 of 42 | 29 → 37 | 36.5 → 35.2 |
| Qwen3.5 9B | held out | 3 of 22 | 4 of 22 | 18 → 15 | 25.2 → 26.7 |
| Qwen3.8 27B | development | 28 of 42 | 31 of 42 | 38 → 37 | 64.5 → 51.7 |

On the development tasks the templates triple what the 9B does right and add four passes to the 4B's; nearly every change the 4B
proposes now assembles and has the expected shape (40 of 42). On the held-out tasks nothing moved beyond one or two tasks, which at
these numbers is noise: the templates help with what they were written for, and that does not show yet on requests nobody tuned
them for. The 27B shows what the same procedure gives a model that knows more: three quarters of the development tasks. Of its 84
development runs, 9 ended with an answer the tool could not read (no content after a long time thinking, up to 8 minutes); its
held-out runs are left out, because from then on most requests to the service failed the same way (1 and 5 of 22 assembled, against
37 of 42 in development). They were not repeated: each run is paid.

## Several attempts, a reviewer, a remote service offered (2026-12-04)

Three ideas for the guided procedure were tried with the change benchmark. The rule for what stays: it has to improve what VCSIDE
does, measured. Two did not and were taken out; what stayed is the offer of a remote service and a crash fix.

**Kept: a remote service when the guided procedure cannot.** When no recipe has code ready for the request (the model writes the
lines itself) or the procedure gives up, and the user has a remote service set up with its key (not the built-in model, not a local
server), the panel offers it under the answer: "This is outside the local model's recipes. Try with <service>: it uses your account
there, about N tokens", with what goes and where (the request, the file and parts of the project; the service's address and model).
Nothing is sent until the user presses "Try with <service>"; then that one request runs in Agent mode with the service, and the chat
goes back to the model it had, also if the request could not go (the settings saved meanwhile keep the user's choice). "No, thanks"
removes the offer. The tokens are an estimate, not measured on a service (each run is paid): the first request as Agent mode would
build it (system prompt, tool definitions, the part of the file, the question, some 700 for the reference entries), about six
requests that each send the conversation again, some 950 tokens a step for calls and results and 200 an answer, rounded up to 5,000;
about 40,000 for the empty template. Checked in the app with the built-in Qwen3 4B and a request no recipe covers ("put a blue
background only on lines 80 to 100"): the offer showed OpenRouter, the cost and what goes; nothing was pressed.

**Kept: a crash on a cut answer.** An answer to the second question (which routine) with no JSON object in it, as when it is cut
short, made `value()` throw on a null; it now fails like any other unusable answer (`tests.cpp`).

**Tried and dropped: several attempts and a judge that is not a model.** The whole procedure ran up to three times (the later
attempts at higher temperatures: at 0.1 the small models give the same answer every time) and a judge picked one with no model:
first a change that left no action out, then one whose condition slots were the ones the request named, then the change most
attempts made, then the earliest. It stopped early when two attempts agreed. The benchmark judged every attempt, not only the one
picked. With Qwen3.5 9B and the reviewer below, on the 17 development tasks of the first pass that finished:

| | Passed | Seconds per task |
|---|---|---|
| `main`, the same 17 tasks, its two passes | 9 and 11 of 17 | 30 and 31 |
| Three attempts and the reviewer: VCSIDE's pick | 8 of 17 | 143 |
| ... the first attempt alone | 8 of 17 | |
| ... any attempt (pass@3: what a perfect judge could pick) | 10 of 17 | |

VCSIDE's pick was the first attempt in all 17 tasks, so with this judge three attempts add nothing to one, at four times the time.
A better attempt was there in two tasks, but nothing VCSIDE has can tell it: what tells a good change from a bad one is running
the ROM with the task's inputs and checks, and a request in the app comes with neither (and VCSIDE has no emulator inside: it starts
external ones). A check that needs no task (every frame keeps its lines and its VSYNC under every control) picked the same as
VCSIDE's judge. The measurement was stopped there.

**Tried and dropped: a reviewer.** Before the judge, the model was shown its own change and asked for up to three flaws; with any,
it wrote the change again. In the run above it rewrote most changes, and two tasks that `main` passes in both passes (the joystick
moving an X, a sound every N frames) failed after the rewrite. The idea is Self-Refine (Aman Madaan and others, 2023).

**Tried and dropped: taking keys of the answer out of the code.** Qwen3.5 4B had copied pieces of the JSON answer into the lines it
writes by hand (a line `new_variables": [], `). A filter took such lines out before DASM. With the recipes of 2026-12-04 that model
no longer writes lines by hand on the development tasks: in 42 runs it always filled a template, the filter took out nothing, and
the score did not move (8 of 42 on `main`, 7 with the filter, one attempt).

Measured with `guided_run.py` (two passes unless said), the helper started as VCSIDE starts it (16K tokens, thinking off), Apple M1
Pro with 16 GB. After the change, one pass of Qwen3 4B on the development tasks: 3 of 21 at 14.6 seconds a task, as on `main` (3 and 4
of 21 in its two passes, at 14.5 and 8.1 seconds).

## Larger models in the catalogue (2026-12-05)

For machines with more memory, three larger models of the same lineage can be downloaded from the settings, all Apache-2.0, in
Unsloth's Q4_K_M conversions of Qwen's weights (Qwen3 Coder Next added the same day, for 128 GB), each address pinned to a commit
and its checksum checked after the download:

| Model | File | Memory | For |
|---|---|---|---|
| Qwen3.8 27B | 15.4 GB | about 20 GB | 32 GB machines (an Apple Silicon Mac with 32 GB, a GPU with 20 GB) |
| Qwen3.6 35B-A3B | 20.6 GB | about 26 GB | 48 GB machines; a mixture of experts (about 3 B parameters work per token), so it answers about as fast as a small model |
| Qwen3 Coder Next | 45.2 GB | about 51 GB | 128 GB machines, or Macs with 96 GB; Qwen's model for programming, 80 B with about 3 B at work per token, no thinking mode |

All three use an architecture the bundled helper (`b12200`) already loads: `qwen35` and `qwen35moe`, the same as Qwen3.5 4B and 9B,
whose chat templates turn thinking off the same way (`enable_thinking`), and `qwen3next` for Coder Next, which has no thinking mode. They were not run on a machine of VCSIDE's own (none has the
memory). The only measurement is of Qwen3.8 27B through a remote service on the change benchmark (above): 31 of 42 development tasks
in the guided procedure, against 19-21 for Qwen3.5 9B, but with thinking on, as the service does it, where VCSIDE turns it off.
Qwen4 35B-A3B (published 2026-12-03) is not offered yet: its architecture is too new to rely on without a run.

The model list now says which models are too large for this computer, by the rule of the recommendation (on the best GPU when it
has room, or on the CPU within 60% of the RAM): on a 16 GB Apple M1 Pro that marks the 14B and the three large ones. Qwen3.8 27B
is also the recommended one from 32 GB, when it fits (see "Since 2026-12-05 the recommended model follows the computer's memory").

## More templates for the guided procedure: what was kept (2026-12-05)

The templates of 2026-12-04 cover what they were written for and almost nothing else: most held-out requests ask for something no
template does. Four kinds of request were missing: changing a value the game already has, stopping code it already has while a
control is held, testing the difficulty and TV type switches (or one joystick direction on its own), and changes inside the kernel.
They were designed from the development tasks and from what a 2600 game commonly needs, never from the held-out tasks (only their
totals are read). Two of them are kept, because they won tasks the procedure never got right; the rest were measured, won nothing
and are out of the code.

**Kept.**

- **A `flip` action**: `lda X / eor #1 / sta X`, a variable between 0 and 1. With it `empty-every-32` ("flip a new variable between
  0 and 1" on every multiple of 32) passed in every pass of both models; on `main` it never had. Like `random`, it is offered only
  when the request asks for it (flip, toggle, alternate, "0 and 1", and their Spanish words): offered to every request, its one line
  was the only change in the prompt of `osito-held`, and the 9B then reset the counter on release in both runs (0 of 2, against 2
  of 2).
- **A constant takes a new value where it is defined.** A `set` whose target is a constant of the file (`LIVES = 3`, defined once,
  with `=` or `EQU`) rewrites that line (`LIVES = 5`, its comment kept in its column) instead of adding code, so every use of the
  constant changes. A new recipe, `change-a-value`, has one template with a single slot and no test of its own; when it is one of
  the chosen recipes, the code step lists the constants the routine uses, with their values. A constant set inside a template with a
  test is refused (a definition does not change on a press). `game-start-left` passed with the 9B in both quick passes (0 of 2 on
  `main`), `game-lives` with the 4B in both (0 of 2).
- **`change-a-value` goes alone.** For "count in a new variable the frames the fire button is held" the 9B chose it as the second
  recipe, in place of `fire-button-action`, and lost the steps that recipe brings: `game-colour` and `osito-held` went from 2 of 2
  to 0 of 2. Dropping it was not enough (with `read-controls` alone, 1 of 2 and 0 of 2), so when it comes beside another recipe the
  recipes are asked for again, without it in the list (one short question more); the 9B then chose `fire-button-action` or
  `every-n-frames` and passed.

**Measured and left out** (two quick passes of one run each, development and held-out, against the two runs of `main`):

- **Lines the routine has, skipped while a control is held**: a `{LINES}` placeholder kept the routine's own lines from
  `after_line + 1` to a new answer field, `until_line`, behind the template's test (`lda REG / and #MASK / bne .Run / jmp .Skip`);
  the test moved after a label or blank line that opened the range, and a range with WSYNC, VSYNC, VBLANK, TIM64T or INTIM was
  refused. A recipe `freeze-while-held` had one such template with 13 conditions (the fire button, Select, Reset, the four
  directions, each difficulty switch at A or B, colour, black and white).
- **While a switch is in a position, while the joystick is pushed one way**: `console-switches/while-switch` and
  `move-with-joystick/while-pushed`, each with a slot for while it holds and one for while it does not.
- The tasks they were meant for (`empty-freeze`, `empty-band`, `game-select`, `game-hide-score`, `empty-buzz-up`, `osito-brake`)
  passed in no pass of either model: the variant was often another one (`reset-and-select` for Select held), or the actions did
  not fit it (the 9B's buzz went to channel 0 with `tone`). Meanwhile the 9B lost tasks it passed on `main`: `game-colour` and `osito-held`
  (2 of 2 to 0 of 2; the answers carried the extra choices of the new templates in every `read-controls` answer), `empty-random`
  (its new number went after `jmp StartFrame`, where nothing reaches); the 4B lost `empty-reset` (2 of 2 to 0 of 2).

| | `main` (two runs) | with all four families, pass 1 | pass 2 |
|---|---|---|---|
| Qwen3.5 9B, development | 21 of 42 | 8 of 21 | 7 of 21 |
| Qwen3.5 9B, held-out | 4 of 22 | 3 of 11 | 3 of 11 |
| Qwen3 4B, development | 7 of 42 | 4 of 21 | 4 of 21 |
| Qwen3 4B, held-out | 2 of 22 | 1 of 11 | 1 of 11 |

- **Not done: changes inside the kernel.** A test in a line of the kernel adds cycles to that line; the kernels of the templates
  count them to the cycle (the score's PF1 writes must land between cycles 39 and 54). The guided procedure only inserts code where
  timing does not matter; a kernel change stays with Agent mode or a larger model.

**The code that went to `main`** (flip and `change-a-value`, with the two fixes above), two runs against `main`'s two, on
2026-12-05:

| | `main` | now |
|---|---|---|
| Qwen3.5 9B, development | 21 of 42 | 20 of 42 |
| Qwen3.5 9B, held-out | 4 of 22 | 6 of 22 |
| Qwen3 4B, development | 7 of 42 | 12 of 42 |
| Qwen3 4B, held-out | 2 of 22 | 2 of 22 |

The 9B won `empty-every-32` and `game-start-left` (0 of 2 each on `main`, 2 of 2 now) and lost five runs: `osito-sound` (2),
`game-wall-sound`, `game-colour` and `osito-held` (one each). The first two had a code prompt the same, to the character, as on
`main`; the last two passed in both runs of the quick check just before. That is the model's own variation between runs, which
`main`'s two runs show too (1 of 2 in three tasks). The 4B won `empty-every-32`, `game-lives` and a run of `osito-jump`, and lost
nothing. Time per task: 40.2 seconds for the 9B and 13.6 for the 4B, against 34 and 12 on `main`.

## The built-in model kept in memory; MLX not bundled (2026-12-05)

**Reserve memory for the model** is a setting of the built-in model, off by default. With it the helper starts with
`--load-mode mmap+mlock`: the model is mapped from its file as usual and the pages are locked, so the system neither moves them to
disk nor compresses them. Without it, a model left idle while other programs use the memory can come back slowly on the next question
(the system has compressed or dropped its pages); with it, that memory is the model's alone while the helper runs. The setting stops
the helper, which starts again with it on the next question. Under the setting, two lines for anyone: what it does (while the
model is loaded, with the assistant panel open and until ten minutes pass without a question, the size of the model's file,
"2.3 GB", is kept for it alone: the system cannot give it to other programs or move it to disk) and what it costs (it answers just
as fast when other programs use a lot of memory; those programs have less left, and they are the ones that slow down).

**The ten quiet minutes, fixed.** The built-in model was meant to give its memory back after ten minutes without questions, but
the panel prepares the model on every frame while it is open, and that started the helper again at once: the model was loaded
again within seconds and the memory never came back. Now the model rests after those minutes (the panel says so: "After ten
minutes without questions the model gave its memory back. Your next question loads it again."), and the next question loads it and
goes by itself once it is loaded, without a second click. A question from elsewhere ("Explain this error" in Problems) waits for the
model the same way, also while it is loading; before, it was dropped when the model was not ready.

**Not on a Mac with Apple silicon.** Measured with the built-in 4B (Qwen3 4B, Q4_K_M, 2.3 GB) and a 16K context on a 16 GB Mac
with Apple silicon, as the memory the system keeps in place ("wired") once the model was loaded, against before:

| How the helper ran | Without the lock | With the lock |
| --- | --- | --- |
| On the GPU (Metal), as VCSIDE runs it | +4,046 MB | +3,941 MB |
| On the processor only (`-ngl 0`) | +354 MB | +2,418 MB |

On the GPU the model, its context cache and its working buffers were already kept in place without the lock: Metal keeps the
memory of the GPU's buffers, which on Apple silicon is the system's own memory, where it is. The lock added nothing. On the
processor alone the model's pages were not kept in place without the lock (the system can take them back and read them from the
file again) and were with it: the 2.3 GB of the file. So on a Mac with Apple silicon, where the helper always puts the whole model on
the GPU, the setting is shown off and greyed (`memoryLockHelps`), with the reason under it and in a tooltip, and a setting saved as
on is kept but not used. On a Mac with an Intel processor, on Windows and on Linux it stays: there the model can run on the
processor (no GPU the helper can use, or a build without Vulkan). Whether it answers faster with the lock under memory pressure there
was not measured.

The lock has limits that VCSIDE cannot change: macOS caps what a program may lock with `vm.user_wire_limit` (on a 16 GB Mac it is
about 13 GB, more than any model the list does not mark as too large there), Linux with `ulimit -l` (often 8 MB or less for a user). When the system refuses, the helper writes `failed to mlock` and goes on without the lock; VCSIDE reads that line from the
helper's output once the model is loaded and says so under the setting. Nothing else changes: the model answers as before.

**MLX was looked at and not bundled.** MLX is Apple's array library for Apple Silicon, and `mlx-lm` serves models with an
OpenAI-style API. It was weighed as a second engine for Macs, with models in MLX format offered for download, and left out:

- It is Python. VCSIDE ships one native helper (llama.cpp's `llama-server`) for every system; an MLX engine would mean shipping a
  Python runtime and its packages for macOS only.
- On one request at a time, the way VCSIDE uses a model, published measurements give MLX a small lead on generation (from about 5%
  to about 30%, depending on the model and the machine) and llama.cpp the lead on long prompts, which is what Agent mode sends.
- The guided procedure needs every answer to follow a JSON schema; `llama-server` turns the schema into a grammar. `mlx-lm`'s own
  server did not document such a constraint when this was written; the servers that offer it (LM Studio's MLX engine, through the Outlines
  library) are separate programs.

Someone who wants MLX on a Mac can run LM Studio with an MLX model and add it in VCSIDE as a local server ("Detect local servers"
finds it); the guided procedure then gets LM Studio's structured output. That route was not measured with the benchmark.

## Ask, Guided and Agent in the panel's menu (2026-12-05)

Until now the menu under *Send* had two entries, and which of two things *Agent* did was decided by the model: a built-in model, or a
service whose name says 14B or less, was led by the guided procedure; any other got the free agent. A built-in 27B or 35B could
never be a free agent, and a user could not see which of the two would run. Now the menu has the three modes (`modeSwitch`), and
any of them works with any model:

- **The model's size sets the mode when the model is chosen** (`followModel`): *Guided* for 14B or less, *Agent* for more, local
  or remote. The catalogue gives each built-in model's size (`parameters_b` in `data/assistant/models.json`); any other model's
  size is read from its name (`smallByName`: "qwen3-8b", "Qwen3.8-27B"); a service whose name says no size counts as large, a
  built-in one as small. *Ask* stays *Ask* when the model changes. At start the saved mode stands, whatever the model.
- **The mode is saved** (`guided` beside `agent` in the settings). Settings from before it get what the old rule gave, with the
  size from the name; a service that had *Allow Agent mode with this model* gets *Agent*. That setting is gone: the menu does it.
- **The remote service offered when the guided procedure gives up** runs that one request in *Agent* mode and puts back the mode
  the user had.
- **Not changed:** the agent's kit. A built-in model in *Agent* mode gets the short prompt and the seven tools, whatever its size,
  as the benchmark's `vcside_agent` runs it unless it is told `--large`; giving the built-in 27B the full kit is not measured.

## A reasoning menu, when the model can reason (2026-12-05)

Until now VCSIDE never let a model reason: the built-in models were always told not to (`enable_thinking: false`), and a remote
service did what it does by default (Qwen3.8 27B through OpenRouter reasons). Now a menu under the mode chooses how much the
model reasons before it answers, and it is there only when the model can:

- **Which models.** The built-in ones say it in the catalogue (`thinking` in `data/assistant/models.json`: the Qwen3 family yes,
  Qwen3 Coder Next no). A service says it in its list of models: OpenRouter gives each model that reasons a `reasoning` object
  (the levels it takes in `supported_efforts`, `mandatory` when it cannot be turned off), and older lists put `reasoning` among
  the `supported_parameters` (`modelIdsFrom`). A service whose list says nothing, and any other local server, gets no menu and
  is sent nothing. So that the menu is right without opening the model list, the panel asks the active service for its list
  once, as the model menu does (never a remote service without a key).
- **The levels.** For a service: *default* (nothing is sent: what the service does), *off* (`"reasoning": {"effort": "none"}`)
  unless it is mandatory, and *low*, *medium* and *high* as the model takes them (`"reasoning": {"effort": ...}`). For a built-in
  model: *off* (the default, as before, but for Qwen3.5 9B in Agent mode: below), and *low*, *medium* and *high*, which turn
  thinking on with a budget of a sixteenth, an
  eighth and a quarter of the window (1024, 2048 and 4096 tokens at 16K: `thinking_budget_tokens`, which llama.cpp's server
  takes per request). The budget is added to the answer's room (`replyRoom`), both in `max_tokens` and in what the prompt
  leaves free, because the reasoning comes out of the same tokens.
- **Where it applies.** The turns of Ask and Agent. The guided procedure's steps, the tab's title, the first pass and the
  translation are asked without it, and the menu is hidden in Guided mode; `vcside_guided` drops a saved level too.
- **While it reasons.** The reasoning comes apart from the answer (`reasoning_content` from llama.cpp's server, `reasoning` from
  OpenRouter, `thinking_delta` from Anthropic: `Event::Thinking`); the panel says "Reasoning before it answers" with the
  seconds until the first word. The reasoning itself is not shown or kept in the chat.
- **Saved per service** (`reasoning` in each provider of the settings).
- **Why off by default.** With Qwen3 4B as a free agent (2026-12-03), reasoning within 1024 tokens passed 2 of
  10 tasks against 1-2 of 10 without it, took 132 s a task instead of 39 and stopped using the tools. The menu's tip says so.
  `free_agent_run.py --reasoning LEVEL` (through `vcside_agent --reasoning`) measures the app's own run at a level.
- **Qwen3.5 9B at *low*, measured** (2026-12-05, `main` `04b96f9`, as a free agent, the development tasks once each): 5 of 21
  passed (the static check 14) against 2 of 21 (11) *off*, at 187 s a task instead of 116. It gained `empty-count`,
  `game-select` and `game-wall-sound` and lost none. On the held-out tasks, run afterwards as the guard (twice each, only the
  totals), it held: 6 of 22 at *low* and 6 of 22 *off* (the static check 11 and 15), at 179 s a task instead of 111.
- **So Qwen3.5 9B reasons at *low* by default in Agent mode.** The catalogue's `agent_reasoning` gives a built-in model's level
  there when the user picked none, and only the 9B has one. Ask stays off, as do the other models, and a level chosen in the
  menu wins. The menu shows *low* as the default, with a tip that says it was measured and that each answer takes longer
  (about 60 % here). `vcside_agent` takes the same default when it gets no `--reasoning` (it finds the model in the catalogue
  by id or file name), so the change benchmark measures what the panel does, and each log says the level.

## The guided prompt's order, measured and dropped (2026-12-05)

`a5e44f1` put what does not change between requests first in each of the guided procedure's three questions (the recipe list,
the routine listing, the variables, the templates) and the user's request last, so that the helper's prompt cache could reuse a
longer start. Measured on `main` `04b96f9` against the full benchmark's guided runs on `cd405ba` the same morning (nothing else
in the guided path changed in between), two runs each, 16K tokens:

| Model, tasks | Request first (before) | Request last |
|---|---|---|
| Qwen3.5 9B, development | 20/42, 41.5 s a task | 17/42, 27.6 s |
| Qwen3.5 9B, held-out | 4/22, 32.3 s | 1/22, 28.7 s |
| Qwen3 4B, development | 10/42, 11.8 s | 10/42, 10.7 s |
| Qwen3 4B, held-out | 2/22, 10.1 s | 2/22, 11.4 s |

The 9B got faster (24 s a try instead of 31, and 47 tries instead of 55) but passed fewer: it lost `game-start-left` and
`osito-held` in both runs and `game-enemy-slow` in one, and gained `game-wall-sound` and `osito-jump` in one each. The 4B passed
as many, but other tasks. Moving the request changes what the model writes, not only how fast it reads, and the held-out tasks
went down, so the request goes first again. An order the cache can reuse that keeps the request where the model reads it first
is left as an idea.

## The full benchmark on `main`, with Qwen3.8 27B in both modes (2026-12-05)

Everything measured again on `main` `e880419`, Apple M1 Pro with 16 GB: the guided procedure (each task twice), Ask (the 46
questions) and Agent mode through `vcside_agent` (the development tasks once, the held-out ones twice), the built-in models with
16K tokens and Qwen3.5 9B at *low* in Agent mode, its default now. Qwen3.8 27B ran remotely through OpenRouter in Guided and Agent
mode, through the service as saved in VCSIDE (`VCSIDE_GUIDED_PROVIDER`, and now `VCSIDE_AGENT_PROVIDER` for `vcside_agent`), with
the model given by `--model-name` and reasoning as the service does it; as a model above 14B it gets the full Agent kit, in the
service's 32K window. Passed runs, the static check in brackets, seconds per run:

| Model | Mode | Development (21 tasks) | Held out (11 tasks) |
|---|---|---|---|
| Qwen3 4B | Guided | 11/42 (38), 11 s | 2/22 (12), 10 s |
| Qwen3 4B | Agent | 2/21 (11), 36 s | 4/22 (10), 47 s |
| Qwen3.5 4B | Guided | 10/42 (36), 17 s | 4/22 (15), 12 s |
| Qwen3.5 9B | Guided | 24/42 (36), 37 s | 4/22 (13), 25 s |
| Qwen3.5 9B | Agent, *low* | 7/21 (13), 151 s | 5/22 (12), 168 s |
| Qwen3.8 27B, remote | Guided | 34/42 (37), 52 s | 11/22 (15), 72 s |
| Qwen3.8 27B, remote | Agent | 12/21 (14), 54 s | 10/22 (15), 126 s |

Ask, with the knowledge base and without it: Qwen3 4B 45 and 13 of 46, Qwen3.5 9B 45 and 15, Qwen3.5 4B 46 and 14.

- **The 27B holds up on the held-out tasks; the local models do not.** The 9B passes 24 of 42 development runs in Guided mode
  and 4 of 22 held out; the 27B passes 34 and 11. In Agent mode the 27B passes about as many held-out runs as in Guided mode
  (10 and 11 of 22), at almost twice the time; the 9B 5 and 4.
- **What two runs of the same code differ by.** The 9B's Guided development figure was 20 of 42 on `cd405ba` that morning and
  24 of 42 here, with nothing in the guided procedure changed in between (its files, recipes and requests are the same; the
  panel, the reasoning menu and the benchmark changed). A difference of a few development tasks between two benchmark runs is
  within what the runs vary by themselves; the held-out figure, 4 of 22 both times, did not move.
- **The 27B's failures.** 5 of its 8 Guided development failures are answers the tool could not read (the service answered
  without content: "the server answered something unexpected"), as on 2026-12-04 but fewer (9 of 84 runs then). Its Agent
  failures are the model's: the same call again and again, its 24 calls used up, or a change that does not assemble or does not
  do what was asked.
- **Held-out runs now say how each run ended** (`e827fb7`): passed, no change, a change that failed, or what the server or the
  program said, counted, with nothing of the tasks. The first Agent held-out run of the 27B stopped at the key's spending limit
  (`HTTP 403`), which the totals alone did not show (1 of 22 at 12 s a run); it was run again the next morning, once the limit
  was raised, on `e827fb7`: 10 passed, 6 changed with a good static check and failed, 4 stopped without a change (2 repeating a
  call, 2 with their calls used up), 1 stopped without a change and without a reason, and 1 changed with its calls used up. No
  server errors.
- **Cost:** about 3.9 US dollars for the four 27B stages at OpenRouter's prices that day (0.06 dollars a million tokens in,
  1.96 out), about 1 of them for the Agent held-out run.
