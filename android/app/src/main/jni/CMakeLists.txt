# EchoLRC Android JNI 动态库
cmake_minimum_required(VERSION 3.20)
project(echolrc_jni LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 核心库以共享库形式供 JNI 链接，并随 APK 打包
set(ECHOLRC_ANDROID_SHARED ON CACHE BOOL "" FORCE)
set(ECHOLRC_BUILD_GUI OFF CACHE BOOL "" FORCE)
set(ECHOLRC_BUILD_CLI OFF CACHE BOOL "" FORCE)
set(ECHOLRC_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ECHOLRC_WITH_WHISPER ON CACHE BOOL "" FORCE)
set(ECHOLRC_WITH_TAGLIB ON CACHE BOOL "" FORCE)
set(ECHOLRC_WITH_VULKAN OFF CACHE BOOL "" FORCE)
set(ECHOLRC_WITH_QWEN3_ASR ON CACHE BOOL "" FORCE)
set(ECHOLRC_TRANSCRIBE_LIBRARY "${CMAKE_CURRENT_LIST_DIR}/../jniLibs/arm64-v8a/libtranscribe.so" CACHE FILEPATH "" FORCE)
set(ECHOLRC_THIRD_PARTY "${CMAKE_CURRENT_LIST_DIR}/../../../../../third_party" CACHE PATH "" FORCE)

add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/../../../../.. ${CMAKE_BINARY_DIR}/echolrc-core EXCLUDE_FROM_ALL)

add_library(echolrc_jni SHARED echolrc_jni.cpp media_ffmpeg.cpp)
target_link_libraries(echolrc_jni PRIVATE asrcore)
target_compile_definitions(echolrc_jni PRIVATE ECHOLRC_VERSION_STR="${PROJECT_VERSION}")
# FFmpeg：使用 LGPL-2.1+ 预编译的 libffmpeg.so（音频解码 + 重采样；不含 GPL 编码器）
set(FFMPEG_ANDROID_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../../../third_party/ffmpeg-android" CACHE PATH "" FORCE)
if(NOT EXISTS "${FFMPEG_ANDROID_ROOT}/include/libavformat/avformat.h")
  message(FATAL_ERROR "EchoLRC: 缺少 FFmpeg Android 头文件 ${FFMPEG_ANDROID_ROOT}/include/libavformat/avformat.h")
endif()
if(NOT EXISTS "${FFMPEG_ANDROID_ROOT}/lib/libffmpeg.so")
  message(FATAL_ERROR "EchoLRC: 缺少 ${FFMPEG_ANDROID_ROOT}/lib/libffmpeg.so，请先运行 scripts/android/fetch_ffmpeg_android.sh")
endif()
target_include_directories(echolrc_jni PRIVATE "${FFMPEG_ANDROID_ROOT}/include")
target_link_libraries(echolrc_jni PRIVATE "${FFMPEG_ANDROID_ROOT}/lib/libffmpeg.so" log android)
set_target_properties(echolrc_jni PROPERTIES BUILD_RPATH "\$ORIGIN")