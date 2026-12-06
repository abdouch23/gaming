# Upstream reference: Mesa Intel GenXML + Gallium (Gen7)

Verbatim reference copies of Mesa sources used for the Ivy Bridge command-stream
description (`gen70.xml`), its C packer (`gen_pack_header.py`), and the crocus
Gallium state setup (`crocus_state.c`).

## Pin

- Project: Mesa (`mesa/mesa`)
- Commit: `09268eadc6a88108855e159baa071f91a2fbfee0`
- License: MIT (Mesa is MIT-licensed; see https://docs.mesa3d.org/license.html)

## Note on fetch route

`gitlab.freedesktop.org` presents an Anubis proof-of-work gate to non-browser
clients from this environment. The identical commit was fetched from the
read-only GitLab.com mirror:

- `https://gitlab.com/freedesktop-sdk/mirrors/freedesktop/mesa/mesa/-/raw/09268eadc6a88108855e159baa071f91a2fbfee0/<path>`

The content is byte-identical to the pinned freedesktop commit; SHA-256 sums are
recorded in `upstream/SHA256SUMS`.

## Files

| File | Purpose |
| --- | --- |
| `gen70.xml` | Ivy Bridge command and field encoding description (no SPDX; Mesa MIT). |
| `gen60.xml` / `gen50.xml` / `gen45.xml` / `gen40.xml` | Recursive `<import>` dependencies of `gen70.xml`, required by the generator. |
| `gen_pack_header.py` | Generates C pack headers from the XML (Mesa MIT). |
| `intel_genxml.py`, `util.py` | Generator support modules (Mesa MIT). |
| `genX_helpers.h`, `bitpack_helpers.h` | Support headers included by the generated packer (Mesa MIT). |
| `../generated/gen70_pack.h` | Full generated GFX7 packer, do not hand-edit. |
| `../generated/gen70_pack_min.h` | Six-command subset used by the kernel driver. |

## Regenerating

```sh
python3 tools/generate_mesa_genxml.py
python3 tools/check_mesa_genxml.py
```

The generator copies the pinned inputs into a temp dir, runs
`gen_pack_header.py gen70.xml --pack`, and writes UTF-8 output to
`generated/gen70_pack.h`. The committed output hash is in
`generated/SHA256SUMS` and is enforced by `make check`; generation is
deterministic with the vendored inputs.

The `elk` shader-compiler folder is large and is fetched separately when the
Gen8-and-earlier shader compiler work begins.
