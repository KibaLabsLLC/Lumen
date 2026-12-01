#!/usr/bin/env python3
# Copyright 2026 The Chromium Authors
# Use of this source code is governed by a BSD-style license that can be
# found in the LICENSE file.
"""Repairs GN files after a source import removed quoted lines.

A source import that drops every line holding a quoted string leaves three
kinds of damage behind:

  * list entries disappear (`deps = [ "//a", ]` loses `"//a"`),
  * scalars disappear or arrive empty (`script = "//x.py"` vanishes),
  * arguments inside calls disappear (`rebase_path("//p", root_build_dir)`
    becomes `rebase_path(root_build_dir)`).

Every pass compares this checkout with an upstream Chromium checkout and only
proposes things upstream has and this checkout lacks, resolving here (the file
or directory exists, it is a DEPS-managed checkout, it is a generated
mojom/proto, or the label names a target declared in the referenced BUILD.gn).
An entry of `sources`, `public` or `inputs` resolves only when the file itself
is here or generated: those lists name files the build opens, and adding one
this checkout lacks only turns into `source file not found` in `gn gen`.
Anything that cannot be resolved is reported and left alone, because "did the
import strip it" and "is it simply newer upstream" cannot be told apart
statically.

Usage:
  # Dry run, all passes, printing what would change.
  python3 tools/gn_import_repair/gn_import_repair.py --upstream ../upstream/src

  # Apply the list restores (the only pass that edits files).
  python3 tools/gn_import_repair/gn_import_repair.py --upstream ../upstream/src \
      --apply --passes lists

  # Scan one subtree only, machine readable.
  python3 tools/gn_import_repair/gn_import_repair.py --upstream ../upstream/src \
      --only third_party/blink --passes scalars,calls --json

Get an upstream tree with `git clone --depth 1 https://chromium.googlesource.com/
chromium/src` or `gclient sync`. Only *.gn and *.gni files are read from it.
"""

import argparse
import collections
import json
import os
import re
import sys

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__))))

# Keys whose value is a list assigned to a target or template.
LIST_KEYS = (
    'sources', 'deps', 'public', 'public_deps', 'traits_sources',
    'traits_headers', 'traits_private_headers', 'inputs', 'data', 'defines',
    'cflags',
    'configs', 'public_configs', 'data_deps', 'outputs', 'visibility', 'libs',
    'include_dirs', 'frameworks', 'weak_frameworks', 'framework_dirs',
    'ldflags', 'lib_dirs', 'args', 'steps', 'cflags_c', 'cflags_cc',
    'cflags_objc', 'cflags_objcc', 'asmflags', 'swiftflags', 'rustflags',
)
# Keys that are additive: an entry that does not resolve must not block the
# ones that do (a permission or requirement list, unlike `deps`).
PARTIAL_KEYS = {
    'visibility', 'include_dirs', 'lib_dirs', 'frameworks', 'weak_frameworks',
    'framework_dirs', 'ldflags', 'libs', 'cflags_c', 'cflags_cc',
    'cflags_objc', 'cflags_objcc', 'asmflags', 'swiftflags', 'rustflags',
}
# Positional: appending is only safe when the local list is an upstream prefix.
POSITIONAL_KEYS = {'args', 'steps'}

FILE_KEYS = {'sources', 'inputs', 'traits_sources', 'traits_headers',
             'traits_private_headers'}
# Keys whose entries name files the build opens: compiled, copied or read. A
# label or a directory can resolve while the file does not exist here, so these
# entries are only restorable when the file itself is present.
SOURCE_KEYS = {'sources', 'public', 'inputs'}
LABEL_KEYS = {'deps', 'public_deps', 'data_deps', 'configs', 'public_configs',
              'visibility'}
GENERATED_RE = re.compile(r'\.(mojom|pb\.(cc|h))$')
# Tokens a list literal may follow when it is the value of an assignment.
LIST_PREV = '=+,-*/%&|^!<>(,:?'
CALL_FUNCS = ('rebase_path', 'get_path_info', 'get_label_info', 'read_file',
              'filter_include', 'filter_exclude', 'get_target_outputs',
              'exec_script', 'write_file', 'string_replace', 'path_exists',
              'string_split', 'string_join')
COND_RE = re.compile(r'^(if|else|foreach|while)\b')
# A declaration is `kind(<arguments>) {`, where the arguments may hold an
# expression rather than a literal name (`target(link_target_type, "child")`).
DECL_RE = re.compile(r'([A-Za-z_]\w*)\s*\(')
BLOCK_KEYWORDS = {'if', 'foreach', 'while', 'else'}


# --------------------------------------------------------------------------
# Lexing helpers
# --------------------------------------------------------------------------
def mask(text):
    """text with comments and string contents blanked, same length."""
    out = list(text)
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if c == '#':
            while i < n and text[i] != '\n':
                out[i] = ' '
                i += 1
        elif c == '"':
            i += 1
            while i < n and text[i] != '"':
                if text[i] == '\\' and i + 1 < n:
                    out[i] = ' '
                    i += 1
                out[i] = ' '
                i += 1
            i += 1
        else:
            i += 1
    return ''.join(out)


def targets(masked, text):
    """(kind, name, body_start, body_end) for every declaration body.

    The name is the last quoted string of the argument list, so
    `target(link_target_type, "child")` and `template("t")` both work.
    """
    res = []
    for m in DECL_RE.finditer(masked):
        kind = m.group(1)
        if kind in BLOCK_KEYWORDS:
            continue
        close = match_bracket(masked, m.end() - 1)
        if close < 0:
            continue
        rest = masked[close + 1:close + 40].lstrip(' \t')
        if rest[:1] == '\n':
            rest = rest[1:].lstrip(' \t')
        if not rest.startswith('{'):
            continue
        names = re.findall(r'"[^"]*"', text[m.end():close])
        name = names[-1].strip('"') if names else ' '.join(
            text[m.end():close].split())
        start = masked.index('{', close)
        depth = 0
        for j in range(start, len(masked)):
            if masked[j] == '{':
                depth += 1
            elif masked[j] == '}':
                depth -= 1
                if depth == 0:
                    res.append((kind, name, start + 1, j))
                    break
    return res


def match_bracket(masked, i):
    depth = 0
    for j in range(i, len(masked)):
        if masked[j] in '[({':
            depth += 1
        elif masked[j] in '])}':
            depth -= 1
            if depth == 0:
                return j
    return -1


def cond_stack(masked, text, body_start, pos):
    """Enclosing if/foreach headers, so equal lists in different branches are
    not confused with each other."""
    stack, start, i = [], body_start, body_start
    pos = min(pos, len(masked))
    while i < pos:
        c = masked[i]
        if c == '{':
            header = re.sub(r'\s+', ' ', text[start:i]).strip()
            stack.append(header if COND_RE.match(header) else '')
            start = i + 1
        elif c == '}':
            if stack:
                stack.pop()
            start = i + 1
        elif c == ';':
            start = i + 1
        i += 1
    return tuple(h for h in stack if h)


def list_blocks(masked, text, body_start, body_end, key):
    """List literals assigned to `key`, whatever expression precedes them.

    Returns (operator, open_bracket, close_bracket, condition stack) for
    `key = [ ... ]`, `key = [ ... ] + expr`, `key = expr + [ ... ]` including
    prefixes that hold calls and subscripts (`rebase_path(x, y) + [`,
    `invoker.sources + [`, `outputs[0] + [`).
    """
    out = []
    start_re = re.compile(r'(?:^|\n)[ \t]*' + key + r'[ \t]*(\+?=)')
    for m in start_re.finditer(masked[body_start:body_end]):
        op = m.group(1)
        p = body_start + m.end()
        limit = min(body_end, p + 4000)
        found = -1
        while p < limit:
            c = masked[p]
            if c == '[':
                q = p - 1
                while q > body_start and masked[q] in ' \t':
                    q -= 1
                if q < body_start or masked[q] in LIST_PREV:
                    found = p
                    break
                close = match_bracket(masked, p)   # a subscript, skip it
                if close < 0:
                    break
                p = close + 1
                continue
            if c == '\n':
                q = p - 1
                while q > body_start and masked[q] in ' \t':
                    q -= 1
                if q < body_start or masked[q] in LIST_PREV:
                    p += 1
                    continue
                break
            if c in '};':
                break
            p += 1
        if found < 0:
            continue
        close = match_bracket(masked, found)
        if close < 0:
            continue
        out.append((op, found, close,
                    cond_stack(masked, text, body_start,
                               body_start + m.start() + 1)))
    return out


def start_of_line(masked, pos):
    return masked.rfind('\n', 0, pos) + 1


def quoted(text, open_bracket, close_bracket):
    return re.findall(r'"[^"]*"', text[open_bracket + 1:close_bracket])


def line_of(text, pos):
    return text.count('\n', 0, pos) + 1


# --------------------------------------------------------------------------
# Resolution
# --------------------------------------------------------------------------
def deps_prefixes(root):
    """Directories the DEPS file guarantees after `gclient sync`, as relative
    paths with a trailing slash."""
    prefixes = set()
    for name in ('DEPS', 'DEPS.chromium'):
        path = os.path.join(root, name)
        if not os.path.exists(path):
            continue
        text = open(path, encoding='utf-8', errors='replace').read()
        for m in re.finditer(r"(?m)^\s*'(?:\+)?src/([^':]+)'\s*:", text):
            prefixes.add(m.group(1).rstrip('/') + '/')
    return prefixes


class Resolver:
    def __init__(self, root, prefixes):
        self.root = root
        self.prefixes = prefixes

    def path(self, value, filedir):
        """True/False/None for a filesystem path value."""
        if not value or '$' in value or '{{' in value:
            return None
        if value.startswith('//'):
            rel = value[2:]
            if rel == 'chrome' or rel.startswith('chrome/'):
                return False               # deleted by this fork
            full = os.path.join(self.root, rel)
            if os.path.exists(full):
                return True
            if rel.endswith('/*'):
                rel = rel[:-2]
            if any(rel.startswith(p) for p in self.prefixes):
                return True
            if GENERATED_RE.search(rel) and os.path.isdir(
                    os.path.dirname(os.path.join(self.root, rel))):
                return True
            return False
        full = os.path.normpath(os.path.join(self.root, filedir, value))
        if os.path.exists(full):
            return True
        rel = os.path.relpath(full, self.root)
        return any(rel.startswith(p) for p in self.prefixes)

    def source_path(self, value, filedir):
        """True only when value names a source file this checkout has.

        `sources`, `public` and `inputs` are opened by the build, so a
        DEPS-managed directory or a matching label is not evidence enough: the
        file has to be here, or be generated from a `*.mojom`/`*.pb.*` (or a
        `gen/` path) whose directory exists. Restoring an entry whose file is
        absent only trades a stripped BUILD.gn for `source file not found`.
        """
        if not value or '$' in value or '{{' in value:
            return False
        if value.startswith('//'):
            rel = value[2:]
        else:
            rel = os.path.normpath(os.path.join(filedir, value))
        rel = rel.replace(os.sep, '/')
        if rel == 'chrome' or rel.startswith('chrome/'):
            return False
        full = os.path.join(self.root, rel)
        if os.path.isfile(full):
            return True
        if rel.startswith('gen/') or GENERATED_RE.search(rel):
            return os.path.isdir(os.path.dirname(full))
        return False

    def label(self, value, local_names, filedir):
        if not value or '$' in value:
            return False
        if value in ('*', ':*'):
            return True
        rel = value[2:] if value.startswith('//') else value
        if rel == 'chrome' or rel.startswith('chrome/') or '/chrome:' in value:
            return False
        if value.endswith('/*'):
            return self.path(value[:-2], filedir) is True
        if value.startswith(':'):
            return value[1:] in local_names
        base, _, target = value.partition(':')
        if not base.startswith('//'):
            return False
        directory = base[2:]
        if target:
            for candidate in (os.path.join(directory, 'BUILD.gn'), directory):
                full = os.path.join(self.root, candidate)
                if os.path.isfile(full) and candidate.endswith('.gn'):
                    declared = set(re.findall(r'([A-Za-z_]\w*)\("[^"]*"\)',
                                              open(full, encoding='utf-8').read()))
                    if target in declared:
                        return True
            return any(directory.startswith(p) for p in self.prefixes)
        return self.path(base, filedir) is True

    def value(self, entry, key, filedir, local_names):
        v = entry.strip('"')
        if key in SOURCE_KEYS:
            return self.source_path(v, filedir)
        if key in FILE_KEYS:
            return self.path(v, filedir)
        if key in LABEL_KEYS:
            return self.label(v, local_names, filedir)
        if key in ('defines', 'cflags', 'cflags_c', 'cflags_cc', 'cflags_objc',
                   'cflags_objcc', 'asmflags', 'swiftflags', 'rustflags',
                   'ldflags', 'libs', 'frameworks', 'weak_frameworks'):
            return '$' not in v and '{{' not in v
        if key in ('include_dirs', 'lib_dirs', 'framework_dirs'):
            return self.path(v, filedir)
        if key in ('args', 'steps'):
            if not v or '$' in v or '{{' in v:
                return False
            if v.startswith('//'):
                return self.path(v, filedir) is True
            return True
        if key == 'outputs':
            if '$' in v or not v:
                return False
            full = os.path.join(self.root, v[2:] if v.startswith('//') else
                                os.path.join(filedir, v))
            return os.path.isdir(os.path.dirname(full) or self.root)
        return self.path(v, filedir) is True


# --------------------------------------------------------------------------
# Alignment
# --------------------------------------------------------------------------
def align(local_blocks, up_blocks, local_entries, up_entries):
    """Monotonic alignment of local list blocks to upstream ones."""
    n, m = len(local_blocks), len(up_blocks)
    if not n or not m:
        return []
    score = [[0] * (m + 1) for _ in range(n + 1)]
    for i in range(1, n + 1):
        for j in range(1, m + 1):
            best = max(score[i - 1][j], score[i][j - 1])
            if (local_blocks[i - 1][0] == up_blocks[j - 1][0]
                    and local_blocks[i - 1][3] == up_blocks[j - 1][3]):
                ls, us = set(local_entries[i - 1]), set(up_entries[j - 1])
                if ls <= us:
                    weight = 30 if ls == us else (4 if not ls else 20)
                    best = max(best, score[i - 1][j - 1] + weight)
            score[i][j] = best
    pairs, i, j = [], n, m
    while i > 0 and j > 0:
        lb, ub = local_blocks[i - 1], up_blocks[j - 1]
        ls, us = set(local_entries[i - 1]), set(up_entries[j - 1])
        same = lb[0] == ub[0] and lb[3] == ub[3] and ls <= us
        weight = (30 if ls == us else (4 if not ls else 20)) if same else 0
        if same and score[i][j] == score[i - 1][j - 1] + weight:
            pairs.append((i - 1, j - 1))
            i -= 1
            j -= 1
        elif score[i][j] == score[i - 1][j]:
            i -= 1
        else:
            j -= 1
    pairs.reverse()
    return pairs


# --------------------------------------------------------------------------
# Passes
# --------------------------------------------------------------------------
class Report:
    def __init__(self):
        self.entries = []

    def add(self, kind, path, line, target, detail, accepted=False,
            applied=False):
        self.entries.append({'pass': kind, 'path': path, 'line': line,
                             'target': target, 'detail': detail,
                             'accepted': accepted, 'applied': applied})


def iter_upstream(root, upstream, only):
    for path in sorted(_gn_files(root)):
        if only and only not in path:
            continue
        up = os.path.join(upstream, path)
        if not os.path.isfile(up):
            continue
        yield (path, open(os.path.join(root, path), encoding='utf-8').read(),
               open(up, encoding='utf-8').read())


def _gn_files(root):
    for base, dirs, files in os.walk(root):
        dirs[:] = [d for d in dirs
                   if d not in ('.git', 'out', 'node_modules', '.cipd')]
        for f in files:
            if f.endswith(('.gn', '.gni')):
                yield os.path.relpath(os.path.join(base, f), root)


def paired_targets(masked_local, text_local, masked_up, text_up):
    """Yield (kind, name, local span, upstream span or None)."""
    local = targets(masked_local, text_local)
    up = collections.defaultdict(list)
    for kind, name, bs, be in targets(masked_up, text_up):
        up[(kind, name)].append((bs, be))
    seen = collections.Counter()
    for kind, name, bs, be in local:
        key = (kind, name)
        idx = seen[key]
        seen[key] += 1
        spans = up.get(key, [])
        yield (kind, name, (bs, be), spans[idx] if idx < len(spans) else None)


def pass_lists(report, path, local, upstream_text, resolver, apply_edits):
    masked_local, masked_up = mask(local), mask(upstream_text)
    filedir = os.path.dirname(path)
    names = {n for _, n, _, _ in targets(masked_local, local)}
    edits = []
    seen_edits = set()

    def add_edit(start, close, missing, target, key):
        # Nested declarations (a template body and the target it creates) see
        # the same list; insert it once.
        ident = (start, close, tuple(missing))
        if ident in seen_edits:
            return False
        seen_edits.add(ident)
        edits.append((start, close, missing, target, key))
        return True

    for kind, name, (bs, be), uspan in paired_targets(
            masked_local, local, masked_up, upstream_text):
        if uspan is None:
            continue
        target = '%s("%s")' % (kind, name)
        for key in LIST_KEYS:
            lb = list_blocks(masked_local, local, bs, be, key)
            ub = list_blocks(masked_up, upstream_text, uspan[0], uspan[1], key)
            if not lb or not ub:
                continue
            le = [quoted(local, b[1], b[2]) for b in lb]
            ue = [quoted(upstream_text, b[1], b[2]) for b in ub]
            for li, ui in align(lb, ub, le, ue):
                missing = [e for e in ue[ui] if e not in le[li]]
                if not missing:
                    continue
                ok = [e for e in missing
                      if resolver.value(e, key, filedir, names)]
                if not ok:
                    report.add('lists', path, line_of(local, lb[li][1]),
                               target, '%s: nothing resolvable from %s'
                               % (key, ', '.join(missing)))
                    continue
                if key in PARTIAL_KEYS:
                    dropped = [e for e in missing if e not in ok]
                    missing = ok
                    if dropped:
                        report.add('lists', path, line_of(local, lb[li][1]),
                                   target, '%s: declined %s'
                                   % (key, ', '.join(dropped)))
                elif len(ok) != len(missing):
                    report.add('lists', path, line_of(local, lb[li][1]),
                               target, '%s: declined %s (unresolved entry)'
                               % (key, ', '.join(missing)))
                    continue
                elif key in POSITIONAL_KEYS and le[li] != ue[ui][:len(le[li])]:
                    report.add('lists', path, line_of(local, lb[li][1]),
                               target, '%s: declined %s (interior position)'
                               % (key, ', '.join(missing)))
                    continue
                if (path == 'BUILD.gn' and target == 'group("gn_all")'
                        and key == 'deps'):
                    # The root target tracks upstream's target graph, whose
                    # conditions drift between revisions; restoring pieces of
                    # it here never converges, so it is reviewed by hand.
                    report.add('lists', path, line_of(local, lb[li][1]),
                               target, 'deps: skipped gn_all by policy')
                    continue
                add_edit(lb[li][1], lb[li][2], missing, target, key)
        local_fvf = call_lists(local, masked_local, bs, be)
        up_fvf = call_lists(upstream_text, masked_up, uspan[0], uspan[1])
        if len(local_fvf) != len(up_fvf):
            if (len(up_fvf) > len(local_fvf)
                    or any(set(u[3]) - set(l[3])
                           for l, u in zip(local_fvf, up_fvf))):
                report.add('lists', path, line_of(local, bs), target,
                           'forward_variables_from: declined, %d call list(s) '
                           'here against %d upstream'
                           % (len(local_fvf), len(up_fvf)))
        else:
            for (lf, lo, lc, le), (uf, _, _, ue) in zip(local_fvf, up_fvf):
                if lf != uf:
                    report.add('lists', path, line_of(local, lo), target,
                               '%s: declined, call order differs' % lf)
                    continue
                missing = [e for e in ue if e not in le]
                if not missing:
                    continue
                if not all(re.fullmatch(r'"[^"]+"', e) for e in missing):
                    report.add('lists', path, line_of(local, lo), target,
                               '%s: declined %s' % (lf, ', '.join(missing)))
                    continue
                if not stripped_only(upstream_text, local, missing):
                    report.add('lists', path, line_of(local, lo), target,
                               '%s: declined %s (target differs beyond the '
                               'stripped lines)'
                               % (lf, ', '.join(e.strip('"') for e in missing)))
                    continue
                if not add_edit(lo, lc, missing, target, lf):
                    continue
                report.add('lists', path, line_of(local, lo), target,
                           '%s: +%s' % (lf, ', '.join(missing)),
                           accepted=True, applied=apply_edits)
    if not edits:
        return local
    new = local
    for start, close, missing, target, key in sorted(edits, key=lambda e: -e[0]):
        new = _insert_entries(new, start, close, missing, key)
        report.add('lists', path, line_of(local, start), target,
                   '%s: +%s' % (key, ', '.join(missing)),
                   accepted=True, applied=apply_edits)
    return new if apply_edits else local


def _insert_entries(text, start, close, missing, key):
    """Add entries to the list spanning [start, close] in text."""
    inner = text[start + 1:close]
    line_start = start_of_line(text, start)
    key_indent = re.match(r'[ \t]*', text[line_start:]).group(0)
    if '\n' not in inner:
        existing = re.findall(r'"[^"]*"', inner)
        if key in ('forward_variables_from', 'not_needed'):
            body = ' ' + ', '.join(existing + missing) + ' '
        else:
            body = ('\n' + ''.join(key_indent + '  ' + e + ',\n'
                                   for e in existing + missing) + key_indent)
        return text[:start + 1] + body + text[close:]
    lines = inner.split('\n')
    last = None
    for i, line in enumerate(lines):
        if re.search(r'"[^"]*"', line):
            last = i
    if last is None:
        indent = key_indent + '  '
        body = ''.join(indent + e + ',\n' for e in missing)
        pos = start + 1 + len(inner) - len(lines[-1])
        return text[:pos] + body + text[pos:]
    line = lines[last]
    quote_end = None
    for match in re.finditer(r'"[^"]*"', line):
        quote_end = match.end()
    line_start = start + 1 + sum(len(x) + 1 for x in lines[:last])
    end_of_line = line_start + len(line)
    indent = re.match(r'[ \t]*', line).group(0)
    if quote_end is not None:
        # The entry owns everything up to the end of its line, comment
        # included, so the comma goes right after the closing quote.
        tail = line[quote_end:]
        if not tail.lstrip().startswith(','):
            text = text[:line_start + quote_end] + ',' + text[line_start + quote_end:]
            end_of_line += 1
    elif not line.rstrip().endswith(','):
        text = text[:end_of_line] + ',' + text[end_of_line:]
        end_of_line += 1
    body = '\n' + ''.join(indent + e + ',\n' for e in missing).rstrip('\n')
    return text[:end_of_line] + body + text[end_of_line:]


FVF_RE = re.compile(r'\b(forward_variables_from|not_needed)\s*\(')


def call_lists(text, masked, start, end):
    """List literals passed to forward_variables_from / not_needed."""
    res = []
    for m in FVF_RE.finditer(masked, start, end):
        p, depth = m.end(), 0
        while p < end:
            c = masked[p]
            if c == '(':
                depth += 1
            elif c == ')':
                if depth == 0:
                    break
                depth -= 1
            elif c == '[' and depth == 0:
                close = match_bracket(masked, p)
                if close < 0:
                    break
                res.append((m.group(1), p, close, quoted(text, p, close)))
                p = close + 1
                continue
            p += 1
    return res


def stripped_only(up_body, local_body, missing):
    """True when upstream minus the lines holding `missing` is this body.

    These lists name variables, and upstream refactors them; only text that is
    literally upstream with those lines deleted may be restored."""
    drop = set(missing)

    def norm(body, dropping):
        out = []
        for line in body.split('\n'):
            s = line.strip()
            if (s and dropping and s.rstrip(',') in drop
                    and re.fullmatch(r'"[^"]*",?', s)):
                continue
            if s:
                out.append(' '.join(line.split()))
        return out

    return norm(up_body, True) == norm(local_body, False)


def outside_targets(text, spans):
    """text with every target body blanked, same length so offsets hold."""
    keep = list(text)
    for start, end in spans:
        for i in range(start, end):
            keep[i] = '\n'
    return ''.join(keep)


def pass_file_scope_lists(report, path, local, upstream_text, resolver,
                          apply_edits):
    """List variables defined outside any target, e.g. the file-wide
    `visibility` a template forwards into every target it creates."""
    masked_local, masked_up = mask(local), mask(upstream_text)
    body_l = outside_targets(local, [(b, e) for _, _, b, e in
                                     targets(masked_local, local)])
    body_u = outside_targets(upstream_text, [(b, e) for _, _, b, e in
                                             targets(masked_up, upstream_text)])
    masked_fl, masked_fu = mask(body_l), mask(body_u)
    filedir = os.path.dirname(path)
    names = set()
    edits = []
    for key in LIST_KEYS:
        if key in POSITIONAL_KEYS:
            continue
        lb = list_blocks(masked_fl, body_l, 0, len(body_l), key)
        ub = list_blocks(masked_fu, body_u, 0, len(body_u), key)
        if not lb or not ub:
            continue
        le = [quoted(local, b[1], b[2]) for b in lb]
        ue = [quoted(body_u, b[1], b[2]) for b in ub]
        for li, ui in align(lb, ub, le, ue):
            missing = [e for e in ue[ui] if e not in le[li]]
            if not missing:
                continue
            ok = [e for e in missing if resolver.value(e, key, filedir, names)]
            if not ok:
                report.add('lists', path, line_of(local, lb[li][1]),
                           '<file scope>', '%s: nothing resolvable from %s'
                           % (key, ', '.join(missing)))
                continue
            if key in PARTIAL_KEYS:
                missing = ok
            elif len(ok) != len(missing):
                report.add('lists', path, line_of(local, lb[li][1]),
                           '<file scope>', '%s: declined %s'
                           % (key, ', '.join(missing)))
                continue
            edits.append((lb[li][1], lb[li][2], missing, '<file scope>', key))
    if not edits:
        return local
    new = local
    for start, close, missing, target, key in sorted(edits, key=lambda e: -e[0]):
        new = _insert_entries(new, start, close, missing, key)
        report.add('lists', path, line_of(local, start), target,
                   '%s: +%s' % (key, ', '.join(missing)),
                   accepted=True, applied=apply_edits)
    return new if apply_edits else local


SCALAR_RE = re.compile(r'(?m)^[ \t]*([A-Za-z_]\w*)[ \t]*=[ \t]*')


def scalar_value(text, pos):
    """The single-string value of an assignment whose '=' ends at pos."""
    p, newlines, n = pos, 0, len(text)
    while p < n and text[p] in ' \t\n':
        if text[p] == '\n':
            newlines += 1
            if newlines > 1:
                return None
        p += 1
    if p < n and text[p] == '"':
        q = p + 1
        while q < n:
            if text[q] == '\\':
                q += 2
                continue
            if text[q] == '"':
                return text[p + 1:q]
            if text[q] == '\n':
                return None
            q += 1
    return None


def scalars(text, masked, start, end):
    out = []
    for m in SCALAR_RE.finditer(masked, start, end):
        out.append((m.group(1), scalar_value(text, m.end()),
                    line_of(text, m.start())))
    return out


def pass_scalars(report, path, local, upstream_text, resolver):
    masked_local, masked_up = mask(local), mask(upstream_text)
    filedir = os.path.dirname(path)
    for kind, name, (bs, be), uspan in paired_targets(
            masked_local, local, masked_up, upstream_text):
        if uspan is None:
            continue
        have = {n for n, v, _ in scalars(local, masked_local, bs, be)}
        seen = set()
        for key, value, line in scalars(upstream_text, masked_up, *uspan):
            if not value or key in have or key in seen:
                continue
            seen.add(key)
            state = resolver.path(value, filedir)
            if state:
                report.add('scalars', path, line, '%s("%s")' % (kind, name),
                           '%s = "%s" (absent here)' % (key, value))
            elif state is False:
                report.add('scalars', path, line, '%s("%s")' % (kind, name),
                           '%s = "%s" (declined: does not resolve)'
                           % (key, value))


def split_args(masked, open_paren):
    """Spans of the top-level arguments of the call at open_paren."""
    close = match_bracket(masked, open_paren)
    if close < 0:
        return None, None
    spans, depth, start = [], 0, open_paren + 1
    for p in range(open_paren + 1, close):
        if masked[p] in '[({':
            depth += 1
        elif masked[p] in '])}':
            depth -= 1
        elif masked[p] == ',' and depth == 0:
            spans.append((start, p))
            start = p + 1
    if masked[start:close].strip():
        spans.append((start, close))
    return close, spans


def calls(text, masked, start, end):
    out = collections.defaultdict(list)
    pattern = re.compile(r'\b(' + '|'.join(CALL_FUNCS) + r')\s*\(')
    for m in pattern.finditer(masked, start, end):
        close, spans = split_args(masked, m.end() - 1)
        if close < 0 or close > end:
            continue
        args = [' '.join(text[s:e].split()) for s, e in spans]
        out[m.group(1)].append((m.start(), args))
    return out


def subsequence(small, big):
    it = iter(big)
    return all(any(x == y for y in it) for x in small)


def pass_calls(report, path, local, upstream_text, resolver):
    masked_local, masked_up = mask(local), mask(upstream_text)
    filedir = os.path.dirname(path)
    for kind, name, (bs, be), uspan in paired_targets(
            masked_local, local, masked_up, upstream_text):
        if uspan is None:
            continue
        local_calls = calls(local, masked_local, bs, be)
        up_calls = calls(upstream_text, masked_up, *uspan)
        for fn in CALL_FUNCS:
            for (pos, la), (_, ua) in zip(local_calls.get(fn, []),
                                          up_calls.get(fn, [])):
                if la == ua or not ua or not subsequence(la, ua):
                    continue
                missing = [a for a in ua if a not in la]
                if not missing or not all(
                        re.fullmatch(r'"[^"]*"', a) for a in missing):
                    continue
                states = [resolver.path(a.strip('"'), filedir) for a in missing]
                if all(states):
                    report.add('calls', path, line_of(local, pos),
                               '%s("%s")' % (kind, name),
                               '%s(): +%s' % (fn, ', '.join(missing)))
                else:
                    report.add('calls', path, line_of(local, pos),
                               '%s("%s")' % (kind, name),
                               '%s(): declined %s (does not resolve)'
                               % (fn, ', '.join(missing)))


def pass_visibility(report, path, local, upstream_text):
    """Empty visibility lists and lists shortened to nothing.

    `visibility = []  # Allow re-assignment of list.` must be followed by the
    real list; if an import removed that line the target becomes invisible and
    every dependant fails with "not in ...'s visibility list: []".
    """
    masked = mask(local)
    for kind, name, bs, be in targets(masked, local):
        assigns = [(m.start(), m.group(1))
                   for m in SCALAR_RE.finditer(masked, bs, be)
                   if m.group(1) == 'visibility']
        if not assigns:
            continue
        for idx, (pos, _) in enumerate(assigns):
            value = scalar_value(local, masked.index('=', pos) + 1)
            if value != '':
                continue
            later = assigns[idx + 1:]
            if not later:
                report.add('visibility', path, line_of(local, pos),
                           '%s("%s")' % (kind, name),
                           'visibility is empty and never re-assigned; the '
                           'target is invisible to its dependants')
            elif all(scalar_value(local, masked.index('=', p) + 1) == ''
                     for p, _ in later):
                report.add('visibility', path, line_of(local, pos),
                           '%s("%s")' % (kind, name),
                           'every visibility assignment is empty')


# --------------------------------------------------------------------------
# Driver
# --------------------------------------------------------------------------
def main(argv):
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--upstream', required=True,
                        help='path to an upstream Chromium src checkout')
    parser.add_argument('--root', default=REPO_ROOT,
                        help='checkout to repair (default: repository root)')
    parser.add_argument('--passes', default='lists,scalars,calls,visibility',
                        help='comma separated: lists, scalars, calls, visibility')
    parser.add_argument('--only', default=None,
                        help='only paths containing this substring')
    parser.add_argument('--apply', action='store_true',
                        help='write the list restores; other passes only report')
    parser.add_argument('--json', action='store_true', help='JSON output')
    args = parser.parse_args(argv)

    passes = [p.strip() for p in args.passes.split(',') if p.strip()]
    unknown = set(passes) - {'lists', 'scalars', 'calls', 'visibility'}
    if unknown:
        parser.error('unknown pass(es): %s' % ', '.join(sorted(unknown)))
    if not os.path.isdir(args.upstream):
        parser.error('--upstream is not a directory: %s' % args.upstream)

    resolver = Resolver(args.root, deps_prefixes(args.root))
    report = Report()
    changed = []
    for path, local, upstream_text in iter_upstream(
            args.root, args.upstream, args.only):
        if 'lists' in passes:
            new = pass_lists(report, path, local, upstream_text, resolver,
                             args.apply)
            new = pass_file_scope_lists(report, path, new, upstream_text,
                                        resolver, args.apply)
            if new != local:
                with open(os.path.join(args.root, path), 'w',
                          encoding='utf-8') as handle:
                    handle.write(new)
                changed.append(path)
        if 'scalars' in passes:
            pass_scalars(report, path, local, upstream_text, resolver)
        if 'calls' in passes:
            pass_calls(report, path, local, upstream_text, resolver)
        if 'visibility' in passes:
            pass_visibility(report, path, local, upstream_text)

    entries = report.entries
    if args.json:
        json.dump({'changed': changed, 'findings': entries}, sys.stdout,
                  indent=2)
        sys.stdout.write('\n')
    else:
        accepted = [e for e in entries if e['accepted']]
        for e in entries:
            mark = '+' if e['accepted'] else '-'
            print('%s %-12s %s:%d  %s  %s' % (mark, e['pass'], e['path'],
                                              e['line'], e['target'],
                                              e['detail']))
        counts = collections.Counter(e['pass'] for e in accepted)
        print('\n%d finding(s), %d restorable (%s), %d declined; %d file(s) %s'
              % (len(entries), len(accepted),
                 ', '.join('%s=%d' % (k, counts[k]) for k in sorted(counts)) or '-',
                 len(entries) - len(accepted), len(changed),
                 'written' if args.apply else 'would be written'))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
