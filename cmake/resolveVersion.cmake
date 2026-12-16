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

# Resolves Rightstamp's numeric CMake project version (X.Y.Z) and full SemVer string.
#
# Resolution priority:
#   1. Explicit RIGHTSTAMP_VERSION_OVERRIDE (e.g. passed by CI release workflow)
#   2. Live git repository tags via `git describe --tags --long --match "v[0-9]*"`
#   3. Exported source archive metadata in cmake/gitArchiveVersion.cmake (git export-subst)
#   4. FALLBACK version (0.1.0 before the initial tag exists)

function(_rightstamp_parse_version_string RAW_INPUT OUT_CMAKE OUT_FULL OUT_OK)
	string(STRIP "${RAW_INPUT}" input)
	if("${input}" STREQUAL "")
		set(${OUT_OK} FALSE PARENT_SCOPE)
		return()
	endif()

	# Strip optional leading 'v'
	string(REGEX REPLACE "^v" "" clean "${input}")

	# Case 1: git describe long/ahead format: X.Y.Z[-rc.N]-<distance>-g<sha>
	if("${clean}" MATCHES "^([0-9]+\\.[0-9]+\\.[0-9]+)(-rc\\.[0-9]+)?-([0-9]+)-g([0-9a-fA-F]+)$")
		set(core "${CMAKE_MATCH_1}")
		set(pre "${CMAKE_MATCH_2}")
		set(distance "${CMAKE_MATCH_3}")
		set(sha "${CMAKE_MATCH_4}")

		if("${distance}" STREQUAL "0")
			set(full "${core}${pre}")
		elseif(NOT "${pre}" STREQUAL "")
			set(full "${core}${pre}.dev.${distance}+${sha}")
		else()
			set(full "${core}-dev.${distance}+${sha}")
		endif()

		set(${OUT_CMAKE} "${core}" PARENT_SCOPE)
		set(${OUT_FULL} "${full}" PARENT_SCOPE)
		set(${OUT_OK} TRUE PARENT_SCOPE)
		return()
	endif()

	# Case 2: exact release / pre-release / custom SemVer: X.Y.Z[-prerelease][+build]
	if("${clean}" MATCHES "^([0-9]+\\.[0-9]+\\.[0-9]+)([+-][0-9A-Za-z.-]+)?$")
		set(core "${CMAKE_MATCH_1}")
		set(suffix "${CMAKE_MATCH_2}")
		set(${OUT_CMAKE} "${core}" PARENT_SCOPE)
		set(${OUT_FULL} "${core}${suffix}" PARENT_SCOPE)
		set(${OUT_OK} TRUE PARENT_SCOPE)
		return()
	endif()

	set(${OUT_OK} FALSE PARENT_SCOPE)
endfunction()

function(rightstamp_resolve_version)
	cmake_parse_arguments(ARG "" "SOURCE_DIR;OVERRIDE;FALLBACK;OUT_CMAKE_VERSION;OUT_FULL_VERSION" "" ${ARGN})

	if("${ARG_SOURCE_DIR}" STREQUAL "")
		set(ARG_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
	endif()
	if("${ARG_FALLBACK}" STREQUAL "")
		set(ARG_FALLBACK "0.1.0")
	endif()

	# 1. Explicit override (CI release build or user -DRIGHTSTAMP_VERSION_OVERRIDE=...)
	if(NOT "${ARG_OVERRIDE}" STREQUAL "")
		_rightstamp_parse_version_string("${ARG_OVERRIDE}" cmakeVer fullVer parsedOk)
		if(NOT parsedOk)
			message(FATAL_ERROR "Invalid RIGHTSTAMP_VERSION_OVERRIDE='${ARG_OVERRIDE}' (expected SemVer X.Y.Z[...])")
		endif()
		set(${ARG_OUT_CMAKE_VERSION} "${cmakeVer}" PARENT_SCOPE)
		set(${ARG_OUT_FULL_VERSION} "${fullVer}" PARENT_SCOPE)
		return()
	endif()

	# 2. Live git checkout (tags or untagged initial development history)
	if(EXISTS "${ARG_SOURCE_DIR}/.git")
		find_program(RIGHTSTAMP_GIT_EXECUTABLE NAMES git)
		if(RIGHTSTAMP_GIT_EXECUTABLE)
			execute_process(
				COMMAND "${RIGHTSTAMP_GIT_EXECUTABLE}" -C "${ARG_SOURCE_DIR}"
					describe --tags --long --abbrev=10 --match "v[0-9]*.[0-9]*.[0-9]*"
				OUTPUT_VARIABLE gitDescribe
				OUTPUT_STRIP_TRAILING_WHITESPACE
				ERROR_QUIET
				RESULT_VARIABLE describeRes
			)
			if(describeRes EQUAL 0 AND NOT "${gitDescribe}" STREQUAL "")
				_rightstamp_parse_version_string("${gitDescribe}" cmakeVer fullVer parsedOk)
				if(parsedOk)
					set(${ARG_OUT_CMAKE_VERSION} "${cmakeVer}" PARENT_SCOPE)
					set(${ARG_OUT_FULL_VERSION} "${fullVer}" PARENT_SCOPE)
					return()
				endif()
			endif()

			# No v* release tag exists yet in git history: attach short commit hash to fallback
			execute_process(
				COMMAND "${RIGHTSTAMP_GIT_EXECUTABLE}" -C "${ARG_SOURCE_DIR}"
					rev-parse --short=10 HEAD
				OUTPUT_VARIABLE gitShortSha
				OUTPUT_STRIP_TRAILING_WHITESPACE
				ERROR_QUIET
				RESULT_VARIABLE revRes
			)
			if(revRes EQUAL 0 AND NOT "${gitShortSha}" STREQUAL "")
				set(${ARG_OUT_CMAKE_VERSION} "${ARG_FALLBACK}" PARENT_SCOPE)
				set(${ARG_OUT_FULL_VERSION} "${ARG_FALLBACK}-dev+${gitShortSha}" PARENT_SCOPE)
				return()
			endif()
		endif()
	endif()

	# 3. Exported git archive source tarball (export-subst placeholders expanded by git archive)
	set(archiveFile "${ARG_SOURCE_DIR}/cmake/gitArchiveVersion.cmake")
	if(EXISTS "${archiveFile}")
		include("${archiveFile}")

		if(DEFINED RIGHTSTAMP_GIT_ARCHIVE_DESCRIBE
			AND NOT "${RIGHTSTAMP_GIT_ARCHIVE_DESCRIBE}" MATCHES "^\\$Format:"
			AND NOT "${RIGHTSTAMP_GIT_ARCHIVE_DESCRIBE}" STREQUAL "")
			_rightstamp_parse_version_string("${RIGHTSTAMP_GIT_ARCHIVE_DESCRIBE}" cmakeVer fullVer parsedOk)
			if(parsedOk)
				set(${ARG_OUT_CMAKE_VERSION} "${cmakeVer}" PARENT_SCOPE)
				set(${ARG_OUT_FULL_VERSION} "${fullVer}" PARENT_SCOPE)
				return()
			endif()
		endif()

		if(DEFINED RIGHTSTAMP_GIT_ARCHIVE_REFS
			AND NOT "${RIGHTSTAMP_GIT_ARCHIVE_REFS}" MATCHES "^\\$Format:"
			AND "${RIGHTSTAMP_GIT_ARCHIVE_REFS}" MATCHES "tag: v([0-9]+\\.[0-9]+\\.[0-9]+(-rc\\.[0-9]+)?)")
			_rightstamp_parse_version_string("${CMAKE_MATCH_1}" cmakeVer fullVer parsedOk)
			if(parsedOk)
				set(${ARG_OUT_CMAKE_VERSION} "${cmakeVer}" PARENT_SCOPE)
				set(${ARG_OUT_FULL_VERSION} "${fullVer}" PARENT_SCOPE)
				return()
			endif()
		endif()

		if(DEFINED RIGHTSTAMP_GIT_ARCHIVE_HASH
			AND NOT "${RIGHTSTAMP_GIT_ARCHIVE_HASH}" MATCHES "^\\$Format:"
			AND NOT "${RIGHTSTAMP_GIT_ARCHIVE_HASH}" STREQUAL "")
			set(${ARG_OUT_CMAKE_VERSION} "${ARG_FALLBACK}" PARENT_SCOPE)
			set(${ARG_OUT_FULL_VERSION} "${ARG_FALLBACK}-dev+${RIGHTSTAMP_GIT_ARCHIVE_HASH}" PARENT_SCOPE)
			return()
		endif()
	endif()

	# 4. Plain source directory fallback
	set(${ARG_OUT_CMAKE_VERSION} "${ARG_FALLBACK}" PARENT_SCOPE)
	set(${ARG_OUT_FULL_VERSION} "${ARG_FALLBACK}" PARENT_SCOPE)
endfunction()
