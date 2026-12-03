#!/usr/bin/env python3
"""Turn compile_commands.json entries into -fsyntax-only checks.

Two modes, both used by tools/lumen/fast_build.sh:

  compile_command.py <compile_commands.json> <source> [-- flags]
      Print the absolute working directory and then one NUL-terminated argv
      record per argument, for checking that one file. The shell reads the
      records into an array, so shell quoting in the recorded command can never
      re-split an argument.

  compile_command.py --tree <compile_commands.json> [--known-outputs FILE]
                     [--jobs N] [-- flags]
      Check every C/C++ translation unit in the database in parallel and stop
      at the first file that fails, printing that compiler's diagnostics. A
      file whose only error is a header that ninja has not generated yet
      (listed in FILE, the output of `ninja -t targets all`) is counted as
      skipped instead: gn gen does not build generated headers, so treating
      those as breakage would fail every tree check.

Both modes drop what only matters to a real build - -c, -o, -MMD/-MF and the
other dependency-file flags, and the source argument itself - and append
-fsyntax-only plus the source, so the compiler sees the same include paths,
defines, sysroot and --target as ninja would give it.
"""

import concurrent.futures
import json
import os
import re
import shlex
import subprocess
import sys
import time

# Flags that write a file; the argument after each one goes too.
WRITES_PAIR = {"-o", "-MF", "-MT", "-MQ", "-MJ", "--serialize-diagnostics"}
# Dependency-only flags: no meaning for a check that produces no object.
DEP_ONLY = {"-c", "-M", "-MM", "-MD", "-MMD", "-MP"}

# clang says "'gen/x.h' file not found", gcc says "gen/x.h: No such file ...".
NOT_FOUND_PATTERNS = (
    re.compile(r"fatal error: '([^']+)' file not found"),
    re.compile(r"fatal error: ([^\n:]+): No such file or directory"),
)

# Only these are handed to the C/C++ front end; .S/.asm and friends are built
# by different rules and would fail -fsyntax-only for the wrong reason.
C_FAMILY = {".c", ".cc", ".cpp", ".cxx", ".m", ".mm"}

PROGRESS_SECONDS = 5.0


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
    """(working directory, argv) that syntax-checks the entry's source."""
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
        # relative route, which the -fsyntax-only path below replaces.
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
    rewritten += ["-fsyntax-only", path]
    return directory, rewritten


def run_argv(directory, argv):
    try:
        proc = subprocess.run(
            argv,
            cwd=directory,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            errors="replace",
        )
    except OSError as exc:
        return directory, argv, 127, "fast_build: cannot run %s: %s" % (argv[0], exc)
    return directory, argv, proc.returncode, proc.stdout


def missing_headers(output):
    names = []
    for pattern in NOT_FOUND_PATTERNS:
        names.extend(pattern.findall(output))
    return [name.strip() for name in names if name.strip()]


class KnownOutputs:
    """Paths ninja can produce, read from `ninja -t targets all`."""

    def __init__(self, path):
        self.by_base = {}
        if not path or not os.path.isfile(path):
            return
        with open(path, encoding="utf-8", errors="replace") as handle:
            for line in handle:
                target = line.split(":", 1)[0].strip()
                if not target or " " in target:
                    continue
                self.by_base.setdefault(os.path.basename(target), []).append(target)

    def covers(self, headers):
        """True when every missing header is an output ninja will write."""
        if not headers:
            return False
        for header in headers:
            candidates = self.by_base.get(os.path.basename(header))
            if not candidates:
                return False
            if not any(
                candidate == header or candidate.endswith("/" + header)
                for candidate in candidates
            ):
                return False
        return True


def check_one(opts, extra):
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

    directory, argv = syntax_argv(entry, extra)
    out = sys.stdout.buffer
    for record in [directory] + argv:
        out.write(record.encode("utf-8") + b"\0")
    out.flush()
    return 0


def check_tree(opts, extra, known_outputs_path, jobs):
    entries = load_entries(opts[0])
    known = KnownOutputs(known_outputs_path)

    plans = []
    seen = set()
    other = 0
    for entry in entries:
        path = entry.get("file")
        if not path:
            continue
        if os.path.splitext(path)[1] not in C_FAMILY:
            other += 1
            continue
        directory = entry.get("directory") or "."
        key = norm(os.path.abspath(os.path.join(directory, path)))
        if key in seen:
            # Same translation unit in another toolchain; checking the first is
            # enough to find a broken include or a bad signature.
            continue
        seen.add(key)
        plans.append(syntax_argv(entry, extra))

    total = len(plans)
    if not total:
        die("%s has no C/C++ translation units to check" % opts[0])

    workers = jobs if jobs > 0 else (os.cpu_count() or 2)
    workers = max(1, min(workers, 64))
    sys.stderr.write(
        "fast_build: tree check: %d translation units, %d jobs%s\n"
        % (total, workers, ", %d non-C/C++ skipped" % other if other else "")
    )

    started = time.time()
    last_report = started
    done = 0
    deferred = 0
    failure = None
    pending = set()

    with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as pool:
        remaining = iter(plans)

        def fill():
            while len(pending) < workers * 2:
                try:
                    pending.add(pool.submit(run_argv, *next(remaining)))
                except StopIteration:
                    return

        fill()
        while pending:
            finished, pending = concurrent.futures.wait(
                pending, return_when=concurrent.futures.FIRST_COMPLETED
            )
            for future in finished:
                directory, argv, code, output = future.result()
                done += 1
                if code != 0:
                    headers = missing_headers(output)
                    if headers and known.covers(headers):
                        # gn gen does not build generated headers; ninja makes
                        # this one before it compiles the file for real.
                        deferred += 1
                    else:
                        failure = (directory, argv, output)
                        break
            if failure:
                break
            fill()
            now = time.time()
            if now - last_report >= PROGRESS_SECONDS:
                sys.stderr.write(
                    "\rfast_build: tree check %d/%d (%d%%) %ds"
                    % (done, total, done * 100 // total, int(now - started))
                )
                sys.stderr.flush()
                last_report = now

    elapsed = int(time.time() - started)
    sys.stderr.write("\r" + " " * 60 + "\r")

    if failure:
        directory, argv, output = failure
        sys.stderr.write(
            "fast_build: tree check FAILED at file %d of %d after %ds\n"
            % (done, total, elapsed)
        )
        sys.stderr.write("fast_build: working directory %s\n" % directory)
        sys.stderr.write("fast_build: command: %s\n" % " ".join(argv))
        lines = output.rstrip().splitlines()
        if len(lines) > 40:
            lines = lines[:20] + ["  ... %d more lines ..." % (len(lines) - 40)] + lines[-20:]
        for line in lines:
            sys.stderr.write("    " + line + "\n")
        return 1

    sys.stderr.write(
        "fast_build: tree check passed: %d of %d checked in %ds"
        % (done - deferred, total, elapsed)
    )
    if deferred:
        sys.stderr.write(
            ", %d skipped (header not generated yet - ninja builds it)" % deferred
        )
    sys.stderr.write("\n")
    return 0


def main(argv):
    args = argv[1:]
    if "--" in args:
        sep = args.index("--")
        args, extra = args[:sep], args[sep + 1 :]
    else:
        extra = []

    tree = False
    known_outputs = None
    jobs = 0
    positional = []
    index = 0
    while index < len(args):
        arg = args[index]
        if arg == "--tree":
            tree = True
            index += 1
        elif arg == "--known-outputs" and index + 1 < len(args):
            known_outputs = args[index + 1]
            index += 2
        elif arg == "--jobs" and index + 1 < len(args):
            try:
                jobs = int(args[index + 1])
            except ValueError:
                die("--jobs needs a number")
            index += 2
        else:
            positional.append(arg)
            index += 1

    if not positional:
        die("usage: compile_command.py [--tree] <compile_commands.json> [source] [-- flags]")
    if tree:
        return check_tree(positional, extra, known_outputs, jobs)
    return check_one(positional, extra)


if __name__ == "__main__":
    sys.exit(main(sys.argv))
