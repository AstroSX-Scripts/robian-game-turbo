
#include "dobby_internal.h"
#include "core/arch/Cpu.h"

#include <unistd.h>
#include <sys/mman.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if !defined(__APPLE__)
PUBLIC MemoryOperationError DobbyCodePatch(void *address, uint8_t *buffer, uint32_t buffer_size) {
#if defined(__ANDROID__) || defined(__linux__)
  if (!address || !buffer) return kMemoryOperationError;
  if (!buffer_size) return kMemoryOperationSuccess;
  const long page_size = sysconf(_SC_PAGESIZE);
  const uintptr_t patch_start = reinterpret_cast<uintptr_t>(address);
  if (page_size <= 0 || patch_start > UINTPTR_MAX - buffer_size) {
    ERROR_LOG("DobbyCodePatch invalid range address=%p size=%u pageSize=%ld", address, buffer_size, page_size);
    return kMemoryOperationError;
  }
  const uintptr_t patch_end = patch_start + buffer_size;
  const uintptr_t first_page = ALIGN_FLOOR(patch_start, page_size);
  const uintptr_t last_page = ALIGN_FLOOR(patch_end - 1, page_size);
  if (last_page < first_page || last_page - first_page > SIZE_MAX - size_t(page_size)) {
    ERROR_LOG("DobbyCodePatch page span overflow address=%p size=%u", address, buffer_size);
    return kMemoryOperationError;
  }
  const size_t protected_size = size_t(last_page - first_page) + size_t(page_size);
  uint8_t *before = static_cast<uint8_t *>(malloc(protected_size));
  if (!before) {
    ERROR_LOG("DobbyCodePatch snapshot allocation failed address=%p bytes=%zu", address, protected_size);
    return kMemoryOperationError;
  }
  memcpy(before, reinterpret_cast<void *>(first_page), protected_size);
  if (mprotect(reinterpret_cast<void *>(first_page), protected_size,
               PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
    ERROR_LOG("DobbyCodePatch mprotect(RWX) failed address=%p bytes=%zu: %s",
              reinterpret_cast<void *>(first_page), protected_size, strerror(errno));
    free(before);
    return kMemoryOperationError;
  }

  memcpy(address, buffer, buffer_size);
  ClearCache(address, reinterpret_cast<void *>(patch_end));
  const bool patch_matches = memcmp(address, buffer, buffer_size) == 0;
  uint64_t before_hash = 14695981039346656037ULL;
  uint64_t after_hash = 14695981039346656037ULL;
  size_t changed_outside_patch = 0;
  const size_t patch_offset = size_t(patch_start - first_page);
  for (size_t i = 0; i < protected_size; ++i) {
    const uint8_t after = reinterpret_cast<const uint8_t *>(first_page)[i];
    before_hash = (before_hash ^ before[i]) * 1099511628211ULL;
    after_hash = (after_hash ^ after) * 1099511628211ULL;
    if (i >= patch_offset && i < patch_offset + buffer_size) continue;
    if (before[i] != after) ++changed_outside_patch;
  }
  const int restore_result = mprotect(reinterpret_cast<void *>(first_page), protected_size,
                                      PROT_READ | PROT_EXEC);
  if (restore_result != 0) {
    ERROR_LOG("DobbyCodePatch mprotect(RX) failed address=%p bytes=%zu: %s",
              reinterpret_cast<void *>(first_page), protected_size, strerror(errno));
  }
  INFO_LOG("DobbyCodePatch address=%p size=%u pages=%p-%p patchVerified=%d untouchedChangedBytes=%zu pageHashBefore=%016llx pageHashAfter=%016llx",
           address, buffer_size, reinterpret_cast<void *>(first_page),
           reinterpret_cast<void *>(last_page + size_t(page_size)), int(patch_matches), changed_outside_patch,
           static_cast<unsigned long long>(before_hash), static_cast<unsigned long long>(after_hash));
  free(before);
  if (!patch_matches || changed_outside_patch || restore_result != 0) return kMemoryOperationError;
#endif
  return kMemoryOperationSuccess;
}

#endif
