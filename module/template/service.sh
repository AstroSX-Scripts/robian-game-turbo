DEBUG=@DEBUG@

MODDIR=${0%/*}
. "$MODDIR/lsfg-assets.sh"

while [ "$(getprop sys.boot_completed)" != "1" ]; do
  sleep 1
done

while [ -d "$MODDIR" ]; do
  [ -f "$MODDIR/disable" ] && exit 0
  [ -f "$MODDIR/remove" ] && exit 0
  rgt_settings_ready=false
  if [ -e /sdcard/settings.prop ] || [ -e /data/media/0/settings.prop ]; then
    rgt_settings_ready=true
  elif [ -d /sdcard ]; then
    (set -C; cat "$MODDIR/settings.prop" > /sdcard/settings.prop) 2>/dev/null && rgt_settings_ready=true
  fi
  if [ "$rgt_settings_ready" = true ]; then
    stage_lsfg_dll "$MODDIR" /data/media/0/lossless.dll /sdcard/lossless.dll /storage/emulated/0/lossless.dll
    exit 0
  fi
  sleep 5
done
