# Generated Mesa Gen7 packers

Generated from the vendored, pinned Mesa GenXML inputs:

- XML: `../upstream/gen70.xml` (+ imports `gen60/gen50/gen45/gen40.xml`)
- Generator: `../upstream/gen_pack_header.py` (+ `intel_genxml.py`, `util.py`)
- Commit: `09268eadc6a88108855e159baa071f91a2fbfee0`
- Command:

  ```sh
  python3 tools/generate_mesa_genxml.py
  ```

Outputs (hashes in `SHA256SUMS`, enforced by `tools/check_mesa_genxml.py`):

| File | Purpose |
| --- | --- |
| `gen70_pack.h` | Full GFX7 packer (all selected render instructions). |
| `gen70_pack_min.h` | Six commands used by the kernel driver: MEDIA_OBJECT, PIPE_CONTROL, STATE_BASE_ADDRESS, MEDIA_VFE_STATE, MEDIA_INTERFACE_DESCRIPTOR_LOAD, PIPELINE_SELECT. |

Do **not** hand-edit these headers; edit the XML/generator and regenerate.

The generated files include `util/bitpack_helpers.h` and `genX_helpers.h`.
For the kernel build these resolve to the small MIT-compatible shims in
`drivers/gpu/intel_gen7/mesa_shim/` (GGTT addresses are plain offsets; only
the bitpack helpers used by these six commands are provided). The Mesa originals
are vendored under `../upstream/` for reference.

`drivers/gpu/intel_gen7/gen7_renderclear.c` now calls
`GFX7_MEDIA_OBJECT_pack()` for the fixed six dwords of every MEDIA_OBJECT and
appends the variable inline block; `tools/test_gen70_pack.c` verifies the
generated output against the hand-emitted Gen7 words.
