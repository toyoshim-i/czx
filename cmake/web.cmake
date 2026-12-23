# WebAssembly executables. One is produced per libretro core because every libretro core
# exports the same retro_* symbols and they cannot be linked together.

add_library(czx_platform STATIC
    src/platform/gles2_presenter.cpp
    src/platform/web/web_platform.cpp
)
target_link_libraries(czx_platform PUBLIC czx_runtime)
target_compile_definitions(czx_platform PUBLIC CZX_BACKEND_WEB=1)

# Bracket the libretro core on the link line; see src/platform/web/core_data_mark.c.
add_library(czx_core_data_begin STATIC src/platform/web/core_data_mark.c)
target_compile_definitions(czx_core_data_begin PRIVATE CZX_CORE_DATA_BEGIN=1)
add_library(czx_core_data_end STATIC src/platform/web/core_data_mark.c)

# czx_add_web_executable(<name> [CORE_ID <id> CORE_LIB <archive>] [PRELOAD <src@dst>...] [LINK_OPTIONS <option>...])
function(czx_add_web_executable name)
    cmake_parse_arguments(ARG "" "CORE_ID;CORE_LIB" "PRELOAD;LINK_OPTIONS" ${ARGN})
    add_executable(${name} src/main.cpp src/platform/web/linked_core.cpp)
    if(ARG_CORE_ID)
        target_compile_definitions(${name} PRIVATE CZX_LINKED_CORE_ID="${ARG_CORE_ID}")
        set_property(TARGET ${name} APPEND PROPERTY LINK_DEPENDS "${ARG_CORE_LIB}")
    endif()
    target_link_libraries(${name} PRIVATE czx_platform czx_runtime)
    if(ARG_CORE_ID)
        # --whole-archive pulls everything in at this point, keeping the core between the
        # markers. Archive paths, not targets, so that CMake cannot reorder them.
        add_dependencies(${name} czx_core_data_begin czx_core_data_end)
        target_link_libraries(${name} PRIVATE
            -Wl,--whole-archive
            $<TARGET_FILE:czx_core_data_begin>
            "${ARG_CORE_LIB}"
            $<TARGET_FILE:czx_core_data_end>
            -Wl,--no-whole-archive
        )
    endif()
    target_link_libraries(${name} PRIVATE idbfs.js)
    target_link_options(${name} PRIVATE
        -sMODULARIZE=1
        -sEXPORT_NAME=createCzx
        -sENVIRONMENT=web,worker
        -sPROXY_TO_PTHREAD=1
        -sPTHREAD_POOL_SIZE=6
        -sEXIT_RUNTIME=1
        -sINITIAL_MEMORY=134217728
        -sSTACK_SIZE=2097152
        -sDEFAULT_PTHREAD_STACK_SIZE=2097152
        -sFORCE_FILESYSTEM=1
        -sEXPORTED_FUNCTIONS=_main,_malloc,_free
        -sEXPORTED_RUNTIME_METHODS=FS,IDBFS,ccall,HEAPU8,wasmMemory,addRunDependency,removeRunDependency
    )
    target_link_options(${name} PRIVATE ${ARG_LINK_OPTIONS})
    foreach(p IN LISTS ARG_PRELOAD)
        target_link_options(${name} PRIVATE "SHELL:--preload-file ${p}")
    endforeach()
endfunction()

czx_add_web_executable(czx-base)

set(CZX_WEB_CORE_DIR "" CACHE PATH "Directory holding <id>/lib<id>.a libretro archives and bluemsx-data (scripts/build-web.sh)")
if(CZX_WEB_CORE_DIR)
    # Data is mounted where the device package installs it, so libretro_core.cpp seeds it unchanged.
    czx_add_web_executable(czx-bluemsx
        CORE_ID bluemsx
        CORE_LIB "${CZX_WEB_CORE_DIR}/bluemsx/libbluemsx.a"
        PRELOAD "${CZX_WEB_CORE_DIR}/bluemsx-data@/usr/share/APPLaunch/share/czx/bluemsx"
    )
    czx_add_web_executable(czx-quasi88
        CORE_ID quasi88
        CORE_LIB "${CZX_WEB_CORE_DIR}/quasi88/libquasi88.a"
    )
    czx_add_web_executable(czx-emuz700
        CORE_ID emuz700
        CORE_LIB "${CZX_WEB_CORE_DIR}/emuz700/libemuz700.a"
    )
    foreach(id IN ITEMS efm7 efm77av efm77av40 vice_x64 vice_x64sc np2kai applewin dosbox_pure)
        czx_add_web_executable(czx-${id} CORE_ID ${id} CORE_LIB "${CZX_WEB_CORE_DIR}/${id}/lib${id}.a")
    endforeach()
    # Keeps a whole SCSI disk image in memory, so the fixed 128 MB may not be enough.
    czx_add_web_executable(czx-msx68k
        CORE_ID msx68k
        CORE_LIB "${CZX_WEB_CORE_DIR}/msx68k/libmsx68k.a"
        LINK_OPTIONS -sALLOW_MEMORY_GROWTH=1 -sMAXIMUM_MEMORY=1GB -Wno-pthreads-mem-growth
    )
endif()
