#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Juan Sánchez Jurado
"""Measures the assistant's guided procedure (vcside_guided) on the benchmark's tasks.

  python3 tools/assistant_eval/guided_run.py (--url URL | --model FILE.gguf) [--osito DIR] [--holdout]
          [--runs N] [--only ID,ID] [--build DIR] [--json FILE]

Each task is a request on a fresh copy of a project: the two DASM templates (made with vcside_new) and, with --osito, a
copy of Osito Panda's source. A task passes when the procedure ends in a proposal and the changed ROM does what the
task asks in the emulator (behaviour.py); without vcsprobe built, the older static check is the verdict (the proposal
assembles and the lines it adds match the task's patterns). Both verdicts are printed.

Development tasks print a line each. --holdout runs the held-out tasks and prints, and keeps, only the totals.
"""
import argparse, json, os, shutil, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import behaviour, model_server  # noqa: E402

def run_task(task, base, tool, url, model_name, data):
    """One request through vcside_guided: (report, new text of the file or None, seconds)."""
    with tempfile.TemporaryDirectory(prefix="vcside-guided-") as work:
        project = os.path.join(work, task["project"])
        shutil.copytree(os.path.join(base, task["project"]), project)
        out = os.path.join(work, "proposal.txt")
        started = time.time()
        done = subprocess.run([tool, behaviour.project_file(project), task["file"], task["request"], "--url", url,
                               "--model", model_name, "--kb", os.path.join(data, "kb"), "--out", out],
                              capture_output=True, text=True, cwd=behaviour.ROOT)
        took = time.time() - started
        try:
            report = json.loads(done.stdout)
        except ValueError:
            report = {"outcome": "crash", "message": (done.stderr or done.stdout)[-300:]}
        after = None
        if report.get("outcome") == "proposal" and os.path.exists(out):
            after = open(out, encoding="utf-8", errors="surrogateescape").read()
        return report, after, took

def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    model_server.add_arguments(parser)
    parser.add_argument("--model-name", default="model", help="the model name sent to the server")
    parser.add_argument("--osito", help="a copy of Osito Panda's DASM source with a .vcsproj (see README.md)")
    parser.add_argument("--holdout", action="store_true", help="the held-out tasks: totals only")
    parser.add_argument("--runs", type=int, default=1)
    parser.add_argument("--only", help="task ids, separated by commas")
    parser.add_argument("--build", default=os.path.join(behaviour.ROOT, "build"), help="VCSIDE's build folder (vcside_guided, vcside_new)")
    parser.add_argument("--json", help="keep every report here (only the totals with --holdout)")
    parser.add_argument("--data", help="VCSIDE's data folder (default: the one beside --build, or this checkout's)")
    args = parser.parse_args()
    args.build = os.path.abspath(args.build)
    data = behaviour.data_dir(args.build, args.data)
    tool = os.path.join(args.build, "vcside_guided")
    if not os.path.isfile(tool):
        sys.exit(f"{tool} is not built")
    probe = behaviour.find_probe()
    if not probe:
        print("vcsprobe is not built: judging with the static check only (see README.md)", file=sys.stderr)
    tasks = behaviour.load_tasks(holdout=args.holdout)
    if args.only:
        tasks = [task for task in tasks if task["id"] in args.only.split(",")]
    if not args.osito:
        tasks = [task for task in tasks if task["project"] != "osito"]
    reports = []
    with tempfile.TemporaryDirectory(prefix="vcside-eval-") as base:
        problem = behaviour.make_projects(base, args.build, args.osito)
        if problem:
            sys.exit(problem)
        with model_server.Server(args, args.build) as url:
            for run in range(args.runs):
                for task in tasks:
                    report, after, took = run_task(task, base, tool, url, args.model_name, data)
                    result = behaviour.score(task, os.path.join(base, task["project"]), {task["file"]: after} if after else {}, probe)
                    if report.get("outcome") != "proposal":
                        result["why"] = result["static_why"] = report.get("outcome", "?")
                    report.update(result, task=task["id"], took=round(took, 1), run=run)
                    reports.append(report)
                    if not args.holdout:
                        print(f"{'PASS' if result['pass'] else 'FAIL'}  {task['id']:<20} {took:5.1f}s  tries {report.get('attempts', '-')}"
                              f"  {report.get('routine', '-'):<16} static {'pass' if result['static_pass'] else 'fail'}"
                              f"  {' '.join(result['why'].split())[:110]}", flush=True)
    total = len(reports)
    passed = sum(1 for report in reports if report["pass"])
    static = sum(1 for report in reports if report["static_pass"])
    seconds = sum(report["took"] for report in reports) / max(1, total)
    label = "held-out" if args.holdout else "development"
    print(f"\n{label}: {passed}/{total} passed (static check: {static}/{total}), {seconds:.1f}s per task")
    if args.holdout:
        behaviour.print_endings(behaviour.holdout_summary(reports))
    if args.json:
        kept = behaviour.holdout_summary(reports) if args.holdout else reports
        json.dump(kept, open(args.json, "w"), indent=1)
    return 0

if __name__ == "__main__":
    sys.exit(main())
