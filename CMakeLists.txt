cmake_minimum_required(VERSION 3.15)

# Статический рантайм, чтобы не требовался VC++ Redistributable
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

project(FilmOverlook LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Путь к папке OpenFX (та, где лежат GainPlugin, OpenFX-1.4, Support).
set(OFX_SDK_DIR "" CACHE PATH "Path to the OpenFX folder")
if(NOT OFX_SDK_DIR OR NOT EXISTS "${OFX_SDK_DIR}")
    message(FATAL_ERROR "Укажи путь к папке OpenFX: -DOFX_SDK_DIR=\"C:/.../OpenFX\"")
endif()

# Ищем нужные файлы внутри папки автоматически
file(GLOB_RECURSE _core_h   "${OFX_SDK_DIR}/ofxCore.h")
file(GLOB_RECURSE _ie_h     "${OFX_SDK_DIR}/ofxsImageEffect.h")
file(GLOB_RECURSE _lib_cpp  "${OFX_SDK_DIR}/ofxsCore.cpp")

# Не берём копии из примеров (GainPlugin)
list(FILTER _core_h  EXCLUDE REGEX "GainPlugin")
list(FILTER _ie_h    EXCLUDE REGEX "GainPlugin")
list(FILTER _lib_cpp EXCLUDE REGEX "GainPlugin")

if(NOT _core_h OR NOT _ie_h OR NOT _lib_cpp)
    message(FATAL_ERROR
        "Не нашёл файлы OpenFX внутри ${OFX_SDK_DIR}\n"
        "ofxCore.h: ${_core_h}\nofxsImageEffect.h: ${_ie_h}\nofxsCore.cpp: ${_lib_cpp}")
endif()

list(GET _core_h  0 _core_h0)
list(GET _ie_h    0 _ie_h0)
list(GET _lib_cpp 0 _lib_cpp0)
get_filename_component(OFX_INCLUDE_DIR  "${_core_h0}"  DIRECTORY)
get_filename_component(OFXS_INCLUDE_DIR "${_ie_h0}"    DIRECTORY)
get_filename_component(OFXS_LIB_DIR     "${_lib_cpp0}" DIRECTORY)

message(STATUS "OFX include:         ${OFX_INCLUDE_DIR}")
message(STATUS "OFX support include: ${OFXS_INCLUDE_DIR}")
message(STATUS "OFX support library: ${OFXS_LIB_DIR}")

file(GLOB OFX_SUPPORT_SRC "${OFXS_LIB_DIR}/*.cpp")
# Этот файл нужен только для окон с собственным интерфейсом, плагину он не нужен
list(FILTER OFX_SUPPORT_SRC EXCLUDE REGEX "ofxsHWNDInteract")

add_library(FilmOverlook MODULE
    FilmOverlook.cpp
    ${OFX_SUPPORT_SRC}
)

target_include_directories(FilmOverlook PRIVATE
    "${OFX_INCLUDE_DIR}"
    "${OFXS_INCLUDE_DIR}"
)

target_compile_definitions(FilmOverlook PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS WIN32_LEAN_AND_MEAN)

if(MSVC)
    target_compile_options(FilmOverlook PRIVATE /EHsc /MP /O2)
endif()

set_target_properties(FilmOverlook PROPERTIES PREFIX "" SUFFIX ".ofx")

set(BUNDLE_DIR "${CMAKE_BINARY_DIR}/FilmOverlook.ofx.bundle/Contents/Win64")
add_custom_command(TARGET FilmOverlook POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${BUNDLE_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:FilmOverlook>" "${BUNDLE_DIR}/FilmOverlook.ofx"
    COMMENT "Creating FilmOverlook.ofx.bundle"
)
