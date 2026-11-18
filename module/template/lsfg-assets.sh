stage_lsfg_dll() {
  local rgt_stage_dir="$1"
  shift
  local rgt_source rgt_bytes rgt_copied rgt_temporary
  RGT_LSFG_SOURCE=""
  for rgt_source in "$@"; do
    [ -f "$rgt_source" ] && [ ! -L "$rgt_source" ] && [ -r "$rgt_source" ] || continue
    rgt_bytes=$(stat -c %s "$rgt_source" 2>/dev/null)
    case "$rgt_bytes" in ''|*[!0-9]*) continue ;; esac
    [ "$rgt_bytes" -ge 128 ] && [ "$rgt_bytes" -le 33554432 ] || continue
    if [ -f "$rgt_stage_dir/lossless.dll" ] && [ ! -L "$rgt_stage_dir/lossless.dll" ] &&
        cmp -s "$rgt_source" "$rgt_stage_dir/lossless.dll"; then
      RGT_LSFG_SOURCE="$rgt_source"
      return 0
    fi
    rgt_temporary="$rgt_stage_dir/.lossless.dll.$$"
    (umask 077; dd if="$rgt_source" of="$rgt_temporary" bs=1048576 count=33 2>/dev/null) || {
      rm -f "$rgt_temporary"
      continue
    }
    rgt_copied=$(stat -c %s "$rgt_temporary" 2>/dev/null)
    if [ "$rgt_copied" != "$rgt_bytes" ] || [ "$(head -c 2 "$rgt_temporary" 2>/dev/null)" != MZ ]; then
      rm -f "$rgt_temporary"
      continue
    fi
    if chown 0:0 "$rgt_temporary" && chmod 0600 "$rgt_temporary" &&
        mv -f "$rgt_temporary" "$rgt_stage_dir/lossless.dll"; then
      RGT_LSFG_SOURCE="$rgt_source"
      return 0
    fi
    rm -f "$rgt_temporary"
  done
  return 1
}
