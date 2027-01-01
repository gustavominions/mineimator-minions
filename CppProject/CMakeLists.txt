cmake_minimum_required(VERSION 3.18)

if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_CURRENT_BINARY_DIR)
	message(FATAL_ERROR "Use a separate build directory: cmake -S CppProject -B build")
endif()

# Toolchain-affecting settings established before project()
set(PROJECT_CONFIGURATION_TYPES "Debug;RelWithDebInfo;Release")
if(CMAKE_GENERATOR MATCHES "^Visual Studio")
	set(PROJECT_CONFIGURATION_TYPES "Debug;DebugGL;RelWithDebInfo;RelWithDebInfoGL;Release")
endif()
get_property(IS_MULTI_CONFIG GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(IS_MULTI_CONFIG)
	set(CMAKE_CONFIGURATION_TYPES "${PROJECT_CONFIGURATION_TYPES}" CACHE STRING "Supported build configurations" FORCE)
else()
	if(NOT DEFINED CMAKE_BUILD_TYPE OR CMAKE_BUILD_TYPE STREQUAL "")
		set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
	endif()
	set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS "${PROJECT_CONFIGURATION_TYPES}")
endif()

if(CMAKE_HOST_WIN32)
	cmake_policy(SET CMP0091 NEW)
elseif(CMAKE_HOST_APPLE)
	if(CMAKE_GENERATOR STREQUAL "Xcode")
		set(CMAKE_SUPPRESS_REGENERATION ON)
	endif()
	if(NOT DEFINED CMAKE_OSX_ARCHITECTURES OR CMAKE_OSX_ARCHITECTURES STREQUAL "")
		execute_process(COMMAND uname -m
			OUTPUT_VARIABLE CMAKE_OSX_ARCHITECTURES
			OUTPUT_STRIP_TRAILING_WHITESPACE)
	endif()
	if(NOT CMAKE_OSX_ARCHITECTURES MATCHES "^(x86_64|arm64)$")
		message(FATAL_ERROR
			"CMAKE_OSX_ARCHITECTURES must contain one architecture: x86_64 or arm64")
	endif()
	set(CMAKE_OSX_ARCHITECTURES "${CMAKE_OSX_ARCHITECTURES}"
		CACHE STRING "macOS target architecture" FORCE)
	if(NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET OR CMAKE_OSX_DEPLOYMENT_TARGET STREQUAL "")
		if(CMAKE_OSX_ARCHITECTURES STREQUAL "arm64")
			set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0")
		else()
			set(CMAKE_OSX_DEPLOYMENT_TARGET "10.15")
		endif()
	endif()
	if(CMAKE_OSX_ARCHITECTURES STREQUAL "arm64"
		AND CMAKE_OSX_DEPLOYMENT_TARGET VERSION_LESS "11.0")
		message(FATAL_ERROR "arm64 requires CMAKE_OSX_DEPLOYMENT_TARGET 11.0 or newer")
	endif()
	set(CMAKE_OSX_DEPLOYMENT_TARGET "${CMAKE_OSX_DEPLOYMENT_TARGET}"
		CACHE STRING "Minimum supported macOS version" FORCE)
else()
	if(NOT DEFINED CMAKE_CXX_COMPILER AND NOT DEFINED ENV{CXX} AND NOT DEFINED CMAKE_TOOLCHAIN_FILE)
		set(CMAKE_CXX_COMPILER clang++ CACHE FILEPATH "Linux C++ compiler")
	endif()
endif()

project(Mine-imator LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CLANG21_WARNING_SUPPRESSIONS)
set_property(GLOBAL PROPERTY USE_FOLDERS ON)
get_filename_component(REPO_DIR
	"${CMAKE_CURRENT_SOURCE_DIR}/.."
	ABSOLUTE
)

# Third-party source and Qt installation roots
if(NOT DEFINED DEV_DIR)
	if(DEFINED ENV{DEV_DIR})
		set(DEV_DIR "$ENV{DEV_DIR}" CACHE PATH "Third-party development directory")
	else()
		message(FATAL_ERROR "DEV_DIR is not set. Define the environment variable or pass -DDEV_DIR=<path>.")
	endif()
endif()
file(TO_CMAKE_PATH "${DEV_DIR}" DEV_DIR)
message(STATUS "DEV_DIR = ${DEV_DIR}")

set(QT_BASE_DIR "${DEV_DIR}/Qt/5.15.19")
set(QT_INSTALL_DIR "${QT_BASE_DIR}/install")
set(QT_SOURCE_DIR "${QT_BASE_DIR}/qt5")
set(LIBZIP_SOURCE_DIR "${DEV_DIR}/Libzip/libzip-1.11.4")
set(FFMPEG_SOURCE_DIR "${DEV_DIR}/FFmpeg/ffmpeg-5.1.10")
set(MINEIMATOR_MEDIA_ROOT "" CACHE PATH "Source-built FFmpeg and x264 package (include and lib directories)")
set(FFMPEG_INCLUDE_DIR "${FFMPEG_SOURCE_DIR}")
if(NOT "${MINEIMATOR_MEDIA_ROOT}" STREQUAL "")
	if(NOT IS_ABSOLUTE "${MINEIMATOR_MEDIA_ROOT}" OR NOT IS_DIRECTORY "${MINEIMATOR_MEDIA_ROOT}")
		message(FATAL_ERROR "MINEIMATOR_MEDIA_ROOT must be an existing absolute directory")
	endif()
	set(FFMPEG_INCLUDE_DIR "${MINEIMATOR_MEDIA_ROOT}/include")
endif()
set(OPENAL_SOURCE_DIR "${DEV_DIR}/OpenAL/openal-soft-1.24.3")
set(ZSTD_SOURCE_DIR "${DEV_DIR}/Zstd/zstd-1.5.7")

set(ASSET_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Asset")
set(GM_SHADERS_DIR "${ASSET_SOURCE_DIR}/Shaders")
set(INSTALL_DIR "${REPO_DIR}/install")

# Enable sccache compiler launcher automatically when available
option(USE_SCCACHE "Use sccache to cache C/C++ compilations" ON)
if(USE_SCCACHE AND NOT CMAKE_CXX_COMPILER_LAUNCHER)
	find_program(SCCACHE_PROGRAM sccache)
	if(SCCACHE_PROGRAM)
		message(STATUS "Using sccache = ${SCCACHE_PROGRAM}")
		set(CMAKE_C_COMPILER_LAUNCHER "${SCCACHE_PROGRAM}")
		set(CMAKE_CXX_COMPILER_LAUNCHER "${SCCACHE_PROGRAM}")
	endif()
endif()

if(WIN32 AND CMAKE_GENERATOR_PLATFORM STREQUAL "Win32")
	set(WINDOWS_ARCH "Win32")
	set(EXTERNAL_PLATFORM_DIR "${CMAKE_CURRENT_SOURCE_DIR}/External/Win32")
	set(QT_INSTALL_DIR "${QT_BASE_DIR}-Win32/install")
	set(QT_SOURCE_DIR "${QT_BASE_DIR}-Win32/qt5")
	set(INSTALL_DIR "${REPO_DIR}/install-Win32")
elseif(WIN32)
	set(WINDOWS_ARCH "x64")
	set(EXTERNAL_PLATFORM_DIR "${CMAKE_CURRENT_SOURCE_DIR}/External/Win64")
elseif(APPLE)
	if(CMAKE_OSX_ARCHITECTURES STREQUAL "arm64")
		set(EXTERNAL_PLATFORM_DIR "${CMAKE_CURRENT_SOURCE_DIR}/External/Mac-arm64")
		set(QT_INSTALL_DIR "${QT_BASE_DIR}-arm64/install")
		set(QT_SOURCE_DIR "${QT_BASE_DIR}-arm64/qt5")
		set(INSTALL_DIR "${REPO_DIR}/install-arm64")
	else()
		set(EXTERNAL_PLATFORM_DIR "${CMAKE_CURRENT_SOURCE_DIR}/External/Mac")
	endif()
	execute_process(COMMAND brew --prefix libomp
		RESULT_VARIABLE LIBOMP_RESULT
		OUTPUT_VARIABLE LIBOMP_PREFIX OUTPUT_STRIP_TRAILING_WHITESPACE)
	if(NOT LIBOMP_RESULT EQUAL 0 OR NOT EXISTS "${LIBOMP_PREFIX}/include/omp.h")
		message(FATAL_ERROR "Homebrew libomp was not found")
	endif()
	if(CMAKE_OSX_ARCHITECTURES STREQUAL "x86_64")
		set(OPENMP_RUNTIME_LIBRARY "${EXTERNAL_PLATFORM_DIR}/libomp.dylib")
		set(OPENMP_LINKED_LIBRARY "/usr/local/opt/libomp/lib/libomp.dylib")
	else()
		set(OPENMP_RUNTIME_LIBRARY "${LIBOMP_PREFIX}/lib/libomp.dylib")
		set(OPENMP_LINKED_LIBRARY "${OPENMP_RUNTIME_LIBRARY}")
	endif()
	if(NOT EXISTS "${OPENMP_RUNTIME_LIBRARY}")
		message(FATAL_ERROR "OpenMP runtime was not found at ${OPENMP_RUNTIME_LIBRARY}")
	endif()
	set(OpenMP_libomp_LIBRARY "${OPENMP_RUNTIME_LIBRARY}" CACHE FILEPATH "" FORCE)
	set(OpenMP_CXX_INCLUDE_DIR "${LIBOMP_PREFIX}/include" CACHE PATH "" FORCE)
else()
	set(EXTERNAL_PLATFORM_DIR "${CMAKE_CURRENT_SOURCE_DIR}/External/Linux")
	if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 21)
		list(APPEND CLANG21_WARNING_SUPPRESSIONS -Wno-nontrivial-memcall)
	endif()
endif()

message(STATUS "External libraries = ${EXTERNAL_PLATFORM_DIR}")
message(STATUS "Qt installation = ${QT_INSTALL_DIR}")

# RelWithDebInfo configuration
if(MSVC)
	set(RELWITHDEBINFO_CXX_FLAGS "${CMAKE_CXX_FLAGS_RELEASE} /Zi")
	set(RELWITHDEBINFO_LINKER_FLAGS
		"${CMAKE_EXE_LINKER_FLAGS_RELEASE} /DEBUG:FULL /OPT:REF /OPT:ICF")
else()
	set(RELWITHDEBINFO_CXX_FLAGS "${CMAKE_CXX_FLAGS_RELEASE} -g")
	set(RELWITHDEBINFO_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS_RELEASE}")
endif()
set(CMAKE_CXX_FLAGS_RELWITHDEBINFO "${RELWITHDEBINFO_CXX_FLAGS}"
	CACHE STRING "C++ flags for RelWithDebInfo" FORCE)
set(CMAKE_EXE_LINKER_FLAGS_RELWITHDEBINFO "${RELWITHDEBINFO_LINKER_FLAGS}"
	CACHE STRING "Executable linker flags for RelWithDebInfo" FORCE)
if(CMAKE_GENERATOR MATCHES "^Visual Studio")
	set(CMAKE_MAP_IMPORTED_CONFIG_DEBUGGL "Release;")
	set(CMAKE_MAP_IMPORTED_CONFIG_RELWITHDEBINFOGL "Release;")
endif()

if(NOT IS_DIRECTORY "${QT_INSTALL_DIR}")
	message(FATAL_ERROR "Qt installation not found at ${QT_INSTALL_DIR}; run Setup with the Qt action first.")
endif()

set(REQUIRED_FILES
	"${QT_INSTALL_DIR}/include/QtZlib/zlib.h"
	"${QT_SOURCE_DIR}/qtbase/src/3rdparty/freetype/include/ft2build.h"
	"${LIBZIP_SOURCE_DIR}/lib/zip.h"
	"${FFMPEG_INCLUDE_DIR}/libavcodec/avcodec.h"
	"${FFMPEG_INCLUDE_DIR}/libavformat/avformat.h"
	"${FFMPEG_INCLUDE_DIR}/libswresample/swresample.h"
	"${FFMPEG_INCLUDE_DIR}/libswscale/swscale.h"
	"${OPENAL_SOURCE_DIR}/include/AL/al.h"
	"${ZSTD_SOURCE_DIR}/lib/zstd.h"
	"${CMAKE_CURRENT_SOURCE_DIR}/Generated/Scripts.hpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/Generated/GmlFunc.hpp"
)
set(MEDIA_LIBRARY_DIR "${EXTERNAL_PLATFORM_DIR}")
if(NOT "${MINEIMATOR_MEDIA_ROOT}" STREQUAL "")
	set(MEDIA_LIBRARY_DIR "${MINEIMATOR_MEDIA_ROOT}/lib")
	list(APPEND REQUIRED_FILES "${FFMPEG_INCLUDE_DIR}/libavutil/avconfig.h")
endif()
set(MEDIA_LIBRARY_NAMES libavformat.a libavcodec.a libswresample.a libswscale.a libavutil.a)
if(WIN32)
	set(EXTERNAL_LIBRARY_NAMES zip.lib OpenAL32.lib zstd_static.lib)
	list(APPEND MEDIA_LIBRARY_NAMES libx264.lib)
else()
	set(EXTERNAL_LIBRARY_NAMES libzip.a libopenal.a libzstd.a)
	list(APPEND MEDIA_LIBRARY_NAMES libx264.a)
endif()
set(EXTERNAL_LIBRARIES)
foreach(ARCHIVE IN LISTS EXTERNAL_LIBRARY_NAMES)
	list(APPEND EXTERNAL_LIBRARIES "${EXTERNAL_PLATFORM_DIR}/${ARCHIVE}")
endforeach()
foreach(ARCHIVE IN LISTS MEDIA_LIBRARY_NAMES)
	list(APPEND EXTERNAL_LIBRARIES "${MEDIA_LIBRARY_DIR}/${ARCHIVE}")
endforeach()
message(STATUS "Media headers = ${FFMPEG_INCLUDE_DIR}")
message(STATUS "Media libraries = ${MEDIA_LIBRARY_DIR}")
list(APPEND REQUIRED_FILES ${EXTERNAL_LIBRARIES})
set(MISSING_FILES)
foreach(REQUIRED_FILE IN LISTS REQUIRED_FILES)
	if(NOT EXISTS "${REQUIRED_FILE}")
		list(APPEND MISSING_FILES "${REQUIRED_FILE}")
	endif()
endforeach()
if(MISSING_FILES)
	list(JOIN MISSING_FILES "\n  " MISSING_FILE_LIST)
	message(FATAL_ERROR "Missing build inputs:\n  ${MISSING_FILE_LIST}\nRun Setup Sources to extract headers and the relevant library setup actions to build missing archives.")
endif()

# Find Qt package
find_package(Qt5 5.15.19 EXACT CONFIG REQUIRED COMPONENTS Widgets Gui Network
	PATHS "${QT_INSTALL_DIR}"
	NO_DEFAULT_PATH)
if(NOT TARGET Qt5::GuiPrivate)
	message(FATAL_ERROR "Qt Gui private headers were not installed at ${QT_INSTALL_DIR}.")
endif()
set_property(GLOBAL PROPERTY AUTOGEN_SOURCE_GROUP "QtGenerated")
set_property(GLOBAL PROPERTY AUTOGEN_TARGETS_FOLDER "CMakePredefinedTargets")
set(CMAKE_AUTORCC OFF)
set(CMAKE_AUTOUIC OFF)

# Find OpenMP
find_package(OpenMP REQUIRED COMPONENTS CXX)

# Discover sprites, shaders, and compiled D3D11 bytecode directly from CppProject/Asset
file(GLOB_RECURSE ASSET_SPRITE_FILES CONFIGURE_DEPENDS LIST_DIRECTORIES FALSE
	"${ASSET_SOURCE_DIR}/Sprites/*.png"
)
list(SORT ASSET_SPRITE_FILES)

file(GLOB_RECURSE SHADER_FILES CONFIGURE_DEPENDS LIST_DIRECTORIES FALSE
	"${ASSET_SOURCE_DIR}/Shaders/*.vsh"
	"${ASSET_SOURCE_DIR}/Shaders/*.fsh"
	"${ASSET_SOURCE_DIR}/Shaders/*.gsh.hlsl"
	"${ASSET_SOURCE_DIR}/Shaders/*.gsh.glsl"
)
list(SORT SHADER_FILES)

file(GLOB_RECURSE D3D_SHADER_FILES CONFIGURE_DEPENDS LIST_DIRECTORIES FALSE
	"${ASSET_SOURCE_DIR}/Shaders/*.d3d"
)
list(SORT D3D_SHADER_FILES)

# Assemble embedded Qt resource entries
set(ASSET_RESOURCE_ENTRIES)
foreach(SPRITE_FILE IN LISTS ASSET_SPRITE_FILES)
	get_filename_component(SPRITE_NAME "${SPRITE_FILE}" NAME)
	list(APPEND ASSET_RESOURCE_ENTRIES "${SPRITE_FILE}|Sprites/${SPRITE_NAME}")
endforeach()
foreach(SHADER_FILE IN LISTS SHADER_FILES)
	get_filename_component(SHADER_NAME "${SHADER_FILE}" NAME)
	list(APPEND ASSET_RESOURCE_ENTRIES "${SHADER_FILE}|Shaders/${SHADER_NAME}")
endforeach()
foreach(D3D_SHADER_FILE IN LISTS D3D_SHADER_FILES)
	file(RELATIVE_PATH D3D_SHADER_ALIAS "${ASSET_SOURCE_DIR}" "${D3D_SHADER_FILE}")
	file(TO_CMAKE_PATH "${D3D_SHADER_ALIAS}" D3D_SHADER_ALIAS)
	list(APPEND ASSET_RESOURCE_ENTRIES "${D3D_SHADER_FILE}|${D3D_SHADER_ALIAS}")
endforeach()

set(IDE_ONLY_FILES ${SHADER_FILES})
set_source_files_properties(${IDE_ONLY_FILES} PROPERTIES HEADER_FILE_ONLY TRUE)
source_group("CppProject/Asset/Shaders" FILES ${SHADER_FILES})

# Generate index file
set(QT_INDEX_FILE "${CMAKE_CURRENT_BINARY_DIR}/index.qrc")
set(INDEX_XML "<!-- Auto-generated by CMake; do not edit. -->\n<RCC>\n\t<qresource prefix=\"/\">")

set(ASSET_RESOURCE_ALIASES)
foreach(ASSET_RESOURCE_ENTRY IN LISTS ASSET_RESOURCE_ENTRIES)
	string(REPLACE "|" ";" ASSET_RESOURCE_PARTS "${ASSET_RESOURCE_ENTRY}")
	list(GET ASSET_RESOURCE_PARTS 0 ASSET_FILE)
	list(GET ASSET_RESOURCE_PARTS 1 ASSET_ALIAS)
	if(ASSET_ALIAS IN_LIST ASSET_RESOURCE_ALIASES)
		message(FATAL_ERROR "Duplicate Qt resource alias: ${ASSET_ALIAS}")
	endif()
	list(APPEND ASSET_RESOURCE_ALIASES "${ASSET_ALIAS}")
	file(TO_CMAKE_PATH "${ASSET_FILE}" ASSET_FILE_CMAKE)
	foreach(XML_VALUE ASSET_ALIAS ASSET_FILE_CMAKE)
		string(REPLACE "&" "&amp;" ${XML_VALUE} "${${XML_VALUE}}")
		string(REPLACE "<" "&lt;" ${XML_VALUE} "${${XML_VALUE}}")
		string(REPLACE ">" "&gt;" ${XML_VALUE} "${${XML_VALUE}}")
		string(REPLACE "\"" "&quot;" ${XML_VALUE} "${${XML_VALUE}}")
	endforeach()
	string(APPEND INDEX_XML "\n\t\t<file alias=\"${ASSET_ALIAS}\">${ASSET_FILE_CMAKE}</file>")
endforeach()
string(APPEND INDEX_XML "\n\t</qresource>\n</RCC>\n")
if(EXISTS "${QT_INDEX_FILE}")
	file(READ "${QT_INDEX_FILE}" PREVIOUS_INDEX_XML)
endif()
if(NOT INDEX_XML STREQUAL PREVIOUS_INDEX_XML)
	file(WRITE "${QT_INDEX_FILE}" "${INDEX_XML}")
endif()

set(RESOURCE_SOURCES "${CMAKE_CURRENT_BINARY_DIR}/qrc_index.cpp")
add_custom_command(
	OUTPUT "${RESOURCE_SOURCES}"
	COMMAND Qt5::rcc --name index --output "${RESOURCE_SOURCES}" "${QT_INDEX_FILE}"
	DEPENDS "${QT_INDEX_FILE}" ${ASSET_SPRITE_FILES} ${SHADER_FILES} ${D3D_SHADER_FILES}
	VERBATIM
)

# CONFIGURE_DEPENDS retains automatic source discovery while making additions
# visible to CMake without a manual reconfigure.
file(GLOB PROJECT_SOURCES CONFIGURE_DEPENDS LIST_DIRECTORIES FALSE
	"${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/*.hpp"
)
foreach(SOURCE_DIR Animation Asset Function Generated Gml Library Mcp Render Type World)
	file(GLOB_RECURSE DIRECTORY_SOURCES CONFIGURE_DEPENDS LIST_DIRECTORIES FALSE
		"${CMAKE_CURRENT_SOURCE_DIR}/${SOURCE_DIR}/*.cpp"
		"${CMAKE_CURRENT_SOURCE_DIR}/${SOURCE_DIR}/*.hpp"
	)
	list(APPEND PROJECT_SOURCES ${DIRECTORY_SOURCES})
endforeach()
source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" PREFIX "CppProject" FILES ${PROJECT_SOURCES})
source_group("QtGenerated" REGULAR_EXPRESSION "[/\\\\]Qt5[^/\\\\]*_Import\\.cpp$")
source_group("QtGenerated" FILES ${RESOURCE_SOURCES})

if(WIN32)
	set(APP_ICON_RESOURCE "${CMAKE_CURRENT_SOURCE_DIR}/Asset/Icons/appicon.rc")
	source_group("CppProject/Asset/Icons" FILES "${APP_ICON_RESOURCE}")
endif()

add_executable(${PROJECT_NAME}
	${PROJECT_SOURCES}
	${IDE_ONLY_FILES}
	${RESOURCE_SOURCES}
	${APP_ICON_RESOURCE}
)

# World.hpp declares Qt objects for signals and slots
set_property(TARGET ${PROJECT_NAME} PROPERTY AUTOMOC OFF)
qt5_wrap_cpp(WORLD_MOC_SOURCES
	"${CMAKE_CURRENT_SOURCE_DIR}/World/World.hpp"
	TARGET ${PROJECT_NAME}
)
target_sources(${PROJECT_NAME} PRIVATE ${WORLD_MOC_SOURCES})

option(MINEIMATOR_WORLD_LIFECYCLE_TEST "Build the editor world lifecycle test driver" OFF)
if(MINEIMATOR_WORLD_LIFECYCLE_TEST)
	target_sources(${PROJECT_NAME} PRIVATE "${REPO_DIR}/tests/world_lifecycle.cpp" "${REPO_DIR}/tests/grade_file_ui.cpp" "${REPO_DIR}/tests/material_graph_ui.cpp" "${REPO_DIR}/tests/camera_lens_ui.cpp" "${REPO_DIR}/tests/material_map_inspector_ui.cpp")
	target_compile_definitions(${PROJECT_NAME} PRIVATE MINEIMATOR_WORLD_LIFECYCLE_TEST=1)
endif()
source_group("QtGenerated" FILES ${WORLD_MOC_SOURCES})

# Precompiled header for Common.hpp (also force-included across all TUs)
target_precompile_headers(${PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Common.hpp")
set_source_files_properties(${RESOURCE_SOURCES} ${WORLD_MOC_SOURCES} PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
if(MSVC)
	set_source_files_properties(${RESOURCE_SOURCES} ${WORLD_MOC_SOURCES} PROPERTIES COMPILE_OPTIONS "/FI${CMAKE_CURRENT_SOURCE_DIR}/Common.hpp")
else()
	set_source_files_properties(${RESOURCE_SOURCES} ${WORLD_MOC_SOURCES} PROPERTIES COMPILE_OPTIONS "-include;${CMAKE_CURRENT_SOURCE_DIR}/Common.hpp")
endif()
target_include_directories(${PROJECT_NAME} PRIVATE
	"${CMAKE_CURRENT_SOURCE_DIR}"
	"${QT_INSTALL_DIR}/include/QtZlib"
	"${CMAKE_CURRENT_SOURCE_DIR}/External/Sources"
	"${LIBZIP_SOURCE_DIR}/lib"
	"${OPENAL_SOURCE_DIR}/include"
	"${ZSTD_SOURCE_DIR}/lib"
	"${QT_SOURCE_DIR}/qtbase/src/3rdparty/freetype/include"
)

if(NOT "${MINEIMATOR_MEDIA_ROOT}" STREQUAL "")
	target_include_directories(${PROJECT_NAME} BEFORE PRIVATE "${FFMPEG_INCLUDE_DIR}")
elseif(APPLE)
	# Fix FFmpeg include issue with VERSION
	target_compile_options(${PROJECT_NAME} PRIVATE
		"SHELL:-idirafter \"${FFMPEG_INCLUDE_DIR}\""
	)
else()
	target_include_directories(${PROJECT_NAME} PRIVATE
		"${FFMPEG_INCLUDE_DIR}"
	)
endif()

target_compile_definitions(${PROJECT_NAME} PRIVATE
	"BUILD_FOLDER=QString(\"${CMAKE_BINARY_DIR}\"\)"
	"PROJECT_NAME=\"${PROJECT_NAME}\""
	"ASSETS_DIR=\"${ASSET_SOURCE_DIR}\""
	"GM_SHADERS_DIR=\"${GM_SHADERS_DIR}\""
	"DEBUG_MODE=$<IF:$<CONFIG:Debug>,1,0>"
	"RELEASE_MODE=$<IF:$<CONFIG:Release>,1,0>"
	"OPTIMIZED=$<IF:$<OR:$<CONFIG:RelWithDebInfo>,$<CONFIG:Release>>,1,0>"
)
add_library(minions_lz4 STATIC External/Sources/Lz4/lz4.c)
target_include_directories(minions_lz4 PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/External/Sources/Lz4")
if(MSVC)
	set_property(TARGET minions_lz4 PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")
endif()
target_link_libraries(${PROJECT_NAME} PRIVATE OpenMP::OpenMP_CXX minions_lz4)

if(WIN32)
	message(STATUS "Windows platform (${WINDOWS_ARCH})")
	set_property(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" PROPERTY VS_STARTUP_PROJECT ${PROJECT_NAME})

	# Qt and the bundled static libraries are built against the static MSVC CRT
	set_property(TARGET ${PROJECT_NAME} PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")
	if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
		target_compile_options(${PROJECT_NAME} PRIVATE
			/bigobj
			/arch:AVX2
			/clang:-Wno-nontrivial-memcall
			/clang:-Wno-unused-value
			/clang:-Wno-parentheses
			/clang:-Wno-logical-op-parentheses
			/clang:-Wno-switch
			/clang:-Wno-dangling-else
			/clang:-Wno-deprecated-declarations
			/clang:-Wno-ignored-attributes
			/clang:-Wno-macro-redefined
			/clang:-Wno-unknown-pragmas
			/clang:-Wno-tautological-compare
			/clang:-Wno-microsoft-enum-value
		)
	else()
		target_compile_options(${PROJECT_NAME} PRIVATE /MP /bigobj)
	endif()
	target_compile_definitions(${PROJECT_NAME} PRIVATE OS_WINDOWS)
	if(MSVC)
		if(SCCACHE_PROGRAM OR CMAKE_CXX_COMPILER_LAUNCHER)
			target_compile_options(${PROJECT_NAME} PRIVATE "$<$<CONFIG:Release>:/Z7>")
		else()
			target_compile_options(${PROJECT_NAME} PRIVATE "$<$<CONFIG:Release>:/Zi>")
		endif()
		target_link_options(${PROJECT_NAME} PRIVATE "$<$<CONFIG:Release>:/DEBUG:FULL>")
	endif()

	target_link_libraries(${PROJECT_NAME} PRIVATE
		Advapi32
		${EXTERNAL_LIBRARIES}
		Mf
		Mfplat
		mfuuid
		strmiids
		Avrt
		d3d11
		dbghelp
		"$<$<OR:$<CONFIG:Debug>,$<CONFIG:RelWithDebInfo>>:d3dcompiler>"
	)
	target_link_options(${PROJECT_NAME} PRIVATE
		"$<$<OR:$<CONFIG:Debug>,$<CONFIG:RelWithDebInfo>>:/IGNORE:4099>"
	)
	
	# Toggle console
	set_property(TARGET ${PROJECT_NAME} PROPERTY WIN32_EXECUTABLE "$<CONFIG:Release>")

	# Set working directories
	set_property(TARGET ${PROJECT_NAME} PROPERTY RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}")
	set_property(TARGET ${PROJECT_NAME} PROPERTY VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_BINARY_DIR}")

	# GL configurations only launch an existing Debug or RelWithDebInfo executable
	if(CMAKE_GENERATOR MATCHES "^Visual Studio")
		set_target_properties(${PROJECT_NAME} PROPERTIES
			VS_GLOBAL_ForceImportAfterCppTargets "${CMAKE_CURRENT_SOURCE_DIR}/LaunchGL.targets"
			VS_DEBUGGER_COMMAND "$<$<CONFIG:DebugGL>:${CMAKE_BINARY_DIR}/Debug/${PROJECT_NAME}${CMAKE_EXECUTABLE_SUFFIX}>$<$<CONFIG:RelWithDebInfoGL>:${CMAKE_BINARY_DIR}/RelWithDebInfo/${PROJECT_NAME}${CMAKE_EXECUTABLE_SUFFIX}>"
			VS_DEBUGGER_COMMAND_ARGUMENTS "$<$<OR:$<CONFIG:DebugGL>,$<CONFIG:RelWithDebInfoGL>>:--gfx gl>"
		)
	endif()
else()
	target_compile_options(${PROJECT_NAME} PRIVATE
		-Wall
		-Wno-overloaded-virtual
		-Wno-parentheses
		"$<$<CXX_COMPILER_ID:Clang,AppleClang>:-Wno-reorder-ctor>"
		"$<$<CXX_COMPILER_ID:Clang,AppleClang>:-Wno-sometimes-uninitialized>"
		-Wno-switch
		-Wno-unknown-pragmas
		${CLANG21_WARNING_SUPPRESSIONS}
	)
	target_compile_definitions(${PROJECT_NAME} PRIVATE OS_UNIX)

	# Static-library order matters to GNU-family linkers: dependants precede the
	# archives that satisfy them
	target_link_libraries(${PROJECT_NAME} PRIVATE
		${EXTERNAL_LIBRARIES}
	)

	if(APPLE)
		message(STATUS "macOS platform")
		target_compile_definitions(${PROJECT_NAME} PRIVATE OS_MAC GL_SILENCE_DEPRECATION)
		set_target_properties(${PROJECT_NAME} PROPERTIES
			CXX_VISIBILITY_PRESET hidden
			VISIBILITY_INLINES_HIDDEN YES
			BUILD_RPATH "@loader_path/Data/Libraries"
			INSTALL_RPATH "@loader_path/Data/Libraries"
			XCODE_GENERATE_SCHEME TRUE
		)

		find_library(ICONV_LIBRARY iconv REQUIRED)
		find_library(AUDIO_TOOLBOX_FRAMEWORK AudioToolbox REQUIRED)
		find_library(CORE_AUDIO_FRAMEWORK CoreAudio REQUIRED)
		find_library(CORE_GRAPHICS_FRAMEWORK CoreGraphics REQUIRED)
		target_link_libraries(${PROJECT_NAME} PRIVATE
			${ICONV_LIBRARY}
			${AUDIO_TOOLBOX_FRAMEWORK}
			${CORE_AUDIO_FRAMEWORK}
			${CORE_GRAPHICS_FRAMEWORK}
		)

		message(STATUS "OpenMP runtime = ${OPENMP_RUNTIME_LIBRARY}")
	else()
		message(STATUS "Linux platform")
		set_target_properties(${PROJECT_NAME} PROPERTIES
			BUILD_RPATH "$ORIGIN/Data/Libraries"
			INSTALL_RPATH "$ORIGIN/Data/Libraries"
		)
	endif()
endif()

target_link_libraries(${PROJECT_NAME} PRIVATE
	Qt5::Widgets
	Qt5::Gui
	Qt5::GuiPrivate
	Qt5::Network
)

# Copy datafiles from Assets into build folder for developer configurations
set(DATAFILES_SOURCE_DIR "${REPO_DIR}/Assets")
if(WIN32)
	set(DATAFILES_OUTPUT_DIR "${CMAKE_BINARY_DIR}")
else()
	set(DATAFILES_OUTPUT_DIR "$<TARGET_FILE_DIR:${PROJECT_NAME}>")
endif()

add_custom_command(
	TARGET ${PROJECT_NAME} POST_BUILD
	COMMAND "${CMAKE_COMMAND}" -E
		"$<IF:$<CONFIG:Release>,echo,copy_directory>"
		"$<$<NOT:$<CONFIG:Release>>:${DATAFILES_SOURCE_DIR}>"
		"$<$<NOT:$<CONFIG:Release>>:${DATAFILES_OUTPUT_DIR}>"
	VERBATIM
)

# Installation layout
if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
	set(CMAKE_INSTALL_PREFIX "${INSTALL_DIR}/Mine-imator"
		CACHE PATH "Mine-imator installation directory" FORCE)
endif()
install(TARGETS ${PROJECT_NAME}
	RUNTIME DESTINATION "."
	BUNDLE DESTINATION "."
)
install(DIRECTORY
	"${DATAFILES_SOURCE_DIR}/Data"
	"${DATAFILES_SOURCE_DIR}/Particles"
	"${DATAFILES_SOURCE_DIR}/Schematics"
	DESTINATION "."
	PATTERN "Libraries" EXCLUDE
)
install(DIRECTORY DESTINATION "Skins")
install(DIRECTORY DESTINATION "Packs")
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/External/Sources/Lz4/LICENSE" DESTINATION "Data/Libraries" RENAME "LICENSE.lz4")

if(WIN32)
	set_target_properties(${PROJECT_NAME} PROPERTIES OUTPUT_NAME "Mine-imator Minions")
	install(FILES "${EXTERNAL_PLATFORM_DIR}/vcomp140.dll" DESTINATION ".")
	install(DIRECTORY DESTINATION "Projects")
elseif(APPLE)
	install(FILES "${OPENMP_RUNTIME_LIBRARY}" DESTINATION "Data/Libraries" RENAME "libomp.dylib")
	set(OPENMP_INSTALLED_EXECUTABLE "\${CMAKE_INSTALL_PREFIX}/Mine-imator")
	install(CODE
		"execute_process(
			COMMAND \"${CMAKE_INSTALL_NAME_TOOL}\"
				-change
				\"${OPENMP_LINKED_LIBRARY}\"
				\"@executable_path/Data/Libraries/libomp.dylib\"
				\"${OPENMP_INSTALLED_EXECUTABLE}\"
				RESULT_VARIABLE OPENMP_PATCH_RESULT
		)
		if(NOT OPENMP_PATCH_RESULT EQUAL 0)
			message(FATAL_ERROR \"Could not patch the installed OpenMP library path\")
		endif()"
	)
else()
	install(DIRECTORY "${EXTERNAL_PLATFORM_DIR}/" DESTINATION "Data/Libraries"
		FILES_MATCHING PATTERN "*.so*"
	)
endif()

include(CTest)
if(BUILD_TESTING)
	add_subdirectory("${REPO_DIR}/tests" "${CMAKE_CURRENT_BINARY_DIR}/unit-tests")
	add_test(NAME cli_headless_exit COMMAND "$<TARGET_FILE:${PROJECT_NAME}>" --ignore-gamingoverlay)
	find_package(Python3 COMPONENTS Interpreter)
	if(Python3_Interpreter_FOUND)
		add_test(NAME mcp_stdio
			COMMAND "${Python3_EXECUTABLE}" "${REPO_DIR}/tests/mcp_stdio.py" "$<TARGET_FILE:${PROJECT_NAME}>")
		set_tests_properties(mcp_stdio PROPERTIES TIMEOUT 45)
	endif()
endif()
