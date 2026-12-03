#!/usr/bin/env python3
"""Emit the working directory and argv to syntax-check one file.

Used by tools/lumen/fast_build.sh --check:

  compile_command.py <compile_commands.json> <source> [-- extra clang flags...]

The first NUL-terminated record on stdout is the directory gn recorded for the
file (relative paths in the command are resolved from there); every following
record is one argument of the rewritten command. Records are NUL-separated
rather than newline-separated so that shell quoting in the recorded command
cannot change how the argument list splits.

The rewrite drops what only matters to the real build - -c, -o, -MMD/-MF and
the other dependency-file flags, and the source file itself - and appends
-fsyntax-only plus the source, so the compiler sees the same include paths,
defines, sysroot and --target as ninja would give it.
"""

import json
import os
import shlex
import sys

# clang/gcc flags that write a file; the argument after each one goes too.
WRITES_PAIR = {"-o", "-MF", "-MT", "-MQ", "-MJ", "--serialize-diagnostics"}
# Dependency-only flags: no meaning for a check that produces no object.
DEP_ONLY = {"-c", "-M", "-MM", "-MD", "-MMD", "-MP"}


def die(message):
    sys.stderr.write("fast_build: " + message + "\n")
    raise SystemExit(1)


def norm(path):
    return os.path.normpath(path)


def main(argv):
    if len(argv) < 3:
        die("usage: compile_command.py <compile_commands.json> <source> [-- flags]")
    ccdb, src = argv[1], argv[2]
    if src.startswith("//"):
        # Accept a GN label-style path as well as a filesystem one.
        src = src[2:]
    sep = argv.index("--") if "--" in argv else len(argv)
    extra = argv[sep + 1 :]

    if not os.path.isfile(ccdb):
        die("%s not found - run tools/lumen/fast_build.sh once to generate it" % ccdb)
    try:
        with open(ccdb, encoding="utf-8") as handle:
            entries = json.load(handle)
    except (OSError, ValueError) as exc:
        die("cannot read %s: %s" % (ccdb, exc))

    src_abs = os.path.abspath(src)
    src_rel = norm(src)

    matches = []
    for entry in entries:
        path = entry.get("file")
        if not path:
            continue
        # "file" is normally relative to "directory", but some generators write
        # it relative to the checkout root; accept either reading.
        directory = entry.get("directory") or "."
        absolute = norm(os.path.abspath(os.path.join(directory, path)))
        if absolute == src_abs or absolute.endswith(os.sep + src_rel):
            matches.append((absolute, entry))

    if not matches:
        base = os.path.basename(src_rel)
        near = sorted(
            {
                norm(entry["file"])
                for entry in entries
                if os.path.basename(entry.get("file") or "") == base
            }
        )
        message = "no compile command for %s in %s" % (src, ccdb)
        if near:
            message += "; that file name is compiled as: " + ", ".join(near[:5])
        die(message)

    absolute, entry = matches[0]
    if len(matches) > 1:
        # One file, several toolchains (host vs target, v8 snapshot): the first
        # entry is the default toolchain, which is the interesting one here.
        sys.stderr.write(
            "fast_build: %d compile commands for %s, using the first\n"
            % (len(matches), src)
        )

    argv_out = entry.get("arguments")
    if argv_out:
        argv_out = list(argv_out)
    else:
        # Older gn writes one shell string; the checkout has no paths with
        # quoting that shlex would not round-trip (Linux-only target).
        argv_out = shlex.split(entry.get("command") or "")
    if not argv_out:
        die("compile command for %s is empty" % src)

    # Drop a leading compiler wrapper (ccache, sccache, cc_wrapper.py, distcc):
    # the interesting part starts at the compiler itself.
    is_clang = False
    for index, token in enumerate(argv_out):
        base = os.path.basename(token)
        if "clang" in base or base in ("g++", "gcc", "c++", "cc"):
            argv_out = argv_out[index:]
            is_clang = "clang" in base
            break

    path = entry["file"]
    directory = entry.get("directory") or "."
    path_forms = {norm(path), norm(absolute)}
    rewritten = []
    index = 0
    while index < len(argv_out):
        token = argv_out[index]
        index += 1
        if token in DEP_ONLY:
            continue
        if token in WRITES_PAIR:
            index += 1
            continue
        # Attached form of -o<object>, e.g. -oobj/foo.o.
        if token.startswith("-o") and len(token) > 2 and ("/" in token or token.endswith(".o")):
            continue
        # The source as gn records it: relative to the build directory
        # (../../ui/gfx/x.cc), to the checkout root, or absolute. The last test
        # also catches a bare argument that names the same file by another
        # relative route, which the -fsyntax-only path below replaces.
        if (
            norm(token) in path_forms
            or norm(os.path.abspath(os.path.join(directory, token))) == absolute
            or (not token.startswith("-") and os.path.basename(token) == os.path.basename(path))
        ):
            continue
        rewritten.append(token)

    if is_clang:
        # The recorded command carries -Werror-style flags plus linker/assembler
        # arguments that a syntax-only run does not use; clang would warn about
        # them unless told not to.
        rewritten += ["-Wno-unused-command-line-argument"]
    rewritten += extra
    rewritten += ["-fsyntax-only", path]

    records = [os.path.abspath(directory)] + rewritten
    out = sys.stdout.buffer
    for record in records:
        out.write(record.encode("utf-8") + b"\0")
    out.flush()
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
