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

find_package(Catch2 3 CONFIG REQUIRED)
include(Catch)

function(rightstamp_add_test_suite TARGET_NAME)
	cmake_parse_arguments(ARG "" "" "SOURCES;LIBS" ${ARGN})

	add_executable("${TARGET_NAME}" ${ARG_SOURCES})
	target_link_libraries("${TARGET_NAME}"
		PRIVATE
			${ARG_LIBS}
			rightstamp_warnings
			Catch2::Catch2WithMain
	)
    rightstamp_use_utf8_code_page("${TARGET_NAME}")
	catch_discover_tests("${TARGET_NAME}")
endfunction()

rightstamp_add_test_suite(rightstamp_util_tests
	SOURCES
		util/terminalSanitizerTest.cpp
	LIBS
		rightstamp::util
)

rightstamp_add_test_suite(rightstamp_config_tests
	SOURCES
		config/configDiscoveryTest.cpp
		config/configLoaderTest.cpp
		config/pathMatcherTest.cpp
		config/scopeResolverTest.cpp
	LIBS
		rightstamp::config
)

rightstamp_add_test_suite(rightstamp_style_tests
	SOURCES
		style/styleRegistryTest.cpp
	LIBS
		rightstamp::style
)

rightstamp_add_test_suite(rightstamp_document_tests
	SOURCES
		document/documentProcessorTest.cpp
		document/preambleTest.cpp
	LIBS
		rightstamp::document
)

rightstamp_add_test_suite(rightstamp_templating_tests
	SOURCES
		templating/templateEngineTest.cpp
	LIBS
		rightstamp::templating
)

rightstamp_add_test_suite(rightstamp_git_tests
	SOURCES
		git/gitHistoryTest.cpp
		git/yearResolverTest.cpp
	LIBS
		rightstamp::git
)

rightstamp_add_test_suite(rightstamp_cli_tests
	SOURCES
		cli/cliParserTest.cpp
	LIBS
		rightstamp::cli
)

rightstamp_add_test_suite(rightstamp_self_tests
	SOURCES
		self/selfManagerTest.cpp
	LIBS
		rightstamp::self
)
target_compile_definitions(rightstamp_self_tests PRIVATE RIGHTSTAMP_SOURCE_DIR="${CMAKE_SOURCE_DIR}")

rightstamp_add_test_suite(rightstamp_engine_tests
	SOURCES
		atomicFileWriterTest.cpp
		engine/pipelineTest.cpp
	LIBS
		rightstamp::engine
)

rightstamp_add_test_suite(rightstamp_app_tests
	SOURCES
		cliEndToEndTest.cpp
		smokeTest.cpp
	LIBS
		rightstamp::lib
)

add_test(
	NAME checkFilenames
	COMMAND "${CMAKE_COMMAND}"
		"-DSOURCE_DIR=${CMAKE_SOURCE_DIR}"
		-P "${CMAKE_SOURCE_DIR}/cmake/checkFilenames.cmake"
)

if(WIN32)
	add_test(
		NAME installPs1Hardening
		COMMAND powershell.exe -NoProfile -NonInteractive -Command
			"& ([scriptblock]::Create([System.IO.File]::ReadAllText($env:RIGHTSTAMP_TEST_SCRIPT))) -RepoRoot $env:RIGHTSTAMP_REPO_ROOT"
	)
	set_tests_properties(installPs1Hardening PROPERTIES
		ENVIRONMENT "RIGHTSTAMP_TEST_SCRIPT=${CMAKE_SOURCE_DIR}/tests/self/installPs1Test.ps1;RIGHTSTAMP_REPO_ROOT=${CMAKE_SOURCE_DIR}"
	)
endif()
