# Calculator title masks

The generated header contains grayscale alpha masks for the shaped Arabic
caption `الحاسِبة`, rasterized at native 16, 20, and 24 px sizes (100%, 125%,
and 150%). The renderer selects one mask at compile time; it does not scale a
bitmap. This is a calculator titlebar pilot, not a desktop-wide scale setting.

Regenerate with `python3 tools/generate_calculator_title_masks.py`. This needs
Pillow with libraqm support; the OS build only consumes the checked-in header.
The source font is DejaVu Sans. Its attribution and Bitstream Vera Fonts
license are in `DejaVuSans-LICENSE.txt`.

The default is 100%. Opt into a pilot size with
`make ZARQAA_EXTRA_CFLAGS=-DZARQAA_TITLE_SCALE_PERCENT=125` (or `150`); only
100, 125, and 150 are valid. Clean-rebuild when switching the flag because the
Makefile does not track compiler-flag changes.

For a legacy-title comparison with the same source tree, use
`-DZARQAA_CALCULATOR_TITLE_PILOT=0`; this restores the original Calculator
title and antialiased separator while leaving the pre-change sibling tree
untouched. The pilot identifies the Calculator by its application id, not its
display title.
