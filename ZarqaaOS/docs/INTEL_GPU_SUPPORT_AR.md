# دعم Intel Integrated Graphics في ZarqaaOS

> حالة جميع خلفيات GPU وخطة الإكمال: `docs/GPU_STATUS_AR.md`

## ما أُضيف في هذه المرحلة

أضيفت طبقة تعريف هوية Intel GPU تعتمد على PCI Device ID بشكل صريح:

- `drivers/gpu/intel_gpu.h`
- `drivers/gpu/intel_gpu.c`

تسجل الطبقة اسم العائلة والجيل والنموذج المعروف، وتمنع الاعتماد على تخمينات بادئة PCI واسعة قد تخلط بين أجيال مختلفة.

تغطي قائمة الهوية الشائعة: Sandy Bridge، Ivy Bridge، Bay Trail، Haswell، Broadwell، Cherryview، Skylake، Kaby Lake، Apollo Lake، Gemini Lake، Coffee Lake، Ice Lake، Tiger Lake، Rocket Lake، Alder Lake، Raptor Lake، Meteor Lake، Arrow Lake، Lunar Lake وPanther Lake، إضافة إلى أجيال Intel الأقدم.

## أول هدف فعلي: Intel HD Graphics 4000

تُعرّف HD 4000 عبر PCI IDs:

- `8086:0162` — Ivy Bridge desktop GT2.
- `8086:0166` — Ivy Bridge mobile GT2.

كلاهما Gen7. كما يسجل `8086:016A` كـHD Graphics P4000.

## حدود التنفيذ الحالية — مهمة

لا تتضمن هذه المرحلة تعريف Intel Gen7 3D Render Engine كاملاً. المسار الموجود في `intel_gma.c` هو مسار 2D Blitter، وليس 3D rendering. لذلك:

- يمكن اكتشاف HD 4000 بالاسم والجيل.
- يمكن تجربة مسار 2D BLT القديم للأجيال التي يسمح بها الكود الحالي (Gen6 إلى Gen9) عند نجاح تهيئة الجهاز.
- لا يوجد حتى الآن Native Intel 3D Command Submission أو Shader Execution في ZarqaaOS.
- مسار ZR ثلاثي الأبعاد الحالي يعمل عبر VirGL/VirtIO عند تفاوض المضيف على VirGL، وهو تسريع افتراضي وليس تعريف Intel Bare-Metal.
- الأجيال Gen11 وما بعدها تُعرّف في كتالوج الهوية فقط؛ لا يسمح لها مسار Intel GMA القديم بتهيئة BLT.

## لماذا لا نشغّل RCS عشوائياً؟

يتطلب تشغيل Gen7 render engine تهيئة صحيحة لحالة الطاقة وForcewake، وGTT/GGTT وخرائط صفحات GPU، وRender Command Stream/Context، ومزامنة fence/seqno، والتعامل مع GPU hangs. كما يتطلب 3D pipeline حالات surface/binding/sampler وshader programs متوافقة مع Ivy Bridge EU ISA. كتابة قيم عشوائية إلى MMIO قد تجمّد GPU أو النظام.

## المسار التالي للتنفيذ

1. إكمال قراءة PCI config وBAR/GMCH/GTT resources بأمان.
2. بناء Gen7 GT power/forcewake bring-up مع timeout وrollback.
3. بناء GGTT allocator/mapper بعمر موارد واضح وعدم الكتابة فوق نطاقات يملكها firmware.
4. إنشاء Render Command Stream ring مستقل عن Blitter ring.
5. إضافة fence/seqno completion وGPU hang detection/reset.
6. توفير واجهة kernel/user resources وexec submission محمية.
7. نقل أو تكييف Crocus/Mesa shader compiler/runtime بعد توفير واجهات DRM/GEM المكافئة أو طبقة تشغيل بديلة.
8. اختبار triangle + depth + texture + shader على HD 4000 فعلياً؛ لا يُعلن Native 3D قبل نجاح هذه الاختبارات.

## مراجع الهوية والمعمارية

- Intel legacy GPU PCI ID matrix: https://dgpu-docs.intel.com/legacy/supported-hardware/legacy-gpus.html
- Mesa drivers (Crocus for Gen7 and earlier; Iris for Gen8+): https://mesa3d.org/
- Linux i915 command submission and engine/context model: https://docs.kernel.org/gpu/i915.html
- Intel Ivy Bridge Render Engine Programming Reference Manual: https://kiwitree.net/~lina/intel-gfx-docs/prm/ivb/ivb_ihd_os_vol1_part5.pdf

هذه المراجع استُخدمت لفهم الهوية والبنية؛ لم تُنسخ شيفرة من هذه المشاريع إلى هذه المرحلة.
