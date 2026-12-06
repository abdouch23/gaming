# حالة سائق GPU في ZarqaaOS وخطة الإكمال (المرحلة 3)

> آخر تحديث: 2026-12-05
> النطاق: طبقة الرسوم (`drivers/gpu/`)، مسار العرض، وتعريفات الأجهزة.
> الوثيقة المرتبطة: `docs/INTEL_GPU_SUPPORT_AR.md` (تفاصيل Intel).
> خطة التطوير الكاملة: `docs/GPU_DRIVER_ROADMAP_AR.md`.

## 1) الخلاصة التنفيذية

لا يوجد حاليًا «سائق GPU كامل» بأي معنى عام. الموجود هو:

- **سائق عرض virtio-gpu 2D** ناضج نسبيًا (نقل + flush لمناطق الإتلاف).
- **مسار Intel 2D BLT قديم** لأجيال Gen6–Gen9 فقط (ملء/نسخ، بدون 3D أو modesetting).
- **هيكل VirGL 3D** موجود في الكود لكنه معطّل عمليًا وينقصه تفاوض `GET_CAPSET`.
- **Bochs BGA** (page-flip) و**Software SIMD** كاحتياط.
- **VMware SVGA** يُكتشف ويُطبع فقط، و**AMD/NVIDIA** غير موجودين.

الأداء الحالي مقبول لأن معظم العمل CPU + نقل بسيط، لكن العائق القادم هو **المزامنة المتقدمة (depth-2) وmulti-head**؛ الـfences وblob وcursorq صارت منفّذة.

### تحديث 2026-12-05
- أُضيف `GET_DISPLAY_INFO` في `drivers/gpu/virtio_gpu.c` مع:
  - تسجيل كل scanout مُمكّن ودقته.
  - `virtio_gpu_get_display_size()` لقراءة الوضع المفضّل من المضيف.
  - تحذير عند اختلاف الوضع المفضّل عن وضع Limine الحالي.
- أُضيف عدّاد أخطاء أوامر GPU (`errors=` في `ZR stats`) مع تجاهل أخطاء capset المتوقعة على أجهزة 2D.
- أُضيفت أداة `tools/gpu_bench.py` لقياس FPS/الأخطاء وتشغيل اختبار F10 عبر QMP.
- أُضيف **cursorq** (queue 1) مع `UPDATE_CURSOR`/`MOVE_CURSOR` وموارد مؤشر 64×64:
  - المؤشر العتادي يُفعّل تلقائياً عند توفره.
  - ZSR يتوقف عن رسم المؤشر البرمجي وإضافة dirty rect له عند نجاح المسار العتادي.
  - fallback تلقائي للمؤشر البرمجي إذا امتلأ/توقف cursorq.
  - QEMU 2D يُظهر `hardware cursor active (cursorq)` في السجل.
- أُضيفت **fences**:
  - `VIRTIO_GPU_FLAG_FENCE` على آخر أمر في كل دفعة.
  - التحقق من عودة `fence_id` في الاستجابة.
  - إحصاء `fences=ok/bad` في `ZR stats`.
  - تعطيل تلقائي إذا لم تدعم المضيفات الـfence.
  - QEMU 2D: `fences=49/0` بعد الإقلاع، بلا أخطاء.
- أُضيفت **الاستعادة من تعليق GPU**:
  - كشف timeout حقيقي (1s) في مسار الدفعة والمسار المتزامن.
  - المسار الأول: إعادة kick لنفس الحلقة عند فقد الإشعار (بدون فقد موارد).
  - المسار الثاني: reset كامل للجهاز عبر `device_status`، إعادة تفاوض الميزات، إعادة برمجة controlq/cursorq، ثم إعادة إنشاء scanout + المؤشر ورفع إطار كامل.
  - عند فشل كل المسارات: تحويل فوري لمسار framebuffer البرمجي بدل تجميد الشاشة.
  - إحصاءات `timeouts=` و`recover=ok/fail` في `ZR stats`.
  - اختبار حقن صناعي عبر `Ctrl+Alt+G` (إعادة kick) و`Ctrl+Alt+Shift+G` (reset كامل).
  - النتيجة: استعادة ناجحة في **1.31s** للمسارين، مع F10 selftest ناجح بعد الاستعادة.
- أُضيف **depth-2 submission pipeline**:
  - A/B مفعّلان الآن: موردان host على نفس ذاكرة الضيف، وكل مورد يحتفظ بلقطة host كاملة.
  - `batch_end` يرسل الدفعة ويعود فورًا دون انتظار.
  - عند بداية الإطار التالي يُنتظر فقط **fence آخر أمر يقرأ ذاكرة الضيف (transfer)**، بينما flush/scanout يكملان بالتوازي مع رسم الإطار الجديد.
  - مجموعتا staging (2×16 slot) وreclaim للـdescriptors من used ring.
  - إحصاءات `pipe=submits/waits/fast` في `ZR stats`.
  - قياس تفاعلي (تحريك مؤشر 8s): **190 دفعة، 0 انتظار متوقف، 189 transfer جاهز مسبقًا، 63fps، errors=0**.
- أُضيف قياس **p99 frame time** (TSC + سجل `ZR frame` كل 5s):
  - عمل الإطار: p50 **157µs**، p99 **888µs**، max 9.4ms.
  - الفاصل بين الإطارات: p50 16ms، p99 **17ms**، max 17ms (سقف 60Hz).
  - 669 submits، 0 انتظار متوقف، fences 668/0، errors=0.
  - ملاحظة: في خمول QEMU على Windows قد يُجمّع المضيف مؤقتات PIT؛ قياسات p99 تؤخذ مع حركة مؤشر لإبقاء وقت الضيف واقعيًا.
- أُنجزت **المرحلة B من مُركّب النوافذ**: تغيّر النوافذ/التركيز أصبح ضررًا دقيقًا (الموقع القديم + الجديد) بدل `full_redraw`، وفِيض الضرر يُدمج بدل إعادة الرسم الكاملة.
  - الإطارات الكاملة (نفس السيناريو): 13/139 (93.5 لكل 1000) → **1/118 (8.5 لكل 1000)**؛ وفي سيناريو نظيف **1/193 (5.2 لكل 1000)**. الإطار الكامل الوحيد هو أول إطار.
  - طلبات `scene_change`: 12–16 → **1**، و`request`: 11–23 → **1**.
  - تحقق بصري: سحب/تركيز/إغلاق بلا أشباح أو بقايا.
- أُنجزت **المرحلة C: الحجب المرئي**:
  - كل نافذة تُقص إلى مناطقها الظاهرة بعد طرح النوافذ الأعلى؛ المحجوبة كليًا لا تُبنى.
  - متوسط رسم الإطار: 4.0ms → **1.37ms**، وp99: 30.7ms → **14.9ms**، وعمل الإطار p99: 31ms → **11.9ms**.
  - 173 نافذة محجوبة كليًا من 1331 (13%)، و2573 منطقة ظاهرة (≈1.93/نافذة).
- أُجريت **المرحلة D** (كاش نوافذ وظل 9-slice):
  - الكاش الكامل **أبطأ** في السحب على مسار المعالج (p50 20ms مقابل 3.6ms مباشر)، لذلك أُبقي معطّلًا افتراضيًا ومتاحًا بـ`Ctrl+Alt+C`.
  - أُصلح دمج alpha للأسطح خارج الشاشة، وحُوّل التكبير/الاستعادة والسناب إلى ضرر دقيق.
  - قياس السحب المباشر الافتراضي: p50 3.6ms، p99 7.6ms.
- أُضيف **SIMD (SSE2)** للملء والنسخ:
  - Fill: 597 مقابل 383 Mpix/s (1.56×)، Copy: 603 مقابل 320 Mpix/s (1.88×).
  - السحب الافتراضي: p50 4.27ms، p99 12.3ms.
  - قياس مجهري عبر `Ctrl+Alt+M` أو `tools/simd_bench.py`.
- عُزلت **ZR Runner** عن سطح المكتب: عند تفعيلها لم يعد المُركّب يرسم النوافذ/الخلفية، بل يرسم اللعبة فقط.
  - 62–65fps مع 7 نوافذ، و62–63fps مع 9 نوافذ بينها 3D Cube Benchmark.
  - Esc يعيد سطح المكتب بكل نوافذه.
  - التقرير الكامل: `docs/COMPOSITOR_BASELINE_AR.md`.
- المؤشر: المسار العتادي (cursorq) منفّذ لكنه **معطّل افتراضيًا** بعد فشل ظهوره في QEMU SDL؛ المؤشر البرمجي يعمل ويبدأ في مركز الشاشة.
- نتيجة QEMU الحالية: المضيف يعلن **1280×800** بينما Limine يطلب **1280×720**؛ لا يزال الرسم على 1280×720 حتى يتم تنفيذ modeset آمن.

## 2) جدول الحالة

| الخلفية | الحالة | 2D | 3D | Page-flip | Multi-head |
|---|---|---|---|---|---|
| virtio-gpu (2D) | يعمل | ✅ | ❌ | ⚠️ عبر flush/flip منطقي | ❌ |
| virtio-gpu (virgl) | ✅ يعمل ومُتحقق | ✅ | ✅ | ⚠️ نصي | ❌ |
| Intel GMA (Gen6–9) | 2D BLT | ✅ جزئي | ❌ | ⚠️ BLT copy لا flip فعلي | ❌ |
| Bochs BGA | يعمل | ✅ | ❌ | ✅ | ❌ |
| VMware SVGA | كشف فقط | ❌ | ❌ | ❌ | ❌ |
| Software SIMD | يعمل | ✅ | ❌ | — | — |

## 3) virtio-gpu: ما يعمل وما ينقص

### يعمل
- تفاوض ميزات VirtIO الحديثة (MMIO)، طابور تحكم 64 مدخلًا.
- موارد 2D: `RESOURCE_CREATE_2D`، `ATTACH_BACKING`، `SET_SCANOUT`، `TRANSFER_TO_HOST_2D`، `RESOURCE_FLUSH` لكل مستطيل إتلاف.
- **تجميع إطار كامل (2D و3D)**: كل أوامر الإطار في kick واحد وانتظار واحد (`virtqueue_wait_n`)، بدل round-trip لكل مستطيل.
- **Depth-2 submission pipeline**: `batch_end` لا ينتظر؛ الإطار التالي ينتظر transfer fence فقط، وflush/scanout يعملان بالتوازي مع الرسم (A/B مفعّل).
- **إكمال عبر IRQ**: تسجيل خط PCI، قراءة ISR byte (تفكّ المستوى)، والانتظار ينام بـ`sti; hlt` مع مهلة زمنية حقيقية (لا تعليق عند فقد مقاطعة).
- دمج dirty rects إلى bbox عند >16 مستطيلًا (آمن لأن flush لا ينقل بكسلات).
- مورد scanout واحد ثابت + framebuffer في الذاكرة الفيزيائية.

### ينقص
1. **Depth-2 pipelining**: ✅ منفّذ مع A/B (انتظار transfer fence فقط عند بداية الإطار). p99 ما زال بندًا قياسيًا.
2. **Blob resources**: ✅ منفّذ (create blob + SET_SCANOUT_BLOB، عرض صفري النسخ من ذاكرة الضيف). غير قابل للاختبار على QEMU/Windows لأن المضيف يتطلب `udmabuf` (لينكس) أو `rutabaga`؛ عند غياب الميزة يسقط السائق تلقائيًا إلى مسار 2D الحالي (مُتحقق).
3. **Double buffering**: ✅ A/B مفعّل الآن مع pipeline؛ تكلفة `SET_SCANOUT` (~7ms في QEMU) تُخفى خلف رسم الإطار التالي بدل أن تُجمّد `batch_end`. القياس التفاعلي بقي 63fps.
4. **`GET_CAPSET_INFO`/`GET_CAPSET`**: ✅ منفّذ. على `virtio-vga-gl` يُتفاوض على Virgl capset 1 (v1, 308B) وcapset 2 (v2, 1408B).
5. **`GET_DISPLAY_INFO` / EDID / hotplug / multi-head**: `GET_DISPLAY_INFO` ✅، EDID/hotplug/multi-head لا.
6. **Cursor queue**: ✅ مؤشر عتادي عبر cursorq مع fallback برمجي.
7. **Error recovery/reset**: ✅ إعادة kick ثم reset كامل مع إعادة إنشاء الموارد وfallback نهائي للبرمجيات.

### مراجع كود
- `drivers/gpu/virtio_gpu.c`: `virtio_gpu_flush_rect` (~513)، `virtio_gpu_present_now` (~565)، تجميع الأوامر (~83–131).
- `drivers/gpu/gpu_hal.c`: `virtio_swap_buffers` (~316).
- `drivers/virtio/virtqueue.c`: `virtqueue_execute_sync` (~108)، `virtqueue_wait_n` (~216).

## 4) VirGL 3D

- البنية موجودة: `drivers/gpu/virgl/zr.c`، `virgl_compositor.c`، `zr_draw.c`، `virgl_protocol.h`.
- مشروط بـ`VIRTIO_GPU_F_VIRGL`؛ يتطلب تشغيل QEMU بـ `-display sdl,gl=on -device virtio-vga-gl`.
- **`GET_CAPSET` منفّذ ومُتحقق**: capset 1 (Virgl v1, 308B) وcapset 2 (Virgl v2, 1408B)، والـcompositor يعلن `Hardware 3D Acceleration ACTIVE`.
- **الاختبار الذاتي 3D (F10) ينجح كاملًا** على `virtio-vga-gl`:
  - readback، clear، solid fill، quad (شيدر + إكساء، الأركان الأربعة صحيحة)، scissor، وتنظيف الموارد (delta=0).
- ملاحظة أداء (أُصلحت): كان المسار اليومي يرفع **كامل النافذة كل إطار** (لأن `first=true` كان يُمرَّر كـcontent_dirty)، ثم قياس 565MB/s. الآن الرفع مرة واحدة لكل نافذة/إطار وبمستطيل الإتلاف الجزئي فقط: الخمول 0 رفعة/ث، وكتابة 5 أحرف كلّفت ~211KB بدل ~4.8MB.

## 5) Intel

- مسار 2D BLT فقط (Gen6–Gen9)؛ Gen10+ يُرفض صراحة.
- لا modesetting/EDID، لا IRQ/vsync، لا GEM/tiling، لا HW cursor، لا 3D.
- التفاصيل الكاملة في `docs/INTEL_GPU_SUPPORT_AR.md`.

## 6) خط الأساس المقاس (QEMU TCG، 2 vCPU، 1280×720)

| الحالة | قبل P0 | بعد P0 |
|---|---|---|
| خمول (بدون إتلاف) | ~1000 | ~1000 |
| إطار كامل الشاشة | 70 | **250** |
| إطار كامل مع A/B (تبديل scanout كل إطار) | — | 88 |
| السقف الحالي (16ms) | 62 | 62–63 |

السبب: كان كل مستطيل إتلاف يكلّف transfer + flush متزامنين (round-trip لكل منهما)؛ الآن كل أوامر الإطار تُرسل في kick واحد وينتظر مرة واحدة مع IRQ (نوم hlt بدل دوران pause).

ملاحظة A/B: تبديل `SET_SCANOUT` في QEMU يكلّف ~7ms لأنه يعيد إنشاء سطح العرض؛ مع depth-2 pipeline أصبح هذا التبديل في ذيل الدفعة ولا يوقف `batch_end`، فبقي التفاعل عند 63fps مع سحب نافذة وتحريك مؤشر (بلا شبح أو إطار أسود).

ملاحظة: هذه أرقام TCG وليست مقياسًا للعتاد الحقيقي (عادة أسرع 5–15x في الرسم بالمعالج).

### التغييرات في P0
- `drivers/gpu/virtio_gpu.c`: تفعيل batch لمسار 2D في كل إطار، قراءة ISR capability، تسجيل IRQ، `virtio_gpu_irq_enable()`، **وحدة A/B double buffering** مع تاريخ إتلاف لكل مورد و`virtio_gpu_present_dirty()`.
- `drivers/virtio/virtqueue.c`: مهلة زمنية حقيقية + hook نوم (`virtio_wait_hook`) بدل عدّاد دوران.
- `gui/zml_smart_renderer.c`: فتح/إغلاق دفعة الإطار لمسار 2D العادي.
- `kernel/main.c`: تفعيل IRQ الإكمال بعد `sti()`.
- `drivers/gpu/gpu_hal.c`: تسليم العرض إلى `virtio_gpu_present_dirty()` (لا نقل أوسع من الإتلاف).
- إصلاح خريطة BAR: توسيع التعيين عند زيارة capability أكبر لاحقًا (كان يسبب page fault عند boot).

## 7) معايير قبول المرحلة 3 (قابلة للقياس)

### 3.1 المزامنة والأداء
- [x] **IRQ completion**: الإكمال عبر مقاطعة، والانتظار ينام بـhlt (لا دوران pause).
- [x] **تجميع الإطار**: kick واحد وانتظار واحد لكل إطار في مسار 2D أيضًا.
- [x] **Double buffering (A/B)**: موردان على نفس الـbacking + تاريخ إتلاف لكل مورد؛ مفعّل الآن لتغذية depth-2 pipeline (الانتظار مؤجل إلى بداية الإطار التالي).
- [x] **Depth-2 pipelining**: منفّذ مع A/B؛ ينتظر transfer fence فقط عند بداية الإطار التالي.
- [x] **Fences** (`VIRTIO_GPU_FLAG_FENCE`) على الأقل لأمر العرض الأخير.
- [x] **Full-screen redraw**: 70 → 250fps في QEMU TCG (3.6x).
- [x] **p99 frame time**: عمل الإطار p99 **888µs**، والفاصل p99 **17ms** عند سقف 60Hz (max 17ms).
- [ ] **لا إطار > 33ms** عند فتح/سحب/تكبير نافذة.

### 3.2 الذاكرة والنقل
- [x] **Blob resources**: ميزة `VIRTIO_GPU_F_RESOURCE_BLOB` تُتفاوض عند توفرها، و`RESOURCE_CREATE_BLOB` (GUEST) + `SET_SCANOUT_BLOB`، وبلا TRANSFER في العرض. اختبار فعلي يتطلب مضيفًا يدعم udmabuf/rutabaga (غير متاح على Windows).
- [ ] **دمج dirty rects ذكي** بدل bbox عند >16 (نقل أقل مع بقاء الصحة).
- [ ] **GEM-like allocator** لموارد GPU بعمر واضح، بدون عناوين GTT ثابتة متصادمة.

### 3.3 العرض
- [x] **`GET_DISPLAY_INFO`** + قراءة الوضع الحالي بدل افتراض 1280×720.
- [ ] **Multi-head**: scanoutان بدقتين مختلفتين.
- [x] **Cursor queue**: مؤشر عتادي منفّذ عبر cursorq، لكنه معطّل افتراضيًا لحين التحقق على عتاد حقيقي؛ المؤشر البرمجي هو الافتراضي الظاهر.
- [ ] **vsync/flip**: لا tearing؛ flip مرتبط بـvblank.

### 3.4 3D
- [x] **`GET_CAPSET`** + اختبار virgl على `-device virtio-vga-gl` (capset v1/v2، الاختبار الذاتي F10 ناجح).
- [ ] قرار موثّق: دعم 3D أصلي لشريحة واحدة فقط (Intel Gen7) أم الاكتفاء بـvirgl + GPU service.
- [x] إزالة إعادة رفع إكساءات النوافذ غير المتغيرة (كانت ~565MB/s → الخمول 0، والكتابة ترفع سطرًا واحدًا فقط).

### 3.5 الموثوقية
- [x] **GPU hang → reset خلال ≤2s** مع استمرار سطح المكتب (لا تجمّد). القياس: 1.31s للمسارين (re-kick وreset كامل).
- [ ] **اختبار انحدار آلي**: screenshot-diff بعد سحب/إغلاق نافذة (يمنع عودة الشبح).
- [ ] **إحصاءات لكل مرحلة**: build/render/transfer/present معروضة في السجل.

## 8) خطة الاختبار

1. **QEMU 2D**: `./run_os.bat`؛ تحقق من `VirtIO GPU: 2D scanout ... active` و`ZR PERF` عند الخمول/السحب.
2. **QEMU virgl**: `-display sdl,gl=on -device virtio-vga-gl` (أو `virtio-gpu-gl-pci`)؛ يجب أن يظهر `Virgl 3D feature negotiated` ثم capset v1/v2 و`Hardware 3D Acceleration ACTIVE`. اختبر بـF10 (self-test) وF9 (clear).
3. **الشبح/الإتلاف**: برنامج QMP: سحب نافذة بعدة خطوات + لقطات أثناء وبعد + فحص عدم وجود قفزات لونية عند حدود الإطار القديم.
4. **الأداء**: قياس دوري مع سقف 16ms وبدونه؛ حفظ النتائج في `docs/perf/` (تاريخ + SHA للـISO). استخدم `--mouse` لتفعيل pipeline أثناء القياس.
5. **الاستعادة**: `python tools/gpu_bench.py --inject 1` (إعادة kick) و`--inject 2` (reset كامل)؛ يجب أن يظهر `recovery OK` وزمن ≤2s مع استمرار `ZR PERF`.

## 9) الأولويات المقترحة

1. **P0**: ✅ fences-less IRQ completion + batching + A/B machinery (A/B off by default).
2. **P0**: ✅ blob resources منفّذة؛ تنتظر مضيفًا يدعم udmabuf/rutabaga للاختبار.
3. **P1**: ✅ `GET_CAPSET` + virgl (مُتحقق بالاختبار الذاتي).
4. **P1**: `GET_DISPLAY_INFO` + cursor queue.
5. **P1**: ✅ تقليل رفع إكساءات النوافذ في وضع virgl (رفع مرة/إطار + مستطيل جزئي).
6. **P2**: GEM/allocator + multi-head + recovery.
7. **P2**: Intel modesetting/IRQ (اختياري) — أو تجميده كمسار 2D احتياطي.

## 10) قرار معماري

لا نطارد تعريفات GPU داخل النواة لكل شريحة. النموذج المستهدف:

- **سائق virtio-gpu كامل كمرجع** (2D + 3D).
- **واجهة GPU موحّدة** (موارد/أوامر/fences) تُستخدم من النواة والخدمات.
- **تعريفات الأجهزة الحقيقية لاحقًا في user space** (بأسلوب DRM/GEM أو بديل أبسط)، مع إبقاء Intel BLT كاحتياط 2D فقط.

هذا يقلل سطح الخطأ، ويمنع تكرار أخطاء «سائق لكل شريحة داخل النواة» التي التهمت عقودًا من الجهد.
