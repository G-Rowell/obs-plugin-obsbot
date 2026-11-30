cmake_minimum_required(VERSION 3.28...3.30)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/bootstrap.cmake" NO_POLICY_SCOPE)

project(${_name} VERSION ${_version})

option(ENABLE_FRONTEND_API "Use obs-frontend-api for UI functionality" ON)
option(ENABLE_QT "Use Qt functionality" ON)

include(compilerconfig)
include(defaults)
include(helpers)

add_library(${CMAKE_PROJECT_NAME} MODULE)

find_package(libobs REQUIRED)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::libobs)

target_sources(
  ${CMAKE_PROJECT_NAME}
  PRIVATE
    src/plugin-main.cpp
    src/core/camera-controller.cpp
    src/core/camera-controller.hpp
    src/core/camera-device.hpp
    src/core/device-id.cpp
    src/core/device-id.hpp
    src/core/log.hpp
    src/core/obsbot-protocol.cpp
    src/core/obsbot-protocol.hpp
    src/core/simulated-device.cpp
    src/core/simulated-device.hpp
    src/core/uvc-descriptors.cpp
    src/core/uvc-descriptors.hpp
    src/core/uvc.cpp
    src/core/uvc.hpp
    src/plugin/camera-manager.cpp
    src/plugin/camera-manager.hpp
    src/plugin/obsbot-filter.cpp
    src/plugin/obsbot-filter.hpp
    src/plugin/source-mapping.cpp
    src/plugin/source-mapping.hpp
)
target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE src)

if(OS_WINDOWS)
  target_sources(${CMAKE_PROJECT_NAME} PRIVATE src/platform/device-windows.cpp)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE ole32 oleaut32 strmiids)
  target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE NOMINMAX)
elseif(OS_MACOS)
  target_sources(${CMAKE_PROJECT_NAME} PRIVATE src/platform/device-macos.cpp)
  target_link_libraries(
    ${CMAKE_PROJECT_NAME}
    PRIVATE "$<LINK_LIBRARY:FRAMEWORK,IOKit.framework>" "$<LINK_LIBRARY:FRAMEWORK,CoreFoundation.framework>"
  )
elseif(OS_LINUX)
  target_sources(${CMAKE_PROJECT_NAME} PRIVATE src/platform/device-linux.cpp)
else()
  message(FATAL_ERROR "Unsupported platform: camera control is implemented for Windows, macOS and Linux")
endif()

if(ENABLE_FRONTEND_API)
  find_package(obs-frontend-api REQUIRED)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::obs-frontend-api)
  target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE OBSBOT_WITH_FRONTEND)
endif()

if(ENABLE_QT)
  if(NOT ENABLE_FRONTEND_API)
    message(FATAL_ERROR "The OBSBOT dock (ENABLE_QT) requires ENABLE_FRONTEND_API")
  endif()
  find_package(Qt6 COMPONENTS Widgets Core)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE Qt6::Core Qt6::Widgets)
  target_compile_options(
    ${CMAKE_PROJECT_NAME}
    PRIVATE $<$<C_COMPILER_ID:Clang,AppleClang>:-Wno-quoted-include-in-framework-header -Wno-comma>
  )
  set_target_properties(
    ${CMAKE_PROJECT_NAME}
    PROPERTIES AUTOMOC ON AUTOUIC ON AUTORCC ON
  )
  target_sources(${CMAKE_PROJECT_NAME} PRIVATE src/ui/obsbot-dock.cpp src/ui/obsbot-dock.hpp)
  target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE OBSBOT_WITH_QT)
endif()

set_target_properties_plugin(${CMAKE_PROJECT_NAME} PROPERTIES OUTPUT_NAME ${_name})
