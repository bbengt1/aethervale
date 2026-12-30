#!/usr/bin/env python3
"""Fail when a UE build log has compiler or UnrealHeaderTool diagnostics attributable to client-ue/Source.

Usage: python3 scripts/check_ue_warnings.py <build-log> [--source-prefix client-ue/Source/]

A warning is attributable to our code when the warning line itself, or any line
in its diagnostic block, names a path under client-ue/Source/. The block is the
warning line plus everything after it up to the next warning or error line, or
the next line that is not part of the diagnostic (a source excerpt "  12 | ...",
a caret line "     |  ^", a "note:" line and an "In file included from" line all
belong to the block). This catches clang warnings that are reported at an engine
header but caused by our code, for example:

    .../Engine/Source/Runtime/CoreUObject/Public/Templates/Casts.h:156:6: warning: ...
    ...
    .../client-ue/Source/AethervaleClient/Private/AethervaleLyraTests.cpp:882:65: note: in instantiation of ... requested here

Warnings whose whole block only names engine (or other non-Source) paths pass.
Diagnostics labeled "error" count too, notably the UnrealHeaderTool/IWYU
messages "path(1): error: Expected X.h to be first header included.", which do
not fail the build but come from our sources.
Recognized formats: clang/GCC "path:line[:col]: warning|error:", MSVC
"path(line[,col]): warning|error C4996:", and UBT/UHT "path(line): warning|error:".
Exit status: 0 clean, 1 warnings found in our sources, 2 usage or unreadable log.
"""

from __future__ import annotations

import argparse
import re
import sys
from dataclasses import dataclass, field

ANSI_RE = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")

# clang/GCC: "path:line:col: warning: msg" (column optional)
CLANG_WARN_RE = re.compile(r"^(?P<path>.+?):(?P<line>\d+)(?::(?P<col>\d+))?:\s+warning:\s")
# MSVC: "path(line): warning C4996: msg" or "path(line,col): warning C4996: msg".
# Also matches UBT-style "path(line): warning: msg".
MSVC_WARN_RE = re.compile(
    r"^(?P<path>.+?)\((?P<line>\d+)(?:,\s*(?P<col>\d+))?\)\s*:\s+warning(?:\s+(?P<code>C\d+))?\s*:"
)
CLANG_ERROR_RE = re.compile(r"^.+?:\d+(?::\d+)?:\s+(?:fatal\s+)?error:\s")
MSVC_ERROR_RE = re.compile(r"^.+?\(\d+(?:,\s*\d+)?\)\s*:\s+(?:fatal\s+)?error(?:\s+C\d+)?\s*:")

NOTE_RE = re.compile(r"(?:^|:\d+(?::\d+)?|\(\d+(?:,\s*\d+)?\))\s*:?\s*note:\s|^\s*note:\s")
INCLUDED_FROM_RE = re.compile(r"^\s*(?:In file included from|\s+from)\s")
# Source excerpt and caret lines printed under a diagnostic.
EXCERPT_RE = re.compile(r"^\s*\d*\s*\|")
# MSVC template instantiation context lines.
MSVC_CONTEXT_RE = re.compile(r"^\s+(?:see reference to|with\b|\[|\])")


def strip_ansi(text: str) -> str:
    return ANSI_RE.sub("", text)


def is_warning(line: str) -> bool:
    return bool(CLANG_WARN_RE.match(line) or MSVC_WARN_RE.match(line))


CLANG_DIAG_RE = re.compile(r"^(?P<path>.+?):(?P<line>\d+)(?::(?P<col>\d+))?:\s+(?:warning|error|fatal error):\s")
MSVC_DIAG_RE = re.compile(
    r"^(?P<path>.+?)\((?P<line>\d+)(?:,\s*(?P<col>\d+))?\)\s*:\s+(?:warning|error|fatal error)(?:\s+[A-Z]+\d+)?\s*:"
)


def is_diagnostic(line: str) -> bool:
    """A compiler/UHT warning or error line (starts a diagnostic block)."""
    return bool(CLANG_DIAG_RE.match(line) or MSVC_DIAG_RE.match(line))


def is_error(line: str) -> bool:
    return bool(CLANG_ERROR_RE.match(line) or MSVC_ERROR_RE.match(line))


def is_continuation(line: str) -> bool:
    if line.strip() == "":
        return False
    return bool(
        NOTE_RE.search(line)
        or EXCERPT_RE.match(line)
        or INCLUDED_FROM_RE.match(line)
        or MSVC_CONTEXT_RE.match(line)
    )


@dataclass
class Warning:
    line_no: int
    text: str
    block: list[str] = field(default_factory=list)

    def our_lines(self, needle: str) -> list[str]:
        hits = []
        for entry in [self.text, *self.block]:
            if needle in entry.replace("\\", "/"):
                hits.append(entry)
        return hits


def find_warnings(lines: list[str]) -> list[Warning]:
    warnings: list[Warning] = []
    i = 0
    n = len(lines)
    while i < n:
        line = lines[i]
        if not is_diagnostic(line):
            i += 1
            continue
        warning = Warning(line_no=i + 1, text=line)
        j = i + 1
        while j < n:
            nxt = lines[j]
            if is_diagnostic(nxt):
                break
            if not is_continuation(nxt):
                break
            warning.block.append(nxt)
            j += 1
        warnings.append(warning)
        i = j if j > i + 1 else i + 1
    return warnings


def check(text: str, source_prefix: str = "client-ue/Source/") -> tuple[list[Warning], list[Warning]]:
    needle = source_prefix.replace("\\", "/")
    lines = [strip_ansi(l).rstrip("\r") for l in text.split("\n")]
    warnings = find_warnings(lines)
    ours = [w for w in warnings if w.our_lines(needle)]
    return warnings, ours


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("log", help="captured UE build log")
    parser.add_argument("--source-prefix", default="client-ue/Source/", help="path segment that marks our sources")
    args = parser.parse_args(argv)

    try:
        with open(args.log, "r", encoding="utf-8", errors="replace") as fh:
            text = fh.read()
    except OSError as exc:
        print(f"check_ue_warnings: cannot read {args.log}: {exc}", file=sys.stderr)
        return 2

    warnings, ours = check(text, args.source_prefix)
    print(f"check_ue_warnings: {len(warnings)} compiler/UHT warning or error diagnostic(s) in {args.log}; "
          f"{len(ours)} attributable to {args.source_prefix}")
    if not ours:
        print("check_ue_warnings: OK, no compiler or UHT warnings/errors from our sources.")
        return 0

    print(f"check_ue_warnings: FAIL, compiler or UHT warnings/errors attributable to {args.source_prefix}:")
    for w in ours:
        print(f"--- log line {w.line_no} ---")
        print(w.text)
        for entry in w.block:
            print(entry)
    return 1


if __name__ == "__main__":
    sys.exit(main())
