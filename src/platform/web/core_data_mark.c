// Linked immediately before and after the libretro core archive, so that the core's
// writable data lies between these symbols (see reload_core() in linked_core.cpp).
#if defined(CZX_CORE_DATA_BEGIN)
_Alignas(16) char czx_core_data_begin[16] = {1};
_Alignas(16) char czx_core_bss_begin[16];
#else
_Alignas(16) char czx_core_data_end[16] = {1};
_Alignas(16) char czx_core_bss_end[16];
#endif
