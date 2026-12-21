cmake_minimum_required(VERSION 3.20)
project(pcdd_desktop LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

if(CMAKE_SIZEOF_VOID_P EQUAL 4)
  message(FATAL_ERROR "请用 64 位（x64）工具链构建。")
endif()

# ---- WebView2 SDK（NuGet 包 Microsoft.Web.WebView2 里的 build/native 目录） ----
set(WEBVIEW2_SDK_DIR "" CACHE PATH "WebView2 SDK 的 build/native 目录")
if(NOT WEBVIEW2_SDK_DIR)
  file(GLOB _wv2 "$ENV{USERPROFILE}/.nuget/packages/microsoft.web.webview2/*/build/native")
  if(_wv2)
    list(SORT _wv2)
    list(GET _wv2 -1 WEBVIEW2_SDK_DIR)
  endif()
endif()
if(NOT WEBVIEW2_SDK_DIR OR NOT EXISTS "${WEBVIEW2_SDK_DIR}/include/WebView2.h")
  message(FATAL_ERROR "没找到 WebView2 SDK。请用 -DWEBVIEW2_SDK_DIR=<...>\\microsoft.web.webview2\\<版本>\\build\\native 指定。")
endif()
message(STATUS "WebView2 SDK: ${WEBVIEW2_SDK_DIR}")

# ---- 网页文件所在目录（上一层）：构建时把 index.html 编进 exe ----
get_filename_component(HTML_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
file(TO_CMAKE_PATH "${HTML_DIR}" HTML_DIR_CMAKE)

set(EMBED_HEADER "${CMAKE_CURRENT_BINARY_DIR}/embedded_html.h")
add_custom_command(
  OUTPUT "${EMBED_HEADER}"
  COMMAND "${CMAKE_COMMAND}"
          "-DINPUT=${HTML_DIR_CMAKE}/index.html"
          "-DOUTPUT=${EMBED_HEADER}"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/embed.cmake"
  DEPENDS "${HTML_DIR_CMAKE}/index.html" "${CMAKE_CURRENT_SOURCE_DIR}/embed.cmake"
  COMMENT "把 index.html 嵌入 exe"
  VERBATIM)

add_executable(Pcdd WIN32 main.cpp "${EMBED_HEADER}" pcdd.rc)
target_include_directories(Pcdd PRIVATE "${WEBVIEW2_SDK_DIR}/include" "${CMAKE_CURRENT_BINARY_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(Pcdd PRIVATE "$<$<CXX_COMPILER_ID:MSVC>:/utf-8>")
target_link_libraries(Pcdd PRIVATE
  "${WEBVIEW2_SDK_DIR}/x64/WebView2LoaderStatic.lib"
  ole32 oleaut32 shlwapi shell32 user32 gdi32 advapi32)
target_compile_definitions(Pcdd PRIVATE UNICODE _UNICODE)
