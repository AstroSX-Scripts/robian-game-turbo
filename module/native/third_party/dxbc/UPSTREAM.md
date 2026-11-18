# DXBC source provenance

Original: https://github.com/PancakeTAS/dxbc (deleted), based on DXVK 2.6.2.
Preserved at https://github.com/ducvd89/bloodframe, revision 50d1e312f8af62f787b138ca8ff398b07d6245a1.
Bloodframe records the original DXBC revision as 78ab59a.
License: zlib/libpng, see LICENSE.md. Original authors are retained there.

Local change: compile for SPIR-V 1.3 at code generation time, and declare
SPV_KHR_vulkan_memory_model. The Vulkan memory model feature is required on the
actual device. Module version words are not rewritten after compilation.
