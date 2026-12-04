#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Juan Sánchez Jurado
"""Measures the knowledge-base search with no model (docs/design-assistant.md, "Search for change requests").

Change requests (search_gold.json): for each one, what `vcside_ground` puts first, against the entries that should.

  python3 tools/assistant_eval/search_eval.py --ground build/vcside_ground [--untranslated] [--show] [--json out.json]

  top-1      the first entry is one of 'first'
  top-3      one of 'first' is among the entries the panel sends (at most 3, and what fits in its characters)
  mean rank  where the best of 'first' stands in the order, with no limit of characters (11 when not in the first 10)
  also       entries of 'also' among the ones sent, of all the 'also'
  avoid      requests whose entries sent include one of 'avoid'

The Ask questions (questions.json): which entries each one gets, and whether the facts its answer must have are in them
(the 'must' expressions, matched on the block of entries instead of an answer). With --baseline, what changed since.

  python3 tools/assistant_eval/search_eval.py --ground build/vcside_ground --questions [--json now.json] [--baseline before.json]
"""
import argparse, json, os, re, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
DEPTH = 10


def ground(program, data, text):
    return json.loads(subprocess.check_output([program, data, text, "--rank", str(DEPTH)]))


def query_of(item, untranslated):
    # panel.cpp: the question as written plus its English form, when the panel translated it
    english = item.get("english", "")
    return item["text"] if untranslated or not english else item["text"] + " " + english


def score_requests(args):
    requests = json.load(open(args.gold))["requests"]
    rows = []
    for item in requests:
        found = ground(args.ground, args.data, query_of(item, args.untranslated))
        sent, ranked = found["entries"], found.get("ranked", [])
        first = item["first"]
        rank = next((i + 1 for i, entry in enumerate(ranked) if entry in first), DEPTH + 1)
        row = {"id": item["id"], "split": item.get("split", "tune"), "spanish": "english" in item, "sent": sent, "ranked": ranked,
               "top1": bool(sent) and sent[0] in first, "top3": any(entry in first for entry in sent), "rank": rank,
               "also": [entry for entry in item.get("also", []) if entry in sent], "also_total": len(item.get("also", [])),
               "avoided": [entry for entry in item.get("avoid", []) if entry in sent]}
        rows.append(row)
        if args.show or not row["top1"]:
            mark = "ok " if row["top1"] else ("3  " if row["top3"] else "-- ")
            extra = (" avoid:" + ",".join(row["avoided"])) if row["avoided"] else ""
            print(f"{mark}{row['id']:28} rank {rank:2}  sent {','.join(sent) or '(nothing)'}  want {'|'.join(first)}{extra}")

    def summary(label, subset):
        if not subset:
            return
        n = len(subset)
        also_total = sum(r["also_total"] for r in subset)
        print(f"{label:16} {n:3}  top-1 {sum(r['top1'] for r in subset):3} ({100 * sum(r['top1'] for r in subset) / n:5.1f}%)"
              f"  top-3 {sum(r['top3'] for r in subset):3} ({100 * sum(r['top3'] for r in subset) / n:5.1f}%)"
              f"  mean rank {sum(r['rank'] for r in subset) / n:5.2f}"
              f"  also {sum(len(r['also']) for r in subset)}/{also_total}  avoid {sum(bool(r['avoided']) for r in subset)}")

    print()
    summary("all", rows)
    for split in sorted({r["split"] for r in rows}):
        summary(split, [r for r in rows if r["split"] == split])
    summary("spanish", [r for r in rows if r["spanish"]])
    return rows


def score_questions(args):
    questions = json.load(open(args.questions))["questions"]
    before = {}
    if args.baseline:
        before = {r["id"]: r for r in json.load(open(args.baseline))}
    rows = []
    for item in questions:
        found = ground(args.ground, args.data, item["q"])
        fact = all(re.search(pattern, found["block"], re.I | re.S) for pattern in item["must"])
        row = {"id": item["id"], "kind": item["kind"], "entries": found["entries"], "fact": fact}
        rows.append(row)
        old = before.get(item["id"])
        changed = old is not None and (old["entries"] != row["entries"] or old["fact"] != row["fact"])
        if args.show or changed:
            note = ""
            if changed:
                note = f"   was {','.join(old['entries']) or '(nothing)'}" + ("" if old["fact"] == fact else f" fact {old['fact']} -> {fact}")
            print(f"{'ok ' if fact else '-- '}{item['kind']:10} {item['id']:22} {','.join(row['entries']) or '(nothing)'}{note}")
    print()
    for kind in ("name", "concept", "concept-es", None):
        subset = [r for r in rows if kind is None or r["kind"] == kind]
        line = f"{kind or 'all':10} facts in the entries {sum(r['fact'] for r in subset):2}/{len(subset)}"
        if before:
            old = [before[r["id"]] for r in subset if r["id"] in before]
            line += f"   before {sum(r['fact'] for r in old):2}/{len(old)}   entries changed {sum(before.get(r['id'], {}).get('entries') != r['entries'] for r in subset)}"
        print(line)
    return rows


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--ground", required=True, help="the vcside_ground program")
    parser.add_argument("--data", default=os.path.join(ROOT, "data"))
    parser.add_argument("--gold", default=os.path.join(HERE, "search_gold.json"))
    parser.add_argument("--untranslated", action="store_true", help="search the requests as written, without their English form (a model that is not sent translations)")
    parser.add_argument("--questions", nargs="?", const=os.path.join(HERE, "questions.json"), help="score the Ask questions instead")
    parser.add_argument("--baseline", help="with --questions: an earlier --json to compare with")
    parser.add_argument("--show", action="store_true", help="print every row, not only the misses and changes")
    parser.add_argument("--json", help="write the rows as JSON")
    args = parser.parse_args()
    rows = score_questions(args) if args.questions else score_requests(args)
    if args.json:
        json.dump(rows, open(args.json, "w"), indent=1, ensure_ascii=False)


if __name__ == "__main__":
    sys.exit(main())
