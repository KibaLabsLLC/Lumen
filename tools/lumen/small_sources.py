#!/usr/bin/env python3
"""List build targets for small C++ source files in compile_commands.json.

Used by tools/lumen/fast_build.sh to warm ccache before the main build:

  small_sources.py <compile_commands.json> <out_dir> <max_kb>

Print one build target per line (the object path relative to <out_dir>) for
every C++ source file in the compile database whose size is at most <max_kb>
KiB. Files inside <out_dir> are skipped because they are generated build
outputs, not source files.
"""

import json
import os
import shlex
import sys

CPP_SUFFIXES = (".cc", ".cpp", ".cxx", ".c++")


def die(message):
    sys.stderr.write("fast_build: " + message + "\n")
    raise SystemExit(1)


def load_entries(ccdb):
    if not os.path.isfile(ccdb):
        die("%s not found" % ccdb)
    try:
        with open(ccdb, encoding="utf-8") as handle:
            entries = json.load(handle)
    except (OSError, ValueError) as exc:
        die("cannot read %s: %s" % (ccdb, exc))
    if not isinstance(entries, list):
        die("%s is not a compile command list" % ccdb)
    return entries


def command_argv(entry):
    argv = entry.get("arguments")
    if argv:
        return list(argv)
    try:
        return shlex.split(entry.get("command") or "")
    except ValueError:
        return []


def output_path(entry, argv):
    out = entry.get("output")
    if isinstance(out, str) and out:
        return out
    for index, token in enumerate(argv):
        if token == "-o" and index + 1 < len(argv):
            return argv[index + 1]
        if token.startswith("-o") and len(token) > 2:
            if token.endswith(".o") or token.endswith(".obj"):
                return token[2:]
    return None


def main(argv):
    if len(argv) != 4:
        die("usage: small_sources.py <compile_commands.json> <out_dir> <max_kb>")
    ccdb, out_dir, max_kb_text = argv[1], argv[2], argv[3]
    try:
        max_kb = int(max_kb_text)
    except ValueError:
        die("max_kb must be an integer: %s" % max_kb_text)
    if max_kb < 0:
        die("max_kb must not be negative")

    out_abs = os.path.abspath(out_dir)
    max_bytes = max_kb * 1024
    targets = set()

    for entry in load_entries(ccdb):
        path = entry.get("file")
        if not path:
            continue
        directory = os.path.abspath(entry.get("directory") or ".")
        source_forms = [
            os.path.normpath(os.path.join(directory, path)),
            os.path.normpath(os.path.abspath(path)),
        ]
        source = next((p for p in source_forms if os.path.isfile(p)), source_forms[0])
        if not source.lower().endswith(CPP_SUFFIXES):
            continue
        if source == out_abs or source.startswith(out_abs + os.sep):
            continue
        try:
            if os.path.getsize(source) > max_bytes:
                continue
        except OSError:
            continue

        out = output_path(entry, command_argv(entry))
        if not out:
            continue
        out_abs_file = os.path.normpath(os.path.join(directory, out))
        if out_abs_file == out_abs or out_abs_file.startswith(out_abs + os.sep):
            target = os.path.relpath(out_abs_file, out_abs)
        else:
            target = out_abs_file
        targets.add(target.replace(os.sep, "/"))

    for target in sorted(targets):
        sys.stdout.write(target + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
