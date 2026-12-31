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

add_library(rightstamp_util STATIC
	confinedFileReader.cpp
	confinedFileReader.hpp
	pathUtil.cpp
	pathUtil.hpp
	processRunner.cpp
	processRunner.hpp
	propertyValue.hpp
	regexPattern.cpp
	regexPattern.hpp
	result.hpp
	semver.cpp
	semver.hpp
	sha256.cpp
	sha256.hpp
	terminalSanitizer.cpp
	terminalSanitizer.hpp
)
add_library(rightstamp::util ALIAS rightstamp_util)

target_compile_features(rightstamp_util PUBLIC cxx_std_20)
target_compile_definitions(rightstamp_util PUBLIC RIGHTSTAMP_VERSION="${RIGHTSTAMP_FULL_VERSION}")
target_include_directories(rightstamp_util PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(rightstamp_util
	PRIVATE
		rightstamp_warnings
		re2::re2
)
