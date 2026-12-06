# ZarqaaOS — تعريفات الصوت والشبكة الحقيقية

## ملخص التنفيذ

هذه الحزمة تستبدل قائمة نقاط Wi-Fi الوهمية بمسار Ethernet فعلي، وتربط مشغّل الصوت بواجهتي PCM للأجهزة المدعومة. لا يعني وجود ملف تعريف أن كل بطاقة في السوق مدعومة؛ الجدول أدناه يحدد نطاق التنفيذ الحالي.

## الشبكة السلكية

| العائلة | PCI ID الذي يتعرف عليه الكود | الحالة في المصدر |
|---|---|---|
| Intel E1000 / 82540EM | `8086:100E` | حلقات RX/TX DMA، MAC، Link Status، polling |
| Intel 82545EM | `8086:100F` | نفس مسار E1000 |
| Intel 82543GC | `8086:1004` | نفس مسار E1000 |
| Intel 82574L | `8086:10D3` | نفس مسار E1000؛ يحتاج اختبار جهاز فعلي |
| Intel 82547EI | `8086:1019` | نفس مسار E1000؛ يحتاج اختبار جهاز فعلي |
| Realtek RTL8168 | `10EC:8168` | MMIO + RX/TX descriptors + polling |
| Realtek RTL810xE | `10EC:8136` | مسار RTL8168 الحالي؛ التوافق الفعلي يختلف باختلاف المراجعة |
| Realtek RTL8139 | `10EC:8139` | I/O registers + RX ring + أربعة TX descriptors |

طبقة البروتوكولات هي **lwIP**: Ethernet ARP، IPv4، DHCP، DNS وTCP/UDP وفق خيارات البناء. lwIP مكدس TCP/IP وليس تعريف بطاقة؛ تعريفات E1000 وRTL هي التي تقرأ/ترسل إطارات Ethernet من العتاد.

كل هذه المسارات تعمل بالـpolling حالياً مع تعطيل مقاطعات NIC؛ هذا اختيار مقصود لأن دورة حياة IRQ لكل جهاز لم تُثبت بعد. يجب عدم تقديم polling كأداء نهائي أو كدعم DMA/IRQ مكتمل.

**لا يوجد تعريف Wi-Fi 802.11 حالياً.** لا يوجد scan SSID، ولا WPA2/WPA3 authentication أو association. الواجهة أصبحت Ethernet Manager، ولا تعرض نقاط وصول أو RSSI مختلقة.

## الصوت

| الجهاز | الوظيفة الحالية | القيود |
|---|---|---|
| Intel-compatible AC'97 PCI | PCM output، 48 kHz، 16-bit stereo، 32-entry BDL، ring DMA تحت 4 GiB | خرج فقط؛ لا تسجيل ميكروفون؛ لم يختبر على جهاز مادي |
| Intel HD Audio (HDA) PCI | controller reset، CORB/RIRB، codec discovery أولي، output stream وBDL DMA | التنفيذ تجريبي؛ مسار التوصيل codec widgets مبسط ولا يغطي كل خرائط connection/pin المعقدة؛ لا capture |

مشغّل الصوت يستخدم minimp3 لفك MP3 إلى PCM، ثم يملأ حلقات الصوت. تنسيق العتاد الحالي ثابت عند 48 kHz و16-bit stereo؛ تحويل معدلات العينات وعدد القنوات للملفات المختلفة ليس مكتملاً، ولذلك قد لا يكون تشغيل كل ملفات MP3 صحيحاً بعد.

بدأ تهيئة الصوت الافتراضية بعد PCI probe في هذه النسخة، بحيث تُطبّق قيمة الصوت بعد أن يتمكن تعريف HDA من الظهور فعلاً.

## مصدر مفتوح وتراخيص

- **lwIP**: مكدس TCP/IP مفتوح المصدر بترخيص BSD ثلاثي الشروط. ملفات lwIP الموجودة تحت `libs/lwip/` تحتفظ بإشعارات حقوقها وترخيصها؛ نسخة شروط الترخيص مرفقة في `licenses/lwip-BSD-3-Clause.txt`.
- **minimp3**: مفكك MP3 أحادي الرأس، ويذكر ملف المصدر أنه مكرس للملك العام إلى الحد الذي يسمح به القانون. الإشعار محفوظ في `licenses/minimp3-Public-Domain.txt`.
- **SerenityOS**: استُخدم كمصدر مفتوح مرجعي لمقارنة نطاق دعم الأجهزة وهندسة الأنظمة الصغيرة؛ لا ندّعي نسخ كود Serenity إلى تعريفات Zarqaa الحالية. المشروع يعلن ترخيص BSD-2-Clause. رابط المصدر والترخيص في `THIRD_PARTY_NOTICES.md`.
- تعريفات E1000 وRTL وAC'97 وHDA داخل ZarqaaOS هي تطبيقات Zarqaa الأصلية المبنية على واجهات سجلات الأجهزة المنشورة. ليست هذه الحزمة نسخة من تعريف Linux أو Serenity، ولا ينبغي أن توصف بذلك.

## اختبارات QEMU المقترحة

1. `make run` — RTL8139 + AC'97 (الملف الافتراضي الحالي).
2. `make run-e1000` — Intel E1000 + AC'97.
3. `make run-hda` — RTL8139 + Intel HDA + HDA duplex codec.
4. `make run-e1000-hda` — E1000 + Intel HDA.

على Linux قد تحتاج تحديد backend صوت متاح، مثلاً `QEMU_AUDIODEV=pa` أو `QEMU_AUDIODEV=alsa` بحسب تثبيت QEMU. على Windows القيمة الافتراضية هي `dsound`. تحقق من دعم backend بواسطة `qemu-system-x86_64 -audiodev help`.

تحقق في Serial Log من رسائل `[E1000] Ready` أو `[RTL8139] Ready`، ثم `[NET] DHCP lease`. للصوت تحقق من `[AC97] Ready` أو `[HDA] Driver initialization complete!`، ثم جرّب ملف صوت من Audio Player. وجود الرسالة وحده لا يغني عن سماع الصوت فعلياً.

## حدود التحقق الحالي

- نجحت ترجمة وحدات C المعدّلة واختبارات المصدر `make check`.
- لم يُنفّذ إقلاع QEMU أو اختبار جهاز صوت/شبكة فعلي ضمن بيئة إعداد هذه الحزمة.
- ما زال بناء ISO الكامل يحتاج NASM وLimine وOVMF وxorriso المتاحة في بيئة البناء.
- لا يوجد اختبار بعد لـWi-Fi أو التقاط الصوت أو مقاطعات NIC أو SMP.
