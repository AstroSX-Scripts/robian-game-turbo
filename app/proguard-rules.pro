-keep class com.yassernull.robiangameturbo.services.** { *; }
-keep class com.yassernull.robiangameturbo.core.managers.ShizukuFileProxy { *; }
-keep class rikka.shizuku.** { *; }
-keep interface rikka.shizuku.** { *; }
-keep class moe.shizuku.** { *; }
-dontwarn rikka.shizuku.**
# Reads and writes certificates by reflection.
-keep class com.android.apksig.** { *; }
-dontwarn com.android.apksig.**
# The menu in a patched game loads it by name (MenuService in tools/apk_patch).
-keep class com.yassernull.robiangameturbo.core.embed.EmbeddedMenu { *; }
