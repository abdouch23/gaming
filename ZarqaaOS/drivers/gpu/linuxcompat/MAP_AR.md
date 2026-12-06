# طبقة التوافق `linuxcompat` — جدول التعيين

تعيين رموز Linux التي يستخدمها الكود المستورد حرفيًا (`third_party/linux-i915/upstream`) إلى مقابلاتها في ZarqaaOS. كل سطر هنا له مستهلك فعلي في الملفات المستوردة، ولا نضيف رموزًا لا تُستعمل.

## التعيين

| رمز Linux | مقابل ZarqaaOS | المستهلك (ملف مستورد) |
| --- | --- | --- |
| `spin_lock` / `spin_unlock` | `include/kernel/spinlock.h` | `intel_ggtt.c` |
| `spin_lock_irq` / `spin_unlock_irq` | `spin_lock` / `spin_unlock` (غلاف) | `intel_ggtt.c:196,199` |
| `spin_lock_irqsave` / `spin_unlock_irqrestore` | نفس الاسم في `spinlock.h` | جاهزة للاستخدام لاحقًا |
| `kmalloc` / `kfree` / `kzalloc` / `krealloc` | `include/kernel/heap.h` | `intel_ring_submission.c`، `intel_ggtt.c` |
| `list_head` + `list_add`/`list_del`/`list_empty` | قائمة مزوّجة خاصة (`linuxcompat.h`) | `intel_ggtt.c` |
| `list_for_each_entry(_safe)` | ماكرو خاص بـ `container_of` | `intel_ggtt.c:135,188,1089` |
| `container_of` | `offsetof` + إزاحة | قوائم i915 |
| `FIELD_PREP` / `FIELD_GET` | `__builtin_ctzl` | (احتياط لـ `REG_FIELD_PREP`) |
| `BIT` / `GENMASK` / `BITS_PER_LONG` | تعاريف خاصة | `intel_gpu_commands.h` |
| `ALIGN` / `IS_ALIGNED` / `PTR_ALIGN` / `offset_in_page` | تعاريف خاصة | `gen7_renderclear.c:123,137` |
| `lower_32_bits` / `upper_32_bits` | تحويل `uint32_t` | `intel_ring_submission.c:59`، `intel_ggtt.c:399` |
| `is_power_of_2` | تعبير منطقي | جاهز |
| `ERR_PTR` / `IS_ERR` / `PTR_ERR` / `IS_ERR_OR_NULL` | تحويل مؤشر/عدد | `gen6_engine_cs.c`، `intel_ggtt.c:378,1002` |
| أخطاء `-ENOMEM` / `-EINVAL` … | ثوابت errno | `intel_ggtt.c:1590` |
| `ioread32` / `iowrite32` / `wmb` | volatile + `sfence` | `intel_ggtt.c:627,640` |
| `kref_read` | `struct kref { refcount_t }` | `intel_ggtt.c:1142` |
| `ktime_get` / `cpu_relax` / `msleep` | `pit_get_ms` / `pause` / `pit_sleep_ms` | جاهز |
| `WARN_ON(_ONCE)` / `BUG_ON` / `GEM_BUG_ON` / `GEM_WARN_ON` / `drm_err` / `drm_WARN_ON` | `kprintf` (+ `__builtin_trap`) | `intel_ggtt.c`، `gen7_renderclear.c` |
| `stop_machine` | stub يعيد `-ENOTSUPP` (مسرح GUC خارج النطاق) | `intel_ggtt.c` |

## ملاحظات

- لا يعتمد هذا الملف على أي بنية خاصة بـ i915. بنى `i915_reg_t`/`intel_gt`/`i915_wa_list`/`i915_ggtt` ستُعرّف في `drivers/gpu/intel_gen7/` (المرحلة 2).
- مسار التضمين لملفات Linux هو `drivers/gpu/linuxcompat/linux/` حتى يتحقق `#include <linux/types.h>` وغيره كما في المصدر الأصلي.
- `verify_linuxcompat.py` يتحقق أن كل رمز مطلوب موجود فعلًا في الرأس، كعقد مصدري سريع.

## الحالة

- [x] المرحلة 1: رموز Linux (هذه الطبقة).
- [ ] المرحلة 2: بنى i915 (`i915_reg_defs.h` + `i915_utils.h` + بنى gt/wa/ggtt).
