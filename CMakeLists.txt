cmake_minimum_required(VERSION 3.20)
project(EchoLRC VERSION 0.6.5.3 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(MSVC)
  add_compile_options(/utf-8)
endif()
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(ECHOLRC_WITH_WHISPER "Enable whisper.cpp local inference" ON)
option(ECHOLRC_WITH_TAGLIB "Enable TagLib ID3v2 lyrics writing" ON)
option(ECHOLRC_WITH_VULKAN "Enable ggml Vulkan backend for whisper.cpp" OFF)
option(ECHOLRC_WITH_QWEN3_ASR "Enable Qwen3-ASR via transcribe.cpp shared runtime" OFF)
set(ECHOLRC_TRANSCRIBE_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/transcribe/include" CACHE PATH "transcribe.cpp headers")
set(ECHOLRC_TRANSCRIBE_LIBRARY "" CACHE FILEPATH "libtranscribe import/shared library to link")
option(ECHOLRC_BUILD_TESTS "Build unit tests" ON)
option(ECHOLRC_BUILD_CLI "Build the command line tool" ON)
option(ECHOLRC_BUILD_GUI "Build the Qt desktop GUI" ON)
option(ECHOLRC_ANDROID_SHARED "Build libasrcore as shared library for Android JNI" OFF)

set(ECHOLRC_THIRD_PARTY "${CMAKE_CURRENT_SOURCE_DIR}/third_party")

# Windows 10+ 目标版本：ggml 的线程 QoS API 需要较新的 SDK 声明（MinGW 13 默认头文件版本较旧）
if(WIN32)
  add_compile_definitions(_WIN32_WINNT=0x0A00 WINVER=0x0A00)
endif()

# ---------------------------------------------------------------- 第三方依赖（源码内嵌，离线可用）
set(WHISPER_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(WHISPER_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(WHISPER_BUILD_SERVER OFF CACHE BOOL "" FORCE)
set(WHISPER_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
set(GGML_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
set(GGML_NATIVE OFF CACHE BOOL "" FORCE)
set(GGML_OPENMP OFF CACHE BOOL "" FORCE)
set(GGML_VULKAN ${ECHOLRC_WITH_VULKAN} CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)

if(ECHOLRC_WITH_WHISPER)
  add_subdirectory(${ECHOLRC_THIRD_PARTY}/whisper.cpp ${CMAKE_BINARY_DIR}/whisper EXCLUDE_FROM_ALL)
endif()

if(ECHOLRC_WITH_TAGLIB)
  set(BUILD_BINDINGS OFF CACHE BOOL "" FORCE)
  set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
  set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(WITH_APE OFF CACHE BOOL "" FORCE)
  set(WITH_ASF OFF CACHE BOOL "" FORCE)
  set(WITH_DSF OFF CACHE BOOL "" FORCE)
  set(WITH_MP4 OFF CACHE BOOL "" FORCE)
  set(WITH_MOD OFF CACHE BOOL "" FORCE)
  set(WITH_MPC OFF CACHE BOOL "" FORCE)
  set(WITH_SHORTEN OFF CACHE BOOL "" FORCE)
  set(WITH_TRUEAUDIO OFF CACHE BOOL "" FORCE)
  set(WITH_WAVPACK OFF CACHE BOOL "" FORCE)
  set(TAGLIB_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
  add_subdirectory(${ECHOLRC_THIRD_PARTY}/taglib ${CMAKE_BINARY_DIR}/taglib EXCLUDE_FROM_ALL)
  # TagLib 2.x 把公开头文件放在各自子目录下：统一生成一个可 include 的目录
  file(GLOB_RECURSE TAGLIB_PUBLIC_HEADERS "${ECHOLRC_THIRD_PARTY}/taglib/taglib/*.h" "${ECHOLRC_THIRD_PARTY}/taglib/taglib/*.tcc")
  set(TAGLIB_FLAT_INCLUDE "${CMAKE_BINARY_DIR}/taglib-include/taglib")
  file(MAKE_DIRECTORY "${TAGLIB_FLAT_INCLUDE}")
  foreach(hdr ${TAGLIB_PUBLIC_HEADERS})
    get_filename_component(fname "${hdr}" NAME)
    configure_file("${hdr}" "${TAGLIB_FLAT_INCLUDE}/${fname}" COPYONLY)
  endforeach()
  configure_file("${CMAKE_BINARY_DIR}/taglib/taglib_config.h" "${TAGLIB_FLAT_INCLUDE}/taglib_config.h" COPYONLY)
  configure_file("${ECHOLRC_THIRD_PARTY}/taglib/taglib/taglib_export.h" "${TAGLIB_FLAT_INCLUDE}/taglib_export.h" COPYONLY)
endif()

# ---------------------------------------------------------------- 核心库 libasrcore
set(ASRCORE_SOURCES
  src/core/timeline.cpp
  src/core/timeline_types.cpp
  src/core/timeline_editor.cpp
  src/core/audio/audio_pipeline.cpp
  src/core/audio/chunk_scheduler.cpp
  src/core/models.cpp
  src/core/audio.cpp
  src/core/transcriber.cpp
  src/core/export.cpp
  src/core/external_engine.cpp
  src/core/sherpa_engine.cpp
  src/core/qwen3_asr.cpp
  src/core/model_pack.cpp
  src/core/model/model_domain.cpp
  src/core/model/sqlite_migrations.cpp
  src/core/model/sqlite_model_repository.cpp
  src/core/model/sha256.cpp
  src/core/model/model_file_store.cpp
  src/core/model/model_file_service.cpp
  third_party/sqlite/sqlite3.c
  src/core/log.cpp
  third_party/miniz/miniz.c
  third_party/miniz/miniz_tdef.c
  third_party/miniz/miniz_tinfl.c
  third_party/miniz/miniz_zip.c
)
set(ECHOLRC_TAGLIB_VERSION "2.x")
if(ECHOLRC_WITH_TAGLIB)
  file(STRINGS "${ECHOLRC_THIRD_PARTY}/taglib/taglib/toolkit/taglib.h" _taglib_major REGEX "#define TAGLIB_MAJOR_VERSION")
  file(STRINGS "${ECHOLRC_THIRD_PARTY}/taglib/taglib/toolkit/taglib.h" _taglib_minor REGEX "#define TAGLIB_MINOR_VERSION")
  file(STRINGS "${ECHOLRC_THIRD_PARTY}/taglib/taglib/toolkit/taglib.h" _taglib_patch REGEX "#define TAGLIB_PATCH_VERSION")
  string(REGEX REPLACE ".* ([0-9]+)" "\\1" _taglib_major "${_taglib_major}")
  string(REGEX REPLACE ".* ([0-9]+)" "\\1" _taglib_minor "${_taglib_minor}")
  string(REGEX REPLACE ".* ([0-9]+)" "\\1" _taglib_patch "${_taglib_patch}")
  set(ECHOLRC_TAGLIB_VERSION "${_taglib_major}.${_taglib_minor}.${_taglib_patch}")
endif()
if(ECHOLRC_ANDROID_SHARED)
  add_library(asrcore SHARED ${ASRCORE_SOURCES})
else()
  add_library(asrcore STATIC ${ASRCORE_SOURCES})
endif()
target_include_directories(asrcore PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${ECHOLRC_THIRD_PARTY}/nlohmann
  ${ECHOLRC_THIRD_PARTY}/miniz
  ${ECHOLRC_THIRD_PARTY}/sqlite
)
target_compile_definitions(asrcore PRIVATE
  $<$<BOOL:${ECHOLRC_WITH_WHISPER}>:ECHOLRC_HAVE_WHISPER>
  $<$<BOOL:${ECHOLRC_WITH_QWEN3_ASR}>:ECHOLRC_HAVE_QWEN3_ASR>
  $<$<BOOL:${ECHOLRC_WITH_TAGLIB}>:ECHOLRC_HAVE_TAGLIB>
  ECHOLRC_HAVE_JSON
  NOMINMAX
  SQLITE_THREADSAFE=1
  SQLITE_DEFAULT_FOREIGN_KEYS=1
  SQLITE_OMIT_LOAD_EXTENSION=1
  SQLITE_OMIT_DEPRECATED=1
  SQLITE_DQS=0
  SQLITE_USE_URI=0
)
if(ECHOLRC_WITH_WHISPER)
  target_link_libraries(asrcore PUBLIC whisper)
endif()
if(ECHOLRC_WITH_QWEN3_ASR)
  if(NOT ECHOLRC_TRANSCRIBE_LIBRARY)
    message(FATAL_ERROR "ECHOLRC_WITH_QWEN3_ASR=ON requires -DECHOLRC_TRANSCRIBE_LIBRARY=<libtranscribe import lib/.so>")
  endif()
  target_include_directories(asrcore PUBLIC "${ECHOLRC_TRANSCRIBE_INCLUDE_DIR}")
  target_link_libraries(asrcore PUBLIC "${ECHOLRC_TRANSCRIBE_LIBRARY}")
endif()
if(ECHOLRC_WITH_TAGLIB)
  target_link_libraries(asrcore PUBLIC tag)
  target_include_directories(asrcore PRIVATE "${CMAKE_BINARY_DIR}/taglib-include")
endif()
if(WIN32)
  target_link_libraries(asrcore PUBLIC shell32 ole32)
endif()
if(UNIX AND NOT ANDROID)
  find_package(Threads REQUIRED)
  target_link_libraries(asrcore PUBLIC Threads::Threads)
endif()

# ---------------------------------------------------------------- 服务层（任务队列）
add_library(asrservice STATIC src/service/task_queue.cpp)
target_include_directories(asrservice PUBLIC src/service)
target_link_libraries(asrservice PUBLIC asrcore)

# ---------------------------------------------------------------- CLI
if(ECHOLRC_BUILD_CLI AND NOT ANDROID)
  add_executable(echolrc-cli src/cli/main.cpp)
  target_compile_definitions(echolrc-cli PRIVATE ECHOLRC_TAGLIB_VERSION="${ECHOLRC_TAGLIB_VERSION}")
  target_link_libraries(echolrc-cli PRIVATE asrservice asrcore)
endif()

# ---------------------------------------------------------------- 测试
if(ECHOLRC_BUILD_TESTS AND NOT ANDROID)
  enable_testing()
  add_executable(echolrc-tests tests/unit_tests.cpp)
  target_link_libraries(echolrc-tests PRIVATE asrservice asrcore)
  target_compile_definitions(echolrc-tests PRIVATE ECHOLRC_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
  add_test(NAME echolrc_unit COMMAND echolrc-tests)
  set_tests_properties(echolrc_unit PROPERTIES TIMEOUT 30)
  add_executable(echolrc-model-registry-tests tests/model_registry/model_registry_tests.cpp)
  target_link_libraries(echolrc-model-registry-tests PRIVATE asrservice asrcore)
  target_include_directories(echolrc-model-registry-tests PRIVATE ${ECHOLRC_THIRD_PARTY}/sqlite)
  add_test(NAME echolrc_model_registry COMMAND echolrc-model-registry-tests)
  set_tests_properties(echolrc_model_registry PROPERTIES TIMEOUT 60)
  add_executable(echolrc-model-file-store-tests tests/model_registry/model_file_store_tests.cpp)
  target_link_libraries(echolrc-model-file-store-tests PRIVATE asrservice asrcore)
  add_test(NAME echolrc_model_file_store COMMAND echolrc-model-file-store-tests)
  set_tests_properties(echolrc_model_file_store PROPERTIES TIMEOUT 120)
  if(ECHOLRC_BUILD_CLI AND ECHOLRC_WITH_WHISPER)
    find_program(ECHOLRC_TEST_FFMPEG ffmpeg)
    if(ECHOLRC_TEST_FFMPEG)
      add_test(NAME echolrc_cli_smoke COMMAND "${CMAKE_COMMAND}"
        "-DCLI=$<TARGET_FILE:echolrc-cli>" "-DFFMPEG=${ECHOLRC_TEST_FFMPEG}"
        "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}" "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/test-tmp-cli"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/cli_smoke.cmake")
      set_tests_properties(echolrc_cli_smoke PROPERTIES TIMEOUT 120)
    endif()
  endif()
endif()

# ---------------------------------------------------------------- Qt 桌面 GUI
if(ECHOLRC_BUILD_GUI AND NOT ANDROID)
  find_package(Qt6 6.4 QUIET COMPONENTS Widgets Multimedia)
  if(Qt6_FOUND)
    set(CMAKE_AUTOMOC ON)
    set(CMAKE_AUTORCC ON)
    add_subdirectory(src/gui)
  else()
    message(STATUS "EchoLRC: 未找到 Qt6 Widgets，跳过 GUI。安装 Qt6 或用 -DECHOLRC_BUILD_GUI=OFF 可显式关闭。")
  endif()
endif()

# ---------------------------------------------------------------- 安装与打包
if(NOT ANDROID)
  include(GNUInstallDirs)
  install(TARGETS asrcore asrservice ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
  install(DIRECTORY include/echolrc DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
  if(TARGET echolrc-cli)
    install(TARGETS echolrc-cli RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
  endif()
  if(TARGET echolrc-gui)
    install(TARGETS echolrc-gui RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
  endif()
  install(DIRECTORY resources/models DESTINATION ${CMAKE_INSTALL_DATADIR}/echolrc OPTIONAL)
endif()

include(CMakePackageConfigHelpers)
write_basic_package_version_file(${CMAKE_BINARY_DIR}/EchoLRCConfigVersion.cmake
  VERSION ${PROJECT_VERSION} COMPATIBILITY SameMajorVersion)
