# Third-party notices

## Application engines added in the 2026 redesign

- **libvterm** — VT220/xterm screen emulation for Terminal. Source: https://github.com/neovim/libvterm (`mirror`, revision `dfc4c5e5b3dd99247dc95031a8f40087f181dea5`). MIT license; full notice in `third_party/libvterm/LICENSE`.
- **TinyExpr** — expression parsing and evaluation for Calculator. Source: https://github.com/codeplea/tinyexpr (revision `ba2e32bbcc2d1e644a7e132d24c2f542821cabe0`). zlib license; full notice in `third_party/tinyexpr/LICENSE`.

## lwIP

- Project: https://github.com/lwip-tcpip/lwip
- Purpose in ZarqaaOS: TCP/IP protocol stack (ARP, IPv4, DHCP, DNS, TCP/UDP as configured).
- License: BSD 3-Clause / modified BSD, as stated by the upstream project and the license headers in `libs/lwip/`.
- License text: `licenses/lwip-BSD-3-Clause.txt`.

## minimp3

- Project: https://github.com/lieff/minimp3
- Purpose in ZarqaaOS: MP3 decoding used by Audio Player.
- License statement: public-domain dedication; see `licenses/minimp3-Public-Domain.txt` and the header in `libs/minimp3/minimp3.h`.

## stb_textedit

- Project: https://github.com/nothings/stb (file `stb_textedit.h`)
- Purpose in ZarqaaOS: editing core for the Zarqaa Word application (cursor, selection, undo/redo, click/drag, keyboard editing).
- License: dual-licensed MIT or public domain, at your option; see `libs/stb_textedit/README.md` and the license text at the end of `libs/stb_textedit/stb_textedit.h`.

## SerenityOS — reference only, not copied source

- Project: https://github.com/SerenityOS/serenity
- Hardware support reference: https://github.com/SerenityOS/serenity/blob/master/Documentation/BareMetalInstallation.md
- License: BSD-2-Clause (upstream LICENSE).
- Use here: comparison/reference for supported hardware families and small-OS driver architecture. No SerenityOS driver source is included or claimed as copied in this change set.

## ZarqaaOS native driver implementations

The ZarqaaOS E1000, RTL8168, RTL8139, AC'97 and HDA driver files in this update are original ZarqaaOS implementations using published device programming interfaces. They are not represented as imported Linux or SerenityOS driver code. Their runtime behavior remains subject to hardware/QEMU validation described in `docs/DRIVERS_AUDIO_NETWORK_AR.md`.

## NetBSD rump kernel / rumprun (optional, `make RUMP=1`)

- Projects: https://github.com/rumpkernel/rumprun (bmk scheduler, rumpuser hypercalls, build glue) and the NetBSD sources it builds (https://github.com/rumpkernel/src-netbsd: rump kernel, `pcn(4)`, TCP/IP stack, netconfig).
- License: BSD-2-Clause (rumprun, Antti Kantee et al.); the NetBSD sources are BSD-2/3-Clause with the copyright notices of The NetBSD Foundation and the Regents of the University of California, which rump prints at boot.
- Use here: only when built with `RUMP=1`. `tools/build_rump.sh` fetches and builds them outside the source tree (`build/rump`); no rump source or prebuilt archive is committed. `tools/rump/pcn-qemu-mac.patch` is a small local patch to NetBSD's `if_pcn.c`.

## Inter typeface

- Project: https://github.com/rsms/inter (v4.0)
- Purpose in ZarqaaOS: source of the baked text atlases in `include/gui/ztext_fonts.h` (desktop UI text). Only rasterised coverage bitmaps and kerning values are embedded in the kernel; the TTFs in `gui/fonts/` are bake-time inputs.
- License: SIL Open Font License 1.1; see `gui/fonts/Inter-OFL-LICENSE.txt`.

## Lucide icon paths (gui/zicons.c)

- Project: https://github.com/lucide-icons/lucide (derived from Feather, https://github.com/feathericons/feather)
- Purpose in ZarqaaOS: 24x24 stroke path data for the app glyphs (palette, edit, code, globe, activity, power, network, cpu, hard-drive, list, info, calculator, clock, calendar, music, film, bug, grid, flag, gauge, file-text, box, compass, search, chevrons, plus, check) drawn at runtime by `gui/zpaint.c`. The brand star, folder, terminal, gear, file, image and window-control glyphs come from the project's own reference design.
- License: ISC (Lucide) and MIT (Feather).

```
ISC License

Copyright (c) for portions of Lucide are held by Cole Bemis 2013-2022 as part of Feather (MIT). All other copyright (c) for Lucide are held by Lucide Contributors 2022.

Permission to use, copy, modify, and/or distribute this software for any purpose with or without fee is hereby granted, provided that the above copyright notice and this permission notice appear in all copies.

THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
```
