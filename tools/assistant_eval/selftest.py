#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Juan Sánchez Jurado
"""Checks the benchmark's behaviour checks against reference changes, with no model involved.

  python3 tools/assistant_eval/selftest.py [--osito DIR] [--holdout] [--only ID,ID] [--build DIR] [--jobs N]

For every task with references (references.txt; holdout_references.txt with --holdout), its "good" change must pass
the task's checks, each "broken" change must fail them, and the project left as it is must fail them too (a task that
passes with no change measures nothing). Prints one line per change and exits 1 if any is judged wrongly. Run it after
editing a task, a check or vcsprobe.
"""
import argparse, concurrent.futures, os, re, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import behaviour  # noqa: E402

# Tasks that a project left as it is passes, on purpose: the game already does what they ask (osito-jump checks that a
# change keeps the jump working).
UNCHANGED_PASSES = {"osito-jump"}

def read_references(path):
    """{task id: [(kind, why, [(find, replace), ...]), ...]}, kind "good" or "broken"."""
    references, current, edit, part = {}, None, None, None
    for line in open(path, encoding="utf-8").read().splitlines():
        if line.startswith("=== "):
            head = line[4:]
            task, _, rest = head.partition(" ")
            kind, _, why = rest.partition(":")
            current = (kind.strip(), why.strip(), [])
            references.setdefault(task, []).append(current)
            edit = part = None
        elif line == "--- find" and current:
            edit = ["", ""]
            current[2].append(edit)
            part = 0
        elif line == "+++ replace" and edit:
            part = 1
        elif part is not None:
            edit[part] += line + "\n"
        elif line.strip() and not line.startswith("#"):
            raise ValueError(f"{path}: stray line {line!r}")
    for task, variants in references.items():
        for kind, why, edits in variants:
            for edit in edits:
                edit[0] = edit[0].rstrip("\n")
                edit[1] = edit[1].rstrip("\n")
    return references

def apply_edits(text, edits):
    """The text with each find replaced (whitespace runs in a find match any whitespace; each must match once)."""
    for find, replace in edits:
        pattern = r"[ \t]*" + r"\s+".join(re.escape(word) for word in find.split())
        matches = list(re.finditer(pattern, text))
        if len(matches) != 1:
            raise ValueError(f"{len(matches)} matches for {find.splitlines()[0]!r}")
        match = matches[0]
        text = text[:match.start()] + replace + text[match.end():]
    return text

def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--osito", help="a copy of Osito Panda's DASM source with a .vcsproj (see README.md)")
    parser.add_argument("--holdout", action="store_true", help="the held-out tasks instead of the development ones")
    parser.add_argument("--only", help="task ids, separated by commas")
    parser.add_argument("--build", default=os.path.join(behaviour.ROOT, "build"), help="VCSIDE's build folder")
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    probe = behaviour.find_probe()
    if not probe:
        sys.exit("vcsprobe is not built: see tools/assistant_eval/README.md")
    tasks = behaviour.load_tasks(holdout=args.holdout)
    references = read_references(os.path.join(HERE, "holdout_references.txt" if args.holdout else "references.txt"))
    if args.only:
        tasks = [task for task in tasks if task["id"] in args.only.split(",")]
    with tempfile.TemporaryDirectory(prefix="vcside-selftest-") as work:
        problem = behaviour.make_projects(work, args.build, args.osito)
        if problem:
            sys.exit(problem)
        jobs = []
        for task in tasks:
            project = os.path.join(work, task["project"])
            if not os.path.isdir(project):
                print(f"skip  {task['id']:<20} (no {task['project']} project)")
                continue
            if task["id"] not in references:
                print(f"skip  {task['id']:<20} (no references)")
                continue
            original = open(os.path.join(project, task["file"]), encoding="utf-8", errors="surrogateescape").read()
            variants = [("unchanged", "", None)] + [(kind, why, edits) for kind, why, edits in references[task["id"]]]
            for kind, why, edits in variants:
                jobs.append((task, project, original, kind, why, edits))

        def judge(job):
            task, project, original, kind, why, edits = job
            try:
                changes = {task["file"]: apply_edits(original, edits)} if edits is not None else {}
            except ValueError as problem:
                return job, None, [f"the reference does not apply: {problem}"]
            passed, reasons = behaviour.judge_change(project, changes, task["behaviour"], probe)
            return job, passed, reasons

        wrong = 0
        with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
            for job, passed, reasons in pool.map(judge, jobs):
                task, _, _, kind, why, _ = job
                expected = kind == "good" or (kind == "unchanged" and task["id"] in UNCHANGED_PASSES)
                ok = passed is not None and passed == expected
                wrong += not ok
                label = kind + (": " + why if why else "")
                verdict = "passes" if passed else "fails"
                print(f"{'ok  ' if ok else 'BAD '}  {task['id']:<20} {label[:60]:<60} {verdict}"
                      + ("" if passed or not reasons else "  (" + " ".join(reasons[0].split())[:90] + ")"), flush=True)
    print(f"\n{len(jobs) - wrong}/{len(jobs)} judged as expected")
    return 1 if wrong else 0

if __name__ == "__main__":
    sys.exit(main())
