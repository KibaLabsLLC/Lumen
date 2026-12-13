# Copyright 2025 The Chromium Authors
# Use of this source code is governed by a BSD-style license that can be
# found in the LICENSE file.

"""Writes an empty code cache manifest.

LDE has no V8, so a WebUI bundle has no code cache: the cache is a serialized
V8 compile result, and there is no engine to read it. The manifest still has to
exist, because generate_grd() lists it as an input, so this script writes the
same shape generate_code_cache.py wrote, with no files in it.
"""

import argparse
import json
import os


def main():
  parser = argparse.ArgumentParser()
  parser.add_argument('--out_folder', required=True)
  parser.add_argument('--out_manifest', required=True)
  args = parser.parse_args()

  manifest_data = {
    'base_dir': args.out_folder,
    'files': [],
  }

  manifest_path = os.path.normpath(
      os.path.join(os.getcwd(), args.out_manifest))
  os.makedirs(os.path.dirname(manifest_path), exist_ok=True)
  with open(manifest_path, 'w', newline='', encoding='utf-8') as manifest_file:
    json.dump(manifest_data, manifest_file)


if __name__ == '__main__':
  main()
