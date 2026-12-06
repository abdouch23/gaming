# stb_textedit (vendored)

- Upstream: https://github.com/nothings/stb
- File: `stb_textedit.h`
- Version: 1.16 (2026-11-12)
- Author: Sean Barrett
- License: dual-licensed **MIT** or **public domain** (see the end of the header)

ZarqaaOS uses `stb_textedit.h` as the editing core of the `Zarqaa Word`
application (`desktop/applications/word.c`). The OS supplies the text buffer,
word-wrapped layout row, character widths, and insertion/deletion callbacks;
stb_textedit supplies cursor movement, selection, undo/redo and click/drag
mapping.
