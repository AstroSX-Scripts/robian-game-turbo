# shellcheck disable=SC2034
SKIPUNZIP=1

DEBUG=@DEBUG@
SONAME=@SONAME@
SUPPORTED_ABIS="@SUPPORTED_ABIS@"
ZYGISK_ABIS="@ZYGISK_ABIS@"

if [ "$BOOTMODE" = true ] && [ -n "$MAGISK_VER_CODE" ] && [ -z "$KSU" ]; then
  ui_print "- Installing for Magisk built-in Zygisk"
else
  abort "! Install from the Magisk app and enable its built-in Zygisk"
fi

VERSION=$(grep_prop version "${TMPDIR}/module.prop")
ui_print "- Installing Root Game Turbo $VERSION"

# check architecture
support=false
for abi in $SUPPORTED_ABIS
do
  if [ "$ARCH" == "$abi" ]; then
    support=true
  fi
done
if [ "$support" == "false" ]; then
  abort "! Unsupported platform: $ARCH"
else
  ui_print "- Device platform: $ARCH"
fi

ui_print "- Extracting verify.sh"
unzip -o "$ZIPFILE" 'verify.sh' -d "$TMPDIR" >&2
if [ ! -f "$TMPDIR/verify.sh" ]; then
  ui_print "*********************************************************"
  ui_print "! Unable to extract verify.sh!"
  ui_print "! This zip may be corrupted, please try downloading again"
  abort    "*********************************************************"
fi
. "$TMPDIR/verify.sh"
extract "$ZIPFILE" 'customize.sh'  "$TMPDIR/.vunzip"
extract "$ZIPFILE" 'verify.sh'     "$TMPDIR/.vunzip"
extract "$ZIPFILE" 'sepolicy.rule' "$TMPDIR"

ui_print "- Extracting module files"
extract "$ZIPFILE" 'module.prop'     "$MODPATH"
extract "$ZIPFILE" 'post-fs-data.sh' "$MODPATH"
extract "$ZIPFILE" 'service.sh'      "$MODPATH"
extract "$ZIPFILE" 'settings.prop'   "$MODPATH"
extract "$ZIPFILE" 'lsfg-assets.sh' "$MODPATH"
mv "$TMPDIR/sepolicy.rule" "$MODPATH"

. "$MODPATH/lsfg-assets.sh"
if stage_lsfg_dll "$MODPATH" /data/media/0/lossless.dll /sdcard/lossless.dll \
    /storage/emulated/0/lossless.dll "/data/adb/modules/$SONAME/lossless.dll"; then
  ui_print "- Staged your LSFG DLL from $RGT_LSFG_SOURCE"
else
  ui_print "- LSFG DLL not found; place your lossless.dll in shared storage before reboot"
fi

ui_print "- Installing Zygisk libraries for configured applications"
mkdir -p "$MODPATH/zygisk"
for ABI in $ZYGISK_ABIS; do
  extract "$ZIPFILE" "zygisk/$ABI.so" "$MODPATH"
done
set_perm_recursive "$MODPATH/zygisk" 0 0 0755 0644
ui_print "- Enable built-in Zygisk in Magisk, reboot, then reopen configured applications"
