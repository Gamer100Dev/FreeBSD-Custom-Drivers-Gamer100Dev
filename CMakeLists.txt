cmake_minimum_required(VERSION 3.16)
project(freebsd_native_modules NONE)
if(NOT CMAKE_SYSTEM_NAME STREQUAL "FreeBSD")
  message(FATAL_ERROR "Build the kernel modules on FreeBSD with matching kernel sources.")
endif()
set(FREEBSD_SRCROOT "/usr/src" CACHE PATH "FreeBSD source tree matching the target kernel")
set(outputs)
foreach(module if_rtw88_native if_mt7902_native ng_ubt ng_ubt_mt7902 ps3joy)
  list(APPEND outputs "${CMAKE_BINARY_DIR}/${module}.ko")
endforeach()
file(GLOB inputs CONFIGURE_DEPENDS
  "drivers/common/*.h" "drivers/rtw88/native/*.[ch]" "drivers/mt7902/*.[ch]"
  "drivers/ps3joy/ps3controller.c" "drivers/ps3joy/ps3_report.h" "drivers/ps3joy/Makefile"
  "sys/modules/rtw88_native/Makefile" "sys/modules/mt7902_native/Makefile"
  "sys/modules/ng_ubt_mt7902/Makefile" "patches/ng_ubt/*.patch")
add_custom_command(OUTPUT ${outputs}
  COMMAND "${CMAKE_COMMAND}" -E env "SRCROOT=${FREEBSD_SRCROOT}" "OUTDIR=${CMAKE_BINARY_DIR}"
          sh "${CMAKE_SOURCE_DIR}/tools/build-native-module.sh"
  DEPENDS ${inputs} "${CMAKE_SOURCE_DIR}/tools/build-native-module.sh"
  VERBATIM)
add_custom_target(rtw88_native ALL DEPENDS ${outputs})
install(FILES ${outputs} DESTINATION lib)
