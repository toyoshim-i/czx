# Included by the AppleWin project in the web build, on top of the device build's override.
include("${CMAKE_CURRENT_LIST_DIR}/applewin_no_roms/override.cmake")

# The objects end up in a normal executable, so avoid the cost of position independent code.
function(czx_web_disable_pic)
  foreach(t IN ITEMS applewin_libretro appleii common2 apple2roms windows spng yaml minizip zlib2)
    set_target_properties(${t} PROPERTIES POSITION_INDEPENDENT_CODE OFF)
  endforeach()
endfunction()

cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL czx_web_disable_pic)

set_property(GLOBAL PROPERTY TARGET_SUPPORTS_SHARED_LIBS FALSE)
