# Colloid default icon pack

These PNG icons are rendered from the SVG sources of the Colloid icon theme:

- Project: https://github.com/vinceliuice/Colloid-icon-theme
- License: GPL-3.0 (see `LICENSE` in this directory)

Colloid is the default KibaOS icon pack. `ash/system/kibaos/kiba_icon_theme.cc`
compiles these images into the resource bundle, so the shell keeps the Colloid
look when the theme is not installed. At run time the shell first looks for the
icon in the installed icon packs (`Colloid` by default, then its inherited
themes and `hicolor`); these bundled images are the fallback.
