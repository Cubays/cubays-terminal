cmake_minimum_required(VERSION 3.21)
project(terminal LANGUAGES CXX)

# Standalone build: cmake -S . -B build -G "NMake Makefiles" [-DCUBAYS_ROOT=<path to Cubays>]
if(NOT CUBAYS_ROOT)
  set(CUBAYS_ROOT "${CMAKE_CURRENT_LIST_DIR}" CACHE PATH "Folder with cmake/CubaysMod.cmake and sdk/ (this repository)")
endif()
include("${CUBAYS_ROOT}/cmake/CubaysMod.cmake")

# WebView2 SDK: headers + the static loader (the core's hot reload copies only terminal.dll, so no WebView2Loader.dll
# next to it). Downloaded once into the build tree and checked; TERMINAL_WEBVIEW2_NUPKG = a local copy for offline builds.
set(WV2_VERSION 1.0.4370.26)
set(WV2_SHA256 1C0DACAC84B70109B3FD42F90C53A0BA942ABC3A87590D7A4E0CCD86E4A06CF4)
set(TERMINAL_WEBVIEW2_NUPKG "" CACHE FILEPATH "Local Microsoft.Web.WebView2.${WV2_VERSION}.nupkg (empty: download from nuget.org)")
set(WV2_DIR "${CMAKE_CURRENT_BINARY_DIR}/webview2-${WV2_VERSION}")
if(NOT EXISTS "${WV2_DIR}/build/native/x64/WebView2LoaderStatic.lib")
  set(pkg "${CMAKE_CURRENT_BINARY_DIR}/webview2-${WV2_VERSION}.zip")
  if(TERMINAL_WEBVIEW2_NUPKG)
    file(COPY_FILE "${TERMINAL_WEBVIEW2_NUPKG}" "${pkg}")
  else()
    file(DOWNLOAD "https://www.nuget.org/api/v2/package/Microsoft.Web.WebView2/${WV2_VERSION}" "${pkg}"
         STATUS st TLS_VERIFY ON)
    list(GET st 0 code)
    if(code)
      message(FATAL_ERROR "terminal: WebView2 SDK download failed (${st}); set TERMINAL_WEBVIEW2_NUPKG to a local copy")
    endif()
  endif()
  file(SHA256 "${pkg}" got)
  string(TOUPPER "${got}" got)
  if(NOT got STREQUAL WV2_SHA256)
    file(REMOVE "${pkg}")
    message(FATAL_ERROR "terminal: WebView2 SDK package has SHA-256 ${got}, expected ${WV2_SHA256}")
  endif()
  file(ARCHIVE_EXTRACT INPUT "${pkg}" DESTINATION "${WV2_DIR}"
       PATTERNS build/native/include/* build/native/x64/WebView2LoaderStatic.lib)
  file(REMOVE "${pkg}")
endif()

cubays_add_mod(terminal
  SOURCES src/terminal.cpp src/session.cpp src/term_logic.cpp
  LIBS user32 ole32 oleaut32 shell32 advapi32 version "${WV2_DIR}/build/native/x64/WebView2LoaderStatic.lib")
target_include_directories(terminal PRIVATE "${WV2_DIR}/build/native/include")

# The page and the bundled third-party files go next to terminal.dll (ui\, licenses\) before the folder is zipped.
set(tp "${CMAKE_CURRENT_SOURCE_DIR}/third_party")
set(out "${CUBAYS_MODS_DIST}/terminal")
add_custom_target(terminal-assets
  COMMAND ${CMAKE_COMMAND} -E make_directory "${out}/ui" "${out}/licenses"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/ui/index.html" "${out}/ui/index.html"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${tp}/xterm/xterm.js" "${tp}/xterm/xterm.css" "${tp}/addon-fit/addon-fit.js" "${out}/ui/"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${tp}/xterm/LICENSE" "${out}/licenses/xterm-LICENSE.txt"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${tp}/addon-fit/LICENSE" "${out}/licenses/addon-fit-LICENSE.txt"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${tp}/webview2/LICENSE.txt" "${out}/licenses/WebView2-LICENSE.txt"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${tp}/webview2/NOTICE.txt" "${out}/licenses/WebView2-NOTICE.txt"
  COMMENT "Staging terminal ui\\ and licenses\\")
add_dependencies(terminal-assets terminal-stage-prep)
add_dependencies(terminal-stage terminal-assets)

# Pure-logic self-test (no Cubase): runs after every build; a failed check fails the build.
add_executable(terminal-selftest src/term_logic.cpp src/selftest.cpp)
set_target_properties(terminal-selftest PROPERTIES
  CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON
  MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")
target_include_directories(terminal-selftest PRIVATE "${CUBAYS_ROOT}/sdk/include")
target_compile_definitions(terminal-selftest PRIVATE UNICODE _UNICODE _ITERATOR_DEBUG_LEVEL=0)
target_compile_options(terminal-selftest PRIVATE /utf-8 /W3 /permissive-)
add_custom_command(TARGET terminal-selftest POST_BUILD COMMAND terminal-selftest COMMENT "Running terminal-selftest")
add_dependencies(terminal terminal-selftest)
