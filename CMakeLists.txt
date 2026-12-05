cmake_minimum_required(VERSION 3.16)
project(superccd2dng VERSION 2.2.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(APPLE AND NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET)
  set(CMAKE_OSX_DEPLOYMENT_TARGET "13.0" CACHE STRING "Minimum macOS version" FORCE)
endif()

# Locate prebuilt FLTK 1.4.2 static libraries
set(FLTK_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../s7raw/third_party/fltk-1.4.2" CACHE PATH "FLTK 1.4 source directory")
if(NOT DEFINED FLTK_BUILD_DIR OR FLTK_BUILD_DIR STREQUAL "")
  if(WIN32)
    set(FLTK_BUILD_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../s7raw/third_party/fltk-build-win64" CACHE PATH "FLTK 1.4 build directory")
  else()
    set(FLTK_BUILD_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../s7raw/third_party/fltk-build-linux" CACHE PATH "FLTK 1.4 build directory")
  endif()
endif()

find_package(FLTK REQUIRED CONFIG PATHS "${FLTK_BUILD_DIR}" NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
find_package(Threads REQUIRED)

set(LIBRAW_ROOT "" CACHE PATH "Root directory for LibRaw installation")
find_path(LIBRAW_INCLUDE_DIR NAMES libraw/libraw.h raw/libraw.h
          PATHS ${LIBRAW_ROOT}
          PATH_SUFFIXES include include/lib)
find_library(LIBRAW_LIBRARY NAMES raw_r raw libraw_static rawlibraw libraw libraw-19 libraw19
              PATHS ${LIBRAW_ROOT}
              PATH_SUFFIXES lib lib64 lib/x64 lib64/x64 lib/Win32 lib/aarch64-linux-gnu lib/x86_64-linux-gnu)

set(DNG_SDK_ROOT "" CACHE PATH "Root directory for Adobe DNG SDK installation")
find_path(DNG_SDK_INCLUDE_DIR NAMES dng_sdk.h
          PATHS ${DNG_SDK_ROOT}
          PATH_SUFFIXES source include dng_sdk source/dng_sdk)
find_library(DNG_SDK_LIBRARY NAMES dng_sdk
             PATHS ${DNG_SDK_ROOT}
             PATH_SUFFIXES lib lib64 bin)

if(NOT LIBRAW_INCLUDE_DIR OR NOT LIBRAW_LIBRARY)
  message(FATAL_ERROR
    "LibRaw not found. Install LibRaw and retry.\n"
    "Set LIBRAW_ROOT to the LibRaw install root, or specify LIBRAW_INCLUDE_DIR "
    "and LIBRAW_LIBRARY manually.")
endif()

include_directories(${LIBRAW_INCLUDE_DIR})

# Allow specifying a LibTIFF root if installed in a custom location
set(TIFF_ROOT "" CACHE PATH "Root directory for LibTIFF installation")
find_package(TIFF QUIET HINTS ${TIFF_ROOT})
if(NOT TIFF_FOUND)
  find_path(TIFF_INCLUDE_DIR NAMES tiffio.h tiff.h
            PATHS ${TIFF_ROOT}
            PATH_SUFFIXES include include/tiff libtiff)
  find_library(TIFF_LIBRARY NAMES tiff libtiff TIFF TIFF_4
               PATHS ${TIFF_ROOT}
               PATH_SUFFIXES lib lib64 bin)
  if(TIFF_INCLUDE_DIR AND TIFF_LIBRARY)
    set(TIFF_FOUND TRUE)
    set(TIFF_INCLUDE_DIRS ${TIFF_INCLUDE_DIR})
    set(TIFF_LIBRARIES ${TIFF_LIBRARY})
  elseif(TIFF_INCLUDE_DIR)
    message(WARNING "Found LibTIFF headers at ${TIFF_INCLUDE_DIR} but no library was found.")
  endif()
endif()

if(DNG_SDK_INCLUDE_DIR AND DNG_SDK_LIBRARY)
  message(STATUS "Adobe DNG SDK found: ${DNG_SDK_INCLUDE_DIR}")
  add_compile_definitions(HAVE_DNG_SDK=1)
  include_directories(${DNG_SDK_INCLUDE_DIR})
endif()

if(TIFF_FOUND)
  message(STATUS "LibTIFF found: ${TIFF_INCLUDE_DIRS}")
  add_compile_definitions(HAVE_LIBTIFF=1)
  include_directories(${TIFF_INCLUDE_DIRS})
endif()

if(NOT (DNG_SDK_INCLUDE_DIR AND DNG_SDK_LIBRARY) AND NOT TIFF_FOUND)
  message(WARNING "Neither Adobe DNG SDK nor LibTIFF were found. DNG export will be disabled until one is configured.")
endif()

set(SOURCES
    src/main.cpp
    src/fltk/SuperCCDFltkApp.cpp
    src/SuperCCDEngine.cpp
    src/AmazeDemosaic.cpp
    src/PreviewPixelCorrection.cpp
    src/SceneRender.cpp
    src/SceneDenoise.cpp
    src/SrMerge.cpp
    src/CfaPlaneAlignment.cpp
    src/SuperCCDNativeLayout.cpp
    src/DngWriter.cpp
)

if(WIN32)
  list(APPEND SOURCES resources/app_icon.rc)
endif()

if(WIN32)
  set(EXECUTABLE_TYPE WIN32)
elseif(APPLE)
  set(EXECUTABLE_TYPE MACOSX_BUNDLE)
else()
  set(EXECUTABLE_TYPE "")
endif()

add_executable(superccd2dng ${EXECUTABLE_TYPE} ${SOURCES})

if(APPLE)
  set_target_properties(superccd2dng PROPERTIES
    MACOSX_BUNDLE TRUE
    MACOSX_BUNDLE_GUI_IDENTIFIER "com.superccd.superccd2dng"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
    MACOSX_BUNDLE_LONG_VERSION_STRING "${PROJECT_VERSION}"
    MACOSX_BUNDLE_BUNDLE_NAME "SuperCCD RAF to DNG"
    MACOSX_BUNDLE_DISPLAY_NAME "SuperCCD RAF to DNG"
    MACOSX_BUNDLE_ICON_FILE "app_icon"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_SOURCE_DIR}/macos/Info.plist"
    XCODE_ATTRIBUTE_PRODUCT_NAME "SuperCCD2DNG"
  )
  add_custom_command(TARGET superccd2dng POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy
    "${CMAKE_SOURCE_DIR}/resources/icons/app_icon.icns"
    "$<TARGET_FILE_DIR:superccd2dng>/../Resources/app_icon.icns"
  )
  add_custom_command(TARGET superccd2dng POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
    "${CMAKE_SOURCE_DIR}/presets"
    "$<TARGET_FILE_DIR:superccd2dng>/../Resources/presets"
  )
else()
  add_custom_command(TARGET superccd2dng POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
    "${CMAKE_SOURCE_DIR}/presets"
    "$<TARGET_FILE_DIR:superccd2dng>/presets"
  )
endif()

target_include_directories(superccd2dng PRIVATE
  src
  "${FLTK_SRC_DIR}/jpeg"
  "${FLTK_BUILD_DIR}/jpeg"
)
target_compile_definitions(superccd2dng PRIVATE
  APP_VERSION_STRING="${PROJECT_VERSION}"
  HAVE_FLTK_JPEG=1
)

target_link_libraries(superccd2dng PRIVATE
  fltk::fltk
  fltk::images
  fltk::jpeg
  Threads::Threads
  ${LIBRAW_LIBRARY}
)

if(DNG_SDK_LIBRARY)
  target_link_libraries(superccd2dng PRIVATE ${DNG_SDK_LIBRARY})
endif()
if(TIFF_FOUND)
  target_link_libraries(superccd2dng PRIVATE ${TIFF_LIBRARIES})
endif()
if(WIN32)
  target_link_libraries(superccd2dng PRIVATE ws2_32)
endif()
if(MINGW)
  # Self-contained single-file Windows x64 executable (zero external runtime DLLs)
  target_link_options(superccd2dng PRIVATE -static -static-libgcc -static-libstdc++ -mwindows)
endif()

if(MSVC)
  target_compile_options(superccd2dng PRIVATE /W4 /permissive-)
  target_compile_options(superccd2dng PRIVATE "$<$<CONFIG:Release>:/O2>")
  target_compile_options(superccd2dng PRIVATE "$<$<CONFIG:Release>:/Oi>")
  target_compile_options(superccd2dng PRIVATE "$<$<CONFIG:Release>:/Ot>")
  target_compile_options(superccd2dng PRIVATE "$<$<CONFIG:Release>:/GL>")
else()
  target_compile_options(superccd2dng PRIVATE -Wall -Wextra -Wpedantic)
  target_compile_options(superccd2dng PRIVATE "$<$<CONFIG:Release>:-O3>")
endif()

include(CTest)
if(BUILD_TESTING AND NOT CMAKE_CROSSCOMPILING)
  add_executable(cfa_plane_alignment_test
    src/tests/CfaPlaneAlignmentTest.cpp
    src/CfaPlaneAlignment.cpp
  )
  target_include_directories(cfa_plane_alignment_test PRIVATE src)
  target_link_libraries(cfa_plane_alignment_test PRIVATE Threads::Threads)
  add_test(NAME cfa_plane_alignment_test COMMAND cfa_plane_alignment_test)

  add_executable(superccd_native_layout_test
    src/tests/SuperCCDNativeLayoutTest.cpp
    src/SuperCCDNativeLayout.cpp
  )
  target_include_directories(superccd_native_layout_test PRIVATE src)
  target_link_libraries(superccd_native_layout_test PRIVATE Threads::Threads)
  add_test(NAME superccd_native_layout_test COMMAND superccd_native_layout_test)

  if(TIFF_FOUND)
    add_executable(native_superccd_dng_roundtrip_test
      src/tests/NativeSuperCcdDngRoundTripTest.cpp
      src/DngWriter.cpp
      src/SuperCCDNativeLayout.cpp
    )
    target_include_directories(native_superccd_dng_roundtrip_test PRIVATE src)
    target_link_libraries(native_superccd_dng_roundtrip_test PRIVATE
      Threads::Threads ${LIBRAW_LIBRARY} ${TIFF_LIBRARIES})
    add_test(NAME native_superccd_dng_roundtrip_test COMMAND native_superccd_dng_roundtrip_test)
  endif()

  add_executable(parallel_processing_test
    src/tests/ParallelProcessingTest.cpp
  )
  target_include_directories(parallel_processing_test PRIVATE src)
  target_link_libraries(parallel_processing_test PRIVATE Threads::Threads)
  add_test(NAME parallel_processing_test COMMAND parallel_processing_test)

  add_executable(amaze_demosaic_test
    src/tests/AmazeDemosaicTest.cpp
    src/AmazeDemosaic.cpp
  )
  target_include_directories(amaze_demosaic_test PRIVATE src)
  target_link_libraries(amaze_demosaic_test PRIVATE Threads::Threads ${LIBRAW_LIBRARY})
  add_test(NAME amaze_demosaic_test COMMAND amaze_demosaic_test)

  add_executable(sr_merge_test
    src/tests/SrMergeTest.cpp
    src/SrMerge.cpp
  )
  target_include_directories(sr_merge_test PRIVATE src)
  target_link_libraries(sr_merge_test PRIVATE Threads::Threads)
  add_test(NAME sr_merge_test COMMAND sr_merge_test)
endif()

if(LINUX)
  install(TARGETS superccd2dng RUNTIME DESTINATION bin)
  install(FILES "${CMAKE_SOURCE_DIR}/LICENSE" DESTINATION share/doc/superccd2dng RENAME copyright)
endif()
