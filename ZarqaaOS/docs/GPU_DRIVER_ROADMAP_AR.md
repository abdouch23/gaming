# خطة تطوير سائق GPU في ZarqaaOS

> تاريخ الإصدار: 2026-12-05
> النطاق: `drivers/gpu/`، `gui/` (ZSR)، واجهة HAL، وتعريفات أجهزة العرض.
> الوثائق المرتبطة: `docs/GPU_STATUS_AR.md` (الحالة الحالية)، `docs/INTEL_GPU_SUPPORT_AR.md` (تفاصيل Intel).

---

## 1) الهدف

الانتقال من «مسار عرض 2D يعمل + VirGL تجريبي + Intel BLT قديم» إلى **مكدّس GPU قابل للتوسّع**:

1. **virtio-gpu كمسار مرجعي كامل** (2D + 3D + fences + multi-head + cursor).
2. **Intel HD 4000 (Gen7) كأول مسار عتاد حقيقي** للتجربة والتعلّم.
3. **واجهة موحّدة** تسمح للنواة/الخدمات/التطبيقات باستخدام GPU بدون معرفة نوع الشريحة.
4. **اختبارات أداء وموثوقية قابلة للتكرار** في QEMU وعتاد حقيقي.

---

## 2) الحالة الحالية باختصار

| المسار | الحالة | ملاحظات |
|---|---|---|
| VirtIO-GPU 2D | ✅ يعمل | batching + IRQ completion، 250fps في QEMU TCG |
| VirGL 3D | ✅ يعمل عبر QEMU `virtio-vga-gl` | F10 selftest ناجح، capset v1/v2 |
| Blob resources | ✅ منفّذ | يحتاج مضيف يدعم `udmabuf/rutabaga` |
| A/B double buffering | ✅ مفعّل | depth-2 pipeline يخفي تكلفة `SET_SCANOUT` خلف رسم الإطار التالي |
| Intel BLT | ⚠️ 2D فقط (Gen6–9) | لا modesetting ولا 3D |
| Bochs BGA | ✅ احتياط | page-flip |
| Software SIMD | ✅ احتياط | عبر `zr_soft.c` |
| AMD/NVIDIA/VMware | ❌ | كشف فقط أو غير موجود |

---

## 3) مبادئ معمارية ثابتة

1. **لا «سائق لكل شريحة» داخل النواة** بشكل دائم.
2. **النواة تحتوي فقط على**: كشف أجهزة، MMIO أولي، fences، وإدارة ذاكرة GPU الأساسية.
3. **كل منطق التنفيذ المعقّد** (3D command streams، shader compilation، tiling) يجب أن يقبل الانتقال لاحقًا إلى **user-space GPU service**.
4. **virtio-gpu هو المرجع القياسي** لأنه موثّق، قابل للاختبار في QEMU، ولا يحمل مخاطر عتاد.
5. **Intel Gen7 هو هدف تعلّم محدود**، وليس وعدًا بدعم كل أجيال Intel.
6. أي ميزة جديدة يجب أن يكون لها:
   - اختبار في QEMU.
   - اختبار عتاد حقيقي أو تبرير واضح لعدم إمكانه.
   - قياس أداء قبل/بعد.

---

## 4) المعمارية المستهدفة

```text
                    ┌──────────────────────────────┐
                    │  ZSR Compositor / GUI / Apps  │
                    └──────────────┬───────────────┘
                                   │
                         ┌─────────▼─────────┐
                         │  GPU HAL / API    │
                         │  resources, cmds, │
                         │  fences, displays  │
                         └─────────┬─────────┘
              ┌────────────────────┼────────────────────┐
              │                    │                    │
       VirtIO-GPU 2D/3D       Intel Gen7 path      Software SIMD
       (reference driver)    (bring-up driver)    (fallback)
```

### المكونات المطلوبة

| المكوّن | الملف الحالي / الجديد | الهدف |
|---|---|---|
| HAL | `include/drivers/gpu.h`, `drivers/gpu/gpu_hal.c` | واجهة موحّدة: resources، submits، fences، displays |
| VirtIO | `drivers/gpu/virtio_gpu.c`, `drivers/virtio/virtqueue.c` | مسار مرجعي كامل |
| VirGL | `drivers/gpu/virgl/*` | 3D افتراضي + compositor |
| Intel | `drivers/gpu/intel_gpu.c`, `intel_gma.c` | bring-up Gen7 |
| Compositor | `gui/zml_smart_renderer.c` | استخدام HAL بدون معرفة الجهاز |
| GPU service (لاحقًا) | `services/gpu/` أو `z_server/` | تنفيذ user-space |

---

## 5) الخطة التنفيذية

### المرحلة 1 — إكمال virtio-gpu (P1)

**الهدف:** مسار مرجعي كامل وقابل للقياس.

#### 1.1 Display/modesetting
- [x] `GET_DISPLAY_INFO` (يُسجّل الوضع المفضّل ويوفّر `virtio_gpu_get_display_size`)
- [ ] استخدام الوضع المفضّل فعليًا بدل افتراض 1280×720 (يحتاج modeset آمن)
- [ ] قراءة EDID
- [ ] كشف hotplug
- [ ] دعم multi-head (scanout لكل شاشة)
- [ ] اختيار الدقة ديناميكيًا بدل افتراض 1280×720

**الاختبار:**
- QEMU بشاشتين بدقتين مختلفتين.
- التأكد أن سطح المكتب لا يفترض شاشة واحدة.

#### 1.2 Cursor
- [x] `cursorq` منفصل (queue 1) مع إعادة تدوير descriptors من used ring
- [x] `UPDATE_CURSOR` / `MOVE_CURSOR` + مورد مؤشر 64×64
- [x] مؤشر عتادي بلا إتلاف CPU عند توفره
- [x] fallback تلقائي إلى مسار البرمجيات عند فشل/توقف cursorq
- [x] المؤشر البرمجي افتراضي وظاهر دائمًا (`mouse_set_bounds` عند بدء GUI) بعد أن لم يظهر cursor العتاد في QEMU SDL
- [ ] إعادة تفعيل cursor العتاد بعد التحقق البصري على عتاد حقيقي

**الاختبار:**
- المؤشر يظهر فور الإقلاع في مركز الشاشة ويتحرك مع أحداث USB.
- حركة مؤشر بدون تكرار/شبح في A/B.

#### 1.3 Fences/pipelining
- [x] `VIRTIO_GPU_FLAG_FENCE` على آخر أمر في كل دفعة
- [x] التحقق من `fence_id` في الاستجابة وإحصاء `fences=ok/bad`
- [x] تعطيل تلقائي للـfences عند تكرار عدم الدعم
- [x] depth-2 submission pipeline مع A/B: fence على آخر transfer، والانتظار عند بداية الإطار التالي فقط
- [x] مجموعتا staging (2×16) + reclaim للـdescriptors من used ring
- [x] إحصاءات `pipe=submits/waits/fast`
- [x] قياس p99: عمل الإطار p99=888µs، الفاصل p99=17ms (60Hz)

**الاختبار:**
- تحريك مؤشر 8s: 190 submits، 0 waits متوقفة، 63fps، errors=0.
- `ZR frame`: work p50=157µs p99=888µs | interval p50=16ms p99=17ms.
- بيانات: `docs/perf/gpu_pipeline_mouse.json` و`docs/perf/gpu_p99_mouse.json`.

#### 1.4 Reliability
- [x] عدّاد أخطاء أوامر GPU (`virtio_gpu_stat_errors`) مع تجاهل أخطاء capset المتوقعة على أجهزة 2D
- [x] كشف أوامر فاشلة (`resp type != OK`) وعدّها وإعادة المحاولة للأوامر الآمنة فقط
- [x] re-kick عند فقد إشعار الطابور، ثم full device reset عند التعليق الحقيقي
- [x] reset كامل: إعادة تفاوض الميزات + إعادة برمجة controlq/cursorq + إعادة إنشاء scanout/المؤشر
- [x] watchdog: أمر متأخر > 1s → استعادة تلقائية
- [x] fallback نهائي إلى framebuffer البرمجي إذا فشلت الاستعادة
- [x] اختبار hang صناعي: استعادة سطح المكتب في **1.31s** (المساران) على QEMU 2D
- [x] إحصاءات `timeouts=` و`recover=ok/fail` في `ZR stats`

**الاختبار:**
- `python tools/gpu_bench.py --inject 1` → re-kick recovery.
- `python tools/gpu_bench.py --inject 2` → full reset + resource recreation.
- كلاهما يجب أن يعرض `recovery OK` ثم `ZR PERF` مستمرًا.

#### 1.5 تحسين dirty rects
- [ ] استبدال bbox عند >16 بمجموعات مستطيلات أقل تكلفة
- [ ] حساب تكلفة النقل: bbox area مقابل sum(areas)
- [ ] إحصاءات في السجل: rects، bytes، transfers

---

### المرحلة 2 — VirGL 3D إلى مستوى قابل للاستخدام (P1)

**الهدف:** استخدام 3D فعليًا من التطبيقات، لا مجرد selftest.

#### 2.1 Resource lifetime
- [ ] cache للموارد بعمر واضح
- [ ] evict policy
- [ ] إعادة استخدام texture/context
- [ ] كشف تسريب موارد عبر عدّادات

#### 2.2 Fence + batches
- [ ] fence لكل submit
- [ ] batch موسّع: لا إرسال أكثر من N أوامر قبل انتظار
- [ ] تقسيم الشيدر/الإكساء عن أوامر الرسم

#### 2.3 ZR API
- [ ] `zr.h`: resource submit، texture update، shader compile، render target
- [ ] compositor يستخدم نفس الحاوية (common surface pool)
- [ ] مسار CPU fallback يبقى متطابقًا مع نفس الـAPI

#### 2.4 قياسات
- [ ] idle: 0 upload/s
- [ ] typing: upload فقط للمستطيل المتغيّر
- [ ] fullscreen: ≤2 submits/frame
- [ ] shader compile time في السجل

**الاختبار:**
- F10 selftest كما هو.
- demo 3D بدون أنخفاض ZR fps.
- screenshot-diff بعد تشغيل demo ثم إغلاقه (لا بقايا).

---

### المرحلة 3 — Intel HD 4000 bring-up (P2)

**الهدف:** أول مسار عتاد حقيقي، بحدود واضحة.

#### 3.1 Bring-up آمن
- [ ] فحص PCI/BAR دون الكتابة قبل التأكد من الحجم
- [ ] جدول MMIO آمن (regmap) مع دالة `intel_safe_write`
- [ ] forcewake + GT power timeout
- [ ] rollback إذا فشل bring-up
- [ ] سجل كل تسلسل التهيئة (`[IntelGen7] ...`)

**بوابة قبول:**
- لا boot ناجح على عتاد حقيقي؟ يبقى المسار معطّل.
- لا كتابة MMIO على أجيال غير Gen7.

#### 3.2 GGTT / memory manager
- [ ] allocator بسيط بعمر صفحات
- [ ] منع الكتابة فوق مناطق firmware
- [ ] pin/unpin لمورد واحد
- [ ] debug counters

**بوابة قبول:**
- لا استخدام أكثر من حد معروف.
- كل مورد له owner وid.

#### 3.3 Rings/fences
- [ ] RCS ring منفصل عن BLT
- [ ] seqno/fence
- [ ] completion عبر polling أولًا ثم IRQ لاحقًا
- [ ] hang detection + reset

**بوابة قبول:**
- أمر واحد، fence واحد، انتظار واحد، لا تعليق.

#### 3.4 3D primitive
- [ ] triangle test
- [ ] depth buffer
- [ ] texture 2D
- [ ] shader بسيط
- [ ] تقارير نجاح في السجل قبل أي دعم موسّع

**بوابة قبول:**
- لا إعلان "Native 3D" إلا بعد triangle+depth+texture+shader ناجح على عتاد حقيقي.

#### 3.5 Display/modesetting (لاحقًا)
- [ ] قراءة EDID عبر GMBus/I2C
- [ ] pipe/plane bring-up
- [ ] cursor plane
- [ ] vsync/flip عبر interrupt

---

### المرحلة 4 — GPU service / user-space (P3)

**الهدف:** نقل منطق التنفيذ الثقيل خارج النواة.

#### 4.1 واجهة syscall
- [ ] `gpu_open`, `gpu_create_resource`, `gpu_submit`, `gpu_fence_wait`
- [ ] تخزين handles مع تحقق ملكية
- [ ] copy_from_user/to_user لكل أوامر

#### 4.2 خدمة GPU
- [ ] عملية user-space تقرأ أوامر وتترجمها إلى HAL
- [ ] واجهة IPC بسيطة (message queue أو shared memory)
- [ ] restart آمن للخدمة دون إسقاط سطح المكتب

#### 4.3 نقطة تقييم
- هل يبقى Intel bring-up في النواة؟
- هل تنتقل VirGL command streamer إلى الخدمة؟
- ما الذي يوازن الأداء مقابل الأمان؟

---

### المرحلة 5 — أداء وموثوقية (P2)

#### 5.1 أهداف
- [ ] p99 frame ≤ 16ms في QEMU TCG
- [ ] p99 frame ≤ 8.3ms على عتاد Gen7 في 120Hz
- [ ] لا إطار > 33ms عند سحب نافذة
- [ ] idle upload = 0
- [ ] typing upload ≤ rect فقط
- [ ] fullscreen ≤ 2 submits/frame

#### 5.2 أدوات
- [x] `tools/gpu_bench.py` يجمع FPS/الأخطاء ويشغّل F10 (عبر QMP)
- [ ] `tools/gpu_regression.py` يعمل screenshot-diff
- [ ] حفظ النتائج في `docs/perf/` مع SHA للـISO

#### 5.3 CI مقترح
- QEMU 2D (tcg)
- QEMU virgl (sdl, gl=on)
- QEMU bochs
- software fallback
- كاشات ذاكرة/موارد لا تتزايد بعد 10 دقائق

---

### المرحلة 6 — توسيع الاختياري (P4)

- [ ] Intel Gen8/Gen9 bring-up
- [ ] AMD/NVIDIA جدول مبدئي فقط، لا تنفيذ قبل قرار معماري
- [ ] vGPU/virtio-mgpu
- [ ] dGPU power management
- [ ] GPU compute interface

هذه المرحلة لا تبدأ قبل اكتمال المرحلة 1–3.

---

## 6) ترتيب التنفيذ المقترح

```text
P1.4 GPU reliability  [منفّذ]
  ↓
P1.1 GET_DISPLAY_INFO  [منفّذ]
  ↓
P1.2 cursor queue  [منفّذ]
  ↓
P1.3 fences/pipelining  [منفّذ: depth-2 + A/B؛ p99 لاحقًا]
  ↓
P1.5 dirty rect optimizer
```
  ↓
P2 VirGL resource lifecycle + fences
  ↓
P3.1 Intel bring-up safe
  ↓
P3.2 GGTT
  ↓
P3.3 ring/fence
  ↓
P3.4 native triangle test
  ↓
P4 user-space GPU service
```

---

## 7) ملفات ومسارات الكود

| المهمة | ملفات |
|---|---|
| IRQ/fences/batching | `drivers/gpu/virtio_gpu.c`, `drivers/virtio/virtqueue.c` |
| HAL | `include/drivers/gpu.h`, `drivers/gpu/gpu_hal.c` |
| Compositor integration | `gui/zml_smart_renderer.c`, `gui/zsr_*` |
| VirGL | `drivers/gpu/virgl/virgl_compositor.c`, `zr.c`, `zr_draw.c` |
| Intel identity | `drivers/gpu/intel_gpu.c`, `intel_gpu.h` |
| Intel bring-up | `drivers/gpu/intel_gma.c`, ملف جديد `intel_gen7.c` |
| Testing | `tools/test_gpu_recovery.py`, `tools/gpu_bench.py`, `tools/gpu_regression.py` |
| Perf history | `docs/perf/` |

---

## 8) اختبار القبول لكل مرحلة

### VirtIO
- [ ] boot مع `virtio-vga`
- [ ] boot مع `virtio-vga-gl`
- [ ] multi-head
- [x] cursorqueue (hardware cursor + software fallback)
- [x] recovery بعد أمر سيئ (re-kick ثم full reset؛ 1.31s)
- [ ] 10 دقائق idle بدون تسريب موارد

### VirGL
- [ ] F10 selftest ناجح
- [ ] fullscreen demo 3D
- [ ] لا تسريب textures
- [ ] p99 زمن إطار موثّق

### Intel Gen7
- [ ] bring-up ناجح على HD 4000 حقيقي
- [ ] 2D fill/copy على عتاد
- [ ] triangle/depth/texture/shader
- [ ] hang recovery
- [ ] لا تسرّب GGTT بعد 10 دقائق

---

## 9) مخاطر وحواجز

| الخطر | التأثير | التخفيف |
|---|---|---|
| تعليق GPU على عتاد حقيقي | فقدان الجلسة | bring-up في مرحلة boot مبكرة + rollback |
| تسريب موارد VirGL | نفاد ذاكرة | عدّادات + evict + اختبار 10 دقائق |
| `SET_SCANOUT` بطيء في QEMU | أداء | يُخفى داخل depth-2 pipeline (لا انتظار في batch_end) |
| قياسات QEMU مضللة | خطأ في القرار | مقارنة دائمًا مع عتاد حقيقي أو QEMU + شرح |
| معقّد Intel shader/compiler | تأخير كبير | لا يبدأ إلا بعد rings/fences + قرار معماري |
| عطل من انحدار dirty rect | شبح/إطارات ناقصة | screenshot-diff إلزامي لكل تغيير |

---

## 10) أول 10 مهام فورية

1. [x] عدّاد أخطاء أوامر GPU + تجاهل أخطاء capset المتوقعة.
2. [x] `GET_DISPLAY_INFO` + API للوضع المفضّل.
3. [x] `cursorq` + مؤشر عتادي مع fallback.
4. [x] `VIRTIO_GPU_FLAG_FENCE` لأمر العرض الأخير + تحقق الاستجابة.
5. [x] `tools/gpu_bench.py`.
6. [ ] `tools/gpu_regression.py`.
7. [ ] تحسين دمج dirty rects.
8. [ ] resource cache لـVirGL.
9. [ ] `intel_gen7.c` skeleton.
10. [ ] تجهيز عتاد HD 4000 للاختبار.

---

## 11) مخرجات الخطة

- سائق virtio-gpu كامل كمرجع.
- سائق Intel Gen7 قابل للاختبار على عتاد حقيقي.
- واجهة HAL مستقرة تستخدمها ZSR والتطبيقات.
- أدوات قياس وتشخيص.
- نتائج أداء محفوظة مع كل إصدار ISO.

---

## 12) معايير النجاح النهائية

1. **QEMU 2D**: سطح مكتب 60fps مع p99 ≤ 16ms.
2. **QEMU VirGL**: F10 + demo 3D بدون تسريب موارد.
3. **Intel HD 4000**: 2D يعمل + triangle/depth/texture/shader على عتاد حقيقي.
4. **Recovery**: لا تعليق دائم بعد أمر GPU خاطئ.
5. **قابلية صيانة**: كل ميزة لها اختبار وقياس أداء.
