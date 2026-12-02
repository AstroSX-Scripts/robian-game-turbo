#include "NearMemoryAllocator.h"

#include "dobby_internal.h"

#include "PlatformUtil/ProcessRuntimeUtility.h"

using namespace zz;

#define KB (1024uLL)
#define MB (1024uLL * KB)
#define GB (1024uLL * MB)

#if defined(WIN32)
static const void *memmem(const void *haystack, size_t haystacklen, const void *needle, size_t needlelen) {
  if (!haystack || !needle) {
    return haystack;
  } else {
    const char *h = (const char *)haystack;
    const char *n = (const char *)needle;
    size_t l = needlelen;
    const char *r = h;
    while (l && (l <= haystacklen)) {
      if (*n++ != *h++) {
        r = h;
        n = (const char *)needle;
        l = needlelen;
      } else {
        --l;
      }
      --haystacklen;
    }
    return l ? nullptr : r;
  }
}
#endif

#define min(a, b) (((a) < (b)) ? (a) : (b))
#define max(a, b) (((a) > (b)) ? (a) : (b))

NearMemoryAllocator *NearMemoryAllocator::shared_allocator = nullptr;
NearMemoryAllocator *NearMemoryAllocator::SharedAllocator() {
  if (NearMemoryAllocator::shared_allocator == nullptr) {
    NearMemoryAllocator::shared_allocator = new NearMemoryAllocator();
  }
  return NearMemoryAllocator::shared_allocator;
}

MemBlock *NearMemoryAllocator::allocateNearBlockFromDefaultAllocator(uint32_t size, addr_t pos, size_t search_range,
                                                                     bool executable) {
  addr_t min_valid_addr, max_valid_addr;
  min_valid_addr = pos - search_range;
  max_valid_addr = pos + search_range;

  auto allocateFromDefaultArena = [&](MemoryArena *arena, uint32_t size) -> addr_t {
    addr_t unused_mem_start = arena->cursor_addr;
    addr_t unused_mem_end = arena->addr + arena->size;

    // check if unused region total out of search range
    if (unused_mem_end < min_valid_addr || unused_mem_start > max_valid_addr)
      return 0;

    unused_mem_start = max(unused_mem_start, min_valid_addr);
    unused_mem_end = min(unused_mem_end, max_valid_addr);
    
    // check if invalid
    if(unused_mem_start >= unused_mem_end)
      return 0;
    

    // check if has sufficient memory
    if (unused_mem_end - unused_mem_start < size)
      return 0;
    
    DLOG(0, "[near memory allocator] unused memory from default allocator %p(%p), within pos: %p, serach_range: %p", unused_mem_start, size, pos, search_range);
    return unused_mem_start;
  };

  MemoryArena *arena = nullptr;
  addr_t unused_mem = 0;
  if (executable) {
    for (auto iter = default_allocator->code_arenas.begin(); iter != default_allocator->code_arenas.end(); iter++) {
      arena = *iter;
      unused_mem = allocateFromDefaultArena(arena, size);
      if (!unused_mem)
        continue;

      break;
    }
  } else {
    for (auto iter = default_allocator->data_arenas.begin(); iter != default_allocator->data_arenas.end(); iter++) {
      arena = *iter;
      unused_mem = allocateFromDefaultArena(arena, size);
      if (unused_mem)
        continue;
    }
  }
  
  if (!unused_mem)
    return nullptr;
  
  // skip placeholder block
  // FIXME: allocate the placeholder but mark it as freed
  auto placeholder_block_size = unused_mem - arena->cursor_addr;
  arena->allocMemBlock(placeholder_block_size);
  

  auto block = arena->allocMemBlock(size);
  return block;
}

MemBlock *NearMemoryAllocator::allocateNearBlockFromUnusedRegion(uint32_t size, addr_t pos, size_t search_range,
                                                                 bool executable) {
  const addr_t min_valid_addr = pos > search_range ? pos - search_range : 0;
  const addr_t max_valid_addr = search_range > UINTPTR_MAX - pos ? UINTPTR_MAX : pos + search_range;
  const size_t pageSize = size_t(OSMemory::PageSize());
  if (!pageSize || !size) return nullptr;

  auto regions = ProcessRuntimeUtility::GetProcessMemoryLayout();
  for (size_t i = 0; i + 1 < regions.size(); i++) {
    const addr_t gapStart = regions[i].start + regions[i].size;
    const addr_t gapEnd = regions[i + 1].start;
    if (gapEnd <= gapStart || gapEnd < min_valid_addr || gapStart > max_valid_addr) continue;

    // Round reservation out to pages but keep it entirely within the verified
    // gap. In particular, an end exactly on a page boundary needs no extra page.
    addr_t candidate = max(gapStart, min_valid_addr);
    if (candidate > UINTPTR_MAX - 3) continue;
    candidate = ALIGN_CEIL(candidate, 4);
    const addr_t candidateEnd = candidate + size;
    if (candidate < gapStart || candidateEnd < candidate || candidateEnd > gapEnd ||
        candidateEnd > max_valid_addr || candidate > max_valid_addr)
      continue;
    const addr_t arenaStart = ALIGN_FLOOR(candidate, pageSize);
    if (candidateEnd > UINTPTR_MAX - (pageSize - 1)) continue;
    const addr_t arenaEnd = ALIGN_CEIL(candidateEnd, pageSize);
    if (arenaStart < gapStart || arenaEnd > gapEnd || arenaEnd <= arenaStart) continue;
    const size_t arenaSize = size_t(arenaEnd - arenaStart);

    // A /proc/self/maps snapshot can become stale before mmap. The address is
    // only a hint; never let trampoline allocation replace a neighboring map.
    void *mapped = OSMemory::Allocate(arenaSize, kNoAccess, reinterpret_cast<void *>(arenaStart));
    if (!mapped) {
      DLOG(0, "[near memory allocator] safe reservation failed hint=%p size=%zu",
           reinterpret_cast<void *>(arenaStart), arenaSize);
      continue;
    }
    if (reinterpret_cast<addr_t>(mapped) != arenaStart ||
        !OSMemory::SetPermission(mapped, arenaSize, executable ? kReadExecute : kReadWrite)) {
      ERROR_LOG("[near memory allocator] reservation validation failed hint=%p actual=%p size=%zu executable=%d",
                reinterpret_cast<void *>(arenaStart), mapped, arenaSize, int(executable));
      OSMemory::Free(mapped, arenaSize);
      continue;
    }

    MemoryArena *arena = executable
        ? static_cast<MemoryArena *>(new CodeMemoryArena(arenaStart, arenaSize))
        : static_cast<MemoryArena *>(new DataMemoryArena(arenaStart, arenaSize));
    if (executable) default_allocator->code_arenas.push_back(static_cast<CodeMemoryArena *>(arena));
    else default_allocator->data_arenas.push_back(static_cast<DataMemoryArena *>(arena));
    const size_t placeholderSize = size_t(candidate - arena->cursor_addr);
    if (placeholderSize) arena->allocMemBlock(placeholderSize);
    auto block = arena->allocMemBlock(size);
    if (!block) {
      ERROR_LOG("[near memory allocator] reserved arena could not satisfy candidate=%p size=%u",
                reinterpret_cast<void *>(candidate), size);
      continue;
    }
    INFO_LOG("[near memory allocator] reserved %s page hint=%p actual=%p bytes=%zu block=%p blockSize=%u",
             executable ? "RX" : "RW", reinterpret_cast<void *>(arenaStart), mapped, arenaSize,
             reinterpret_cast<void *>(block->addr), size);
    return block;
  }
  return nullptr;
}

MemBlock *NearMemoryAllocator::allocateNearBlock(uint32_t size, addr_t pos, size_t search_range, bool executable) {
  MemBlock *result = nullptr;
  result = allocateNearBlockFromDefaultAllocator(size, pos, search_range, executable);
  if (!result) {
    result = allocateNearBlockFromUnusedRegion(size, pos, search_range, executable);
  }

  if (!result) {
    ERROR_LOG("[near memory allocator] allocate near block failed (%p, %p, %p)", size, pos, search_range);
  }
  return result;
}

uint8_t *NearMemoryAllocator::allocateNearExecMemory(uint32_t size, addr_t pos, size_t search_range) {
  auto block = allocateNearBlock(size, pos, search_range, true);
  if (!block)
    return nullptr;

  DLOG(0, "[near memory allocator] allocate exec memory at: %p, size: %p", block->addr, block->size);
  return (uint8_t *)block->addr;
}

uint8_t *NearMemoryAllocator::allocateNearExecMemory(uint8_t *buffer, uint32_t buffer_size, addr_t pos,
                                                     size_t search_range) {
  auto mem = allocateNearExecMemory(buffer_size, pos, search_range);
  if (!mem) return nullptr;
  auto ret = DobbyCodePatch(mem, buffer, buffer_size);
  if (ret != kMemoryOperationSuccess) {
    ERROR_LOG("[near memory allocator] executable trampoline write failed address=%p size=%u", mem, buffer_size);
    return nullptr;
  }
  return mem;
}

uint8_t *NearMemoryAllocator::allocateNearDataMemory(uint32_t size, addr_t pos, size_t search_range) {
  auto block = allocateNearBlock(size, pos, search_range, false);
  if (!block)
    return nullptr;

  DLOG(0, "[near memory allocator] allocate data memory at: %p, size: %p", block->addr, block->size);
  return (uint8_t *)block->addr;
}

uint8_t *NearMemoryAllocator::allocateNearDataMemory(uint8_t *buffer, uint32_t buffer_size, addr_t pos,
                                                     size_t search_range) {
  auto mem = allocateNearDataMemory(buffer_size, pos, search_range);
  if (!mem) return nullptr;
  memcpy(mem, buffer, buffer_size);
  return mem;
}
