#!/usr/bin/env python3
"""Describe what changed in the PixelStereo submodules between two releases.

Usage: notes.py OWNER/REPO TAG [PREVIOUS_TAG]
Prints Markdown, or nothing when no PixelStereo submodule moved. Needs gh.
"""
import base64
import configparser
import json
import re
import subprocess
import sys

OWNER = "PixelStereo"


def api(path):
    return json.loads(subprocess.check_output(["gh", "api", path], text=True))


def version(tag):
    return tuple(int(n) for n in re.findall(r"\d+", tag))


def previous_release(repo, tag):
    releases = api(f"repos/{repo}/releases?per_page=100")
    older = [r["tag_name"] for r in releases
             if not r["draft"] and not r["prerelease"] and version(r["tag_name"]) < version(tag)]
    return max(older, key=version, default=None)


def submodules(repo, ref):
    """{PixelStereo repository name: pinned commit} at ref."""
    root = api(f"repos/{repo}/contents?ref={ref}")
    if not any(e["name"] == ".gitmodules" for e in root):
        return {}
    config = configparser.ConfigParser()
    content = api(f"repos/{repo}/contents/.gitmodules?ref={ref}")["content"]
    config.read_string(base64.b64decode(content).decode().replace("\t", ""))
    pins = {}
    for section in config.sections():
        url = config[section]["url"]
        match = re.search(rf"[/:]{OWNER}/([\w.-]+?)(?:\.git)?/?$", url)
        if match:
            entry = api(f"repos/{repo}/contents/{config[section]['path']}?ref={ref}")
            pins[match.group(1)] = entry["sha"]
    return pins


def changes(name, old, new):
    """Subjects of the commits on the main line from old to new, newest first."""
    path = f"repos/{OWNER}/{name}/compare/{old}...{new}?per_page=100"
    compare = api(path)
    if compare["status"] != "ahead":
        return []
    page, found = 1, compare["commits"]
    while len(found) < compare["total_commits"]:
        page += 1
        found = found + api(f"{path}&page={page}")["commits"]
    commits = {c["sha"]: c for c in found}
    subjects, sha = [], new
    while sha in commits:
        commit = commits[sha]
        subject = commit["commit"]["message"].splitlines()[0]
        # Submodule bumps are described by their own section
        if not re.match(r"Merge |Update pxs-[\w-]+ to [0-9a-f]+", subject):
            # A bare #12 would link to the releasing repository
            subjects.append(re.sub(r"(?<![\w/])#(\d+)", rf"{OWNER}/{name}#\1", subject))
        sha = commit["parents"][0]["sha"] if commit["parents"] else None
    return subjects


def describe(before, after, seen):
    sections = []
    for name, new in after.items():
        old = before.get(name)
        if not old or old == new or (name, old, new) in seen:
            continue
        seen.add((name, old, new))
        subjects = changes(name, old, new)
        lines = [f"### {name}", ""]
        lines += [f"- {s}" for s in subjects]
        link = f"https://github.com/{OWNER}/{name}/compare/{old[:12]}...{new[:12]}"
        lines += ["", f"[All {name} changes]({link})"]
        sections.append("\n".join(lines))
        nested = f"{OWNER}/{name}"
        sections += describe(submodules(nested, old), submodules(nested, new), seen)
    return sections


def main():
    repo, tag = sys.argv[1], sys.argv[2]
    previous = sys.argv[3] if len(sys.argv) > 3 else previous_release(repo, tag)
    if previous:
        sections = describe(submodules(repo, previous), submodules(repo, tag), set())
        if sections:
            # Folded by default: it is often longer than the release's own changes
            print("\n\n".join(["<details>\n<summary>Library updates</summary>", *sections, "</details>"]))


if __name__ == "__main__":
    main()
