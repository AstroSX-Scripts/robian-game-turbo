#include "dobby_internal.h"
#include "InterceptRouting/Routing/FunctionInlineHook/FunctionInlineHookRouting.h"

void FunctionInlineHookRouting::BuildRouting() {
  SetTrampolineTarget((addr_t)replace_func);

  // generate trampoline buffer, run before GenerateRelocatedCode
  addr_t from = entry_->patched_addr;
#if defined(TARGET_ARCH_ARM)
  if (entry_->thumb_mode)
    from += 1;
#endif
  addr_t to = GetTrampolineTarget();
  GenerateTrampolineBuffer(from, to);
}

void FunctionInlineHookRouting::DispatchRouting() {
  BuildRouting();

  if (!GetTrampolineBuffer())
    return;
#if defined(TARGET_ARCH_ARM64) && defined(DOBBY_REQUIRE_SHORT_ARM64_PATCH)
  // A 12/16-byte fallback can overwrite the next eight-byte Vulkan dispatch
  // entry. Reject it before relocation or any write to the target function.
  if (GetTrampolineBuffer()->GetBufferSize() != 4) {
    ERROR_LOG("ARM64 hook rejected: a four-byte entry branch is required");
    return;
  }
#endif

  // generate relocated code which size == trampoline size
  valid_ = GenerateRelocatedCode();
}
