# ZarqaaOS — بدء سريع (GUI Policy + ISO Builder)

## بناء ISO على Windows

1. فك ضغط المشروع كاملاً إلى مجلد عمل، ولا تحذف مجلد `limine/` من نسختك الأصلية إن كان موجوداً.
2. ثبّت MSYS2 64-bit وأدوات البناء الموضحة في `docs/BUILD_ON_WINDOWS_AR.md`.
3. تأكد من وجود ملفات Limine المطابقة لإصدار المشروع داخل `limine/`، بما فيها BIOS وUEFI و`BOOTX64.EFI` و`BOOTIA32.EFI`.
4. انقر نقراً مزدوجاً على `BUILD_ISO.bat`.
5. للبناء النظيف استخدم `BUILD_ISO.bat clean` من CMD.
6. ستجد ISO المنشور مع SHA-256 داخل `dist\`.

`make_iso.bat` اسم قديم متوافق مع `BUILD_ISO.bat`.

## كتابة ISO على USB

هذه عملية مستقلة ومدمرة لمحتويات القرص المختار:

1. شغّل `BURN_USB.bat` بعد نجاح بناء ISO.
2. اختر قرص USB الصحيح من القائمة.
3. اكتب `ERASE` حرفياً للموافقة؛ أي إدخال آخر يلغي العملية.
4. ينتظر البرنامج حتى ينتهي النسخ ثم يقرأ USB للتحقق من SHA-256.

لا تشغّل أداة الحرق لمجرد إنشاء ISO. بناء ISO لا يكتب إلى أي قرص USB.

## قواعد GUI

اقرأ `docs/GUI_DESIGN_RULES_AR.md`. يجب أن تمر كل إضافة GUI عبر `make check`، ثم اختبار تفاعلي مرئي على QEMU يغطي السحب وZ-order والأزرار وDock وGhosting.

مجموعة التطبيقات أُعيد تصميمها بالكامل: Files وTerminal وText وPaint وViewer وCalculator وSystem. تفاصيل المصادر المفتوحة والحدود الحالية في `docs/APPS_REDESIGN_AR.md`.

## حدود التحقق في هذه الحزمة

- اختبارات المصدر `make check` ناجحة، وبناء ISO ناجح (`build/zarqaaos.iso`).
- على Linux ثبّت clang وlld وnasm وxorriso وqemu-system-x86 وImageMagick، ثم نفّذ `make -C limine && make`.
- تحقق الإقلاع والتطبيقات المستضافة بصريًا في QEMU؛ نتائج اختبارات المجدول وحدود الأداء المتبقية موثقة في `PLAN_AND_GAPS_AR.md`.
- لم يُشغّل Windows CMD هنا؛ اختبر `BUILD_ISO.bat` على Windows بعد تثبيت المتطلبات.
