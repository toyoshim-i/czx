# WebAssembly executables. One is produced per libretro core because every libretro core
# exports the same retro_* symbols and they cannot be linked together.

add_library(czx_platform STATIC
    src/platform/gles2_presenter.cpp
    src/platform/web/web_platform.cpp
)
target_link_libraries(czx_platform PUBLIC czx_runtime)
target_compile_definitions(czx_platform PUBLIC CZX_BACKEND_WEB=1)

# czx_add_web_executable(<name> [CORE_ID <id> CORE_LIB <archive>] [PRELOAD <src@dst>...])
function(czx_add_web_executable name)
    cmake_parse_arguments(ARG "" "CORE_ID;CORE_LIB" "PRELOAD" ${ARGN})
    add_executable(${name} src/main.cpp src/platform/web/linked_core.cpp)
    if(ARG_CORE_ID)
        target_compile_definitions(${name} PRIVATE CZX_LINKED_CORE_ID="${ARG_CORE_ID}")
        set_property(TARGET ${name} APPEND PROPERTY LINK_DEPENDS "${ARG_CORE_LIB}")
    endif()
    target_link_libraries(${name} PRIVATE czx_platform czx_runtime ${ARG_CORE_LIB} idbfs.js)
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
        -sEXPORTED_RUNTIME_METHODS=FS,IDBFS,ccall,HEAPU8,addRunDependency,removeRunDependency
    )
    foreach(p IN LISTS ARG_PRELOAD)
        target_link_options(${name} PRIVATE "SHELL:--preload-file ${p}")
    endforeach()
endfunction()

czx_add_web_executable(czx-base)

set(CZX_WEB_BLUEMSX_LIB "" CACHE FILEPATH "blueMSX libretro static archive built with Emscripten")
set(CZX_WEB_BLUEMSX_DATA "" CACHE PATH "Staged open-source blueMSX data (scripts/stage-bluemsx-data.sh)")
if(CZX_WEB_BLUEMSX_LIB)
    # Mounted where the device package installs it, so libretro_core.cpp seeds it unchanged.
    czx_add_web_executable(czx-bluemsx
        CORE_ID bluemsx
        CORE_LIB "${CZX_WEB_BLUEMSX_LIB}"
        PRELOAD "${CZX_WEB_BLUEMSX_DATA}@/usr/share/APPLaunch/share/czx/bluemsx"
    )
endif()
