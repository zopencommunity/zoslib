set(gtest_sources gtest_main.cc gtest/gtest-all.cc)
file(GLOB zoslib_test_sources "${CMAKE_CURRENT_SOURCE_DIR}/test-*.cc")

add_executable(cctest ${gtest_sources} ${zoslib_test_sources})
add_executable(cctest_a ${gtest_sources} ${zoslib_test_sources})
add_dependencies(cctest zoslib)
add_dependencies(cctest_a zoslib_a)

target_include_directories(cctest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(cctest PRIVATE ${zoslib_defines})
target_compile_options(cctest PRIVATE ${zoslib_cflags})

target_include_directories(cctest_a PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(cctest_a PRIVATE ${zoslib_defines})
target_compile_options(cctest_a PRIVATE ${zoslib_cflags})

target_link_libraries(cctest_a zoslib_a)
target_link_libraries(cctest ${PROJECT_BINARY_DIR}/lib/libzoslib.x)

# Helper binary for the subprocess stdin-probe integration tests: it
# links zoslib so its process initialization (the untagged-stdin
# probe) runs before main(), with stdin redirected by the test.
add_executable(stdin_probe_helper stdin-probe-helper.cc)
target_include_directories(stdin_probe_helper PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/include)
# Compile like a real zopen consumer: ASCII mode AND bimodal, so the
# zoslib constructor's thread-mode switch establishes ThliCcsid=819
# before the stdin probe arms conversion (without bimodal, the
# SETCVTON program-ccsid defaults to ThliCcsid=1047 and the armed
# conversion becomes a no-op).
target_compile_options(stdin_probe_helper PRIVATE ${zoslib_cflags})
target_compile_definitions(stdin_probe_helper PRIVATE _AE_BIMODAL=1 _ALL_SOURCE)
# When the library does not self-initialize (ENABLE_STATIC_INIT off),
# the helper must instantiate the zoslib initializer itself so the
# startup probe runs; otherwise nothing exercises it.
if(NOT ENABLE_STATIC_INIT)
  target_compile_definitions(stdin_probe_helper PRIVATE ZOSLIB_HELPER_SELF_INIT)
endif()
target_link_libraries(stdin_probe_helper ${PROJECT_BINARY_DIR}/lib/libzoslib.x)
# The sidedeck does not establish the dependency: make the library a
# build-order dependency so parallel/clean builds link correctly.
add_dependencies(stdin_probe_helper zoslib)

# Delivery driver: plain LE open (no zoslib linkage), so the helper
# receives a clean untagged stdin.
add_executable(stdin_probe_driver stdin-probe-driver.c)
target_compile_options(stdin_probe_driver PRIVATE ${zoslib_cflags})

# Both test runners compile the subprocess tests: give each the
# executables' absolute paths and the build library directory (the
# exec'd helper dynamically loads libzoslib.so, so the test prepends
# the build lib directory to LIBPATH, covering the static cctest_a
# runner invoked without a configured LIBPATH).
foreach(runner cctest cctest_a)
  target_compile_definitions(${runner} PRIVATE
      TEST_HELPER_PATH="${CMAKE_CURRENT_BINARY_DIR}/stdin_probe_helper"
      TEST_DRIVER_PATH="${CMAKE_CURRENT_BINARY_DIR}/stdin_probe_driver"
      TEST_LIB_DIR="${PROJECT_BINARY_DIR}/lib")
  add_dependencies(${runner} stdin_probe_helper stdin_probe_driver)
endforeach()

# Regression checks for the LE-compatible ACL activation gate in
# include/sys/acl.h.  The normal cctest build always has _ALL_SOURCE,
# which implies _OPEN_SYS, so it cannot exercise the inactive branches.
include(CheckCSourceCompiles)

set(_acl_guard_saved_includes "${CMAKE_REQUIRED_INCLUDES}")
set(_acl_guard_saved_flags "${CMAKE_REQUIRED_FLAGS}")
set(CMAKE_REQUIRED_INCLUDES "${PROJECT_SOURCE_DIR}/include")
set(CMAKE_REQUIRED_FLAGS
    "${CMAKE_REQUIRED_FLAGS} -mzos-target=zosv2r5 -m64 -fzos-le-char-mode=ascii")

# No _OPEN_SYS: the header must not create it, expose zoslib ACL
# declarations, or install zoslib replacement macros.
unset(ACL_GUARD_NO_OPEN_SYS CACHE)
check_c_source_compiles([=[
#include <features.h>
#undef __EDC_TARGET
#define __EDC_TARGET 0x42050000
#undef _OPEN_SYS
#undef _ALL_SOURCE
#include <sys/acl.h>
#ifdef _OPEN_SYS
#error "zoslib ACL header introduced _OPEN_SYS"
#endif
#ifdef __zos_acl_get_file_replaced
#error "zoslib ACL override unexpectedly active"
#endif
#ifdef ACL_USER_OBJ
#error "zoslib ACL macros unexpectedly visible"
#endif
int main(void) { return 0; }
]=] ACL_GUARD_NO_OPEN_SYS)
if(NOT ACL_GUARD_NO_OPEN_SYS)
  message(FATAL_ERROR "ACL guard: no-_OPEN_SYS configuration failed")
endif()

# _OPEN_SYS with a target below V1R3: LE does not expose ACL, and the
# zoslib override must stay inactive.
unset(ACL_GUARD_OLD_TARGET CACHE)
check_c_source_compiles([=[
/* Keep LE from emitting unusable V1R3 declarations below the gate. */
#include <features.h>
#undef __new4103
#define __new4103(ret, func, parms)
#undef __EDC_TARGET
#define __EDC_TARGET 0x41020000
#undef _OPEN_SYS
#define _OPEN_SYS 1
#include <sys/acl.h>
#ifdef __zos_acl_get_file_replaced
#error "zoslib ACL override active below __EDC_LE4103"
#endif
#ifdef ACL_USER_OBJ
#error "zoslib ACL macros visible below __EDC_LE4103"
#endif
int main(void) { return 0; }
]=] ACL_GUARD_OLD_TARGET)
if(NOT ACL_GUARD_OLD_TARGET)
  message(FATAL_ERROR "ACL guard: below-V1R3 configuration failed")
endif()

# _OPEN_SYS at V1R3 without override: preserve the system declarations
# but do not install zoslib replacements.
unset(ACL_GUARD_SYSTEM_DECLS CACHE)
check_c_source_compiles([=[
#include <features.h>
#undef __EDC_TARGET
#define __EDC_TARGET 0x41030000
#undef _OPEN_SYS
#define _OPEN_SYS 1
#include <sys/acl.h>
#ifdef __zos_acl_get_file_replaced
#error "zoslib ACL override active without ZOSLIB_OVERRIDE_CLIB"
#endif
#ifdef acl_entry_t
#error "zoslib ACL entry remap active without override"
#endif
int main(void) { acl_t acl = 0; return acl != 0; }
]=] ACL_GUARD_SYSTEM_DECLS)
if(NOT ACL_GUARD_SYSTEM_DECLS)
  message(FATAL_ERROR "ACL guard: system-declaration configuration failed")
endif()

# _OPEN_SYS at V1R3 with override: the zoslib POSIX API must be visible.
unset(ACL_GUARD_OVERRIDE_ACTIVE CACHE)
check_c_source_compiles([=[
#include <features.h>
#undef __EDC_TARGET
#define __EDC_TARGET 0x41030000
#undef _OPEN_SYS
#define _OPEN_SYS 1
#undef ZOSLIB_OVERRIDE_CLIB
#define ZOSLIB_OVERRIDE_CLIB 1
#include <sys/acl.h>
#ifndef ACL_TYPE_ACCESS
#error "zoslib ACL override not active with ZOSLIB_OVERRIDE_CLIB"
#endif
#ifndef acl_entry_t
#error "zoslib ACL entry type not remapped"
#endif
int main(void) { acl_t acl = 0; return acl != 0; }
]=] ACL_GUARD_OVERRIDE_ACTIVE)
if(NOT ACL_GUARD_OVERRIDE_ACTIVE)
  message(FATAL_ERROR "ACL guard: override-active configuration failed")
endif()

set(CMAKE_REQUIRED_INCLUDES "${_acl_guard_saved_includes}")
set(CMAKE_REQUIRED_FLAGS "${_acl_guard_saved_flags}")
