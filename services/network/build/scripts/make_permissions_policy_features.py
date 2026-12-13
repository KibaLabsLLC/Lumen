# Copyright 2020 The Chromium Authors
# Use of this source code is governed by a BSD-style license that can be
# found in the LICENSE file.

import sys
import os

# json5_generator and template_expander live beside this script, so they are
# importable without a path hack.
current_dir = os.path.dirname(os.path.abspath(__file__))
sys.path.append(current_dir)

import json5_generator  # noqa: E402
import template_expander  # noqa: E402


class PermissionsPolicyFeatureWriter(json5_generator.Writer):
    file_basename = 'permissions_policy_features_generated'

    def __init__(self, json5_file_path, output_dir):
        super(PermissionsPolicyFeatureWriter, self).__init__(
            json5_file_path, output_dir
        )

        current_dir = os.path.dirname(os.path.realpath(__file__))

        @template_expander.use_jinja(
            self.file_basename + '.cc.tmpl',
            template_dir=os.path.join(current_dir, 'templates'),
        )
        def generate_implementation():
            return {
                'input_files': self._input_files,
                'features': self.json5_file.name_dictionaries,
            }

        self._outputs = {
            self.file_basename + '.cc': generate_implementation,
        }


if __name__ == '__main__':
    json5_generator.Maker(PermissionsPolicyFeatureWriter).main()
