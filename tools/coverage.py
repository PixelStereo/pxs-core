#!/usr/bin/env python3
"""Line coverage of pxs-core's own sources (src/ and include/), from a build made with --coverage whose tests have run.

    cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS="--coverage -O0" && cmake --build build && ctest --test-dir build
    tools/coverage.py build --min 90

Runs gcov over every object, keeps for each line the highest count any object gave it (a header is compiled into many), and prints the
total and the least covered files. Exit status 1 when the total is under --min.
"""
import argparse
import glob
import gzip
import json
import os
import subprocess
import sys


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("build", help="the build directory")
    ap.add_argument("--min", type=float, default=0.0, help="the least total coverage accepted, in percent")
    ap.add_argument("--worst", type=int, default=12, help="how many of the least covered files to list")
    args = ap.parse_args()

    root = os.path.realpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
    build = os.path.realpath(args.build)
    for note in glob.glob(os.path.join(build, "**", "*.gcno"), recursive=True):
        subprocess.run(["gcov", "--json-format", note], cwd=os.path.dirname(note), capture_output=True, check=False)

    lines = {}  # file -> {line: highest count}
    for report in glob.glob(os.path.join(build, "**", "*.gcov.json.gz"), recursive=True):
        with gzip.open(report) as handle:
            data = json.load(handle)
        for entry in data.get("files", []):
            path = entry["file"]
            if not os.path.isabs(path):
                path = os.path.join(data.get("current_working_directory", ""), path)
            path = os.path.realpath(path)
            relative = os.path.relpath(path, root)
            if relative.startswith("..") or not relative.split(os.sep)[0] in ("src", "include"):
                continue
            counts = lines.setdefault(relative, {})
            for line in entry["lines"]:
                counts[line["line_number"]] = max(counts.get(line["line_number"], 0), line["count"])

    if not lines:
        print("no coverage data: was the build made with --coverage, and did the tests run?", file=sys.stderr)
        return 2
    total = sum(len(c) for c in lines.values())
    covered = sum(1 for c in lines.values() for n in c.values() if n > 0)
    percent = 100.0 * covered / total
    print(f"{len(lines)} files, {covered}/{total} lines covered: {percent:.1f} %")
    worst = sorted(((sum(1 for n in c.values() if n > 0) / len(c), len(c), f) for f, c in lines.items() if len(c) >= 40))
    print("least covered (files of 40 lines or more):")
    for fraction, count, name in worst[: args.worst]:
        print(f"  {100 * fraction:5.1f} %  {count:5d} lines  {name}")
    if percent < args.min:
        print(f"under the {args.min:.1f} % asked for", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
