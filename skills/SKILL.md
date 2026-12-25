---
name: rgt-apk-engine-integration
description: Explain or refresh Robian Game Turbo's shared native graphics engine inside a game's Android APK. Use for APK packaging, bootstrap DEX, the generated in-game menu, signing, and verification; not for Gradle app or Magisk module builds.
---

# دمج محرك Robian Game Turbo داخل APK

استخدم هذه المهارة عندما يريد المستخدم فهم أو تحديث دمج المحرك والقائمة العائمة داخل APK يملك حق تعديله. الفكرة باختصار: ينشئ Android مزوّد bootstrap من DEX إضافي داخل عملية اللعبة، فيحمّل المكتبة native قبل كود اللعبة، ثم يركّب المحرك hooks على Vulkan وEGL/GLES ويقرأ ملف الإعدادات.

## الأداة

سكربت واحد لأي لعبة، ويأخذ مسار APK. التفاصيل والحدود في `tools/apk_patch/README.md`.

```bash
python3 tools/apk_patch/patch_apk.py game.apk [output.apk]
python3 tools/apk_patch/test_patch.py
```

- المحرك المشترك الوحيد في `shared/native/engine/`، ويُبنى من `SOURCES.txt` في كل تشغيل مع `RGT_TARGET_VIRTUAL=1` وDobby من Bcore. لا تنسخ ملفات المحرك، ولا تضف كودًا خاصًا بلعبة. هذا ليس بناء Gradle.
- القائمة هي قائمة التطبيق نفسها، تؤخذ من آخر بناء له (`app/build/outputs/apk`) أو من `--app`. إن تغيّرت مصادر التطبيق بعد البناء، يبنيه السكربت أولًا. أي إعداد جديد في قائمة التطبيق يظهر وحده.
- الإعدادات لكل لعبة في ملفاتها الخاصة (`files/rgt/config/<package>`). تعمل القائمة في عملية مستقلة `:rgt_menu` عائمةً فوق اللعبة، ويُطلب إذن الظهور فوق التطبيقات مرة واحدة؛ وإن رُفض صارت نافذةً من نشاط اللعبة.
- يضاف provider لكل عملية فيها نشاط للعبة، والمكتبة فقط لمعماريات ABI الموجودة في اللعبة، وتبقى بقية الملفات في مواقعها.

## التوقيع والتحقق

- استخدم APK الأصلي النظيف؛ السكربت يرفض نسخة فيها المحرك، والملف المقسّم (`.xapk`)، وإخراجًا موجودًا دون `--force`.
- استخدم مفتاح التوقيع نفسه دائمًا. إذا اختلف عن توقيع النسخة المثبتة فلن يقبل Android التحديث فوقها، وحذفها يمسح ملفات الحفظ.
- يحتاج مساحة حرة تقارب ضعفي حجم APK.
- أبلغ بوضوح إن تم إنشاء APK والتحقق من توقيعه دون تثبيته وتشغيله. نجاح البناء لا يثبت أن المحرك يعمل داخل اللعبة؛ ذلك يحتاج تشغيلها وقراءة السجل (`RobianGameTurbo` و`FrameGenV2`).
