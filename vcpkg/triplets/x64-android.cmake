set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE static)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_CMAKE_SYSTEM_NAME Android)
set(VCPKG_MAKE_BUILD_TRIPLET "--host=x86_64-linux-android")
set(VCPKG_CMAKE_CONFIGURE_OPTIONS -DANDROID_ABI=x86_64)
set(VCPKG_CMAKE_SYSTEM_VERSION 24)

# Cap google/highway at AVX2: NDK r29 (clang 21) ships renamed AVX10.2
# intrinsics that break highway's AVX3/AVX512 code paths. Emulators and
# x86_64 Android devices top out at AVX2 anyway, so nothing is lost.
# Cap google/highway at AVX2: NDK r29 (clang 21) ships renamed AVX10.2
# intrinsics that break highway's AVX3/AVX512 code paths. Emulators and
# x86_64 Android devices top out at AVX2 anyway, so nothing is lost.
# Value = HWY_SCALAR|HWY_SSE2|HWY_SSSE3|HWY_SSE4|HWY_AVX2 as a numeric mask
# (2^62 + 2^14 + 2^12 + 2^11 + 2^9 = 2^62 + 23040) to stay shell-safe on Windows.
set(VCPKG_C_FLAGS "-DHWY_ATTAINABLE_TARGETS_X86=4611686018427410944")
set(VCPKG_CXX_FLAGS "-DHWY_ATTAINABLE_TARGETS_X86=4611686018427410944")

include(${CMAKE_CURRENT_LIST_DIR}/android-dynamic-libs.cmake)