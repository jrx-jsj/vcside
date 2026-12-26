#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Juan Sánchez Jurado
"""Behaviour checks for the assistant benchmark: does a proposed change do what the task asks, and nothing else?

A task's change is judged by running two ROMs in an emulator without a window, under the same scripted input: the
project as it was and the project with the change. vcsprobe (probe/, built on Gopher2600) reports every frame: its
length in lines, the RAM, the audio registers, the collision latches, a digest of the picture and the most common
colour of each line. The checks compare the two runs.

Every task gets the general checks unless it turns one off:

  frames      every frame of the changed ROM is as long as the original's (the kernel still gives its lines)
  idle        while the script's first step runs (nothing the task is about happens), the picture is the original's

and its own, listed in guided_tasks.json under "behaviour" (see README.md for the vocabulary).
"""
import json, os, re, shutil, subprocess, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))

# ---- tasks and their projects -----------------------------------------------------------------------------------------

def load_tasks(holdout=False):
    """The development tasks (guided_tasks.json), or the held-out ones (holdout_tasks.json)."""
    return json.load(open(os.path.join(HERE, "holdout_tasks.json" if holdout else "guided_tasks.json"), encoding="utf-8"))

OSITO_HELP = """\
--osito needs a folder with Osito Panda's DASM source and a .vcsproj, for example:
  git -C osito-panda archive master | tar -x -C /some/folder
and in /some/folder a file osito.vcsproj with:
  {"name": "osito", "language": "dasm", "main": "ositopanda.asm", "format": "4K", "tv": "NTSC"}"""

def data_dir(build_dir, explicit=None):
    """VCSIDE's data folder (knowledge base, prompts) of the source tree being measured: the one given, or the data/
    next to the build folder (a build inside a checkout), or this checkout's."""
    if explicit:
        return os.path.abspath(explicit)
    beside = os.path.join(os.path.dirname(os.path.abspath(build_dir)), "data")
    return beside if os.path.isdir(os.path.join(beside, "kb")) else os.path.join(ROOT, "data")

def make_projects(work, build_dir, osito=None):
    """The tasks' projects in WORK: empty and game (made with vcside_new from BUILD_DIR) and, given a folder, osito.
    Returns what went wrong, or None."""
    new = os.path.join(build_dir, "vcside_new")
    if not os.path.isfile(new):
        return f"{new} is not built (cmake --build {build_dir} --target vcside_new)"
    for name, template in (("empty", "-"), ("game", "game")):
        done = subprocess.run([new, os.path.join(work, name), name, "dasm", "NTSC", template], capture_output=True, text=True)
        if done.returncode != 0:
            return f"vcside_new could not make the {name} project: {(done.stderr or done.stdout)[-300:]}"
    if osito:
        if not os.path.isdir(osito):
            return f"--osito: {osito} is not a folder"
        if not project_file(osito):
            return f"--osito: no .vcsproj in {osito}\n" + OSITO_HELP
        shutil.copytree(osito, os.path.join(work, "osito"), ignore=shutil.ignore_patterns(".git", ".vcsai", "build", "bin", ".claude"))
    return None

# ---- projects and ROMs ----------------------------------------------------------------------------------------------

def project_file(folder):
    """The project's .vcsproj, or None."""
    if not os.path.isdir(folder):
        return None
    for name in sorted(os.listdir(folder)):
        if name.endswith(".vcsproj"):
            return os.path.join(folder, name)
    return None

def dasm_arguments(project_dir, settings, output):
    """DASM's command line as VCSIDE builds it (Project::buildArguments in src/project.cpp)."""
    def absolute(path):
        return path if os.path.isabs(path) else os.path.join(project_dir, path)
    stem = os.path.splitext(output)[0]
    arguments = [os.environ.get("DASM", "dasm"), absolute(settings["main"]), "-f3", "-v0", "-o" + output,
                 "-l" + stem + ".lst", "-s" + stem + ".sym", "-I" + project_dir]
    if settings.get("source_dir"):
        arguments.append("-I" + absolute(settings["source_dir"]))
    if settings.get("generated_dir"):
        arguments += ["-I" + absolute(settings["generated_dir"] + "/gfx"), "-I" + absolute(settings["generated_dir"] + "/music")]
    arguments += ["-I" + absolute(folder) for folder in settings.get("include_dirs", [])]
    arguments += [flag for flag in settings.get("build_flags", "").split() if flag[:2] in ("-D", "-M", "-I")]
    return arguments

def read_symbols(path):
    """DASM's symbol file as {name: value}."""
    symbols = {}
    if not os.path.exists(path):
        return symbols
    for line in open(path, encoding="latin-1"):
        parts = line.split()
        if len(parts) >= 2 and re.fullmatch(r"[0-9a-fA-F]{4}", parts[1]):
            symbols[parts[0]] = int(parts[1], 16)
    return symbols

class Rom:
    def __init__(self, path=None, symbols=None, errors=""):
        self.path, self.symbols, self.errors = path, symbols or {}, errors

def build(project_dir, work, changes=None):
    """Assembles a copy of the project, with {relative path: new text} written over it, into WORK/rom.bin."""
    vcsproj = project_file(project_dir)
    if not vcsproj:
        return Rom(errors="no .vcsproj in " + project_dir)
    settings = json.load(open(vcsproj))
    if settings.get("language", "dasm") != "dasm":
        return Rom(errors="only DASM projects are built here")
    copy = os.path.join(work, "project")
    shutil.copytree(project_dir, copy, ignore=shutil.ignore_patterns(".git", ".vcsai", "build", "bin"))
    for relative, text in (changes or {}).items():
        os.makedirs(os.path.dirname(os.path.join(copy, relative)), exist_ok=True)
        with open(os.path.join(copy, relative), "w", encoding="utf-8", newline="") as out:
            out.write(text)
    output = os.path.join(work, "rom.bin")
    done = subprocess.run(dasm_arguments(copy, settings, output), capture_output=True, text=True, cwd=copy)
    if done.returncode != 0 or not os.path.exists(output):
        return Rom(errors=(done.stdout + done.stderr).replace(copy + os.sep, "")[-2000:])
    return Rom(output, read_symbols(os.path.join(work, "rom.sym")))

# ---- running ROMs -----------------------------------------------------------------------------------------------------

def find_probe():
    """The vcsprobe executable: $VCSPROBE, or probe/vcsprobe next to this file."""
    for candidate in (os.environ.get("VCSPROBE"), os.path.join(HERE, "probe", "vcsprobe")):
        if candidate and os.path.isfile(candidate) and os.access(candidate, os.X_OK):
            return candidate
    return None

class Run:
    """One ROM run under a script: its frames and the frame numbers of each named step."""
    def __init__(self, frames, steps, error=None, jammed=False):
        self.frames, self.steps, self.error, self.jammed = frames, steps, error, jammed

    def step_frames(self, name):
        return self.steps.get(name, [])

    def ram(self, frame, address):
        return int(self.frames[frame - 1]["ram"][2 * (address - 0x80):2 * (address - 0x80) + 2], 16)

# Scripts can start with one of these: the way into each project's game.
PREFIXES = {
    "@game": [["title", 20], ["start", 2, "fire"], ["wait", 10]],    # the game template: its title, then fire
    "@osito": [["title", 4], ["start", 2, "reset"], ["settle", 30]],  # Osito Panda: its title, then Reset
}

def expand_script(script):
    """The script with its shorthands written out: "@game" and "@osito" (PREFIXES), and {"repeat": N, "steps": [...]},
    whose steps are numbered from 1 (["f", 2, "fire"] becomes f1, f2... fN)."""
    steps = []
    for entry in script:
        if isinstance(entry, str):
            steps += PREFIXES[entry]
        elif isinstance(entry, dict):
            for number in range(1, entry["repeat"] + 1):
                steps += [[step[0] + str(number)] + list(step[1:]) for step in entry["steps"]]
        else:
            steps.append(entry)
    return steps

def script_text(script):
    """[[name, frames, "fire+left"], ...] as vcsprobe's script, and {name: [frame numbers]}."""
    parts, steps, number = [], {}, 0
    for entry in expand_script(script):
        name, count = entry[0], entry[1]
        held = entry[2] if len(entry) > 2 else ""
        parts.append(f"{count}:{held}" if held else str(count))
        steps[name] = list(range(number + 1, number + count + 1))
        number += count
    return ";".join(parts), steps

def run(probe, rom, script, tv="NTSC", timeout=120):
    text, steps = script_text(script)
    try:
        done = subprocess.run([probe, "-tv", tv, rom.path, text], capture_output=True, text=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        return Run([], steps, error="the emulator took longer than %d s" % timeout)
    try:
        out = json.loads(done.stdout)
    except ValueError:
        return Run([], steps, error=(done.stderr or done.stdout)[-300:] or "the emulator printed nothing")
    # a ROM that jams before its first frame gets "frames": null (a nil slice in the probe)
    return Run(out.get("frames") or [], steps, out.get("error"), out.get("jammed", False))

# ---- checks -----------------------------------------------------------------------------------------------------------

def volume(frame, channel):
    peaks = frame["audio_peak"]
    return max(peaks) if channel == "any" else peaks[channel]

def collision_bit(frame, register):
    """A collision latch seen during the frame: CXM0P ... CXPPMM, bit 7 or 6 ("CXP0FB" or "CXP0FB.6")."""
    names = ["CXM0P", "CXM1P", "CXP0FB", "CXP1FB", "CXM0FB", "CXM1FB", "CXBLPF", "CXPPMM"]
    name, _, bit = register.partition(".")
    value = int(frame["collisions"][2 * names.index(name):2 * names.index(name) + 2], 16)
    return bool(value & (1 << int(bit or 7)))

def address_of(rom, symbol):
    if isinstance(symbol, int):
        return symbol
    if symbol not in rom.symbols:
        raise KeyError(symbol)
    return rom.symbols[symbol]

def in_range(value, expected):
    """expected: a number, [low, high], "+" (1..127) or "-" (-127..-1); value is a signed byte difference."""
    if expected == "+":
        return 1 <= value <= 127
    if expected == "-":
        return -127 <= value <= -1
    if isinstance(expected, list):
        return expected[0] <= value <= expected[1]
    return value == expected

def signed(byte):
    return byte - 256 if byte > 127 else byte

def span_frames(run, name):
    """The frames of a step, or of several consecutive ones joined with "+" ("press+release")."""
    frames = []
    for part in name.split("+"):
        frames += run.step_frames(part)
    return frames

def step_deltas(run, address, names):
    """How much the byte changed over each named step (from the end of the step before)."""
    deltas = []
    for name in names:
        frames = span_frames(run, name)
        before = frames[0] - 1
        start = run.ram(before, address) if before >= 1 else run.ram(frames[0], address)
        deltas.append(signed((run.ram(frames[-1], address) - start) & 0xFF))
    return deltas

def check_ram_steps(check, original, changed, rom_before, rom_after):
    """A byte (a named one, or any byte of RAM) changes by the given amount over each named step."""
    expect = check["steps"]
    names = list(expect)
    if "symbol" in check:
        deltas = step_deltas(changed, address_of(rom_after, check["symbol"]), names)
        bad = [f"{name} {delta:+d}" for name, delta in zip(names, deltas) if not in_range(delta, expect[name])]
        return not bad, "%s changed %s" % (check["symbol"], ", ".join(bad)) if bad else ""
    # any byte: one that does this in the changed ROM and did not already do it in the original
    for address in range(0x80, 0x100):
        if address >= 0xF0 and check.get("skip_stack", True):
            continue  # the stack moves with any extra jsr
        deltas = step_deltas(changed, address, names)
        if all(in_range(delta, expect[name]) for name, delta in zip(names, deltas)):
            old = step_deltas(original, address, names)
            if not all(in_range(delta, expect[name]) for name, delta in zip(names, old)):
                return True, ""
    return False, "no byte of RAM changes like this: " + ", ".join(f"{name} {expect[name]}" for name in names)

def check_ram_values(check, original, changed, rom_before, rom_after):
    """A named byte holds a value (a number or [low, high]) at the end of a step; "frames": "all" on every frame of
    it, "some" on one frame of it at least."""
    address = address_of(rom_after, check["symbol"])
    frames = span_frames(changed, check["during"])
    which = check.get("frames", "last")
    if which == "some":
        values = [changed.ram(number, address) for number in frames]
        if any(in_range(value, check["value"]) for value in values):
            return True, ""
        return False, f"{check['symbol']} is never {check['value']} during {check['during']} (from {min(values)} to {max(values)})"
    for number in frames if which == "all" else frames[-1:]:
        value = changed.ram(number, address)
        if not in_range(value, check["value"]):
            return False, f"{check['symbol']} is {value} on frame {number}, expected {check['value']}"
    return True, ""

def check_ram_compare(check, original, changed, rom_before, rom_after):
    """A named byte compared with the original's at the end of a step: "relation" is <, >, = or !=."""
    after, before = address_of(rom_after, check["symbol"]), address_of(rom_before, check["symbol"])
    number = span_frames(changed, check["during"])[-1]
    new, old = changed.ram(number, after), original.ram(number, before)
    ok = {"<": new < old, ">": new > old, "=": new == old, "!=": new != old}[check["relation"]]
    return ok, "" if ok else f"{check['symbol']} is {new} at the end of {check['during']}, the original {old}"

def changes_of(run, address, frames):
    return sum(1 for n in frames if n >= 2 and run.ram(n, address) != run.ram(n - 1, address))

def check_ram_rate(check, original, changed, rom_before, rom_after):
    """A named byte changes on a number of frames of a step ("changes": [low, high]), or on a share of the frames the
    original's changed on ("ratio": [low, high])."""
    frames = span_frames(changed, check["during"])
    new = changes_of(changed, address_of(rom_after, check["symbol"]), frames)
    if "changes" in check:
        ok = in_range(new, check["changes"])
        return ok, "" if ok else f"{check['symbol']} changed on {new} frames of {check['during']}, expected {check['changes']}"
    old = changes_of(original, address_of(rom_before, check["symbol"]), frames)
    if old == 0:
        raise ValueError(f"{check['symbol']} never changes in the original during {check['during']}")
    low, high = check["ratio"]
    ok = low <= new / old <= high
    return ok, "" if ok else f"{check['symbol']} changed on {new} frames, the original on {old}"

def check_ram_period(check, original, changed, rom_before, rom_after):
    """A new byte of RAM (two values at most) changes when a counter crosses a multiple of `period`, and only then."""
    counter = address_of(rom_after, check["symbol"])
    period, lag = check["period"], check.get("lag", 1)
    frames = span_frames(changed, check["during"])
    multiples = [n for n in frames if changed.ram(n, counter) % period == 0]
    if len(multiples) < 2:
        raise ValueError("the step is too short for two multiples of the period")
    for address in range(0x80, 0xF0):
        if address == counter:
            continue
        values = [changed.ram(n, address) for n in frames]
        if len(set(values)) != 2:
            continue
        moves = [n for n in frames[1:] if changed.ram(n, address) != changed.ram(n - 1, address)]
        near = lambda n: any(m in multiples for m in range(n - lag, n + lag + 1))
        if not all(near(n) for n in moves):
            continue
        if not all(any(abs(n - m) <= lag for n in moves) for m in multiples if m + lag <= frames[-1]):
            continue
        if [original.ram(n, address) for n in frames] == values:
            continue
        return True, ""
    return False, f"no new byte of RAM flips between two values each time {check['symbol']} is a multiple of {period}"

def check_ram_random_steps(check, original, changed, rom_before, rom_after):
    """A new byte of RAM changes over each `change` step, not during the `keep` steps, and takes many values."""
    changing, keeping = check["change"], check["keep"]
    least = check.get("distinct", len(changing) * 3 // 4)
    for address in range(0x80, 0xF0):
        if any(d == 0 for d in step_deltas(changed, address, changing)):
            continue
        if any(d != 0 for d in step_deltas(changed, address, keeping)):
            continue
        values = [changed.ram(span_frames(changed, name)[-1], address) for name in changing]
        if len(set(values)) < least or len({(b - a) & 0xFF for a, b in zip(values, values[1:])}) < 3:
            continue
        old = [original.ram(span_frames(original, name)[-1], address) for name in changing]
        if old == values:
            continue
        return True, ""
    return False, f"no new byte of RAM takes a new, unpredictable value on each of {', '.join(changing)}"

def check_ram_random(check, original, changed, rom_before, rom_after):
    """A byte that was not random before takes many values in a step, without a constant step between them."""
    frames = changed.step_frames(check["during"])
    least = check.get("distinct", 24)
    for address in range(0x80, 0xF0):
        values = [changed.ram(n, address) for n in frames]
        if len(set(values)) < least:
            continue
        differences = {(b - a) & 0xFF for a, b in zip(values, values[1:])}
        if len(differences) < 3:
            continue
        old = [original.ram(n, address) for n in frames]
        if len(set(old)) >= least:
            continue
        return True, ""
    return False, f"no new byte of RAM takes {least} or more different values without a constant step"

def check_audio(check, original, changed, rom_before, rom_after):
    """Sound on (or off) during a step: "on": every frame of it but the first `skip`, or "some" frame of it."""
    channel = check.get("channel", "any")
    frames = changed.step_frames(check["during"])[check.get("skip", 0):]
    if check["sound"] == "on":
        loud = [n for n in frames if volume(changed.frames[n - 1], channel) > 0]
        if check.get("frames", "all") == "some":
            return (bool(loud), "" if loud else "no sound during " + check["during"])
        quiet = sorted(set(frames) - set(loud))
        return (not quiet, f"no sound on frame{'s' if len(quiet) > 1 else ''} {quiet[:6]} of {check['during']}" if quiet else "")
    if check["sound"] == "off":
        loud = [n for n in frames if volume(changed.frames[n - 1], channel) > 0]
        return (not loud, f"sound on frames {loud[:6]} of {check['during']}" if loud else "")
    if check["sound"] == "same":
        different = [n for n in frames if changed.frames[n - 1]["audio_peak"] != original.frames[n - 1]["audio_peak"]
                     or changed.frames[n - 1]["audio"] != original.frames[n - 1]["audio"]]
        return (not different, f"the sound differs from the original's on frames {different[:6]}" if different else "")
    if check["sound"] == "different":
        different = [n for n in frames if changed.frames[n - 1]["audio_peak"] != original.frames[n - 1]["audio_peak"]
                     or changed.frames[n - 1]["audio"] != original.frames[n - 1]["audio"]]
        return (bool(different), "" if different else "the sound is the original's during " + check["during"])
    raise ValueError(check["sound"])

def check_audio_periodic(check, original, changed, rom_before, rom_after):
    """Sound only near multiples of `period` of a counter in RAM, short, and on at every multiple in the run."""
    address = address_of(rom_after, check["symbol"])
    period = check["period"]
    longest, lag = check.get("longest", period // 2), check.get("lag", 1)
    frames = changed.step_frames(check["during"])
    on = [n for n in frames if volume(changed.frames[n - 1], check.get("channel", "any")) > 0]
    if not on:
        return False, "no sound at all during " + check["during"]
    for n in on:
        # frames since the counter last crossed a multiple of the period, as seen `lag` frames before
        since = min((changed.ram(m, address) % period) for m in range(max(1, n - lag), n + 1))
        if since >= longest:
            return False, f"sound on frame {n}, when {check['symbol']} % {period} = {changed.ram(n, address) % period}"
    multiples = [n for n in frames[:-longest] if changed.ram(n, address) % period == 0]
    missed = [n for n in multiples if not any(m in on for m in range(n, n + lag + 2))]
    if missed:
        return False, f"no sound after frame {missed[0]}, where {check['symbol']} is a multiple of {period}"
    return True, ""

def audio_differs(original, changed, number):
    a, b = original.frames[number - 1], changed.frames[number - 1]
    return a["audio_peak"] != b["audio_peak"] or a["audio"] != b["audio"]

def check_audio_regs(check, original, changed, rom_before, rom_after):
    """A channel's registers (at the end of the frame) take the given values on some frame of a step, where the
    original's did not: "control", "frequency" and "volume" (a number or [low, high]) as far as given."""
    channel = check.get("channel", 0)
    def matches(frame):
        for registers in frame["audio"] if channel == "any" else [frame["audio"][channel]]:
            control, frequency, volume = registers
            if all(in_range(value, check[name]) for name, value in
                   (("control", control), ("frequency", frequency), ("volume", volume)) if name in check):
                return True
        return False
    for number in span_frames(changed, check["during"]):
        if matches(changed.frames[number - 1]) and not matches(original.frames[number - 1]):
            return True, ""
    wanted = ", ".join(f"{name} {check[name]}" for name in ("control", "frequency", "volume") if name in check)
    return False, f"channel {channel} never has {wanted} during {check['during']}"

def check_with_collision(check, original, changed, rom_before, rom_after):
    """Something new (the sound differs from the original's, or the background turns a hue) starts within `lag`
    frames of every collision that starts, and does not happen `tail` frames after the last collision."""
    frames = span_frames(changed, check["during"])
    lag, tail = check.get("lag", 2), check.get("tail", 16)
    effect = check.get("effect", "sound")
    hits = [n for n in frames if collision_bit(changed.frames[n - 1], check["register"])]
    if not hits:
        return False, f"{check['register']} never set during {check['during']}: the script does not reach the collision"
    if effect == "sound":
        shows = lambda n: audio_differs(original, changed, n)
    else:
        hue, share = check["hue"], check.get("share", 0.5)
        def shows(n):
            lines = lines_of(changed.frames[n - 1])
            return sum(1 for colour in lines if colour >> 4 == hue) >= share * max(1, len(lines))
    starts = [n for n in hits if n - 1 not in hits]
    for n in starts:
        if not any(shows(m) for m in range(n, min(n + lag, frames[-1]) + 1)):
            return False, f"nothing new within {lag} frames of the collision on frame {n}"
    stray = [n for n in frames if shows(n) and not any(n - tail <= h <= n for h in hits)]
    if stray:
        return False, f"frame {stray[0]} still shows it, with no collision in the {tail} frames before"
    return True, ""

def lines_of(frame):
    colours = frame["line_colours"]
    return [int(colours[i:i + 2], 16) for i in range(0, len(colours), 2)]

def same_picture(old, new, near=False):
    """Two frames show the same picture. With `near`, every line's colour may also be one colour step brighter or
    darker than the original's (the empty template's kernel starts its colours from the carry flag the code before it
    leaves, so harmless changes shift them), as long as each line's other pixels are the same."""
    if old["picture"] == new["picture"]:
        return True
    if not near or old["line_others"] != new["line_others"]:
        return False
    a, b = lines_of(old), lines_of(new)
    return len(a) == len(b) and all((y - x) & 0xFF in (0, 2, 0xFE) for x, y in zip(a, b))

def check_picture(check, original, changed, rom_before, rom_after):
    """The picture is the original's ("same") or not ("different": on every frame, or on "some") during a step."""
    frames = span_frames(changed, check["during"])[check.get("skip", 0):]
    near = check.get("near", False)
    different = [n for n in frames if not same_picture(original.frames[n - 1], changed.frames[n - 1], near)]
    if check["picture"] == "same":
        return (not different, f"the picture differs from the original's on frame {different[0]}" if different else "")
    if check.get("frames", "all") == "some":
        return (bool(different), "" if different else "the picture is the original's all through " + check["during"])
    same = sorted(set(frames) - set(different))
    return (not same, f"the picture is the original's on frame {same[0]}" if same else "")

def check_background(check, original, changed, rom_before, rom_after):
    """The most common colour of most visible lines differs from the original's on every frame of a step."""
    frames = changed.step_frames(check["during"])[check.get("skip", 0):]
    share = check.get("share", 0.6)
    for n in frames:
        new, old = lines_of(changed.frames[n - 1]), lines_of(original.frames[n - 1])
        count = min(len(new), len(old))
        changed_lines = sum(1 for a, b in zip(new, old) if a != b)
        if count == 0 or changed_lines < share * count:
            return False, f"on frame {n} only {changed_lines} of {count} lines have another colour"
    return True, ""

def check_line_colour(check, original, changed, rom_before, rom_after):
    """Some lines (at least `lines`, together) show a colour whose luminance is at least `luma` (or hue `hue`) on every
    frame of a step, where the original had no such run."""
    frames = changed.step_frames(check["during"])[check.get("skip", 0):]
    def matches(colour):
        if "luma" in check and (colour & 0x0F) < check["luma"]:
            return False
        if "hue" in check and (colour >> 4) != check["hue"]:
            return False
        return True
    def longest_run(colours):
        best = current = 0
        for colour in colours:
            current = current + 1 if matches(colour) else 0
            best = max(best, current)
        return best
    for n in frames:
        new, old = longest_run(lines_of(changed.frames[n - 1])), longest_run(lines_of(original.frames[n - 1]))
        if new < check["lines"] or new <= old:
            return False, f"frame {n}: {new} lines in a row of that colour (the original had {old})"
    return True, ""

def check_motion(check, original, changed, rom_before, rom_after):
    """The picture stays still ("static": each frame the same as the one before) or keeps moving ("moving") during a
    step, after its first `skip` frames."""
    frames = span_frames(changed, check["during"])[check.get("skip", 1):]
    same = [n for n in frames if changed.frames[n - 1]["picture"] == changed.frames[n - 2]["picture"]]
    if check["motion"] == "static":
        moved = sorted(set(frames) - set(same))
        return not moved, f"the picture moves on frame {moved[0]}" if moved else ""
    return not same, f"the picture does not move on frame {same[0]}" if same else ""

def check_lines_plain(check, original, changed, rom_before, rom_after):
    """Visible lines `lines` [from, to) (0: the first visible line) are one colour each during a step, where the
    original's were not."""
    start, end = check["lines"]
    frames = span_frames(changed, check["during"])[check.get("skip", 0):]
    def busy(frame):
        others = frame["line_others"]
        return [line for line in range(start, end) if 2 * line + 2 <= len(others) and others[2 * line:2 * line + 2] != "00"]
    if not any(busy(original.frames[n - 1]) for n in frames):
        raise ValueError(f"the original's lines {start}-{end} are already plain during {check['during']}")
    for n in frames:
        lines = busy(changed.frames[n - 1])
        if lines:
            return False, f"frame {n}: line {lines[0]} still shows something"
    return True, ""

def check_all_lines(check, original, changed, rom_before, rom_after):
    """Every visible line's most common colour is `colour` (bit 0 ignored) during a step."""
    frames = span_frames(changed, check["during"])[check.get("skip", 0):]
    for n in frames:
        wrong = [colour for colour in lines_of(changed.frames[n - 1]) if colour & 0xFE != check["colour"] & 0xFE]
        if wrong:
            return False, f"frame {n}: {len(wrong)} lines are another colour (${wrong[0]:02X})"
    return True, ""

def check_spot(check, original, changed, rom_before, rom_after):
    """Something drawn on a plain background (pixels that are not their line's colour) is on every frame of the
    steps named, and its left edge moves over each step as `steps` says (a number, [low, high], "+" or "-")."""
    for name, expected in check["steps"].items():
        frames = span_frames(changed, name)
        missing = [n for n in frames if changed.frames[n - 1]["spot"][0] < 0]
        if missing:
            return False, f"nothing on the background on frame {missing[0]} ({name})"
        start = changed.frames[frames[0] - 2]["spot"][0] if frames[0] >= 2 else changed.frames[frames[0] - 1]["spot"][0]
        moved = changed.frames[frames[-1] - 1]["spot"][0] - start
        if start < 0 or not in_range(moved, expected):
            return False, f"its left edge moved {moved:+d} during {name}, expected {expected}"
    return True, ""

def check_greyscale(check, original, changed, rom_before, rom_after):
    """Every visible line's most common colour has no hue (colour & $F0 = 0) during a step."""
    frames = changed.step_frames(check["during"])[check.get("skip", 0):]
    for n in frames:
        hues = [c >> 4 for c in lines_of(changed.frames[n - 1])]
        coloured = sum(1 for h in hues if h)
        if coloured:
            return False, f"frame {n}: {coloured} lines still have a hue"
    return True, ""

CHECKS = {
    "ram_steps": check_ram_steps,
    "ram_value": check_ram_values,
    "ram_random": check_ram_random,
    "ram_compare": check_ram_compare,
    "ram_rate": check_ram_rate,
    "ram_period": check_ram_period,
    "ram_random_steps": check_ram_random_steps,
    "audio": check_audio,
    "audio_periodic": check_audio_periodic,
    "audio_regs": check_audio_regs,
    "with_collision": check_with_collision,
    "picture": check_picture,
    "background": check_background,
    "line_colour": check_line_colour,
    "greyscale": check_greyscale,
    "motion": check_motion,
    "lines_plain": check_lines_plain,
    "all_lines": check_all_lines,
    "spot": check_spot,
}

def general_checks(behaviour, original, changed):
    failures = []
    if behaviour.get("frames", True):
        loose = {n for name in behaviour.get("frames_except", []) for n in span_frames(original, name)}
        loose |= {n + 1 for n in loose}
        for old, new in zip(original.frames, changed.frames):
            if new["n"] in loose:
                continue
            if old["lines"] != new["lines"] or old["vsync"] != new["vsync"]:
                failures.append(f"frame {new['n']} has {new['lines']} lines, the original {old['lines']}"
                                + ("" if new["vsync"] else " (no VSYNC)"))
                break
    if behaviour.get("idle", True):
        first = expand_script(behaviour["script"])[0][0]
        for n in original.step_frames(first):
            if not same_picture(original.frames[n - 1], changed.frames[n - 1], behaviour.get("near", False)):
                failures.append(f"the picture changed before the task's input (frame {n})")
                break
    return failures

def judge(behaviour, rom_before, rom_after, probe, tv="NTSC"):
    """Runs both ROMs under the task's script and returns (passed, [reasons it failed])."""
    script = behaviour["script"]
    original = run(probe, rom_before, script, tv)
    if original.error or original.jammed or not original.frames:
        return False, ["the original ROM does not run: " + (original.error or "the 6507 jammed")]
    size_before, size_after = os.path.getsize(rom_before.path), os.path.getsize(rom_after.path)
    if size_after != size_before:
        return False, [f"the changed ROM is {size_after} bytes, the original {size_before}: code or data past the end"
                       " of the cartridge"]
    changed = run(probe, rom_after, script, tv)
    if changed.jammed:
        return False, ["the 6507 jammed (KIL instruction or a crash) on frame %d" % (len(changed.frames) + 1)]
    if changed.error or len(changed.frames) != len(original.frames):
        return False, ["the changed ROM does not run: " + (changed.error or "fewer frames")]
    failures = general_checks(behaviour, original, changed)
    for check in behaviour.get("checks", []):
        if behaviour.get("near") and check["kind"] == "picture":
            check = dict(check, near=check.get("near", True))
        try:
            ok, why = CHECKS[check["kind"]](check, original, changed, rom_before, rom_after)
        except KeyError as missing:
            ok, why = False, f"symbol {missing} is not in the changed ROM"
        except ValueError as problem:
            ok, why = False, f"the task's check cannot be judged: {problem}"
        except Exception as problem:  # a bug in a check: say so rather than stop the whole run
            ok, why = False, f"the check failed with {type(problem).__name__}: {problem}"
        if not ok:
            failures.append(check.get("name", check["kind"]) + ": " + why)
    return not failures, failures

def judge_change(project_dir, changes, behaviour, probe, tv="NTSC"):
    """Builds the project with and without the change and judges it. Returns (passed, reasons)."""
    with tempfile.TemporaryDirectory(prefix="vcside-behaviour-") as work:
        os.makedirs(os.path.join(work, "before"))
        os.makedirs(os.path.join(work, "after"))
        before = build(project_dir, os.path.join(work, "before"))
        if not before.path:
            return False, ["the project does not build without the change: " + before.errors[-300:]]
        after = build(project_dir, os.path.join(work, "after"), changes)
        if not after.path:
            return False, ["does not assemble: " + after.errors[-300:]]
        return judge(behaviour, before, after, probe, tv)

# ---- scoring a proposal -----------------------------------------------------------------------------------------------

def code_of(text):
    """Assembly without its comments."""
    return "\n".join(line.split(";", 1)[0] for line in text.splitlines())

def added_lines(before, after):
    """The lines of AFTER that BEFORE does not have (as many times as they were added)."""
    old = {}
    for line in before.splitlines():
        old[line] = old.get(line, 0) + 1
    added = []
    for line in after.splitlines():
        if old.get(line, 0) > 0:
            old[line] -= 1
        else:
            added.append(line)
    return "\n".join(added)

def static_check(task, before, after):
    """The old criterion, kept for comparison: the added code has every "must" pattern and no "must_not" one.
    Returns what is wrong, or ""."""
    added = code_of(added_lines(before, after))
    missing = [pattern for pattern in task.get("must", []) if not re.search(pattern, added)]
    unwanted = [pattern for pattern in task.get("must_not", []) if re.search(pattern, added)]
    return ("missing " + ", ".join(missing)) if missing else ("has " + ", ".join(unwanted)) if unwanted else ""

def changed_files(project_dir, work_dir):
    """{relative path: new text} of the text files of WORK_DIR (a copy of PROJECT_DIR that was worked on) that differ
    from the project's or are new. Build output and VCSIDE's own folders are left out."""
    changes = {}
    for folder, subfolders, files in os.walk(work_dir):
        subfolders[:] = [name for name in subfolders if name not in (".git", ".vcsai", "build", "bin")]
        for name in files:
            path = os.path.join(folder, name)
            relative = os.path.relpath(path, work_dir)
            try:
                text = open(path, encoding="utf-8", errors="strict").read()
            except (UnicodeDecodeError, OSError):
                continue  # not text: not something an edit made
            original = os.path.join(project_dir, relative)
            if not os.path.exists(original) or open(original, encoding="utf-8", errors="surrogateescape").read() != text:
                changes[relative] = text
    return changes

def score(task, project_dir, changes, probe):
    """Judges a change, {relative path: new text} (empty: no change was made). Returns {"pass", "why", "static_pass",
    "static_why", "assembles"}: "pass" is the behaviour checks' verdict when vcsprobe is there, the static one if not.
    The static check looks at the lines added to every changed file."""
    def text_of(relative):
        path = os.path.join(project_dir, relative)
        return open(path, encoding="utf-8", errors="surrogateescape").read() if os.path.exists(path) else ""
    changes = {relative: text for relative, text in (changes or {}).items() if text != text_of(relative)}
    result = {"pass": False, "why": "", "static_pass": False, "static_why": "", "assembles": None}
    if not changes:
        result["why"] = result["static_why"] = "no change"
        return result
    before = "\n".join(text_of(relative) for relative in sorted(changes))
    after = "\n".join(changes[relative] for relative in sorted(changes))
    result["static_why"] = static_check(task, before, after)
    if probe:
        passed, reasons = judge_change(project_dir, changes, task["behaviour"], probe)
        result["assembles"] = not (reasons and reasons[0].startswith("does not assemble"))
        result["pass"], result["why"] = passed, "; ".join(reasons)
    else:
        with tempfile.TemporaryDirectory(prefix="vcside-assemble-") as work:
            result["assembles"] = bool(build(project_dir, work, changes).path)
        result["pass"] = result["assembles"] and not result["static_why"]
        result["why"] = "" if result["pass"] else ("does not assemble" if not result["assembles"] else result["static_why"])
    result["static_pass"] = bool(result["assembles"]) and not result["static_why"]
    if not result["assembles"] and not result["static_why"]:
        result["static_why"] = "does not assemble"
    return result

def assemble(project_dir):
    """Builds the project as it is: (it assembles, its errors)."""
    with tempfile.TemporaryDirectory(prefix="vcside-assemble-") as work:
        rom = build(project_dir, work)
        if rom.path:
            return True, ""
        lines = [line for line in rom.errors.splitlines() if "error" in line.lower() or "unresolved" in line.lower()]
        return False, "\n".join(lines[:8]) or rom.errors[-400:]

def ending(result):
    """How one run ended, in words that hold nothing of the task: passed, the runner's outcome, what the server or the
    program said when it failed (folders taken out), or why the agent stopped (vcside_agent's own words, never the
    model's). A held-out run shows these, counted, beside its totals."""
    if result["pass"]:
        return "passed"
    outcome = result.get("outcome") or "?"
    if outcome in ("server error", "crash"):
        said = result.get("message") or result.get("stop") or ""
    else:
        said = result.get("stop") or ""  # vcside_guided's message can quote the task: left out
        outcome += ", static pass" if result["static_pass"] else ""
    said = re.sub(r"(?:[A-Za-z]:)?[/\\][^\s'\":]+", "<folder>", " ".join(said.removeprefix("server: ").split()))
    return outcome + (": " + said[:80] if said else "")


def holdout_summary(results):
    """What a held-out run may show: totals and how many runs ended each way, nothing per task."""
    endings = {}
    for result in results:
        endings[ending(result)] = endings.get(ending(result), 0) + 1
    return {"tasks": len(results), "passed": sum(1 for result in results if result["pass"]),
            "static_passed": sum(1 for result in results if result["static_pass"]),
            "endings": dict(sorted(endings.items(), key=lambda item: -item[1]))}


def print_endings(summary):
    """The endings of a held-out summary, one line."""
    print("   endings: " + "; ".join(f"{count} {name}" for name, count in summary["endings"].items()), flush=True)
