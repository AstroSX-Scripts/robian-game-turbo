DEBUG=@DEBUG@

MODDIR=${0%/*}

while [ "$(getprop sys.boot_completed)" != "1" ]; do
  sleep 1
done

while [ -d "$MODDIR" ]; do
  [ -f "$MODDIR/disable" ] && exit 0
  [ -f "$MODDIR/remove" ] && exit 0
  settings_ready=false
  if [ -e /sdcard/settings.prop ] || [ -e /data/media/0/settings.prop ]; then
    settings_ready=true
  elif [ -d /sdcard ]; then
    (set -C; cat "$MODDIR/settings.prop" > /sdcard/settings.prop) 2>/dev/null && settings_ready=true
  fi
  if [ "$settings_ready" = true ]; then
    exit 0
  fi
  sleep 5
done
