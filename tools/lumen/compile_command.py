#!/usr/bin/env python3
"""Turn compile_commands.json entries into -fsyntax-only checks.

Modes, all used by tools/lumen/fast_build.sh:

  compile_command.py <compile_commands.json> <source> [-- flags]
      Print the absolute working directory and then one NUL-terminated argv
      record per argument, for checking that one file. The shell reads the
      records into an array, so quoting in the recorded command can never
      re-split an argument.

  compile_command.py --tree <compile_commands.json> --out-dir DIR
                     [--jobs N] [--no-cache] [-- flags]
      Check every C/C++ translation unit in the database and report every
      failure, printing each compiler's diagnostics. Nothing that can be
      checked is skipped because something else broke: the run ends when the
      whole database has been checked, so one invocation lists all the files a
      fix has to touch instead of one per build.

      Files that share a working directory and flags are compiled in one
      process, up to BATCH_SIZE sources per invocation: gn gives every source
      of a target the same flags, so a target with 200 files costs one process
      instead of 200.

      Results are cached in .syntax_check/ next to the database. A group whose
      sources, flags and recorded headers are all unchanged is skipped without
      starting a compiler, so a re-run after an edit only touches what the edit
      can have affected. A file whose only error is a generated file ninja has
      not written yet is counted as skipped instead: gn gen builds no generated
      headers or sources, so treating those as breakage would fail every tree
      check. A missing header counts as generated when a ninja edge writes it,
      when it is already under DIR/gen, or - when no ninja graph can be read at
      all - when the command's own include path resolves it into DIR/gen, where
      only the build writes; and a missing source under DIR/gen is a generated
      source. DIR is the output directory (see Generated below).

Both modes drop what only matters to a real build - -c, -o, -MMD/-MF and the
dependency-file flags, and the source argument itself - and append
-fsyntax-only plus the sources, so the compiler sees the same include paths,
defines, sysroot and --target as ninja would give it.
"""

import concurrent.futures
import hashlib
import json
import os
import pickle
import re
import shlex
import subprocess
import sys
import tempfile
import time

# Bump when the on-disk cache layout or the flag rewrite changes.
CACHE_VERSION = 3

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

# Sources per compiler process.
BATCH_SIZE = 24

PROGRESS_SECONDS = 5.0

# Files whose diagnostics are printed in full when a run fails. The rest are
# listed by name: a broken header can fail thousands of files, and the log is
# meant to be readable, not complete at any cost.
MAX_REPORTED_FAILURES = 200

# Directories a cache snapshot never needs to look into.
SNAPSHOT_SKIP = {".git", ".cipd", "node_modules", ".siso", ".svn"}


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
        # relative route, which the sources passed below replace.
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
        return 127, "fast_build: cannot run %s: %s" % (argv[0], exc)
    return proc.returncode, proc.stdout


def missing_headers(output):
    names = []
    for pattern in NOT_FOUND_PATTERNS:
        names.extend(pattern.findall(output))
    return [name.strip() for name in names if name.strip()]


# Directories inside an output directory that a build never writes ninja files
# into; skipping them keeps the walk off the caches.
NINJA_SKIP = {".git", ".cipd", ".siso", ".syntax_check", "node_modules"}

# Suffixes a file can be #included by and be generated: grit strings and
# resources, buildflag headers, mojom and proto headers are all .h, and some
# generators write .inc files.
HEADER_SUFFIXES = (".h", ".hh", ".hpp", ".inc")

# The directory inside an output directory that generated files are written
# into. Nothing hand-written lives there, so anything missing from it has not
# been generated yet.
GEN_DIR = "gen"


class Generated:
    """Evidence that the build will write a header the checkout does not have.

    gn gen writes no headers: they are ninja's outputs, so a file that includes
    one cannot build until ninja has made it. Three kinds of evidence are used,
    cheapest first:

      * <out>/gen/<header> already exists - it was generated, and <out>/gen is
        on the include path the recorded commands use;
      * a `build` edge in one of the <out>/**/*.ninja files names it as an
        output, which is exactly what ninja itself reads to order the generator
        before the compile;
      * one of the command's own -I directories resolves the header into
        <out>/gen, which only the build writes into. This is the evidence that
        needs no graph, and it is used only when the graph answers nothing -
        an output directory whose ninja files are absent or unreadable, which
        is what a clean package build hands the check.

    Reading the graph needs nothing on PATH. Shelling out to `ninja -t targets
    all` used to provide this, but a clean package build need not have ninja or
    autoninja on PATH at all, and with an empty list every generated header
    (`base/debug/debugging_buildflags.h`, `*_names.h`, grit and mojom headers)
    looked like a missing source file and failed the check. A header the tree
    does not have and that nothing resolves into gen/ is a real breakage, and
    is reported.
    """

    def __init__(self, out_dir):
        self.out_dir = os.path.abspath(out_dir) if out_dir else None
        self._files = None
        self._outputs_index = None
        self._evidence = {}
        self._warned = False

    def _ninja_files(self):
        if self._files is not None:
            return self._files
        found = []
        if self.out_dir and os.path.isdir(self.out_dir):
            for base, dirs, names in os.walk(self.out_dir):
                dirs[:] = [name for name in dirs if name not in NINJA_SKIP]
                for name in names:
                    if name.endswith(".ninja"):
                        found.append(os.path.join(base, name))
        self._files = found
        return found

    @staticmethod
    def _outputs(line):
        """The output paths of one `build` line, implicit ones included."""
        if not line.startswith("build "):
            return ()
        colon = line.find(":")
        if colon < 0:
            return ()
        # Explicit outputs come before the colon; implicit ones after a `|`.
        # `||` and `|@` on that side are not outputs, so they become spaces.
        head = line[6:colon].replace("||", " ").replace("|@", " ").replace("|", " ")
        return tuple(head.split())

    def _header_outputs(self):
        """Every header path the ninja files name as an output, built once.

        Reading the graph per missing header would re-read hundreds of
        megabytes for each one; one pass over the files collects them all, and
        the paths are stored the way an #include spells them (without the
        leading `gen/`) as well as gn writes them.
        """
        if self._outputs_index is not None:
            return self._outputs_index
        found = set()
        for path in self._ninja_files():
            try:
                with open(path, encoding="utf-8", errors="replace") as handle:
                    for line in handle:
                        if not line.startswith("build "):
                            continue
                        for output in self._outputs(line):
                            if not output.endswith(HEADER_SUFFIXES):
                                continue
                            found.add(output)
                            if output.startswith("gen/"):
                                found.add(output[4:])
            except OSError:
                continue
        self._outputs_index = found
        return found

    def _graph_has(self, header):
        outputs = self._header_outputs()
        return header in outputs or ("gen/" + header) in outputs

    def gen_root(self, build_dir=None):
        """The gen directory of the build, if its location is known."""
        root = self.out_dir or build_dir
        return norm(os.path.join(root, GEN_DIR)) if root else None

    def under_gen(self, path, build_dir=None):
        """True when path is inside the directory the build generates into."""
        root = self.gen_root(build_dir)
        if not root:
            return False
        return norm(path).startswith(root + os.sep)

    def resolves_into_gen(self, header, include_dirs, build_dir=None):
        """True when an include path the command uses finds header in gen/.

        A header the checkout lacks but that `-Igen` (or any other include
        directory of that command) resolves under the output directory's gen
        directory is one the build writes before it compiles the file: only
        generated files live there. On its own this cannot tell a generated
        header from a misspelt include, so it is only used when no ninja graph
        can answer (see evidence).
        """
        root = self.gen_root(build_dir)
        if not root:
            return False
        for directory in include_dirs:
            if norm(os.path.join(directory, header)).startswith(root + os.sep):
                return True
        return False

    def _fallback_evidence(self, header, include_dirs, build_dir):
        """Gen-directory evidence, for a run with no readable ninja graph."""
        if self._header_outputs():
            return None
        if not self.resolves_into_gen(header, include_dirs, build_dir):
            return None
        if not self._warned:
            self._warned = True
            sys.stderr.write(
                "fast_build: no readable ninja graph in %s, so a header the "
                "command's include path resolves into %s is treated as generated\n"
                % (self.out_dir or build_dir, GEN_DIR)
            )
        return "the command's include path finds it in %s" % self.gen_root(build_dir)

    def evidence(self, header, include_dirs=(), build_dir=None):
        """Why the build will produce this header, or None when it will not."""
        if header in self._evidence:
            found = self._evidence[header]
        else:
            found = None
            if self.out_dir and os.path.exists(
                os.path.join(self.out_dir, GEN_DIR, header)
            ):
                found = "already generated under %s/%s" % (self.out_dir, GEN_DIR)
            elif self.out_dir and self._graph_has(header):
                found = "an edge in the ninja graph of %s writes it" % self.out_dir
            self._evidence[header] = found
        if found:
            return found
        return self._fallback_evidence(header, include_dirs, build_dir)

    def covers(self, headers, include_dirs=(), build_dir=None):
        """True when every missing header is a file the build will write."""
        if not headers:
            return False
        return all(
            self.evidence(header, include_dirs, build_dir) for header in headers
        )

    def explain(self, headers, include_dirs=(), build_dir=None):
        """The missing headers that no build will generate, with the reason."""
        if not self.out_dir:
            return ["no output directory was given, so no missing header can be known to be generated"]
        graph_read = bool(self._header_outputs())
        lines = []
        for header in headers:
            if self.evidence(header, include_dirs, build_dir):
                continue
            if graph_read:
                lines.append(
                    "missing %s: the checkout does not have it and no build edge in %s writes it"
                    % (header, self.out_dir)
                )
            else:
                lines.append(
                    "missing %s: the checkout does not have it, no ninja graph in %s was readable, and the include path does not resolve it into %s"
                    % (header, self.out_dir, GEN_DIR)
                )
        return lines


# --- cache ---------------------------------------------------------------


def stamp(path):
    """[mtime_ns, size] for a file, or None when it is gone."""
    try:
        info = os.stat(path)
    except OSError:
        return None
    return [info.st_mtime_ns, info.st_size]


def digest(path):
    hasher = hashlib.sha1()
    try:
        with open(path, "rb") as handle:
            for chunk in iter(lambda: handle.read(1 << 20), b""):
                hasher.update(chunk)
    except OSError:
        return None
    return hasher.hexdigest()


def tree_snapshot(root):
    """path -> [mtime_ns, size] for the checkout, in one directory walk.

    Statting a few million recorded headers one at a time is what makes an
    incremental check slow; walking the tree once and looking paths up in the
    result is far cheaper, so cache entries are validated against this.
    """
    snapshot = {}
    for base, dirs, files in os.walk(root):
        dirs[:] = [name for name in dirs if name not in SNAPSHOT_SKIP]
        for name in files:
            path = os.path.join(base, name)
            try:
                info = os.stat(path, follow_symlinks=False)
            except OSError:
                continue
            snapshot[path] = [info.st_mtime_ns, info.st_size]
    return snapshot


def cache_path(ccdb):
    return os.path.join(os.path.dirname(os.path.abspath(ccdb)), ".syntax_check", "cache.pickle")


class Cache:
    """Per flag-group records: sources (mtime, size, sha1) and headers (mtime, size)."""

    def __init__(self, path, enabled):
        self.path = path
        self.enabled = enabled
        self.groups = {}
        if not enabled or not os.path.isfile(path):
            return
        try:
            with open(path, "rb") as handle:
                data = pickle.load(handle)
        except (OSError, pickle.UnpicklingError, EOFError, ValueError):
            sys.stderr.write("fast_build: ignoring unreadable cache %s\n" % path)
            return
        if isinstance(data, dict) and data.get("version") == CACHE_VERSION:
            self.groups = data.get("groups") or {}

    def get(self, key):
        return self.groups.get(key)

    def put(self, key, value):
        self.groups[key] = value

    def save(self):
        if not self.enabled:
            return
        try:
            os.makedirs(os.path.dirname(self.path), exist_ok=True)
            tmp = self.path + ".%d.tmp" % os.getpid()
            with open(tmp, "wb") as handle:
                pickle.dump({"version": CACHE_VERSION, "groups": self.groups}, handle, 4)
            os.replace(tmp, self.path)
        except OSError as exc:
            sys.stderr.write("fast_build: cannot write cache %s: %s\n" % (self.path, exc))


def parse_depfile(path):
    """Dependency paths from a compiler -MM/-MD depfile."""
    try:
        with open(path, encoding="utf-8", errors="replace") as handle:
            text = handle.read()
    except OSError:
        return []
    text = text.replace("\\\n", " ").replace("\\\r\n", " ")
    # Everything after the first unescaped colon is the dependency list.
    colon = 0
    while True:
        colon = text.find(":", colon)
        if colon <= 0 or text[colon - 1] != "\\":
            break
        colon += 1
    deps = []
    token = []
    index = colon + 1
    while index < len(text):
        char = text[index]
        if char == "\\" and index + 1 < len(text):
            token.append(text[index + 1])
            index += 2
            continue
        if char.isspace():
            if token:
                deps.append("".join(token))
                token = []
            index += 1
            continue
        token.append(char)
        index += 1
    if token:
        deps.append("".join(token))
    return deps


def clean_group(key, sources, cache, snapshot):
    """The cached record, when nothing it depends on has changed."""
    entry = cache.get(key)
    if not entry:
        return None
    stored = entry.get("sources") or {}
    if set(stored) != set(sources):
        return None
    deps = entry.get("deps") or {}
    if not deps:
        # Without a dependency list there is nothing to trust.
        return None
    for header, record in deps.items():
        current = snapshot.get(header) or stamp(header)
        if current is None or current[0] != record[0] or current[1] != record[1]:
            return None
    for source, record in stored.items():
        current = snapshot.get(source) or stamp(source)
        if current is None:
            return None
        if current[0] == record[0] and current[1] == record[1]:
            continue
        # Touched (checkout, restore, a touch): compare contents before
        # spending a compile on it.
        if digest(source) != record[2]:
            return None
    return entry


def refresh_deps(directory, flags, name):
    """(header paths, error output) for one source, via a preprocess-only run."""
    handle, depfile = tempfile.mkstemp(prefix="fast_build_deps_", suffix=".d")
    os.close(handle)
    try:
        argv = list(flags) + ["-MM", "-MF", depfile, name]
        code, output = run_argv(directory, argv)
        if code != 0:
            return None, output
        return [norm(os.path.join(directory, dep)) for dep in parse_depfile(depfile)], ""
    finally:
        try:
            os.unlink(depfile)
        except OSError:
            pass


# --- grouping and the tree check -----------------------------------------


def group_plans(entries, extra):
    """{key: (directory, flags, [source names as gn records them])}."""
    groups = {}
    skipped_other = 0
    for entry in entries:
        path = entry.get("file")
        if not path:
            continue
        if os.path.splitext(path)[1] not in C_FAMILY:
            skipped_other += 1
            continue
        directory, flags = syntax_argv(entry, extra)
        key = hashlib.sha1(("\0".join([directory] + flags)).encode()).hexdigest()
        group = groups.get(key)
        if group is None:
            group = groups[key] = [directory, tuple(flags), []]
        group[2].append(path)
    return groups, skipped_other


def include_dirs(directory, flags):
    """The directories a command searches for headers, as absolute paths."""
    dirs = []
    index = 0
    while index < len(flags):
        token = flags[index]
        index += 1
        value = None
        for prefix in ("-I", "-isystem", "-iquote", "-idirafter"):
            if token == prefix:
                if index < len(flags):
                    value = flags[index]
                    index += 1
                break
            if token.startswith(prefix):
                value = token[len(prefix) :]
                break
        if value:
            dirs.append(
                norm(value)
                if os.path.isabs(value)
                else norm(os.path.join(directory, value))
            )
    return dirs


def run_group(key, group, cache, known, snapshot, use_cache):
    """Check one flag group. Returns (status, deferred count, [(name, output)])."""
    directory, flags, names = group
    sources = [norm(os.path.join(directory, name)) for name in names]
    search = include_dirs(directory, flags)
    entry = cache.get(key) or {"sources": {}, "deps": {}}
    stored = entry.get("sources") or {}
    deps = dict(entry.get("deps") or {})

    # Sources whose include graph may have moved need a fresh dependency run;
    # unchanged ones reuse what was recorded. Skipping the run for unchanged
    # sources is what keeps a re-check after one edit down to that edit.
    stale = set()
    for name, source in zip(names, sources):
        record = stored.get(source)
        current = snapshot.get(source) or stamp(source)
        if not record or current is None:
            stale.add(name)
        elif record[0] != current[0] or record[1] != current[1]:
            if digest(source) != record[2]:
                stale.add(name)

    # Deferral is per file, not per group: gn gives every source of a target the
    # same flags, so one file waiting on a generated header must not stop its
    # target's other files from being checked.
    deferred = 0
    failures = []
    live = []
    for name, source in zip(names, sources):
        if name not in stale:
            live.append(name)
            continue
        if stamp(source) is None:
            # A source the build writes (a .mojom.cc, a .pb.cc, a Rust shim)
            # is on no disk until ninja has run, so it can only be checked
            # then. One the tree itself should hold is a failure.
            if known.under_gen(source, directory):
                deferred += 1
                continue
            failures.append(
                (name, "%s: no such file, and the build does not write it\n" % name)
            )
            continue
        found, output = refresh_deps(directory, flags, name)
        if found is None:
            headers = missing_headers(output)
            if headers and known.covers(headers, search, directory):
                # gn gen does not build generated headers; ninja makes this one
                # before it compiles the file for real.
                deferred += 1
                continue
            # One file waiting on a header nothing generates is not a reason
            # to skip the rest of the target: the report has to name them all.
            failures.append((name, output))
            continue
        for header in found:
            if header not in deps:
                current = stamp(header)
                if current:
                    deps[header] = current
        live.append(name)

    for start in range(0, len(live), BATCH_SIZE):
        batch = live[start : start + BATCH_SIZE]
        code, output = run_argv(directory, list(flags) + ["-fsyntax-only"] + batch)
        if code == 0:
            continue
        # Attribute a batch failure by re-running the files it names on their
        # own, so each one reports its own errors. When the output names none of
        # them, every file in the batch is re-run: a file whose error clang does
        # not attribute must not be dropped from the report.
        blamed = [
            name for name in batch if name in output or os.path.basename(name) in output
        ]
        for name in blamed or batch:
            one_code, one_output = run_argv(directory, list(flags) + ["-fsyntax-only", name])
            if not one_code:
                continue
            headers = missing_headers(one_output)
            if headers and known.covers(headers, search, directory):
                deferred += 1
                continue
            failures.append((name, one_output))

    if failures:
        return "failed", deferred, failures
    if deferred:
        # A deferred file may hide a second error; keep the group out of the
        # cache so the next pass looks again once ninja has generated it.
        return "deferred", deferred, []

    updated = {"sources": {}, "deps": deps}
    for name, source in zip(names, sources):
        record = stored.get(source)
        current = snapshot.get(source) or stamp(source) or [0, 0]
        if record and record[0] == current[0] and record[1] == current[1]:
            updated["sources"][source] = record
        else:
            updated["sources"][source] = [current[0], current[1], digest(source) or ""]
    if use_cache:
        cache.put(key, updated)
    return "ok", 0, []


def report_failures(known, failures, deferred, done, total, elapsed):
    """Print every failed file, one block per flag group, in a stable order."""
    by_group = {}
    for group, name, output in sorted(failures, key=lambda item: (item[0][0], item[1])):
        by_group.setdefault((group[0], group[1]), (group, []))[1].append((name, output))

    sys.stderr.write(
        "fast_build: tree check FAILED: %d file(s) in %d flag group(s) did not compile\n"
        % (len(failures), len(by_group))
    )
    sys.stderr.write("fast_build: %d of %d files checked in %ds\n" % (done, total, elapsed))
    if deferred:
        sys.stderr.write(
            "fast_build: %d file(s) skipped (generated file not written yet - ninja builds it)\n"
            % deferred
        )
    sys.stderr.write(
        "fast_build: the files that compiled are cached; a re-run checks only these\n"
    )

    shown = 0
    rest = []
    for group, items in by_group.values():
        directory, flags, _names = group
        search = include_dirs(directory, flags)
        sys.stderr.write(
            "fast_build: --- %d file(s) under %s\n" % (len(items), directory)
        )
        sys.stderr.write("fast_build: flags: %s\n" % " ".join(flags))
        for name, output in items:
            if shown >= MAX_REPORTED_FAILURES:
                rest.append(name)
                continue
            shown += 1
            sys.stderr.write("fast_build: FAILED %s\n" % name)
            lines = output.rstrip().splitlines()
            if len(lines) > 40:
                lines = lines[:20] + ["  ... %d more lines ..." % (len(lines) - 40)] + lines[-20:]
            for line in lines:
                sys.stderr.write("    " + line + "\n")
            for line in known.explain(missing_headers(output), search, directory):
                sys.stderr.write("fast_build: " + line + "\n")

    if rest:
        sys.stderr.write(
            "fast_build: %d more file(s) failed; the first %d are shown in full:\n"
            % (len(rest), MAX_REPORTED_FAILURES)
        )
        for name in rest:
            sys.stderr.write("fast_build:   %s\n" % name)


def check_tree(opts, extra, out_dir, jobs, use_cache=True):
    ccdb = opts[0]
    entries = load_entries(ccdb)
    known = Generated(out_dir)
    groups, skipped_other = group_plans(entries, extra)
    if not groups:
        die("%s has no C/C++ translation units to check" % ccdb)
    cache = Cache(cache_path(ccdb), use_cache)
    snapshot = tree_snapshot(os.getcwd())

    total_files = sum(len(group[2]) for group in groups.values())
    todo = []
    reused = 0
    for key, group in groups.items():
        sources = [norm(os.path.join(group[0], name)) for name in group[2]]
        if use_cache and clean_group(key, sources, cache, snapshot):
            reused += len(group[2])
        else:
            todo.append((key, group))
    todo_files = sum(len(group[2]) for _, group in todo)

    workers = jobs if jobs > 0 else (os.cpu_count() or 2)
    workers = max(1, min(workers, 64))
    sys.stderr.write(
        "fast_build: tree check: %d files in %d flag groups, %d jobs"
        % (total_files, len(groups), workers)
    )
    if reused:
        sys.stderr.write(", %d unchanged (cached)" % reused)
    if skipped_other:
        sys.stderr.write(", %d non-C/C++ skipped" % skipped_other)
    sys.stderr.write("\n")
    if not todo:
        sys.stderr.write("fast_build: tree check passed: nothing changed since the last pass\n")
        return 0

    started = time.time()
    last_report = started
    done = 0
    deferred = 0
    failures = []

    with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as pool:
        futures = {
            pool.submit(run_group, key, group, cache, known, snapshot, use_cache): key
            for key, group in todo
        }
        for future in concurrent.futures.as_completed(futures):
            try:
                status, skipped, group_failures = future.result()
            except concurrent.futures.CancelledError:
                continue
            key = futures[future]
            done += len(groups[key][2])
            deferred += skipped
            for name, output in group_failures:
                failures.append((groups[key], name, output))
            now = time.time()
            if now - last_report >= PROGRESS_SECONDS:
                sys.stderr.write(
                    "\rfast_build: tree check %d/%d files (%d%%) %ds, %d failed"
                    % (
                        done,
                        todo_files,
                        done * 100 // max(1, todo_files),
                        int(now - started),
                        len(failures),
                    )
                )
                sys.stderr.flush()
                last_report = now
    cache.save()

    elapsed = int(time.time() - started)
    sys.stderr.write("\r" + " " * 64 + "\r")

    # A failure does not stop the run: every group has been checked by now, so
    # the report lists everything that needs fixing instead of the first thing
    # clang happened to reach. Only then is one non-zero exit reported.
    if failures:
        report_failures(known, failures, deferred, done, todo_files, elapsed)
        return 1
        return 1

    sys.stderr.write(
        "fast_build: tree check passed: %d of %d files checked in %ds"
        % (done, todo_files, elapsed)
    )
    if deferred:
        sys.stderr.write(
            ", %d file(s) skipped (generated file not written yet - ninja builds it)" % deferred
        )
    sys.stderr.write("\n")
    return 0


# --- single file ---------------------------------------------------------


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

    tree = False
    out_dir = None
    jobs = 0
    use_cache = True
    positional = []
    index = 0
    while index < len(args):
        arg = args[index]
        if arg == "--tree":
            tree = True
            index += 1
        elif arg == "--out-dir" and index + 1 < len(args):
            out_dir = args[index + 1]
            index += 2
        elif arg == "--jobs" and index + 1 < len(args):
            try:
                jobs = int(args[index + 1])
            except ValueError:
                die("--jobs needs a number")
            index += 2
        elif arg == "--no-cache":
            use_cache = False
            index += 1
        else:
            positional.append(arg)
            index += 1

    if not positional:
        die("usage: compile_command.py [--tree] <compile_commands.json> [source] [-- flags]")
    if tree:
        return check_tree(positional, extra, out_dir, jobs, use_cache)
    return check_one(positional, extra)


if __name__ == "__main__":
    sys.exit(main(sys.argv))
