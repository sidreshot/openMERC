#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Independently check the reviewed openMERC OMG2 widening table against public C++ declarations.
# This is a verifier, not the historical generator or a statement of legal provenance.
# Review scope and reproduction: docs/impl/LEGAL-tables.md.
import argparse
import hashlib
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys

REVIEW_ID = "openmerc-save-layout-v1"
TABLE = "game/src/save/save_i386_layout.h"
TABLE_SHA256 = "32892fe6d627eeacff91846a31399dc375e74ebbdae81934b24515046cb350dd"
# All non-system headers reported by Clang -MM for the assertion translation unit.
INPUTS = (
    "engine/src/common/header/om_platform.h",
    "game/src/g_local.h",
    "game/src/ghoul.h",
    "game/src/player_api.h",
    "game/src/q_shared.h",
    "game/src/sof_game.h",
    "game/src/sof_layout.h",
)
INPUTS_SHA256 = "ab44b2c4c2a9c360352c33c853abeac294ca4e53a21af72e3080246dbc53de33"
RECORDS = (("Edict", "edict_t", 197, 1176, 1472),
           ("Client", "gclient_t", 202, 2384, 2440),
           ("Level", "level_locals_t", 56, 780, 888))
# These six spans copy the field plus ABI padding up to the following field.
PADDING = {"gclient_t.pm_set_team": 1, "gclient_t.pm_crouched": 2,
           "gclient_t.pm_lean_out": 3, "gclient_t.pm_rebuild": 2,
           "gclient_t.lean_on": 3, "level_locals_t.materialflags": 2}
ROW = re.compile(r"\s*\{(\d+), (\d+), (\d+), ([01])\}, /\* ([A-Za-z_]\w*(?:\.[A-Za-z_]\w*)*) \*/")


class VerificationError(Exception):
    pass


def inputs_digest(root):
    digest = hashlib.sha256()
    for rel in INPUTS:
        digest.update(rel.encode("utf-8") + b"\0" + (root / rel).read_bytes() + b"\0")
    return digest.hexdigest()


def assertion_source(text, pointer_size):
    """Expected values come from the table; actual values come from C++ declarations."""
    source = ['#include "game/src/g_local.h"', '#include <stddef.h>',
              'template<class T> struct P { enum { value=0 }; };',
              'template<class T> struct P<T*> { enum { value=1 }; };',
              'template<class T, unsigned long N> struct P<T[N]> { enum { value=P<T>::value }; };',
              f'static_assert(sizeof(void*) == {pointer_size}, "ABI pointer size");']
    for table, record, count, size32, size64 in RECORDS:
        block = re.search(r"kWiden" + table + r"\[\] = \{\n(.*?)\n\};", text, re.S)
        if not block:
            raise VerificationError("missing widening record: " + table)
        rows = [ROW.fullmatch(line) for line in block[1].splitlines()]
        if len(rows) != count or not all(rows):
            raise VerificationError("unknown row syntax/count in " + table)
        rows = [row.groups() for row in rows]
        fields = [row[4] for row in rows]
        if len(set(fields)) != count:
            raise VerificationError("duplicate field in " + table)
        size = size32 if pointer_size == 4 else size64
        source.append(f'static_assert(sizeof({record}) == {size}, "size {record}");')
        for i, (src, dst, n, ptr, field) in enumerate(rows):
            offset = src if pointer_size == 4 else dst
            span = int(n) * pointer_size if int(ptr) else int(n)
            name = record + "." + field
            padding = PADDING.get(name, 0)
            next_field = f"offsetof({record}, {fields[i+1]})" if i+1 < count else f"sizeof({record})"
            source.extend([
                f'static_assert(offsetof({record}, {field}) == {offset}, "offset {name}");',
                f'static_assert(sizeof((({record}*)0)->{field}) + {padding} == {span}, "span {name}");',
                f'static_assert(offsetof({record}, {field}) + {span} <= {next_field}, "boundary {name}");',
                f'static_assert(P<decltype((({record}*)0)->{field})>::value == {ptr}, "pointer {name}");',
            ])
            if padding:
                source.append(f'static_assert(offsetof({record}, {field}) + {span} == {next_field}, "padding {name}");')
    # The image length 1124 is a format convention, not sizeof(edict_t).
    # Link-hole positions, unlike that convention, are independently compiler checked.
    if pointer_size == 4:
        source.extend(['static_assert(offsetof(edict_t, area_prev) == 128, "link start");',
                       'static_assert(offsetof(edict_t, svflags) == 280, "link end");'])
    return "\n".join(source) + "\n"


def run_compiler(command, root, source):
    try:
        result = subprocess.run(command, cwd=root, input=source, text=True, capture_output=True, timeout=60)
    except (OSError, subprocess.TimeoutExpired) as exc:
        raise VerificationError(f"cannot run {shlex.join(command)}: {exc}") from exc
    if result.returncode:
        raise VerificationError(f"command failed ({result.returncode}): {shlex.join(command)}\n"
                                + result.stderr.strip())
    return result.stdout


def verify(root, clang="clang++"):
    root = Path(root).resolve()
    try:
        data = (root / TABLE).read_bytes()
        digest = hashlib.sha256(data).hexdigest()
        if digest != TABLE_SHA256:
            raise VerificationError(f"unreviewed table SHA-256 {digest}; expected {TABLE_SHA256}")
        if inputs_digest(root) != INPUTS_SHA256:
            raise VerificationError("reviewed source-header fingerprint changed; re-review inputs, do not auto-update the digest")
        compiler = shutil.which(clang)
        if not compiler:
            raise VerificationError("Clang C++ compiler not found; install clang and Linux x86/x86-64 development headers")
        version = run_compiler([compiler, "--version"], root, "").splitlines()[0]
        if "clang version" not in version.lower():
            raise VerificationError("expected Clang C++ compiler, got: " + version)
        commands = []
        for target, pointer_size in (("i386-pc-linux-gnu", 4), ("x86_64-pc-linux-gnu", 8)):
            command = [compiler, "--target=" + target, "-x", "c++", "-std=c++17", "-I."]
            source = assertion_source(data.decode("utf-8"), pointer_size)
            deps = run_compiler(command + ["-MM", "-MT", "layout", "-"], root, source)
            deps = shlex.split(deps.replace("\\\n", " ").split(":", 1)[1])
            actual = {(root / dep).resolve().relative_to(root).as_posix() for dep in deps}
            if actual != set(INPUTS):
                raise VerificationError(f"{target}: unreviewed header dependency set: {sorted(actual)}")
            check = command + ["-fsyntax-only", "-"]
            run_compiler(check, root, source)
            commands.append(shlex.join(check))
        # Do not accept inputs changed during the two compiler invocations.
        if hashlib.sha256((root / TABLE).read_bytes()).hexdigest() != digest or inputs_digest(root) != INPUTS_SHA256:
            raise VerificationError("reviewed inputs changed during verification")
        return {"review": REVIEW_ID, "table_sha256": digest, "inputs_sha256": INPUTS_SHA256,
                "compiler": version, "commands": commands,
                "result": "455 entries; offsets, pointer kinds, spans, padding and record sizes verified on i386/x86_64"}
    except (OSError, ValueError, IndexError) as exc:
        raise VerificationError("cannot verify reviewed source inputs: " + str(exc)) from exc


def main():
    parser = argparse.ArgumentParser(description=__doc__ or "Verify the reviewed OMG2 layout; never rewrite it.")
    parser.add_argument("root", nargs="?", default=str(Path(__file__).resolve().parents[1]))
    parser.add_argument("--clang", default="clang++", help="Clang C++ executable (default: clang++)")
    args = parser.parse_args()
    try:
        result = verify(args.root, args.clang)
    except VerificationError as exc:
        print("FAIL save-layout review: " + str(exc), file=sys.stderr)
        print("See docs/impl/LEGAL-tables.md; no review fingerprint is updated automatically.", file=sys.stderr)
        return 1
    for key, value in result.items():
        print(key + ": " + ("\n  ".join(value) if isinstance(value, list) else value))
    return 0


if __name__ == "__main__":
    sys.exit(main())
