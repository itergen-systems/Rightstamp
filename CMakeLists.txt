# Copyright (c) 2026 Itergen Systems Ltd.
# SPDX-License-Identifier: Apache-2.0
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     https://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

cmake_minimum_required(VERSION 3.25)

option(RIGHTSTAMP_BUILD_TESTS "Build the Rightstamp test suite" ON)
option(RIGHTSTAMP_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(RIGHTSTAMP_STATIC_STDLIB "Link libstdc++ and libgcc statically on Linux" OFF)
set(RIGHTSTAMP_VERSION_OVERRIDE "" CACHE STRING "Override embedded Rightstamp version (e.g. from release tag)")

if(RIGHTSTAMP_BUILD_TESTS)
	list(APPEND VCPKG_MANIFEST_FEATURES "tests")
endif()

if(VCPKG_TARGET_TRIPLET MATCHES "-static$" AND NOT DEFINED CMAKE_MSVC_RUNTIME_LIBRARY)
	set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/resolveVersion.cmake")
rightstamp_resolve_version(
	SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}"
	OVERRIDE "${RIGHTSTAMP_VERSION_OVERRIDE}"
	FALLBACK "0.1.0"
	OUT_CMAKE_VERSION RIGHTSTAMP_CMAKE_VERSION
	OUT_FULL_VERSION RIGHTSTAMP_FULL_VERSION
)

project(Rightstamp
	VERSION "${RIGHTSTAMP_CMAKE_VERSION}"
	DESCRIPTION "IDE-agnostic copyright header automation for git repositories"
	LANGUAGES CXX
)

message(STATUS "Rightstamp version: ${RIGHTSTAMP_FULL_VERSION} (CMake project version: ${PROJECT_VERSION})")

if(EXISTS "${PROJECT_SOURCE_DIR}/.git/HEAD")
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/.git/HEAD")
endif()
if(EXISTS "${PROJECT_SOURCE_DIR}/.git/packed-refs")
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/.git/packed-refs")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

add_library(rightstamp_warnings INTERFACE)
if(MSVC)
	target_compile_options(rightstamp_warnings INTERFACE
		/W4
		/permissive-
		/utf-8
		/Zc:__cplusplus
		$<$<BOOL:${RIGHTSTAMP_WARNINGS_AS_ERRORS}>:/WX>
	)
else()
	target_compile_options(rightstamp_warnings INTERFACE
		-Wall
		-Wextra
		-Wpedantic
		-Wconversion
		-Wsign-conversion
		-Wshadow
		-Wnon-virtual-dtor
		$<$<BOOL:${RIGHTSTAMP_WARNINGS_AS_ERRORS}>:-Werror>
	)
endif()

# Embeds res/rightstamp.manifest, which makes UTF-8 the process code page. Git reports file names
# in UTF-8 and the code passes them through narrow strings, so every executable that runs the
# library on Windows needs it. The MSVC linker merges a .manifest source into the one it embeds.
function(rightstamp_use_utf8_code_page TARGET_NAME)
    if (MSVC)
        target_sources("${TARGET_NAME}" PRIVATE "${PROJECT_SOURCE_DIR}/res/rightstamp.manifest")
    endif ()
endfunction()

find_package(re2 CONFIG REQUIRED)
find_package(tomlplusplus CONFIG REQUIRED)

add_subdirectory(src)

include(CTest)
if(RIGHTSTAMP_BUILD_TESTS AND BUILD_TESTING)
	add_subdirectory(tests)
endif()
