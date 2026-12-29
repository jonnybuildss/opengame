cmake_minimum_required(VERSION 3.16)
project(opengame C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# Embed the MSVC runtime so players can run the executable without installing it.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

option(OG_SANITIZE "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(OG_BUILD_TESTS "Build tests and benchmarks" ON)
option(OG_WERROR "Treat compiler warnings as errors" OFF)
set(OG_UPDATE_PUBLIC_KEY "" CACHE STRING "Hex-encoded Ed25519 public key for official updates and the network identity")
set(OG_DESKTOP_UPDATE_PUBLIC_KEY "" CACHE STRING "Hex-encoded Ed25519 public key for updates only; keeps the network identity unchanged")
set(OG_NETWORK_NAME "opengame" CACHE STRING "Multiplayer network name; forks must choose their own")
set(OG_UPDATE_URL "" CACHE STRING "Update source URL for this network")
set(OG_VERSION "0.3.0" CACHE STRING "Release version of this build")
foreach(og_key OG_UPDATE_PUBLIC_KEY OG_DESKTOP_UPDATE_PUBLIC_KEY)
  if(NOT "${${og_key}}" STREQUAL "")
    string(LENGTH "${${og_key}}" og_key_length)
    if(NOT og_key_length EQUAL 64 OR NOT "${${og_key}}" MATCHES "^[0-9a-fA-F]+$")
      message(FATAL_ERROR "${og_key} must be 64 hexadecimal characters")
    endif()
  endif()
endforeach()
if(NOT OG_UPDATE_PUBLIC_KEY STREQUAL "" AND NOT OG_DESKTOP_UPDATE_PUBLIC_KEY STREQUAL "")
  message(FATAL_ERROR "Set either OG_UPDATE_PUBLIC_KEY or OG_DESKTOP_UPDATE_PUBLIC_KEY, not both")
endif()
if(NOT OG_NETWORK_NAME MATCHES "^[a-z0-9][a-z0-9._-]*$")
  message(FATAL_ERROR "OG_NETWORK_NAME must use lowercase letters, digits, '.', '_' or '-'")
endif()
if(NOT OG_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
  message(FATAL_ERROR "OG_VERSION must be major.minor.patch")
endif()

if(APPLE)
  enable_language(OBJC)
endif()

file(GLOB_RECURSE OG_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.c")
list(FILTER OG_SOURCES EXCLUDE REGEX "/src/gameplay/main\\.c$")

if(WIN32)
  list(FILTER OG_SOURCES EXCLUDE REGEX "/(posix|linux|macos)[^/]*\\.c$")
elseif(APPLE)
  list(FILTER OG_SOURCES EXCLUDE REGEX "/(windows|linux)[^/]*\\.c$")
  file(GLOB OG_OBJC CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/*.m")
  list(APPEND OG_SOURCES ${OG_OBJC})
else()
  list(FILTER OG_SOURCES EXCLUDE REGEX "/(windows|macos)[^/]*\\.c$")
endif()

add_library(og_crypto STATIC
  third_party/monocypher/monocypher.c
  third_party/monocypher/monocypher-ed25519.c)
target_include_directories(og_crypto PUBLIC third_party/monocypher)
if(NOT MSVC)
  target_compile_options(og_crypto PRIVATE $<$<CONFIG:Release>:-ffunction-sections> $<$<CONFIG:Release>:-fdata-sections>)
endif()

add_library(og_engine STATIC ${OG_SOURCES})
target_include_directories(og_engine PUBLIC include)
target_link_libraries(og_engine PUBLIC og_crypto)
target_compile_definitions(og_engine PUBLIC
  OG_UPDATE_PUBLIC_KEY="${OG_UPDATE_PUBLIC_KEY}"
  OG_DESKTOP_UPDATE_PUBLIC_KEY="${OG_DESKTOP_UPDATE_PUBLIC_KEY}"
  OG_NETWORK_NAME="${OG_NETWORK_NAME}"
  OG_UPDATE_URL="${OG_UPDATE_URL}"
  OG_VERSION="${OG_VERSION}")

if(WIN32)
  target_compile_definitions(og_engine PUBLIC _CRT_SECURE_NO_WARNINGS WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00 UNICODE _UNICODE)
  target_link_libraries(og_engine PUBLIC ws2_32 iphlpapi bcrypt winmm user32 gdi32 winhttp shell32 advapi32 ole32)
else()
  target_compile_definitions(og_engine PUBLIC _GNU_SOURCE _FILE_OFFSET_BITS=64)
  find_package(Threads REQUIRED)
  target_link_libraries(og_engine PUBLIC Threads::Threads m)
  if(APPLE)
    target_link_libraries(og_engine PUBLIC "-framework Cocoa" "-framework AudioToolbox" "-framework CoreAudio" "-framework CoreFoundation" "-framework IOKit")
  else()
    target_link_libraries(og_engine PUBLIC ${CMAKE_DL_LIBS})
  endif()
endif()

function(og_harden target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /GS /guard:cf $<$<CONFIG:Release>:/Gy>)
    # /DEPENDENTLOADFLAG takes system libraries only from the system, not from the
    # folder of the program, which may be a downloads folder.
    target_link_options(${target} PRIVATE /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA /DEPENDENTLOADFLAG:0x800
      $<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>)
    if(OG_WERROR)
      target_compile_options(${target} PRIVATE /WX)
    endif()
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -fstack-protector-strong)
    if(NOT OG_SANITIZE)
      target_compile_options(${target} PRIVATE $<$<CONFIG:Release>:-ffunction-sections> $<$<CONFIG:Release>:-fdata-sections>)
    endif()
    if(OG_WERROR)
      target_compile_options(${target} PRIVATE -Werror)
    endif()
    if(OG_SANITIZE)
      target_compile_options(${target} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer -g)
      target_link_options(${target} PRIVATE -fsanitize=address,undefined)
    endif()
    if(WIN32)
      target_link_options(${target} PRIVATE -Wl,--dynamicbase -Wl,--nxcompat -Wl,--high-entropy-va)
      if(NOT OG_SANITIZE)
        target_link_options(${target} PRIVATE $<$<CONFIG:Release>:-Wl,--gc-sections>)
      endif()
    elseif(APPLE)
      if(NOT OG_SANITIZE)
        target_link_options(${target} PRIVATE $<$<CONFIG:Release>:-Wl,-dead_strip>)
      endif()
    else()
      set_property(TARGET ${target} PROPERTY POSITION_INDEPENDENT_CODE ON)
      target_link_options(${target} PRIVATE -Wl,-z,relro -Wl,-z,now -Wl,-z,noexecstack)
      if(NOT OG_SANITIZE)
        target_compile_options(${target} PRIVATE $<$<CONFIG:Release>:-U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=2>)
        target_link_options(${target} PRIVATE $<$<CONFIG:Release>:-Wl,--gc-sections>)
      endif()
    endif()
  endif()
endfunction()

og_harden(og_engine)

add_executable(opengame src/gameplay/main.c)
target_link_libraries(opengame PRIVATE og_engine)
og_harden(opengame)
if(WIN32)
  set_target_properties(opengame PROPERTIES WIN32_EXECUTABLE TRUE)
  if(MSVC)
    target_link_options(opengame PRIVATE /ENTRY:mainCRTStartup)
  else()
    target_link_options(opengame PRIVATE -mwindows)
  endif()
endif()

if(WIN32)
  set(OG_PACKAGE_PLATFORM windows)
elseif(APPLE)
  set(OG_PACKAGE_PLATFORM macos)
else()
  set(OG_PACKAGE_PLATFORM linux)
endif()
add_custom_target(package-game
  COMMAND ${CMAKE_COMMAND}
    "-DBINARY=$<TARGET_FILE:opengame>"
    "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}"
    "-DOUTPUT_DIR=${CMAKE_CURRENT_BINARY_DIR}/packages"
    "-DPLATFORM=${OG_PACKAGE_PLATFORM}"
    "-DVERSION=${OG_VERSION}"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/tools/package.cmake"
  DEPENDS opengame
  VERBATIM)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/CMakeLists.txt")
  add_subdirectory(tools)
endif()
if(OG_BUILD_TESTS)
  enable_testing()
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt")
    add_subdirectory(tests)
  endif()
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/CMakeLists.txt")
    add_subdirectory(benchmarks)
  endif()
endif()

include(GNUInstallDirs)
install(TARGETS opengame RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
