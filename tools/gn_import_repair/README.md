# gn_import_repair

Repairs `*.gn` / `*.gni` files after a source import that deleted every line
holding a quoted string. That import leaves three kinds of damage: list entries
vanish, scalars vanish or arrive empty, and arguments inside GN function calls
vanish. Each one breaks `gn gen` or the build in its own way (see the examples
below), so this tool compares the checkout against an upstream Chromium
checkout and puts back only what upstream has, this checkout lacks, and
**resolves here**.

## Getting an upstream tree

```sh
git clone --depth 1 https://chromium.googlesource.com/chromium/src /tmp/upstream-src
```

Only `*.gn` and `*.gni` files are read from it, so a shallow clone (or a
`tar` of the GN files) is enough. A checkout of the same revision the import
came from gives the fewest false candidates.

## Usage

```sh
# Report everything, change nothing.
python3 tools/gn_import_repair/gn_import_repair.py --upstream /tmp/upstream-src

# Restore list entries (the only pass that edits files).
python3 tools/gn_import_repair/gn_import_repair.py --upstream /tmp/upstream-src \
    --passes lists --apply

# Check one subtree, machine readable.
python3 tools/gn_import_repair/gn_import_repair.py --upstream /tmp/upstream-src \
    --only third_party/blink --passes calls,visibility --json
```

Options: `--upstream` (required) is the upstream `src` checkout; `--root`
defaults to the repository root; `--only SUBSTR` restricts to paths containing
SUBSTR; `--apply` writes the `lists` pass (the other passes never write);
`--json` prints machine-readable findings.

## The passes

`lists` — restores entries removed from list assignments, including lists
written as `key = [ ... ] + expr`, `key = expr + [ ... ]` and
`key = expr + [ ... ]` where the expression holds calls, dotted paths or
subscripts (`rebase_path(x, y) + [`, `invoker.sources + [`, `outputs[0] + [`)
inside targets and `template("...")` bodies, and the variable lists passed to
`forward_variables_from` / `not_needed` (those are only restored when upstream
minus the stripped lines is exactly this file, because upstream refactors
them). This is the pass to apply.

It also covers lists defined **outside** any target, at the top level of a
`BUILD.gn` or `.gni` (`visibility`, `sources`, shared label variables). Those
are easy to overlook and worse than a missing dependency: a file-wide
`visibility` list is inherited by every target the file declares and by every
target a template there creates, so emptying it makes all of them invisible
and `gn gen` stops with
`can not depend on ... because it is not in ...'s visibility list: [] (no visibility)`.
A declaration is found by `kind(<arguments>) {`, so `target(link_target_type,
"child")` and `template("t")` bodies are scanned like `source_set("x")`; lists
nested inside a target are not counted as file scope.

`scalars` — reports upstream scalars (`script = "..."`, `input_file = "..."`,
`_r8_path`-style variables, template defaults) that are absent or empty here
and whose value resolves. Report only: a changed *value* (a version bump, a
fork's de-chromed path) looks identical to a stripped line, so it needs a
human.

`calls` — reports quoted arguments that upstream passes to `rebase_path`,
`get_path_info`, `get_label_info`, `read_file`, `filter_include`,
`filter_exclude`, `get_target_outputs`, `exec_script`, `write_file`,
`string_replace`, `path_exists`, `string_split` and `string_join` and that are
missing here. Report only, for the same reason.

`visibility` — reports `visibility = []  # Allow re-assignment of list.` that
is never followed by the real list. GN then treats the target as invisible and
every dependant fails with
`can not depend on ... because it is not in ...'s visibility list: []`.
A file-wide visibility list emptied by the import is restored by the `lists`
pass instead, because upstream still has the entries to compare with.

## What "resolves" means

An entry is restorable when it is a path that exists (`//foo/bar` relative to
the checkout root, or a path relative to the file), lives under a directory
`DEPS` guarantees after `gclient sync`, is a generated `*.mojom`/`*.pb.*`, or
is a label naming a target declared in the referenced `BUILD.gn`. Anything
naming `//chrome` is refused: this fork deletes that tree. Anything with a `$`
variable or a `{{template}}` placeholder cannot be checked statically and is
refused. Nothing is ever deleted, reordered or reformatted beyond the list an
entry is added to.

## How it decides what was stripped

For lists, a local list is only compared with the upstream list it lines up
with in the same target, under the same `if`/`foreach` conditions, and only
entered when the local entries are a subset of upstream's. For scalars and
calls the local text must be reachable from upstream by removing quoted lines,
which is why version bumps and rewritten upstream templates are reported
rather than applied: they differ in lines that contain no string.

## After running

```sh
git diff --stat
git diff --check
```

Restored entries are appended to the end of their list, which is valid GN but
not always sorted, so run `gn format` on the touched files if that matters:

```sh
gn format $(git diff --name-only -- '*.gn' '*.gni')
```

Then re-run the same command: a clean run reports no list changes, which is
also how you confirm earlier damage is fully repaired. `gn gen` remains the
only end-to-end check.
