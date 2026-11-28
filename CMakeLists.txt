cmake_minimum_required(VERSION 3.28)
project(xPatch VERSION 2.0.0 LANGUAGES CXX)

# CMake has no C++26 dialect flag for MSVC yet; /std:c++latest is the equivalent.
if(MSVC)
  set(CMAKE_CXX_STANDARD 23)
  add_compile_options(/std:c++latest)
else()
  set(CMAKE_CXX_STANDARD 26)
endif()
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(XPATCH_BUILD_TESTS "Build xPatch tests" ON)
option(XPATCH_SANITIZERS "Enable AddressSanitizer and UBSan (GCC/Clang)" OFF)
option(XPATCH_FETCH_GTEST "Download GoogleTest when not installed locally" ON)

add_library(xpatch_core INTERFACE)
target_include_directories(xpatch_core INTERFACE
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:include>)

add_library(xpatch_c STATIC src/libxpatch.cpp)
target_link_libraries(xpatch_c PUBLIC xpatch_core)
set_target_properties(xpatch_c PROPERTIES OUTPUT_NAME xpatch)

add_executable(xpatch src/main.cpp)
target_link_libraries(xpatch PRIVATE xpatch_core)

# The packed updater carries its own runtime, so link the CRT statically.
add_executable(xpatch_stub src/stub.cpp)
target_link_libraries(xpatch_stub PRIVATE xpatch_core)
if(MSVC)
  set_property(TARGET xpatch_stub PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")
endif()

if(MSVC)
  target_compile_options(xpatch PRIVATE /W4 /permissive- /EHsc)
else()
  target_compile_options(xpatch PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(XPATCH_SANITIZERS AND NOT MSVC)
  target_compile_options(xpatch PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(xpatch PRIVATE -fsanitize=address,undefined)
endif()

include(GNUInstallDirs)
install(TARGETS xpatch xpatch_stub xpatch_c RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
                      ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

if(XPATCH_BUILD_TESTS)
  enable_testing()
  find_package(GTest QUIET)
  if(NOT GTest_FOUND AND XPATCH_FETCH_GTEST)
    include(FetchContent)
    FetchContent_Declare(googletest
      URL https://github.com/google/googletest/archive/refs/tags/v1.14.0.zip)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)
    set(XPATCH_GTEST_READY TRUE)
  elseif(GTest_FOUND)
    set(XPATCH_GTEST_READY TRUE)
  endif()
  if(XPATCH_GTEST_READY)
    add_subdirectory(tests)
  else()
    message(WARNING "GoogleTest not found; configure with -DXPATCH_FETCH_GTEST=ON to build tests")
  endif()
endif()
