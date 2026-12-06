# اختبار Intel Gen7 على عتاد فعلي (Ivy Bridge / Haswell)

## الهدف

التحقق من مسار Gen7 على جهاز حقيقي **بعد الإقلاع** وبأمان، ثم تنفيذ أول batch حقيقي:

- **Haswell probe**: force wake (`FORCEWAKE_MT` + `ACK_HSW` + GT thread status)
  ثم قراءة `RCS_RING_CTL` فقط، دون أي كتابة RCS.
- **Full init**: بعد نجاح probe فقط، تُطبّق workarounds وتُبرمج حلقة RCS.
- **Batch**: إرسال `MI_BATCH_BUFFER_END` واحد وانتظار seqno fence.
  هذا يثبت أن RCS **ينفّذ** أوامر من GGTT، وليس مجرد تسجيل حلقة.
- **لا يبدأ أي اختبار تلقائيًا**.
- **أي فشل في force wake يوقف الاختبار قبل لمس RCS**.

## ISO الاختبار

`dist/ZarqaaOS-gen7-hsw-buttons-20261206.iso`

SHA-256: `de8522c88c5f7525ad552f7b94744833ff92a646448c513605467c1bbf9ed7d0`

(الصورة السابقة: `ZarqaaOS-gen7-hsw-spin-blt-logtop2-20261206.iso`، SHA-256
`b4b1384964441e30a8837bd5c26f54755c067b2d2e828bf0db09f84bd98cbd92`. وقبلها:
`ZarqaaOS-gen7-hsw-spin-blt-logtop-20261206.iso`، SHA-256
`8cd0f84f87498395c51cd2034fa86e22b5846f22212a7231a3de0efb87b4a2a6`. وقبلها:
`ZarqaaOS-gen7-hsw-spin-blt-20261206.iso`، SHA-256
`e3657e040d7da36d8cbd7dcce837a411c605816133d6e3981a414c79cfc47deb`. وقبلها:
`ZarqaaOS-gen7-hsw-spin-20261206.iso`، SHA-256
`d34a03bfaff4e8008326ea676a4e5acdf4710172186167be7f71393dab79ffe0`. وصورة إصلاح USB:
`ZarqaaOS-gen7-hsw-triangle-usbfix-20261206.iso`، SHA-256
`0070eb4a5746e7c40f704c439a00a5515230884761d622251ecf165d3aa404be`. والصورة التي
رُسم عليها المثلث أول مرة: `ZarqaaOS-gen7-hsw-triangle-20261206.iso`،
SHA-256 `f3ea407336b4a62fdc229ea6b620c09efc1d8617575db8b982acd39b083fb892`.)

## التشغيل اليدوي

1. أقلع وانتظر سطح المكتب و Boot Logger.
2. ابحث عن:
   `[Gen7] Test: +7 probe; +8 batch; +9 3D; +0 rect; +1 target; +2 shaders; +3 dump; +4 triangle (Shift=present); +5 vs; +6 ps.`
3. اضغط بالترتيب:

| الاختصار | ماذا يفعل | الخطورة |
| --- | --- | --- |
| **Ctrl+Alt+7** | probe للقراءة فقط: force wake + قراءة CTL | آمن |
| **Ctrl+Alt+8** | full init + batch حقيقي + seqno fence | قد يتجمد؛ اختبره بعد probe |
| **Ctrl+Alt+Shift+7** | full init فقط (ring، وclear على IVB) | قد يتجمد |
| **Ctrl+Alt+9** | أول أمر 3D: `PIPELINE_SELECT(3D)` + seqno fence | آمن نسبيًا؛ بعد batch |
| **Ctrl+Alt+0** | 3D select + `3DSTATE_DRAWING_RECTANGLE` | آمن نسبيًا؛ بعد 3D select |
| **Ctrl+Alt+1** | تخصيص render target 256×256 + `SURFACE_STATE` + rect | آمن نسبيًا؛ بعد 3D rect |
| **Ctrl+Alt+2** | رفع VS/PS إلى GGTT وطباعة عناوينهما | آمن |
| **Ctrl+Alt+3** | dry-run: يبني state batch ويطبع dwords، **دون إرسال** | آمن |
| **Ctrl+Alt+4** | **المثلث الكامل**: كل state + `3DPRIMITIVE TRILIST`، ثم قراءة 256×256 وعدّ البكسلات | قد يتجمد؛ نفّذه بعد نجاح 5 و6 |
| **Ctrl+Alt+Shift+4** | نفس المثلث + نسخ الهدف إلى سطح المكتب في (0,0) | قد يتجمد |
| **Ctrl+Alt+Shift+5** | **مثلث دوّار**: 96 إطارًا (دورة كاملة) مع عرض كل إطار | قد يتجمد |
| **Ctrl+Alt+5** | إرسال base + `3DSTATE_VS` | قد يتجمد |
| **Ctrl+Alt+6** | إرسال base + VS + `3DSTATE_PS` + binding pointer | قد يتجمد |

**عرض النتائج:** آخر 8 أسطر تبدأ بـ`[Gen7` تُثبَّت في أعلى نافذة Boot Logger داخل قسم
`GEN7 TEST`، وتعود النافذة تلقائيًا إلى الأعلى كلما نفّذت اختصارًا، فلا حاجة للتمرير
لرؤية النتيجة. القسم يعرض نتيجة آخر اختبار فقط؛ كل اختبار جديد يبدأ قائمة جديدة.

**أزرار الاختبار داخل Boot Logger:** تحت شريط العنوان صفّان من الأزرار (12 زرًا) تقوم
بنفس عمل الاختصارات:
`7 Probe`, `8 Batch`, `9 3D`, `0 Rect`, `1 Target`, `2 Shaders`,
`3 Dump`, `4 Tri`, `4 Tri+P`, `S5 Spin`, `5 VS`, `6 PS`.
بعد كل زر يُلوَّن أخضر عند PASS وأحمر عند FAIL، وتظهر أسطره في قسم `GEN7 TEST` أعلاه.
الضغط بزر الفأرة الأيسر فقط، والاختبار يعمل مرة واحدة لكل ضغطة.

**لتشغيل الـ3D كاملًا دفعة واحدة: استخدم Ctrl+Alt+4 بعد نجاح 5 و6 (أو Ctrl+Alt+Shift+4 للعرض).**
`Ctrl+Alt+8` يبقى اختبار ring/batch فقط، ولا يرسم المثلث.

## السجل المتوقع — probe

```
[Gen7 TEST] manual probe requested (read-only)
[Gen7 TEST] 8086:0a16 gen=7 mmio=0x...
[Gen7] Haswell force wake...
[Gen7] Haswell force wake ACK ok
[Gen7] HSW probe: force wake + RCS CTL=0x...; ring untouched
[Gen7 TEST] probe=PASS hsw=1 active=0
[Gen7 TEST] result=PASS
```

## السجل المتوقع — full + batch

```
[Gen7 TEST] manual full+batch requested
[Gen7] Haswell force wake ACK ok
[Gen7] Haswell GT workarounds applied
[Gen7] HSW RCS CTL before init: 0x...
[Gen7] RCS ring ready: 16 KiB at GGTT 0x3000000 (phys 0x...)
[Gen7 TEST] init=PASS hsw=1 active=1 ring_gtt=0x3000000 seqno=0
[Gen7 TEST] batch=PASS seqno=1
[Gen7 TEST] batch result=PASS
```

`batch=PASS` يعني أن:

1. حلقة RCS قُبلت.
2. الـcommand streamer قرأ `MI_BATCH_BUFFER_END` من GGTT.
3. `PIPE_CONTROL` كتب seqno.
4. الـfence رأى seqno خلال المهلة.

هذه أول **تنفيذ GPU حقيقي** على Haswell، وليست مجرد init.

## السجل المتوقع — 3D pipeline select

```
[Gen7 TEST] manual 3d-select requested
[Gen7] RCS ring ready: 16 KiB at GGTT 0x3000000
[Gen7 TEST] init=PASS hsw=1 active=1 ...
[Gen7 TEST] 3d-select=PASS seqno=...
[Gen7 TEST] 3d-select result=PASS
```

هذا يثبت أن RCS يقبل الانتقال إلى **pipeline 3D**. لا يوجد بعد:

- render target
- shaders
- vertex buffer
- `3DPRIMITIVE`

أي أنه أول أمر 3D، وليس مثلثًا.

## السجل المتوقع — 3D drawing rectangle

```
[Gen7 TEST] manual 3d-rect requested
[Gen7 TEST] init=PASS hsw=1 active=1 ...
[Gen7 TEST] 3d-rect=PASS seqno=...
[Gen7 TEST] 3d-rect result=PASS
```

هذا يثبت أن `PIPELINE_SELECT(3D)` و`3DSTATE_DRAWING_RECTANGLE` مقبولان.
لا يوجد بعد render target surface ولا shaders ولا مثلث.

## السجل المتوقع — 3D render target

```
[Gen7 TEST] manual 3d-target requested
[Gen7] 3D target: 256x256 GGTT 0x... (phys 0x...), state 0x...
[Gen7 TEST] init=PASS hsw=1 active=1 ...
[Gen7 TEST] 3d-target=PASS seqno=...
[Gen7 TEST] 3d-target result=PASS
```

هذا يثبت تخصيص سطح 256×256 وبناء `SURFACE_STATE` مع drawing rectangle.
لا يوجد بعد binding table أو PS shader أو `3DPRIMITIVE`.

## السجل المتوقع — 3D shaders upload

```
[Gen7 TEST] manual 3d-shaders requested
[Gen7] 3D shaders: VS 28 dwords @ GGTT 0x... (phys 0x...), PS 20 dwords @ 0x... ...
[Gen7 TEST] init=PASS hsw=1 active=1 ...
[Gen7 TEST] 3d-shaders=PASS vs_gtt=0x... ps_gtt=0x... seqno=...
[Gen7 TEST] 3d-shaders result=PASS
```

هذا يثبت أن VS/PS أصبحا في ذاكرة GPU يمكن للـRCS قراءتها.
لا يوجد بعد `3DSTATE_VS/PS` أو binding table أو `3DPRIMITIVE`.

## مراحل 3D state (بدون دفعة كاملة)

**Ctrl+Alt+3 — dry-run فقط:**

```
[Gen7 TEST] manual 3d-state dump requested
[Gen7 TEST] state dump stage=3 dwords=...
[Gen7 DUMP] 00: ...
...
[Gen7 TEST] 3d-state3 result=PASS
```

لا يُرسل أي أمر إلى GPU؛ آمن.

**Ctrl+Alt+5 — base + VS** و **Ctrl+Alt+6 — base + VS + PS/binding:**

```
[Gen7 TEST] 3d-state1=PASS dwords=... seqno=...
[Gen7 TEST] 3d-state2=PASS dwords=... seqno=...
```

هاتان المرحلتان أثبتتا أن `3DSTATE_VS` و`3DSTATE_PS`/binding table لا يسببان تجميدًا،
لكنهما لا تُنفِّذان أي draw، لذا لا تثبتان أن المؤشرات صحيحة.
(`Ctrl+Alt+4` أصبح الآن للمثلث الكامل بدل مرحلة base فقط.)

**إصلاح مهم في هذه النسخة:** الـMesa shim كان يزيح العنوان للأسفل (`addr >> 12`)
بدل إبقاء بتات العنوان في موضعها (bits 31:12). فكانت `STATE_BASE_ADDRESS` تُخزَّن
كـ`0x7400` بدل `0x7400000`، وبالتالي يشير surface/dynamic base إلى 4 KiB فقط.
أصبح shim الآن مطابقًا لـMesa upstream: العنوان الكامل + delta، دون إزاحة، مع قصّ
البتات الأعلى فقط. هذا يصلح `STATE_BASE_ADDRESS` وكذلك `KernelStartPointer`.
بدون هذا الإصلاح كان المثلث سيقرأ surface state من ذاكرة خاطئة.

## المثلث الكامل — Ctrl+Alt+4

هذه هي المحاولة الأولى لرسم هندسة حقيقية. يبني الأمر دفعة كاملة بترتيب
`rendercopy_gen7.c` المُجرَّب على Gen7:

- `PIPELINE_SELECT(3D)` + `STATE_BASE_ADDRESS` (surface/dynamic base = صفحة state).
- `3DSTATE_MULTISAMPLE` + `3DSTATE_SAMPLE_MASK`.
- URB لـ VS/HS/DS/GS + `3DSTATE_VS/HS/TE/DS/GS` (VS pass-through، بلا kernel).
- `3DSTATE_CLIP` + `3DSTATE_SF` (cull none، viewport transform مُعطَّل) + `3DSTATE_WM`.
- `3DSTATE_STREAMOUT` + depth buffer = NULL + `3DSTATE_CLEAR_PARAMS`.
- مؤشرات BLEND/CC viewport/CC state/sampler.
- `3DSTATE_SBE` + `3DSTATE_PS` مع الـPS الأبيض (SIMD16 RT write إلى binding 0).
- `3DSTATE_VERTEX_ELEMENTS` + `3DSTATE_VERTEX_BUFFERS` + binding table.
- `3DSTATE_DRAWING_RECTANGLE` + `3DPRIMITIVE TRILIST` (3 رؤوس).

الإحداثيات في فضاء الشاشة مباشرة (لأن VS pass-through): `(128,32)`، `(32,224)`، `(224,224)`.

**السجل المتوقع:**

```
[Gen7 TEST] manual 3d-triangle requested
[Gen7 TEST] 3d-triangle=PASS dwords=142 seqno=...
[Gen7 TEST] 3d-triangle pixels white=... bg=... total=65536
[Gen7 TEST] 3d-triangle result=PASS
```

شرط النجاح: `white > 0` و`white < 65536`. عدد البكسلات البيضاء المتوقع للمثلث
حوالي **18432** بكسل (نصف مساحة 192×192 تقريبًا). إذا كان `white=0` فالـPS لم يعمل،
وإذا كان `white=65536` فالـPS كتب كل السطح (مشكلة في الإحداثيات/الـrasterizer).

مع **Ctrl+Alt+Shift+4** يُنسخ الهدف أيضًا إلى سطح المكتب في (0,0) بعد الرسم،
لرؤية المثلث بعينك. قد يعيد الـcompositor رسم النافذة بعده مباشرة، لذا اعتمد على
أرقام البكسلات في السجل كدليل نهائي.

## المثلث الدوّار — Ctrl+Alt+Shift+5

يرسم 96 إطارًا متتاليًا (دورة كاملة: 3.75° لكل إطار) ويعرض كل إطار على سطح المكتب.
الرؤوس تُحسب بجدول جيب ثابت النقطة (Q8) داخل النواة، لأن النواة لا تحفظ حالة FPU.
بين كل إطار: انتظار seqno، عرض BLT، ثم 12 ms.

**السجل المتوقع:**

```
[Gen7 TEST] manual 3d-spin requested
[Gen7 TEST] 3d-spin=PASS frames=96 ms=... fps=... white=...
[Gen7 TEST] 3d-spin result=PASS
```

شرط النجاح: `3d-spin=PASS` و`white > 0` للإطار الأخير. الـfps المتوقع بين 20 و60
حسب سرعة العرض. إذا تجمّد، أرسل آخر سطر ظهر.

## إذا فشل force wake

```
[Gen7] Haswell force wake failed; RCS registers untouched
```

الاختبار يتوقف قبل لمس RCS؛ أرسل السطر.

## إذا فشل batch

```
[Gen7] seqno wait timeout: seen ... want ...
[Gen7 TEST] batch=FAIL seqno=...
```

هنا المشكلة في تنفيذ RCS/fence وليست في force wake. أرسل آخر 3 أسطر.

## نتيجة العتاد — 2026-12-06

تم التحقق على HP Haswell (8086:0a16، HD 4400):

- probe: PASS.
- `Ctrl+Alt+4`: `3d-triangle=PASS` (أي `white > 0` و`white < 65536`).
- `Ctrl+Alt+Shift+4`: ظهر المثلث على سطح المكتب.

هذا يثبت أن المسار الكامل (state + VS pass-through + PS + `3DPRIMITIVE`) ينفّذ
ويرسم بكسلات فعلية، وليس مجرد قبول أوامر. عدد البكسلات الدقيق يُسجَّل هنا عند
التقاطه من السجل:

```
[Gen7 TEST] 3d-triangle pixels white=____ bg=____ total=65536
```

ملاحظة: الـPS يكتب أبيض `1.0` في كل القنوات. أي اختلاف لوني في النسخة المعروضة
على الشاشة يكون من مسار النسخ/العرض أو من إعادة رسم الـcompositor، وليس من الـshader؛
الحكم النهائي هو عدّاد البكسلات داخل الهدف.

## فلاشة الإقلاع USB ومنفذ xHCI

إذا كان النظام يُقلع من فلاشة USB، فإن xHCI يراها كجهاز **غير HID**.
بعض الفلاشات تعيد تعداد نفسها بعد `SetConfiguration`، فيظهر تكرار في السجل:

```
[xHCI] Port 6: device connected, speed class=1 (PSIV=3)
[xHCI] Slot N: configuration 1 set, 0 HID interface(s)
[xHCI] Slot N (port 6) removed/aborted
```

أُضيفت حماية في `drivers/usb/xhci.c`: بعد 3 دورات متتالية على نفس المنفذ لجهاز
غير HID، تُتجاهل أحداث ذلك المنفذ لمدة 30 ثانية. أجهزة HID (لوحة المفاتيح والفأرة)
لا تتأثر. هذا يوقف فيضان السجل ويحافظ على معدل الإطارات.

## ما لم يُنفذ بعد

- Haswell clear kernel.
- تسريع الـcompositor أو استخدام RCS لرسم واجهات النظام.
- التحقق من صحة الإحداثيات/الـviewport على شاشة حقيقية (العرض إلى الـscanout مباشرة).

العرض الآن يستخدم BLT مباشرة من سطح الهدف في GGTT إلى الـscanout
(`intel_gma_present_gtt`) بلا نسخ CPU. الديمو الدوّار متاح يدويًا
(`Ctrl+Alt+Shift+5`)، لكنه لم يُختبر على العتاد بعد. الخطوة التالية: ربط الـ3D
بالـcompositor تدريجيًا مع إبقاء سطح المكتب يعمل.

## ISO العادي

`dist/ZarqaaOS-20261206-003043.iso`

SHA-256: `356fdb6147bf16c91b5a33a8f160626732eed541e0425699dbae381d5350a33d`
