add_executable(xpatch_tests
  TestFormat.cpp
  TestExecutableFormat.cpp
  TestCodeFolding.cpp
  TestLiteralCodec.cpp
  TestPatch.cpp
  TestCApi.cpp
  TestSharedLibrary.cpp)

target_link_libraries(xpatch_tests PRIVATE xpatch_core xpatch_c GTest::gtest_main)
target_compile_definitions(xpatch_tests PRIVATE XPATCH_SHARED_PATH="$<TARGET_FILE:xpatch_shared>")
add_dependencies(xpatch_tests xpatch_shared)

if(MSVC)
  target_compile_options(xpatch_tests PRIVATE /W4 /permissive- /EHsc)
else()
  target_compile_options(xpatch_tests PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(XPATCH_SANITIZERS AND NOT MSVC)
  target_compile_options(xpatch_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(xpatch_tests PRIVATE -fsanitize=address,undefined)
endif()

include(GoogleTest)
gtest_discover_tests(xpatch_tests)
