cmake_minimum_required(VERSION 3.20)

project(RtStreaming)

if(ANDROID OR WIN32)
    set(ONVIF_SUPPORT_DEFAULT OFF)
else()
    set(ONVIF_SUPPORT_DEFAULT ON)
endif()

option(ONVIF_SUPPORT "ONVIF support" ${ONVIF_SUPPORT_DEFAULT})
option(H265_SUPPORT "h265 support" OFF)

if(NOT DEFINED GSTREAMER_ROOT)
    if(ANDROID)
        if(NOT DEFINED ENV{GSTREAMER_ANDROID_ROOT})
            message(FATAL_ERROR "GSTREAMER_ANDROID_ROOT environment variable is not defined")
        endif()

        set(GSTREAMER_ANDROID_ROOT $ENV{GSTREAMER_ANDROID_ROOT})

        if(${CMAKE_ANDROID_ARCH_ABI} STREQUAL "x86" OR ${CMAKE_ANDROID_ARCH_ABI} STREQUAL "x86_64")
            set(GSTREAMER_ANDROID_ARCH ${CMAKE_ANDROID_ARCH_ABI})
        elseif(${CMAKE_ANDROID_ARCH_ABI} STREQUAL "arm64-v8a")
            set(GSTREAMER_ANDROID_ARCH arm64)
        elseif(${CMAKE_ANDROID_ARCH_ABI} STREQUAL "armeabi-v7a")
            set(GSTREAMER_ANDROID_ARCH armv7)
        endif()

        set(GSTREAMER_ROOT ${GSTREAMER_ANDROID_ROOT}/${GSTREAMER_ANDROID_ARCH})
    elseif(WIN32)
        if(NOT DEFINED ENV{GSTREAMER_1_0_ROOT_MSVC_X86_64})
            message(FATAL_ERROR "GSTREAMER_1_0_ROOT_MSVC_X86_64 environment variable is not defined")
        endif()

        set(GSTREAMER_ROOT $ENV{GSTREAMER_1_0_ROOT_MSVC_X86_64})
    endif()
endif()

if(ANDROID)
    cmake_path(CONVERT "$ENV{PKG_CONFIG_PATH}" TO_NATIVE_PATH_LIST PKG_CONFIG_PATH NORMALIZE)

    list(APPEND PKG_CONFIG_PATH
        "${GSTREAMER_ROOT}/lib/pkgconfig"
        "${GSTREAMER_ROOT}/lib/gstreamer-1.0/pkgconfig"
    )

    list(REMOVE_DUPLICATES PKG_CONFIG_PATH)

    cmake_path(CONVERT "${PKG_CONFIG_PATH}" TO_NATIVE_PATH_LIST PKG_CONFIG_PATH)

    set(ENV{PKG_CONFIG_PATH} "${PKG_CONFIG_PATH}")
endif()

add_subdirectory(deps/CxxPtr)
add_subdirectory(GstRtStreaming)
if(ONVIF_SUPPORT)
    add_subdirectory(deps/ONVIF)
endif()

file(GLOB SOURCES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}
    *.h
    *.cmake
)

add_library(${PROJECT_NAME} INTERFACE ${SOURCES})
target_link_libraries(${PROJECT_NAME}
    INTERFACE
        GstRtStreaming
)
