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

add_subdirectory(util)
add_subdirectory(style)
add_subdirectory(templating)
add_subdirectory(document)
add_subdirectory(git)
add_subdirectory(config)
add_subdirectory(cli)
add_subdirectory(self)
add_subdirectory(engine)

add_library(rightstamp_lib STATIC
	app.cpp
	app.hpp
)
add_library(rightstamp::lib ALIAS rightstamp_lib)

target_link_libraries(rightstamp_lib
	PUBLIC
		rightstamp::cli
		rightstamp::engine
		rightstamp::self
	PRIVATE
		rightstamp_warnings
)

add_executable(rightstamp
	main.cpp
)

if(WIN32)
	set(RIGHTSTAMP_ICON_PATH "${PROJECT_SOURCE_DIR}/res/rightstamp.ico")
	if(DEFINED PROJECT_VERSION_TWEAK AND NOT "${PROJECT_VERSION_TWEAK}" STREQUAL "")
		set(RIGHTSTAMP_VERSION_TWEAK "${PROJECT_VERSION_TWEAK}")
	else()
		set(RIGHTSTAMP_VERSION_TWEAK "0")
	endif()

	if("${RIGHTSTAMP_FULL_VERSION}" MATCHES "-")
		set(RIGHTSTAMP_RC_PRERELEASE_FLAG "VS_FF_PRERELEASE")
	else()
		set(RIGHTSTAMP_RC_PRERELEASE_FLAG "0x0L")
	endif()

	string(TIMESTAMP RIGHTSTAMP_BUILD_YEAR "%Y" UTC)
	if(RIGHTSTAMP_BUILD_YEAR GREATER 2026)
		set(RIGHTSTAMP_COPYRIGHT_YEARS "2026-${RIGHTSTAMP_BUILD_YEAR}")
	else()
		set(RIGHTSTAMP_COPYRIGHT_YEARS "2026")
	endif()

	set(RIGHTSTAMP_GENERATED_RC "${CMAKE_CURRENT_BINARY_DIR}/rightstamp.rc")
	configure_file(
		"${PROJECT_SOURCE_DIR}/res/rightstamp.rc.in"
		"${RIGHTSTAMP_GENERATED_RC}"
		@ONLY
	)
	set_source_files_properties("${RIGHTSTAMP_GENERATED_RC}" PROPERTIES
		OBJECT_DEPENDS "${RIGHTSTAMP_ICON_PATH}"
	)
	target_sources(rightstamp PRIVATE "${RIGHTSTAMP_GENERATED_RC}")
endif()

# UTF-8 process code page on Windows; shared with the test executables so they run as the tool does.
rightstamp_use_utf8_code_page(rightstamp)

target_link_libraries(rightstamp
	PRIVATE
		rightstamp::lib
		rightstamp_warnings
)

if(RIGHTSTAMP_STATIC_STDLIB AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
	target_link_options(rightstamp PRIVATE -static-libstdc++ -static-libgcc)
endif()
