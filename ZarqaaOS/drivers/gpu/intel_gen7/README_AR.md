# منفذ Intel Gen7 (Ivy Bridge) — المرحلة 2

منفذ محرك الرسم للجيل السابع (Ivy Bridge، HD 4000) بالاستناد إلى المراجع الحرفية في `third_party/`.

## ما أُنجز حتى الآن (سقالة)

- `intel_gen7_regs.h` — اقتباس أمين لـ `i915_reg_defs.h` + `reg_bits.h` (MIT):
  - `i915_reg_t` / `_MMIO` / `i915_mmio_reg_offset`.
  - `REG_FIELD_PREP/GET`، `REG_BIT`، `REG_GENMASK`.
  - `REG_MASKED_FIELD(_ENABLE/_DISABLE)` بمعنى الكتابة المقنّعة (bits 31:16 قناع، 15:0 قيمة).
  - إزاحات وأقنعة سجلات Gen7 المُستخرجة حرفيًا من `intel_gt_regs.h`.
- `intel_gen7_wa.h` — منفذ `ivb_gt_workarounds_init` (معالجات عيوب عتاد GT) بقيم حقيقية:
  - `GEN7_COMMON_SLICE_CHICKEN1` (0x7010) تعطيل bit 10.
  - `GEN7_L3CNTLREG1` (0xb01c) ← `0x3C47FF8C`.
  - `GEN7_L3_CHICKEN_MODE_REGISTER` (0xb030) ← `0x20000000`.
  - `GEN7_L3SQCREG4` (0xb034) مسح bit 27.

- `ivb_clear_kernel.h` — نسخة معدّلة (`u32`→`uint32_t` فقط) من نواة المسح المستوردة `ivb_clear_kernel.c` (MIT، 2.7KB).
- `gen7_renderclear.c/.h` — منفذ `gen7_setup_clear_gpr_bb`/`emit_batch`:
  - بناء batch بحجم 80KB (GT2) في 0x14000 بايت: أوامر + state (4KB) + surface 128×512.
  - `PIPE_CONTROL` flush/invalidate، `MI_LOAD_REGISTER_IMM` لـCACHE_MODE_0/1، `PIPELINE_SELECT|MEDIA`، `STATE_BASE_ADDRESS`، `MEDIA_VFE_STATE`، `MEDIA_INTERFACE_DESCRIPTOR_LOAD`، ثم 128 `MEDIA_OBJECT` و`MI_BATCH_BUFFER_END` (1244 dword لـGT2، 416 لـGT1).
  - `intel_gen7_renderclear(gt, timeout_ms)`: يخصّص الـbatch، يبنيه، يعمل clflush لكل 80KB، ثم يرسله وينتظر seqno. **لا يُستدعى تلقائيًا**.
  - يستخدم الآن معبّئ Mesa المولّد لكل الأوامر الستة: `GFX7_PIPE_CONTROL_pack`، `GFX7_STATE_BASE_ADDRESS_pack`، `GFX7_MEDIA_VFE_STATE_pack`، `GFX7_MEDIA_INTERFACE_DESCRIPTOR_LOAD_pack`، `GFX7_PIPELINE_SELECT_pack`، و`GFX7_MEDIA_OBJECT_pack` (ثم الكتلة inline المتغيرة).
  - اختبار مضيف `tools/test_gen7_renderclear.c`: 11/11 PASS، والناتج مطابق تمامًا للباعث اليدوي السابق (1244 dword GT2 / 416 GT1).
- `intel_gen7.c` / `intel_gen7.h` — أول شريحة تشغيل فعلية:
  - `intel_gma` يصدّر الآن `intel_gma_mmio_base/read32/write32` و`intel_gma_map_gtt` و`intel_gma_generation/device_id`.
  - كشف `8086:0162` و`8086:0166` فقط، وتطبيق GT workarounds.
  - تخصيص حلقة RCS بحجم 16KiB (4 صفحات) وربطها في GGTT عند 48MiB، ثم برمجة `RCS_RING_TAIL/HEAD/START/CTL` بنفس نمط حلقة BLT العاملة.
- `intel_gen7_pte.h` — منفذ `ivb_pte_encode` و`gen6_pte_decode` (من `intel_ggtt.c` و`intel_gtt.h`):
  - `GEN6_PTE_VALID=1`، `GEN6_PTE_UNCACHED=2`، `GEN6_PTE_CACHE_LLC=4`، `GEN7_PTE_CACHE_L3_LLC=6`.
  - ترميز امتداد العنوان 36-bit: bits 35:32 إلى PTE bits 11:8.
  - فك الترميز العكسي `gen7_pte_decode`.
  - تُربط حلقة RCS الآن بـ PTE غير مخبأة (الكتابة من CPU عبر HHDM بلا clflush).
- نقطة الاستدعاء **اختيارية**: تُبنى فقط مع `-DZARQAA_INTEL_GEN7=1`، وبعد نجاح مسار BLT ثنائي الأبعاد. البناء الافتراضي لا يلمس العتاد.
- اختبار مضيف مستقل: `tools/test_intel_gen7_pte.c` (9 حالات، كلها PASS).
- `intel_gen7_ring.h` — باعث أوامر RCS النقي (من `gen6_engine_cs.c` + `intel_gpu_commands.h`):
  - `PIPE_CONTROL` مع `CS_STALL`/`STALL_AT_SCOREBOARD`/`QW_WRITE`/`GLOBAL_GTT_IVB`، و`GEN7_EMIT_FLUSH`/`INVALIDATE`.
  - `MI_BATCH_BUFFER_START | MI_BATCH_NON_SECURE_I965`.
  - breadcrumb: `PIPE_CONTROL` يكتب seqno ثم `MI_USER_INTERRUPT` + `MI_NOOP`.
  - اختبار `tools/test_intel_gen7_ring.c`: 22 حالة، كلها PASS (كلمات الأوامر مطابقة للقيم المحسوبة من Linux).
- `intel_gen7.c`:
  - صفحة scratch عند GGTT 64MiB (uncached) لأهداف post-sync/seqno.
  - إدارة حلقة 16KiB معالتفاف و`MI_NOOP`، وكتابة `RCS_RING_TAIL` بعد `sfence`.
  - `intel_gen7_submit_batch(batch_gtt)`: flush+invalidate (8 dwords) + bb_start (2) + breadcrumb (6) = 16 dword، مع عدّاد seqno.
  - `intel_gen7_wait_seqno(seqno, timeout_ms)`: يقرأ slot الـseqno (offset +8 في صفحة scratch) مع `clflush` قبل كل قراءة لأن CPU cache قد يحتفظ بقيمة قديمة، ثم `lfence`، ومهلة بـ`pit_get_ms`.
  - `intel_gen7_submit_batch_sync(batch_gtt, timeout_ms)`: إرسال ثم انتظار؛ `0` يعني عدم الانتظار. لا يوجد مسار IRQ بعد (polling فقط).

## القيم المُستخرجة (للتدقيق)

| سجل | الإزاحة | العملية | القيمة/القناع |
| --- | ---: | --- | --- |
| GEN7_COMMON_SLICE_CHICKEN1 | 0x7010 | masked dis | bit 10 |
| GEN7_L3CNTLREG1 | 0xb01c | write | 0x3C47FF8C |
| GEN7_L3_CHICKEN_MODE_REGISTER | 0xb030 | write | 0x20000000 |
| GEN7_L3SQCREG4 | 0xb034 | read-clr-write | bit 27 |
| CACHE_MODE_0_GEN7 | 0x7000 | (سياق، لاحقًا) | bit 0 |

## ما تبقّى (بالترتيب)

1. ربط MMIO: كشف `gma_state.mmio_base_virt` (حاليًا `static` داخل `intel_gma.c`) عبر دالة وصول عامة، أو نقل ملكية BAR إلى المنفذ.
2. `intel_gen7.c`: كشف الجهاز (`8086:0162/0166`)، تعيين BAR، تطبيق GT workarounds، تهيئة حلقة RCS.
3. منفذ `intel_ggtt.c`: `ivb_pte_encode` + إدراج/مسح صفحات GTT.
4. منفذ `intel_ring_submission.c` + `gen6_engine_cs.c`: flush/breadcrumb/`bb_start`.
5. `gen7_renderclear.c`: مسح بقايا سياق الرسم.
6. Mesa: `gen70.xml` + `gen_pack_header.py` لتوليد معبّئ الأوامر، ثم `crocus_state.c`.

## اختبار العتاد

يوجد اختبار ذاتي آمن يسجّل PCI/MMIO/RCS دون إرسال batch:

```sh
touch drivers/gpu/intel_gma.c
ZARQAA_EXTRA_CFLAGS=-DZARQAA_INTEL_GEN7_TEST=1 ./tools/build_iso.sh
```

راجع `docs/INTEL_GEN7_HW_TEST_AR.md` للـISO الجاهز والسجل المتوقع.

## التفعيل على عتاد Ivy Bridge

```sh
cd /c/Users/ipiou/ZarqaaOS
touch drivers/gpu/intel_gma.c
ZARQAA_EXTRA_CFLAGS=-DZARQAA_INTEL_GEN7=1 ./tools/build_iso.sh
```

البحث في السجل: `[Gen7] Ivy Bridge GT workarounds applied` ثم `[Gen7] RCS ring ready`.

## قيد بيئة الاختبار

QEMU هنا يحاكي VirtIO-GPU لا Intel Gen7؛ لذلك لا يمكن التحقق زمنيًا من هذه الأكواد إلا على عتاد Ivy Bridge فعلي. القيم مسجّلة من المرجع المثبّت ومراجعة يدويًا.
