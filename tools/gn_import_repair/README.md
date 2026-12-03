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
is a label naming a target declared in the referenced `BUILD.gn`. Entries of
`sources`, `public` and `inputs` are stricter: the build opens those files, so
the file itself must exist here (or be a generated `gen/`, `*.mojom` or
`*.pb.*` whose directory exists). A DEPS-managed directory, a neighbouring file
or a matching label is not enough there — restoring a source this checkout does
not have only turns into `source file not found` in `gn gen`, so such an entry
is reported and never added. Anything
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

## C++ includes (`repair_includes.py`)

The same import also deleted every quoted `#include "..."` line whose target it
could not resolve *inside the imported source set*. That is wider than
PartitionAlloc, and the four groups it hit look nothing alike:

* `partition_alloc/<path>`, reached through an `include_dirs` entry rather than
  from the checkout root;
* trees `DEPS` fills in — `third_party/skia/...`, `third_party/cros_system_api/...`,
  `v8/...`;
* headers GN writes — `*.mojom.h`, `*_buildflags.h`, `vector_icons.h`,
  `grit/*.h`, `ui/chromeos/styles/cros_tokens_color_mappings.h`;
* trees this fork does not build — `//chrome`, `//ios`, `//chromecast`,
  `//android_webview`. Only this group is the import doing the right thing, and
  only this group stays deleted.

Nothing fails until a translation unit that relied on one is compiled:
`partition_alloc_base/check.cc` dies on undeclared `CheckError` and
`PA_BUILDFLAG`, `build/rust/allocator/allocator_impls.cc` on
`BUILDFLAG_INTERNAL_RUST_ALLOCATOR_USES_PARTITION_ALLOC`, `ash/style/system_decoration.h`
on `SkColor` — one identifier at a time, each fix uncovering the next. The
damage is invisible in the GN files and invisible in a grep, because only two
C++ files in the whole tree still carry a `partition_alloc/...` line.

```sh
# Report what would be restored, change nothing.
python3 tools/gn_import_repair/repair_includes.py --check

# Put the lines back and cache the upstream copies under .git/.
python3 tools/gn_import_repair/repair_includes.py --apply
```

Candidates are the files that mention PartitionAlloc (`PA_BUILDFLAG(`,
`PA_DCHECK`, `partition_alloc::`, ...), the files under
`base/allocator/partition_allocator/src`, and the files that still have such an
include. Each one is downloaded from upstream (cached next to this checkout's
git data, `--cache` to move it) and aligned line by line. Inside a region the
import emptied, every `#include "partition_alloc/..."` line this checkout lacks
is restored at its upstream position. The lines are restored
one at a time rather than as a run of bare includes, because the stripped
includes sit between the blank and `#if` lines the import kept and many of them
end in a trailing `//` comment (for example
`#include "partition_alloc/buildflag.h"  // IWYU pragma: export`, whose loss is
what makes `PA_BUILDFLAG` undefined everywhere). Restored lines land back
inside their `#if` blocks and between the same neighbours as upstream.

### Compare against the tag this checkout was cut from, not just `main`

`main` keeps moving, so an include this checkout needs can be gone from it: the
import stripped `#include "partition_alloc/tagging.h"` from
`partition_address_space.h`, and `main` now includes `untagged_addr.h` and
`zero_segment.h` in a version of that file that also replaced the code using
`kPtrTagMask`; the same happens to `scheduler_loop_quarantine.h`, whose
`slot_start.h` include `main` no longer needs after its `Traits` refactor.
Against `main` alone both files look complete, and the build fails anyway. Pass
the release the sources came from, and each file is read from every oracle:
`main` and each `--tag`, with the copy whose non-include lines match this
checkout best (at least `MIN_BODY_MATCH`) deciding.

```sh
python3 tools/gn_import_repair/repair_includes.py --check --tag 159.0.8154.56
```

Pick the tag by comparing a pinned revision in `DEPS` (`v8_revision`,
`skia_revision`, ...) against the same file at upstream tags; per-file the
closest copy wins, so a roughly right tag is enough and neighbouring tags can
be given too. A tag caches under `<cache>_<tag>`, so the next run is offline.
The report names the oracle behind each restored line.

The same pass is easy to run over a whole tree from upstream archives, which is
much faster than the per-file downloads. Archives are fetched at the chosen
tag, because `+archive/main/<dir>.tar.gz` has the same drift:

```bash
mkdir -p /tmp/pa-up/base && curl -fsSL \
  "https://chromium.googlesource.com/chromium/src/+archive/159.0.8154.56/base.tar.gz" |
  tar xz -C /tmp/pa-up/base
python3 tools/gn_import_repair/repair_includes.py --check --cache /tmp/pa-up
```

An archive unpacks relative to the directory it was requested for, so
`base.tar.gz` goes into `<cache>/base` and yields `<cache>/base/allocator/...`.
A file upstream has deleted since this checkout can be seeded the same way from
a revision that still has it (`raw.githubusercontent.com/chromium/chromium/
<sha>/<path>`), which is what `scheduler_loop_quarantine.cc` needs today.

### Restoring the whole class, tree-wide

Fixing the files one build error at a time is the same mistake the import made,
so the pass runs over every source file at once. `--all-files` considers all of
them instead of only the ones that mention PartitionAlloc, and `--oracle-tree`
compares against local archives of upstream at the chosen tag instead of
downloading each file:

```bash
mkdir -p /tmp/era159/ash && curl -fsSL \
  "https://chromium.googlesource.com/chromium/src/+archive/159.0.8154.56/ash.tar.gz" |
  tar xz -C /tmp/era159/ash

python3 tools/gn_import_repair/repair_includes.py --check --all-files \
    --oracle-tree /tmp/era159 --subtree ash --subtree ui
python3 tools/gn_import_repair/repair_includes.py --apply --all-files \
    --oracle-tree /tmp/era159 --subtree ash --subtree ui
```

An archive unpacks relative to the directory it was requested for, so an oracle
root has to mirror the checkout (`/tmp/era159/ash/style/...`). Repeat per
top-level directory that is part of the build; a directory with no oracle copy
is reported, not guessed at. `--subtree` bounds a run (the planner prints
progress every 2000 files): the whole tree is roughly 48000 files and plans in
a few minutes at the default `--jobs 8`, because the tree index is built once
and shared with the workers by `fork`. That run restored 49156 include lines in
23946 files.

An oracle tree is only as good as its archives, and a download cut short by a
timeout still unpacks without an error. `base.tar.gz` had been killed part way
through: `/tmp/era159/base` held 521 files against the checkout's 4314, so
nothing under `base/` was ever compared and `base/debug/dwarf_line_no.cc` kept
failing on `raw_ptr` while the tool reported the import repaired. A run now
refuses to hide that: it prints a line per top-level directory the oracle
covers with fewer than 90% of the checkout's files (`oracle coverage base: 521
of 4314 ... archive looks truncated - fetch it again`), and names files that
had no oracle copy at all (`files with no oracle copy: 76`). A checkout newer
than the tag also produces the second, smaller effect: files added upstream
after the tag have no copy, which is expected and harmless.

Fetching an archive in one `curl | tar` pipeline is what made that happen, so
fetch it to a file, check it, and only then replace the old tree:

```bash
curl -fsSL --retry 3 --max-time 280 -o /tmp/dl/base.tar.gz \
  "https://chromium.googlesource.com/chromium/src/+archive/159.0.8154.56/base.tar.gz"
gzip -t /tmp/dl/base.tar.gz && rm -rf /tmp/era159/base && mkdir -p /tmp/era159/base \
  && tar xzf /tmp/dl/base.tar.gz -C /tmp/era159/base
```

With `base` complete, its subtree planned 306 files and 472 includes that the
truncated copy had hidden, `base/debug/dwarf_line_no.cc` among them
(`partition_alloc/pointers/raw_ptr.h`, `partition_alloc/pointers/raw_ref.h`).
`pdf`, `testing`, `apps` and `buildtools` had no archive at all and were never
compared: 197 files and 594 includes. Both groups now plan to zero.

Guards, so a re-run cannot add anything wrong or twice:

* only a line upstream has, this checkout lacks, and that sits in a region the
  import emptied is restored; a file whose non-include lines differ from its
  copy by more than `MIN_BODY_MATCH` is skipped whole;
* nothing is restored into `//chrome`, `//ios`, `//chromecast` or
  `//android_webview`, and no include naming one of them is put back;
* the target must resolve here: the path exists from the root or the including
  file's directory, or it is reached through an `include_dirs` entry such as
  `//third_party/skia`, or it lives under a directory `DEPS` provides, or GN
  writes it (`*.mojom(-*).h`, `*_buildflags.h`, `vector_icons.h`, `grit/*.h`,
  `*.pbzero.h`, `*_jni.h`, `*.rs.h`);
* a generated name is also accepted when GN spells its parts: a target plus the
  template's suffix (`style_variable_generator`'s `cros_tokens` writes
  `cros_tokens_color_mappings.h`) or a generator input with the header's stem
  (blink's `core/events/event_type_names.json5` writes
  `core/event_type_names.h`, `core/probe/core_probes.json5` writes
  `core/core_probes_inl.h`);
* an include whose directory is absent here comes from outside the checkout (a
  DEPS tree, `gen/`, a system include path) and is restored; one whose
  directory *is* here but whose file is missing means the fork removed that
  header, and the include stays deleted. "Is here" counts a directory this tree
  owns under any prefix, so `partition_alloc/` (at
  `base/allocator/partition_allocator/src/partition_alloc`) refuses a newer
  oracle's `partition_alloc/untagged_addr.h` while this tree still has
  `tagging.h`;
* a line already present in the file is never added again, and nothing is
  removed, changed or reordered.

Only include lines are written; no other line is edited, deleted, reordered or
reformatted, so the diff is additions only. A clean `--check` afterwards means
the class is repaired; the compiler is still the end-to-end check.

### Headers that live outside the checkout: the Rust toolchain

Some includes resolve through an `include_dirs` entry that points at a tree
that is not in the repository at all. The Crubit annotations are the case that
broke a build: `build/rust/crubit/BUILD.gn` adds
`${rust_crubit_root}/lib`, i.e. `third_party/rust-toolchain/lib`, so
`#include "third_party/crubit/support/annotations.h"` is valid even though
`third_party/crubit` holds only a `README.md` and `OWNERS` here (the header
ships inside the Rust toolchain, and `third_party/rust-toolchain` is filled in
by `gclient sync`). The resolver already accepted it — the directory is absent,
so the header comes from outside — but the era-159 oracle predates the
annotations, so the import's deletions were invisible and nothing was planned.

What that looked like in the build, one file at a time:

```
../../base/synchronization/lock.h:33:2: error: expected expression
   33 |  public:
../../base/synchronization/lock.h:32:61: error: variable has incomplete type 'class CRUBIT_NEVER_BITWISE_RELOCATABLE'
   32 | class CRUBIT_NEVER_BITWISE_RELOCATABLE LOCKABLE BASE_EXPORT Lock {
```

The macro is undefined, so it parses as the class name; the errors name
`base::CRUBIT_NEVER_BITWISE_RELOCATABLE` and an incomplete `base::Lock`, which
looks like a broken class rather than a missing include. Every header that uses
one of these annotations lost the line together: `base/synchronization/lock.h`,
`base/observer_list.h`, `base/memory/weak_ptr.h`, `url/gurl.h`, `url/origin.h`,
`url/scheme_host_port.h` and `url/third_party/mozilla/url_parse.h`
(`CRUBIT_NEVER_BITWISE_RELOCATABLE`, `CRUBIT_UNSAFE_BITWISE_RELOCATABLE`,
`CRUBIT_BITWISE_RELOCATABLE_STD_STRING_ONLY_ON_LIBCXX`). All seven are
byte-identical to upstream `main` again once the line is back.

### When the oracle is older than the checkout

A tag is only an oracle for the files that still match it. The checkout is a
few rolls newer than 159, so files whose only difference from the tag is an
`#include <optional>` were counted as body changes, judged unlike the oracle and
skipped whole — the include stripped from them stayed stripped. `body()` now
ignores angle includes too, and the run names what it could not compare
separately from what it had no copy of:

```
files whose every oracle copy is too old to compare: 1651
```

The fix for a file in that list is a newer oracle for its directory, passed as
a second `--oracle-tree`; per file the closest copy still wins, so an old tag
then covers its own files and the newer tree covers the rest:

```bash
mkdir -p /tmp/mainoracle/base && curl -fsSL -o /tmp/dl/base.tar.gz \
  "https://chromium.googlesource.com/chromium/src/+archive/refs/heads/main/base.tar.gz" \
  && gzip -t /tmp/dl/base.tar.gz && tar xzf /tmp/dl/base.tar.gz -C /tmp/mainoracle/base

python3 tools/gn_import_repair/repair_includes.py --apply --all-files \
    --oracle-tree /tmp/era159 --oracle-tree /tmp/mainoracle --subtree base --subtree url
```

That run restored the seven annotation includes plus 34 others under `base/`
and `url/`, and left `partition_alloc/untagged_addr.h` and `zero_segment.h`
alone (see the rule above). Files the fork itself edited — the Gemini app-list
code removed from `ash/app_list/model/search/*` — stay in the list: their
upstream copies are not their ancestors, so no oracle can say what they lost.

### Headers the Rust build generates

A `something.rs.h` header is not a file this checkout contains. The cxx bridge
writes it into `gen/` for the Rust files a target lists in `cxx_bindings`, and
`cpp_api_from_rust` writes `gen/<dir>/<target or crate>.h` for a Crubit
`cpp_api`. Each exists only while that target's own BUILD.gn still asks for it,
so a `.rs.h` include copied from an older oracle can name a header that nothing
in this tree generates. The build stops on the include, not on any code:

```
../../base/logging.cc:38:10: fatal error: 'base/logging/rust_logger/lib.rs.h' file not found
   38 | #include "base/logging/rust_logger/lib.rs.h"
```

`base/logging/rust_logger/BUILD.gn` here is byte-identical to upstream `main`'s
and says `cxx_bindings = [ "print_rust_log.rs" ]` next to a
`cpp_api_from_rust` target called `rust_logger`; era 159 still listed the crate
root as a binding, so its `lib.rs.h` did exist. The resolver had treated every
`.rs.h` include as generated and restored the tag's line — and because a
restore is only ever planned for a *missing* line, the next tree-wide run could
never see it again. It now reads the Rust build files:

- a `.rs.h` include resolves only if the `.rs` file it names is listed in the
  `cxx_bindings` of the closest BUILD.gn above it, literally or as that
  target's own `crate_root`. The list may also be named by an identifier
  (`cxx_bindings = skia_rust_common_ffi_cxx_bridge_srcs`, defined in the same
  file or in an imported `.gni`) or written as
  `rebase_path(<name>, ".", "src")`, which is how `//third_party/openh264rs`
  names its bridge; all three spellings are read, and an expression that
  cannot be resolved here (a list a missing tree defines) leaves the include
  undecided rather than refused, and
- a `<dir>/<target>.h` written by a `cpp_api_from_rust` target resolves, so
  `main`'s correct `#include "base/logging/rust_logger/rust_logger.h"` is still
  restorable (`h_out` defaults to `${target_gen_dir}/${crate_name or
  target_name}.h`), and
- a `_jni.h` include resolves only when a `generate_jni` target whose
  directory it sits in lists the Java (or Kotlin) class it names in
  `sources`, since the generator writes one header per class and nothing
  else. A target that names a source outside this checkout
  (`//chrome/browser/ui/android/omnibox/...`) is left undecided: this fork
  stubs `//chrome` out, so its absence proves nothing.

`--verify-generated` checks the includes that are already in place, which a
restore run never inspects:

```
python3 tools/gn_import_repair/repair_includes.py --verify-generated
Crubit headers this tree generates: 15
generated includes checked: 55 .rs.h, 681 _jni.h; not generated here: 1
  components/omnibox/browser/actions/omnibox_action_factory_android.cc: components/omnibox/browser/jni_headers/OmniboxActionFactory_jni.h  (no java source)
```

`--report-divergent` names includes that two oracles fitting the same file
disagree about and this checkout lacks, i.e. where a restore would have had to
pick an era:

```
python3 tools/gn_import_repair/repair_includes.py --report-divergent --all-files \
    --oracle-tree /tmp/era159 --oracle-tree /tmp/mainoracle --subtree base --subtree url
divergent includes the checkout lacks: 63 in 34 files (2 of them generated headers)
  base/logging.cc: only era159 has base/logging/rust_logger/lib.rs.h  (generated header)
```

Both generated-header entries there are now decided by the rules above: the
`lib.rs.h` line is refused because this tree has no such binding, and the
renamed `ThreadPoolTestHelpers_jni.h` path `main` uses is not needed because
the checkout already includes the name its own GN files generate. The rest of
the list is ordinary headers from the neighbouring era (`base/bits.h`,
`base/types/expected_macros.h`, Android-only libunwindstack paths); they are
redundant where the code still compiles, and a restore must not guess between
two eras when neither build file can decide.

### Files an action writes, whatever the extension

A generated include is not always a header. `base/i18n/internal/` writes the
subtag tables into `bcp47_languages.inc`, `bcp47_scripts.inc`,
`bcp47_regions.inc` and `bcp47_variants.inc` under `gen/`, and
`bcp47_known_subtags.h` includes them between a `#define` and its `#undef`. The
resolver only knew generated *headers* (`.h` named in a BUILD.gn), so an
`#include ".../bcp47_languages.inc"` fell through to "this tree owns that
directory and has no such file", which is the rule for a header the fork
removed. The four lines stayed deleted and every file that reached the header
failed on something else entirely:

```
../../base/i18n/internal/bcp47_known_subtags.h:20:7: error: no matching
function for call to 'MakeFixedFlatSet'
   20 |       base::MakeFixedFlatSet<std::string_view>(base::sorted_unique, {
```

An empty list gives `MakeFixedFlatSet` no `N` to deduce, so the error names a
`base/containers/fixed_flat_set.h` overload that is in fact present and correct.
The resolver now reads every GN `outputs` list, whatever the extension, and
treats an include of one of those files as generated. That pass restored 18
lines in 13 files: the four subtag tables, `canonical_language_tags.inc` in the
i18n converters and tests, `l10n_util_locales_list.inc`,
`application_breadcrumbs_not_user_action.inc` with its test counterpart, and the
five `chrome_root_store` `-inc.cc` files under `net/data/ssl`. Re-running the
pass over `base`, `net`, `components` and `ui` plans zero.

### When the `#define` and its `#undef` are all that are left

The include an X-macro list reads is the line the import was least likely to
leave a trace of: the `#define` above it and the `#undef` below stay, so the
file still looks like a list, and the build reports what the empty list
produced rather than the missing line. `--report-xmacro` looks for exactly that
shape, and needs no oracle to see it:

```
python3 tools/gn_import_repair/repair_includes.py --report-xmacro \
    --oracle-tree /tmp/era159 --oracle-tree /tmp/mainoracle
empty #define/#undef blocks: 4 in 1 files (4 with an include to restore)
  net/quic/platform/impl/quic_test_flags_utils.cc:25: QUICHE_FLAG - restore net/third_party/quiche/src/quiche/common/quiche_feature_flags_list.h
  net/quic/platform/impl/quic_test_flags_utils.cc:28: QUICHE_PROTOCOL_FLAG - restore net/third_party/quiche/src/quiche/common/quiche_protocol_flags_list.h
  net/quic/platform/impl/quic_test_flags_utils.cc:33: QUICHE_FLAG - restore net/third_party/quiche/src/quiche/common/quiche_feature_flags_list.h
  net/quic/platform/impl/quic_test_flags_utils.cc:55: QUICHE_PROTOCOL_FLAG - restore net/third_party/quiche/src/quiche/common/quiche_protocol_flags_list.h
```

A `#define` whose replacement text is only a comment is a documentation
place-holder, not a list: `xxhash.h` keeps `#  define XXH_NAMESPACE /* YOUR NAME
HERE */` directly above its `#undef`, inside `#ifdef XXH_DOXYGEN`, and a macro
that expands to nothing but a comment cannot stand in for entries. A pair
upstream writes the same way is not damage either: `render_frame_impl.cc`
defines `STATIC_ASSERT_ENUM` and undefines it with nothing between, both
fitting oracles do the same, and the report says so in place of an include
(`2 fitting oracle(s) have no line there either`).

The check found a real one straight away. `quic_test_flags_utils.cc` includes
the flags list once per macro block - the saver, the restorer and the checker -
and the restore pass had refused the second, third and fourth copies because
the file already included that path, which is the rule that keeps a re-run from
duplicating a line. A pair that holds nothing is now allowed to take its
include back: four lines returned, and the file is byte-identical to era 159's
again.

### One guard per generated name

The generated-name guards had grown to answer one question twice.
`Tree.gn_strings` held every `.h` a GN file spells out and `Tree.gen_outputs`
held every `outputs` entry; both were asked "may this name be missing from the
checkout because the build writes it?", and an `outputs` entry naming a `.h`
was in both. They are one set now (`gen_outputs`, any extension), so a `.inc`
an `action` writes and a header a template writes get the same answer.

`GENERATED_PATTERNS` keeps one entry per template that writes a name the GN
text never spells out - `mojom(...)` writes `<name>.mojom.h`, protobuf writes
`.pb.h`/`.pbzero.h`, `grit` and `vector_icons` likewise - and lost the three
another entry already matched: `.mojom-shared-internal`, `.mojom-features` and
`.mojom-mojolpm` are all `.mojom(-...).h`. `.rs.h` and `_jni.h` stay, at the
end: the build-file guards refuse a header nothing generates, but a binding
whose `.rs` file is not in the checkout falls through them, and only the
pattern then says the header resolves. Dropping those two to "keep it tidy"
changed the answer for 54 includes.

The merge is a rewrite, not a change of mind: every quoted include in the tree
- 769,312 of them - was resolved by the old code and by the new code, and the
two agreed on every one.

### `buildflags.h` is only generated where a target writes one

`GENERATED_PATTERNS` answered "generated" for every `buildflags.h`, which is
true for the hundred-odd directories that declare a `buildflag_header` and
false for `ui/gfx`. There, `harfbuzz_font_skia.h` and `render_text_harfbuzz.cc`
came from an upstream revision that includes `ui/gfx/buildflags.h` for
`USE_HARFRUST_GFX`, while this tree's `ui/gfx/BUILD.gn` predates the flag, so
the restore only moved the failure one file along:

```
../../ui/gfx/harfbuzz_font_skia.h:11:10: fatal error: 'ui/gfx/buildflags.h' file not found
```

The resolver reads every `buildflag_header` target now - `header` plus
`header_dir`, the GN file's own directory when that is absent - and resolves a
`buildflags.h` include only against those 145 paths, reached from the checkout
root or through an `include_dirs` entry (that is how
`partition_alloc/buildflags.h` matches its target). Both `ui/gfx` restores were
reverted, and the pass is back to `files needing restore: 0` with the two
includes counted as unresolvable.

### Names the build writes without spelling them out

The gen directory is on the include path, so an include never says `gen/`: "does
`ui/gfx/x/xproto.h` exist?" is a question about the build rules. GN writes most
generated names by interpolating a stem into a literal tail, and the stem is a
name the same build text holds:

| the build text | writes |
| --- | --- |
| `protos = [ "xproto", ... ]` and `"${proto}.h"` | `ui/gfx/x/xproto.h` |
| `sources = [ "cookies.webidl" ]` and `"{{source_name_part}}.h"` | `extensions/common/api/cookies.h` |
| `sources = [ "audio.sb" ]` and `"{{source_name_part}}.sb.h"` | `sandbox/policy/mac/audio.sb.h` |
| `output_name = "va_stubs"` and `"${invoker.output_name}.h"` | `media/gpu/vaapi/va_stubs.h` |
| `sources = [ "ia2_api_all.idl" ]` and midl's `"{{source_name_part}}.h"` | `third_party/iaccessible2/ia2_api_all.h` |

The resolver collects, per directory, the stems its build text holds and the
literal tails its rules interpolate into. The text read is the directory's
BUILD.gn plus what it imports, because the template that writes the tail
(`generate_stubs`, `midl`, `generated_types`, `flatbuffer`) lives in a .gni
while the stem is named at the call site. A `.mojom`/`.test-mojom` source
sitting beside the include settles the Mojo variants
(`rect.test-mojom-blink.h`), whose suffixes no GN text spells out at all.

This is what most of the 588 "target does not resolve here" lines turned out
to be. Reading the rules this way resolves 521 of them, which are back in the
tree: `ui/gfx/x/xproto.h` and its eleven sibling extensions (173 call sites,
written from the `protos` list), `extensions/common/api/*.h` (110, from the
schema lists and their `.webidl`/`.json` inputs), FlatBuffers'
`*_generated.h`, the MIDL headers, the sandbox profiles, the gperf DAFSA
tables (`-inc.cc`), `va_stubs.h`, and the blink automation mojoms. 67 are
left, and none of them is a line to add:

- 14 are checkdeps' own fixtures (`buildtools/checkdeps/testdata/...`,
  `/does_not_exist.h`): they include paths that do not exist on purpose, to
  test the checker.
- 26 are protoc-plugin outputs (`<name>.to_value.h`, `.equal.h`, `.ostream.h`,
  `.test.h` from `components/proto_extras`): the names live in the plugin's
  contract, not in any list GN is given.
- 13 name a header this checkout does not have and no BUILD.gn here lists
  (`gl_helper_scaling.h`, `texture_pool.h`, `cache_storage_helper.h`,
  `color_panel_bridge.h`, `frame_generator_util.h`,
  `activation_sequence_mojom_traits.h`, the media_router test data and the
  like): the line would point at a file that does not exist.
- 14 are generated names that need more than a stem and a tail:
  `core_probe_sink.h` (composed from `invoker` properties and a variable
  holding `$root_gen_dir`), `pulse_stubs.h` (`output_name` set in the parent
directory, whose BUILD.gn has no such name), perfetto's
  `chrome_track_event.descriptor.h`, the wayland client helpers, mediapipe's
  `metadata_schema_generated.h`, and `build/util/LASTCHANGE_commit_position.h`,
  which nothing in this tree writes. `dbus/dbus-protocol.h` is libdbus's own
  header, reached through pkg-config rather than this checkout.

### Widening the newer oracle

`--report-divergent` compares a file's include set against *every* oracle that
fits its body, so an include one era has and the other lacks is named even
though the checkout sits between them. Pointing it at `main` for whole
directories is what turns the per-file "closest copy wins" choice into a
check:

```bash
for d in media components third_party/blink; do
  curl -fsSL --retry 4 -o /tmp/dl/$d.tar.gz \
    "https://chromium.googlesource.com/chromium/src/+archive/refs/heads/main/$d.tar.gz" \
    && gzip -t /tmp/dl/$d.tar.gz \
    && mkdir -p /tmp/mainoracle/$d \
    && tar xzf /tmp/dl/$d.tar.gz -C /tmp/mainoracle/$d
done
```

`third_party/blink` also carries `web_tests`, which alone does not fit on a
small disk and which no include is compared against, so extract sources
only:

```bash
tar xzf blink.tar.gz -C /tmp/mainoracle/third_party/blink --wildcards \
    '*.cc' '*.h' '*.c' '*.mm' '*.inc' '*.hh' '*.hxx'
```

Every line is marked `present` (the checkout has it, so a restore picked one
of the two eras) or `absent` (the import stripped it and no restore could see
it), and generated headers are marked because those are the only ones the
build files can judge:

```
divergent includes: 1859 in 945 files (34 generated headers; 1413 already in
the checkout, i.e. a restore that picked one era)
  .../suggestions/suggestion.cc: only era159 has .../AtMemoryPayload_jni.h  (present)  (generated header)
```

The three directories give 169 (media), 1859 (blink) and 1721 (components)
divergent includes, 104 of them generated: 79 `absent` and 25 `present`.
Twenty-three of the present ones are headers this tree does write; the
outliers were `AtMemoryPayload_jni.h`, gone from `components/autofill` (its
`generate_jni` target lists no such class and the file never calls its jni
symbols), and `OmniboxActionFactory_jni.h`, left alone: it is upstream's line
in both eras, its java lives in `//chrome/browser/ui/android/omnibox`, and
this fork stubs `//chrome` out, so that target is short a source rather than
wrong, and nothing here decides it.

The same widened oracle makes the *missing* half visible to `--check`: those
three directories go from nothing to restore to 863 files and 1826 includes —
lines `main` has, the checkout lacks and whose body still matches. They are
not applied here: a 0.90 body match cannot separate such a line from one
`main` added together with code this checkout does not have, so they need the
same evidence as any other restore before they are written.

### When both eras agree

The per-file diff has a blind spot of its own. When a neighbouring include was
renamed between the two eras, the block is a *replacement* rather than a
deletion, and the rule that leaves replacements alone hid the stripped line
inside it. `base/trace_event/memory_pressure_level_proto.h` names
`perfetto::protos::pbzero::MemoryPressureLevel`; this checkout has
`base/memory/memory_pressure_level.h` where era 159 has
`memory_pressure_listener.h`, and *both* eras list
`base/tracing/protos/chrome_track_event.pbzero.h` after it. The build said:

```
../../base/trace_event/memory_pressure_level_proto.h:19:23: error: no member named 'protos' in namespace 'perfetto'
```

An include every oracle that fits the file lists is therefore restored even
inside a replaced block: one era's word is not evidence — that is how
`lib.rs.h` came back — but two eras' word is. `--common-only` restricts a run
to exactly that:

```bash
python3 tools/gn_import_repair/repair_includes.py --apply --common-only \
    --all-files --oracle-tree /tmp/era159 --oracle-tree /tmp/mainoracle \
    --subtree base --subtree url
# restored 1 includes in 1 files
```

In `base` and `url` that is the single `chrome_track_event.pbzero.h` line;
everything else the two eras disagree about stays put, including all 863
`main`-only candidates above. The same pass over `media`, `components` and
`third_party/blink` restores 286 includes in 160 files, every one of them a
line both eras list.

Carrying the newer oracle to the rest of the tree is what rules the replaced-
block blindness out everywhere: `services`, `content`, `ui`, `ash`,
`chromeos`, `net`, `cc`, `gpu`, `mojo`, `sandbox`, `device`, `storage`,
`crypto`, `dbus`, `gin`, `ipc`, `sql`, `printing`, `build`, `buildtools`,
`tools`, `pdf`, `google_apis`, `extensions`, `remoting` and `third_party`
(`blink`, `grpc`, `mediapipe`, `protobuf`, `crashpad`, `abseil-cpp`, `rust`,
`tflite_support`) take 213 more includes in 113 files, none of them in
`third_party`. Every one landed inside an include block, and each affected
directory now plans zero.

### When the newer copy has no line at all

Every pass above adds lines. The same oracle names lines that must not be
there, and only that direction catches a line a *previous* pass put back:
both eras are asked whether a missing include belongs, never whether a present
one does.

`third_party/ipcz` is the case. Era 159 has `src/util/safe_math.h`, main does
not, and eleven files included it. The import took main's text, so the header
was never in the checkout; the era-159 compares restored the eleven includes,
and the build stopped at `ipcz/message.h:21: fatal error: 'util/safe_math.h'
file not found` even though every oracle-based check said the tree was clean.

`--prune-extra` reads the other way: for each file, take the oracle copies
whose non-include text is identical to this checkout's, and drop any include
none of them names. Identical text is what makes it safe - the file is that
revision, so an include its copy lacks was added here. A file with fork edits
keeps every line, because nothing then proves which revision its includes
belong to; for several identical copies they must all lack the line.

```bash
python3 tools/gn_import_repair/repair_includes.py --all-files \
    --oracle-tree /tmp/mainoracle --prune-extra --apply
```

The newer tree alone is the oracle for this run. Passing era 159 as well is
not harmless: the kept set is the intersection of the copies, so an era-159
copy that lacks a line main has also names it (155 such lines in today's
trees, every one of them a line the era-159 pass restored from main's text). The whole-tree run
dropped 860 includes in 737 files, `ipcz` now matches main byte for byte, and
a second run finds nothing. Re-running the restore passes over the same
subtrees still plans zero, so the two directions agree.

The whole-tree run dropped 860 includes in 735 files. Nine of them were not
stray lines at all: `ui/base/models/tree_node_model.h` is only called
`ui/base/models/tree_model.h` in main, so `bookmark_node.h` here still needs
it, and the same goes for the include of `ui/base/test/ui_controls_internal_win.h`,
`services/network/public/cpp/avail_language_header_parser.h`, two woff2
headers in `web_font_decoder.cc` and a moved Blink gles test header. Those
nine are back; 851 stay gone.

Two shapes look like a line the copy lacks but are not, and both are now
refused:

- **The copy names the same header by another path.** This tree writes
  `../common/platform.h`, main writes `common/platform.h`; the header is the
  same one reached through a different include dir, and dropping it would lose
  `platform.h` outright. The basename is what ties the two spellings together.
- **The header exists here and nowhere in the copy's tree.** A vendor import
  carries its own revision, so a rename upstream reads as a deletion here:
  main renamed `ui/base/models/tree_node_model.h` to `tree_model.h`, and
  brotli's `state.h` and `static_init.h` to `enc_state.h` and
  `enc_static_init.h`. Three brotli encoders still have the old names and still
  compile against them. Generated headers are exempt: main generates those too,
  so their absence from an oracle tree says nothing.

With both, the run plans nothing and says how much it held back - 53 files on
one path spelling or another, and the rest by renamed headers.

The `third_party` trees that had no newer copy were covered one file at a time,
because the archive endpoint refused those paths: 3,404 of 3,449 source files
under 290 trees (`opus`, `zlib`, `libvpx`, `iamf_tools`, `sentencepiece`, the
rest). The 45 that had no copy are gone from both upstream mirrors. Against the
fuller oracle the prune still plans nothing, and neither does the restore pass
over the same trees.

`skia/` was still missing from the newer oracle, and that cost a build:

```
../../skia/ext/skia_utils_base.h:30:54: error: unknown type name 'SkString'
```

This checkout's copy of that header is main's text minus one declaration, so
main fits it easily - but the oracle tree had no `skia/` at all, only era 159
did, and a single fitting oracle used to corroborate nothing. Main's 222
`skia/` files are in the oracle now; comparing again restores the four lines
the import stripped from the header - `SkColor.h`, `SkColorType.h`,
`SkFlattenable.h` and `SkFontConfigInterface.h`, which is what `SkColor`,
`SkString`, `SkFontStyle` and `SkFontConfigInterface::FontIdentity` need - and
`skia/` plans zero afterwards.

### A file can hold fewer copies of a line than its copy does

Widening the oracle did not finish that class, and the next build said so:

```
../../skia/ext/font_utils.cc:92:34: error: use of undeclared identifier
    'SkFontScanner_Make_Fontations'
```

`font_utils.cc` names `SkFontScanner_Fontations.h` four times, once per
platform block - Android, Linux/ChromeOS, Fuchsia, and under
`SK_TYPEFACE_FACTORY_FONTATIONS` - and the import stripped the Linux and
Fuchsia ones. Both eras list them, so `--common-only` was ready to restore
them, and the planner refused: the file already included that path, which is
the rule that keeps a re-run from duplicating a line.

A duplicate is only a duplicate when the file already holds as many copies of
the header as its copy does. Each deleted include line may come back while the
copy has a spare, so the branch that lost its line is re-formed and a file
that still has every copy keeps refusing the extra one. Copies are counted by
header, not by line: the surviving copy usually carries a trailing `// IWYU
pragma: export`, and a comment is not a second include. Planning that as a
line count put 206 lines back into 110 files, every one of them a header the
file already had under a comment difference; counting headers leaves the two
that the build was missing. That also covers the X-macro blocks, which is why
the empty-`#define`/`#undef` allowance and this one agree instead of
overlapping.

An empty oracle copy is not evidence of anything, and it looks exactly like a
file the era does not have: the partial fetch left 51 `skia/` copies at zero
bytes, and `--common-only` then saw a single fitting oracle for each of those
files and restored nothing from them. Refetch a stub before reading its
silence as a missing line.

An include that lands in a file with fork edits cannot be judged this way.
Those stay, and `--report-divergent` is what names them.

### Corroboration is per line, not per file

`--common-only` asked the whole file to fit a copy, and a copy whose body had
drifted past `MIN_BODY_MATCH` in any part of it corroborated nothing at all.
A survey of the 95,100 files in the built trees found 4,327 where exactly one
copy fits (90,558 fit both), and those single copies name 2,293 includes this
checkout lacks. Split by whether the *other* copy of the same file also spells
the line:

| the other copy | lines | files | verdict |
| --- | --- | --- | --- |
| lists the line too | 1,370 | 597 | stripped line, restore |
| exists, lacks the line | 464 | 228 | line added after era 159, leave |
| does not exist | 456 | 267 | file postdates era 159, no second opinion |

The first row is the blind spot the unchanged-macro pass had, one level down:
`components/autofill/content/renderer/custom_form_control_script_executor.cc`
holds 34 include lines here against 46 in main and 47 in era 159, and all
eleven `v8/...` lines are in both copies - the file-level ratio was 0.87 over
unrelated edits elsewhere. `ash/wm/native_cursor_manager_ash.cc` is the same
shape with its `SkColor.h`.

So an include is corroborated when every existing copy of the file lists it.
Everything else about the pass is unchanged:

- each of the 1,370 lines sits in a plain deletion gap, so nothing is
  restored into a region this checkout has written; a block the checkout
  edited still needs the copies that *fit* to agree, which is what the
  `chrome_track_event.pbzero.h` rule above is for;
- two copies are still required - a file with a single copy corroborates
  nothing, which is why the three single-line files in that survey that have
  only era 159 (`apps/launcher.cc`, `apps/launcher.h`,
  `ui/base/x/x11_user_input_monitor.h`) stay unverified;
- an empty copy is not a witness, so a stub cannot silence a line.

`--apply --common-only` restores 1,370 includes in 597 files, and a re-run
plans zero.

### A copy's silence is not a veto when the body names the header

Requiring every copy to list the line turned an older copy's silence into a
veto, and the next build showed what that costs:

```
../../skia/ext/rgba_to_yuva.h:40:1: error: unknown type name 'SK_API'
```

`skia/ext/rgba_to_yuva.h` declares `ConvertYUVAToRGBA(const SkYUVAPixmaps&,
...)` here, and so does main; era 159 spells the same declaration with the
older `const SkYUVAInfo&, ..., const std::vector<SkPixmap>&` parameters and
never had `SkYUVAPixmaps.h` to list. Two eras that describe different code
cannot corroborate each other's include list, and the line main has is the
one the file's own text needs.

So a line is also restored when the file's non-include text names the
header's basename: `SkYUVAPixmaps` is written in the declarations the import
did not touch, which is evidence no oracle has to supply. Only names shaped
like a type or a function count, so a header called `types.h` is not "named"
by an English sentence that spells the word, and a name under four characters
is ignored.

That pass restores 275 includes in 194 files. Of the 2,293 the survey above
found, 104 are lines whose other copy exists and lacks them and 85 are in
files only one copy describes; the rest are lines two fitting copies disagree
about where this checkout's text names the header. Each one is an include the
file cannot say the name without.

### Which files a pass covers

The import emptied includes out of the C and Objective-C sources the same way
it did out of the C++ ones, so the pass covers every language the build
compiles: `.cc`, `.hh`, `.hpp`, `.hxx`, `.h`, `.inc`, `.ipp`, `.c`, `.cxx` and
`.m` (`SOURCE_EXTS`). Assembly (`.S`, `.asm`) is deliberately not included: a
check against the archives found no quoted include missing from any of them.
`--ext` limits a run to the given extensions, which is how the languages added
later were replayed without re-planning the 24000 files already done:

```bash
python3 tools/gn_import_repair/repair_includes.py --check --all-files \
    --ext .c --ext .cxx --ext .m --ext .hh --ext .hxx --oracle-tree /tmp/era159
```

That pass restored 82 include lines in 73 files. One of them is
`third_party/zlib/contrib/optimizations/inflate.c`, whose emptied
`#else /* !BUILDFIXED */` branch had dropped `#   include "inffixed.h"`, leaving
the build to fail on undeclared `lenfix` and `distfix`. The file list, not the
resolver, was the gap: a language covered only once stays exposed, so extend
`SOURCE_EXTS` rather than fixing the file the build names.

## Checking the includes by compiling

The include pass can only compare text, so the check that it is finished is a
compile. PartitionAlloc is self-contained enough to check without a Chromium
build: synthesize the one generated header it needs
(`gen/partition_alloc/buildflags.h`, one `PA_BUILDFLAG_INTERNAL_<name>()`
macro per flag listed in `partition_alloc/BUILD.gn`) and syntax-check every
`.cc` under `base/allocator/partition_allocator/src` with
`g++ -fsyntax-only -std=gnu++23 -DIS_PARTITION_ALLOC_IMPL -I<src> -Igen`.
Undeclared PA types and macros are then reported per file, which is how the
last eleven lines were found; platform-only files (`*_win.cc`, Fuchsia, Apple,
test-only) still fail on their missing SDK headers and should be read past.
Any flag value will do for this: the errors looked for are undeclared names,
which do not depend on which branches are switched on.
