# Copyright 2012 The Chromium Authors
# Use of this source code is governed by a BSD-style license that can be
# found in the LICENSE file.
#
# This file is used to assign starting resource ids for resources and strings
# used by Chromium.  This is done to ensure that resource ids are unique
# across all the grd files.  If you are adding a new grd file, please add
# a new entry to this file.
#
# The entries below are organized into sections. When adding new entries,
# please use the right section. Try to keep entries in alphabetical order.
#
# - chrome/app/
# - chrome/browser/
# - chrome/ WebUI
# - chrome/ miscellaneous
# - chromeos/
# - components/
# - ios/ (overlaps with chrome/)
# - content/
# - everything else
#
# The range of ID values, which is used by pak files, is from 0 to 2^16 - 1.
#
# IMPORTANT: For update instructions, see README.md.
{
  # The first entry in the file, SRCDIR, is special: It is a relative path from
  # this file to the base of your checkout.
  "SRCDIR": "../..",

  # START chrome/app section.
  #
  # chrome/ and ios/chrome/ must start at the same id.
  # App only use one file depending on whether it is iOS or other platform.
  # Chromium strings and Google Chrome strings must start at the same id.
  # We only use one file depending on whether we're building Chromium or
  # Google Chrome.

  # Leave lots of space for generated_resources since it has most of our
  # strings.


  # These each start with the same resource id because we only use one
  # file for each build (chromiumos, google_chromeos, linux, mac, or win).


  # Leave space for theme_resources since it has many structures.
  # END chrome/app section.

  # START chrome/browser section.
  # Both browser_resources.grd for chrome/browser/actor/resources and
  # chrome/browser/actor/resources/internal start with the same ids because only
  # one of them is built depending on if is_chrome_branded is true.
  # Both indigo_strings.grd for chrome/browser/indigo/resources and
  # chrome/browser/indigo/resources/internal start with the same ids because
  # only one of them is built.
  # chrome/browser/glic/resources/internal/browser_resources.grd and
  # chrome/browser/glic/resources/browser_resources.grd must share the same id
  # because they define the same resources, but only one of them is built
  # depending on whether src_internal is available.
  # chrome/browser/indigo/resources/internal/browser_resources.grd and
  # chrome/browser/indigo/resources/browser_resources.grd must share the same id
  # because they define the same resources, but only one of them is built
  # depending on whether src_internal is available.
  # END chrome/browser section.

  # START chrome/ WebUI resources section
    "<(SHARED_INTERMEDIATE_DIR)/chrome/browser/resources/glic/selection_overlay/resources.grd": {
    "META": {"sizes": {"includes": [30]}},
    "includes": [4033],
  },
    "<(SHARED_INTERMEDIATE_DIR)/chrome/browser/resources/guest_view_shared/resources.grd": {
    "META": {"sizes": {"includes": [10]}},
    "includes": [4035],
  },
   "<(SHARED_INTERMEDIATE_DIR)/chrome/browser/resources/tabstrip_ntb/resources.grd": {
    "META": {"sizes": {"includes": [20]}},
    "includes": [4663],
  },
   "<(SHARED_INTERMEDIATE_DIR)/chrome/browser/resources/webui_toolbar/code_cache_resources.grd": {
    "META": {"sizes": {"includes": [50]}},
    "includes": [4665],
  },
   "<(SHARED_INTERMEDIATE_DIR)/chrome/browser/resources/webui_toolbar/resources.grd": {
    "META": {"sizes": {"includes": [100]}},
    "includes": [4670],
  },
  # END chrome/ WebUI resources section

  # START chrome/ miscellaneous section.
  # END chrome/ miscellaneous section.

  # START chromeos/ section.
  "chromeos/resources/chromeos_strings.grd": {
    # Big alignment at start of section.
    "META": {"align": 100},
    "messages": [5700],
  },
  "chromeos/ash/components/emoji/emoji.grd" : {
    "META": {"sizes": {"includes": [45],}},
    "includes" : [5740],
  },
  "chromeos/ash/resources/ash_resources.grd": {
    "includes": [5780],
  },
  # Both boca_receiver_app_bundle_resources.grd and
  # boca_receiver_app_bundle_mock_resources.grd start with the same id because
  # only one of them is built depending on if actual app is available.
  # Both boca_app_bundle_resources.grd and boca_app_bundle_mock_resources.grd
  # start with the same id because only one of them is built depending on if
  # actual app is available.
  # Both help_app_kids_magazine_bundle_resources.grd and
  # help_app_kids_magazine_bundle_mock_resources.grd start with the same id
  # because only one of them is built depending on if src_internal is available.
  # Lower bound for number of resource ids is the number of files, which is 3 in
  # in this case (HTML, JS and CSS file).
  # Both help_app_bundle_resources.grd and help_app_bundle_mock_resources.grd
  # start with the same id because only one of them is built depending on if
  # src_internal is available. Lower bound is that we bundle ~100 images for
  # offline articles with the app, as well as strings in every language (74),
  # and bundled content in the top 25 languages (25 x 2).
  # Both media_app_bundle_resources.grd and media_app_bundle_mock_resources.grd
  # start with the same id because only one of them is built depending on if
  # src_internal is available. Lower bound for number of resource ids is number
  # of languages (74).
  # Both ash_eche_bundle_resources.grd and ash_eche_bundle_mock_resources.grd
  # start with the same id because only one of them is built depending on if
  # src_internal is available.


  # Both projector_app_bundle_resources.grd and projector_app_bundle_mock_resources.grd
  # start with the same id because only one of them is built depending on if
  # src_internal is available. Lower bound for number of resource ids is number
  # of languages (79).

  # END chromeos/ section.

  # START components/ section.
  # Both Chrome and Chromium alternative states data must start with the same id.
  # Depending on the build only one of them is used.
  # Chromium strings and Google Chrome strings must start at the same id.
  # We only use one file depending on whether we're building Chromium or
  # Google Chrome.
  "components/components_chromium_strings.grd": {
    # Big alignment at start of section.
    "messages": [7020],
  },
  "components/components_google_chrome_strings.grd": {
    "messages": [7020],
  },
  "components/components_locale_settings.grd": {
    "META": {"join": 2},
    "includes": [7040],
    "messages": [7060],
  },
  "components/components_strings.grd": {
    "messages": [7080],
  },
  # components_variant_internal_strings.grd and
  # components_variant_public_strings.grd must share the same id because they
  # define the same strings, but only one of them is built depending on whether
  # src_internal is available.
  "components/components_variant_public_strings.grd": {
    "messages": [7090],
  },
  "components/embedder_support/android/java/strings/web_contents_delegate_android_strings.grd": {
    "messages": [7100],
  },
  # metrics/internal/server_urls.grd and metrics/server_urls.grd must share the
  # same id because they define the same strings, but only one of them is built
  # depending on whether src_internal is available.
  "components/metrics/server_urls.grd": {
    "messages": [7130],
  },
  # components/policy/resources/policy_templates.grd and
  # components/policy/resources/policy_templates.build.grd must share the same
  # id because they are based on the same structure, however they are used in
  # different pipelines.
  "components/privacy_sandbox_strings.grd": {
    "messages": [7200],
  },
  "components/resources/components_resources.grd": {
    "includes": [7220],
  },
  "components/resources/components_scaled_resources.grd": {
    "structures": [7240],
  },
    "<(SHARED_INTERMEDIATE_DIR)/components/webui/regional_capabilities_internals/resources/resources.grd": {
    "META": {"sizes": {"includes": [5]}},
    "includes": [7490],
  },
  # END components/ section.

  # START ios/ section.
  #
  # chrome/ and ios/chrome/ must start at the same id.
  # App only use one file depending on whether it is iOS or other platform.



  # Chromium strings and Google Chrome strings must start at the same id.
  # We only use one file depending on whether we're building Chromium or
  # Google Chrome.

  # END ios/ section.

  # START ios_internal/ section.
  # END ios_internal/ section.

  # START content/ section.

  # These files are generated during the build.
  # END content/ section.

  # START "everything else" section.
  # Everything but chrome/, chromeos/, components/, content/, and ios/
  "ash/ash_strings.grd": {
    # Big alignment at start of section.
    "META": {"align": 100},
    "messages": [9000],
  },
  "ash/keyboard/ui/keyboard_resources.grd": {
    "includes": [9120],
  },
  "ash/login/resources/login_resources.grd": {
    "structures": [9140],
  },
  "ash/login/resources/ash_login_strings.grd": {
    "messages": [9150],
  },
  "ash/public/cpp/resources/ash_public_unscaled_resources.grd": {
    "includes": [9160],
    "structures": [9180],
  },
  "ash/quick_insert/resources/quick_insert_resources.grd": {
    "structures":[9190],
  },
  "ash/resources/ash_scaled_resources.grd": {
    "structures": [9198],
  },
  "ash/system/mahi/resources/mahi_resources.grd": {
    "structures":[9200],
  },
  "ash/system/video_conference/resources/vc_resources.grd": {
    "structures":[9220],
  },
  "ash/wm/overview/birch/resources/coral_resources.grd": {
    "structures":[9230],
  },
  "base/tracing/protos/resources.grd": {
    "includes": [9240],
  },

  "device/bluetooth/bluetooth_strings.grd": {
    "messages": [9320],
  },

  "device/fido/fido_strings.grd": {
    "messages": [9340],
  },


  "net/base/net_resources.grd": {
    "includes": [9500],
  },

  "remoting/resources/remoting_strings.grd": {
    "messages": [9520],
  },

  "services/device/public/cpp/usb/resources/usb_ids_resources.grd": {
    "includes": [9530],
  },
  "services/services_strings.grd": {
    "messages": [9540],
  },
  "third_party/libaddressinput/chromium/address_input_strings.grd": {
    "messages": [9680],
  },

  "ui/base/test/ui_base_test_resources.grd": {
    "messages": [9700],
  },
  "ui/chromeos/resources/ui_chromeos_resources.grd": {
    "structures": [9720],
  },
  "ui/chromeos/ui_chromeos_strings.grd": {
    "messages": [9760],
  },
  "ui/resources/ui_resources.grd": {
    "structures": [9820],
  },
  "ui/resources/ui_lottie_resources.grd": {
    "structures": [9830],
  },
  "ui/resources/ui_unscaled_resources.grd": {
    "includes": [9840],
  },
  "ui/strings/app_locale_settings.grd": {
    "messages": [9860],
  },
  "ui/strings/auto_image_annotation_strings.grd": {
    "messages": [9870],
  },
  "ui/strings/ax_strings.grd": {
    "messages": [9880],
  },
  "ui/strings/ui_strings.grd": {
    "messages": [9900],
  },
  "ui/views/resources/views_resources.grd": {
    "structures": [9940],
  },

  # This file is generated during the build.
  # .grd extension is required because it's checked before var interpolation.
  "<(DEVTOOLS_GRD_PATH).grd": {
    # In debug build, devtools frontend sources are not bundled and therefore
    # includes a lot of individual resources
    "META": {"sizes": {"includes": [4000],}},
    "includes": [10040],
  },

  # This file is generated during the build.





  "lumen/resources/files_page_slots.grd": {
    "META": {"sizes": {"includes": [10]}},
    "includes": [10160],
  },

  "ash/system/kibaos/kiba_icon_resources.grd": {
    "META": {"sizes": {"includes": [27]}},
    "includes": [10170],
  },


  # END "everything else" section.
  # Everything but chrome/, components/, content/, and ios/

  # Thinking about appending to the end?
  # Please read the header and find the right section above instead.
}
