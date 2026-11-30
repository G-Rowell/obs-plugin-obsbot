# Unit tests for the platform independent core. No OBS installation needed:
#   cmake -S tests -B build_tests && cmake --build build_tests && ctest --test-dir build_tests
cmake_minimum_required(VERSION 3.16)
project(obsbot-control-tests CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Threads REQUIRED)

add_executable(
  obsbot-tests
  test-main.cpp
  ../src/core/uvc.cpp
  ../src/core/uvc-descriptors.cpp
  ../src/core/obsbot-protocol.cpp
  ../src/core/device-id.cpp
  ../src/core/camera-controller.cpp
  ../src/core/simulated-device.cpp
  stub-platform.cpp
)
target_include_directories(obsbot-tests PRIVATE ../src)
target_link_libraries(obsbot-tests PRIVATE Threads::Threads)

if(MSVC)
  target_compile_options(obsbot-tests PRIVATE /W4 /utf-8)
  target_compile_definitions(obsbot-tests PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS)
else()
  target_compile_options(obsbot-tests PRIVATE -Wall -Wextra -Werror -Wno-missing-field-initializers)
  option(OBSBOT_TESTS_SANITIZE "Build tests with address/undefined/thread sanitizers" OFF)
  if(OBSBOT_TESTS_SANITIZE)
    target_compile_options(obsbot-tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(obsbot-tests PRIVATE -fsanitize=address,undefined)
  endif()
endif()

enable_testing()
add_test(NAME obsbot-tests COMMAND obsbot-tests)
