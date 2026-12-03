#!/usr/bin/env python3
"""Turn a compile_commands.json entry into a -fsyntax-only check.

Used by tools/lumen/fast_build.sh --check:

  compile_command.py <compile_commands.json> <source> [-- flags]

Print the absolute working directory and then one NUL-terminated argv record
per argument, for checking that one file. The shell reads the records into an
array, so quoting in the recorded command can never re-split an argument.

The command drops what only matters to a real build - -c, -o, -MMD/-MF and the
dependency-file flags, and the source argument itself - and appends
-fsyntax-only, so the compiler sees the same include paths, defines, sysroot
and --target as ninja would give it.
"""

import json
import os
import shlex
import sys

# Flags that write a file; the argument after each one goes too.
WRITES_PAIR = {"-o", "-MF", "-MT", "-MQ", "-MJ", "--serialize-diagnostics"}
# Dependency-only flags: no meaning for a check that produces no object.
DEP_ONLY = {"-c", "-M", "-MM", "-MD", "-MMD", "-MP"}


def die(message):
    sys.stderr.write("fast_build: " + message + "\n")
    raise SystemExit(1)


def norm(path):
    return os.path.normpath(path)


def load_entries(ccdb):
    if not os.path.isfile(ccdb):
        die("%s not found - run tools/lumen/fast_build.sh once to generate it" % ccdb)
    try:
        with open(ccdb, encoding="utf-8") as handle:
            entries = json.load(handle)
    except (OSError, ValueError) as exc:
        die("cannot read %s: %s" % (ccdb, exc))
    if not isinstance(entries, list) or not entries:
        die("%s has no compile commands" % ccdb)
    return entries


def syntax_argv(entry, extra):
    """(working directory, argv without the source) for a syntax-only run."""
    argv = entry.get("arguments")
    if argv:
        argv = list(argv)
    else:
        # Older gn writes one shell string; the checkout has no paths with
        # quoting that shlex would not round-trip (Linux-only target).
        argv = shlex.split(entry.get("command") or "")
    if not argv:
        die("compile command for %s is empty" % entry.get("file"))

    # Drop a leading compiler wrapper (ccache, sccache, cc_wrapper.py, distcc):
    # the interesting part starts at the compiler itself.
    is_clang = False
    for index, token in enumerate(argv):
        base = os.path.basename(token)
        if "clang" in base or base in ("g++", "gcc", "c++", "cc"):
            argv = argv[index:]
            is_clang = "clang" in base
            break

    directory = os.path.abspath(entry.get("directory") or ".")
    path = entry["file"]
    absolute = norm(os.path.join(directory, path))
    path_forms = {norm(path), absolute}

    rewritten = []
    index = 0
    while index < len(argv):
        token = argv[index]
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
        # relative route, which the source passed below replaces.
        if (
            norm(token) in path_forms
            or norm(os.path.abspath(os.path.join(directory, token))) == absolute
            or (not token.startswith("-") and os.path.basename(token) == os.path.basename(path))
        ):
            continue
        rewritten.append(token)

    if is_clang:
        # The recorded command carries -Werror-style flags plus linker and
        # assembler arguments that a syntax-only run does not use; clang warns
        # about them unless told not to.
        rewritten += ["-Wno-unused-command-line-argument"]
    rewritten += extra
    return directory, rewritten


def check_one(opts, extra):
    """Print the directory, then the argv records, for one source file."""
    src = opts[1] if len(opts) > 1 else None
    if not src:
        die("usage: compile_command.py <compile_commands.json> <source> [-- flags]")
    if src.startswith("//"):
        # Accept a GN label-style path as well as a filesystem one.
        src = src[2:]
    entries = load_entries(opts[0])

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
        message = "no compile command for %s in %s" % (src, opts[0])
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

    directory, flags = syntax_argv(entry, extra)
    argv = list(flags) + ["-fsyntax-only", entry["file"]]
    out = sys.stdout.buffer
    for record in [directory] + argv:
        out.write(record.encode("utf-8") + b"\0")
    out.flush()
    return 0


def main(argv):
    args = argv[1:]
    if "--" in args:
        sep = args.index("--")
        args, extra = args[:sep], args[sep + 1 :]
    else:
        extra = []

    if not args or args[0].startswith("-"):
        die("usage: compile_command.py <compile_commands.json> <source> [-- flags]")
    return check_one(args, extra)


if __name__ == "__main__":
    sys.exit(main(sys.argv))
