# Upstream reference: Linux i915 GT (Ivy Bridge / Gen7)

These files are **verbatim** copies of selected Linux `i915` GT sources used as a
reference for porting the Ivy Bridge (Gen7) render engine to ZarqaaOS. They are
kept unmodified under `upstream/` so a diff against the imported/adapted copies
in `imported/` is always meaningful.

## Pin

- Project: Linux kernel (`torvalds/linux`)
- Commit: `8e5ca834ee396006ec90fb3b9e404bdb5e3357d7`
- Path prefix: `drivers/gpu/drm/i915/gt/`
- License: MIT (each file carries `// SPDX-License-Identifier: MIT`)

## Files

| File | Purpose |
| --- | --- |
| `intel_workarounds.c` | Gen6/Gen7 hardware workaround tables (`gen7_ctx_workarounds_init`, `ivb_gt_workarounds_init`, `rcs_engine_wa_init`). |
| `intel_ggtt.c` | Global GTT page-table and aperture management (`ivb_pte_encode`, `gen6_ggtt_insert_page/entries/clear_range/invalidate`). |
| `intel_ring_submission.c` | Legacy ring-buffer command submission (`xcs_resume`, `i9xx_submit_request`, `reset_prepare/finish`). |
| `gen6_engine_cs.c` | Gen6/Gen7 flush, breadcrumb, `bb_start` and IRQ enable/disable emit helpers. |
| `gen7_renderclear.c` | Gen7 residual-work clear of the render context (verified via `wa_list_verify`). |
| `intel_gt_regs.h` | GT register address definitions. |
| `intel_engine_regs.h` | Engine register address definitions. |
| `intel_gpu_commands.h` | GPU command opcode definitions. |
| `i915_reg_defs.h` | `i915_reg_t` / `_MMIO` abstraction (`drivers/gpu/drm/i915/i915_reg_defs.h`). |
| `reg_bits.h` | `REG_FIELD_PREP/GET`, `REG_MASKED_FIELD` helpers (`include/drm/intel/reg_bits.h`). |

## Rules

1. Never edit anything under `upstream/`. SHA-256 sums are recorded in
   `upstream/SHA256SUMS` and enforced by `tools/check_linux_imports.py`.
2. Adapted copies go under `imported/`. Every changed file must keep a
   provenance header, e.g.:

   ```c
   /* linux 8e5ca834ee396006ec90fb3b9e404bdb5e3357d7 drivers/gpu/drm/i915/gt/intel_workarounds.c:
    *   gen7_ctx_workarounds_init */
   ```

3. `intel_ring_submission.c` references several i915 structures; those names are
   mapped to ZarqaaOS equivalents in the `linuxcompat`/`intel_gen7` layer, never
   by editing the upstream text.

## Verification

```sh
python3 tools/check_linux_imports.py
```

The check re-hashes every `upstream/` file and fails if it differs from the
pinned commit, and confirms the MIT SPDX line is present in the `.c`/`.h` files.
