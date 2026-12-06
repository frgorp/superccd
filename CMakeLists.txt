cmake_minimum_required(VERSION 3.16)
project(superccd2dng VERSION 2.2.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(SUPERCCD_FETCH_FLTK "Download and build FLTK 1.4.2 automatically via FetchContent" OFF)
set(FLTK_BUILD_DIR "" CACHE PATH "Optional path to a prebuilt FLTK 1.4 build/install directory containing FLTKConfig.cmake")
set(FLTK_SRC_DIR "" CACHE PATH "Optional path to FLTK 1.4 source directory (only needed if bundled jpeg headers are not auto-detected)")

find_package(Threads REQUIRED)

# --- FLTK discovery (FetchContent, explicit FLTK_BUILD_DIR, or system/vcpkg/Homebrew install) ---
if(SUPERCCD_FETCH_FLTK)
  include(FetchContent)
  set(FLTK_BUILD_TEST OFF CACHE BOOL "" FORCE)
  set(FLTK_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(FLTK_BUILD_FLUID OFF CACHE BOOL "" FORCE)
  set(FLTK_BUILD_FLTK_OPTIONS OFF CACHE BOOL "" FORCE)
  set(FLTK_BUILD_GL OFF CACHE BOOL "" FORCE)
  set(FLTK_USE_SYSTEM_LIBJPEG OFF CACHE BOOL "" FORCE)
  set(FLTK_USE_SYSTEM_LIBPNG OFF CACHE BOOL "" FORCE)
  set(FLTK_USE_SYSTEM_ZLIB OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(
    fltk
    URL https://github.com/fltk/fltk/releases/download/release-1.4.2/fltk-1.4.2-source.tar.gz
  )
  FetchContent_MakeAvailable(fltk)
  set(_FLTK_JPEG_BUILD_DIR "${fltk_BINARY_DIR}/jpeg")
  set(_FLTK_JPEG_SRC_DIR "${fltk_SOURCE_DIR}/jpeg")
elseif(FLTK_BUILD_DIR)
  find_package(FLTK REQUIRED CONFIG PATHS "${FLTK_BUILD_DIR}" NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
  set(_FLTK_JPEG_BUILD_DIR "${FLTK_BUILD_DIR}/jpeg")
else()
  find_package(FLTK QUIET CONFIG)
  if(NOT FLTK_FOUND)
    find_package(FLTK QUIET MODULE)
  endif()
  if(NOT FLTK_FOUND)
    message(FATAL_ERROR
      "FLTK 1.4 not found.\n"
      "Install FLTK 1.4 via your package manager, or configure with one of:\n"
      "  -DFLTK_BUILD_DIR=/path/to/fltk-build   (prebuilt FLTK 1.4 directory)\n"
      "  -DFLTK_DIR=/path/to/FLTKConfig.cmake   (standard CMake package dir)\n"
      "  -DSUPERCCD_FETCH_FLTK=ON               (auto-download & build FLTK 1.4.2)")
  endif()
  if(FLTK_DIR AND EXISTS "${FLTK_DIR}/jpeg")
    set(_FLTK_JPEG_BUILD_DIR "${FLTK_DIR}/jpeg")
  endif()
endif()

# --- LibRaw discovery ---
set(LIBRAW_ROOT "" CACHE PATH "Root directory for LibRaw installation")
find_path(LIBRAW_INCLUDE_DIR NAMES libraw/libraw.h raw/libraw.h
          PATHS ${LIBRAW_ROOT}
          PATH_SUFFIXES include include/lib)
find_library(LIBRAW_LIBRARY NAMES raw_r raw libraw_static rawlibraw libraw
             PATHS ${LIBRAW_ROOT}
             PATH_SUFFIXES lib lib64 lib/x64 lib64/x64 lib/aarch64-linux-gnu lib/x86_64-linux-gnu)

if(NOT LIBRAW_INCLUDE_DIR OR NOT LIBRAW_LIBRARY)
  message(FATAL_ERROR "LibRaw not found. Install libraw-dev or set LIBRAW_ROOT / LIBRAW_INCLUDE_DIR / LIBRAW_LIBRARY.")
endif()

# --- LibTIFF discovery ---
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
  endif()
endif()

if(NOT TIFF_FOUND)
  message(FATAL_ERROR "LibTIFF not found. Install libtiff-dev or set TIFF_ROOT.")
endif()

# --- Main executable ---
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
  set(EXECUTABLE_TYPE WIN32)
else()
  set(EXECUTABLE_TYPE "")
endif()

add_executable(superccd2dng ${EXECUTABLE_TYPE} ${SOURCES})

target_include_directories(superccd2dng PRIVATE
  src
  ${LIBRAW_INCLUDE_DIR}
  ${TIFF_INCLUDE_DIRS}
)
target_compile_definitions(superccd2dng PRIVATE
  APP_VERSION_STRING="${PROJECT_VERSION}"
  HAVE_LIBTIFF=1
)

# Link FLTK (modern FLTK 1.4 targets or legacy FindFLTK variables)
if(TARGET fltk::fltk)
  target_link_libraries(superccd2dng PRIVATE fltk::fltk)
  if(TARGET fltk::images)
    target_link_libraries(superccd2dng PRIVATE fltk::images)
  endif()
else()
  target_include_directories(superccd2dng PRIVATE ${FLTK_INCLUDE_DIRS})
  target_link_libraries(superccd2dng PRIVATE ${FLTK_LIBRARIES})
endif()

# JPEG support: prefer FLTK's bundled static fltk::jpeg when available, else system libjpeg
if(TARGET fltk::jpeg)
  target_link_libraries(superccd2dng PRIVATE fltk::jpeg)
  target_compile_definitions(superccd2dng PRIVATE HAVE_FLTK_JPEG=1)
  if(_FLTK_JPEG_BUILD_DIR AND EXISTS "${_FLTK_JPEG_BUILD_DIR}")
    target_include_directories(superccd2dng PRIVATE "${_FLTK_JPEG_BUILD_DIR}")
  endif()
  if(_FLTK_JPEG_SRC_DIR AND EXISTS "${_FLTK_JPEG_SRC_DIR}")
    target_include_directories(superccd2dng PRIVATE "${_FLTK_JPEG_SRC_DIR}")
  elseif(FLTK_SRC_DIR AND EXISTS "${FLTK_SRC_DIR}/jpeg")
    target_include_directories(superccd2dng PRIVATE "${FLTK_SRC_DIR}/jpeg")
  endif()
else()
  find_package(JPEG QUIET)
  if(JPEG_FOUND)
    target_link_libraries(superccd2dng PRIVATE JPEG::JPEG)
    target_compile_definitions(superccd2dng PRIVATE HAVE_FLTK_JPEG=1)
  else()
    message(WARNING "Neither fltk::jpeg nor system libjpeg found; JPEG export will be disabled.")
  endif()
endif()

target_link_libraries(superccd2dng PRIVATE
  Threads::Threads
  ${LIBRAW_LIBRARY}
  ${TIFF_LIBRARIES}
)

if(WIN32)
  target_link_libraries(superccd2dng PRIVATE ws2_32)
endif()
if(MINGW)
  # Self-contained single-file Windows x64 executable (zero external runtime DLLs)
  target_link_options(superccd2dng PRIVATE -static -static-libgcc -static-libstdc++ -mwindows)
endif()

if(MSVC)
  target_compile_options(superccd2dng PRIVATE /W4 /permissive- "$<$<CONFIG:Release>:/O2>")
else()
  target_compile_options(superccd2dng PRIVATE -Wall -Wextra -Wpedantic "$<$<CONFIG:Release>:-O3>")
endif()

# --- Unit Tests ---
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

  add_executable(native_superccd_dng_roundtrip_test
    src/tests/NativeSuperCcdDngRoundTripTest.cpp
    src/DngWriter.cpp
    src/SuperCCDNativeLayout.cpp
  )
  target_include_directories(native_superccd_dng_roundtrip_test PRIVATE
    src ${LIBRAW_INCLUDE_DIR} ${TIFF_INCLUDE_DIRS})
  target_compile_definitions(native_superccd_dng_roundtrip_test PRIVATE HAVE_LIBTIFF=1)
  target_link_libraries(native_superccd_dng_roundtrip_test PRIVATE
    Threads::Threads ${LIBRAW_LIBRARY} ${TIFF_LIBRARIES})
  add_test(NAME native_superccd_dng_roundtrip_test COMMAND native_superccd_dng_roundtrip_test)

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
  target_include_directories(amaze_demosaic_test PRIVATE src ${LIBRAW_INCLUDE_DIR})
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
