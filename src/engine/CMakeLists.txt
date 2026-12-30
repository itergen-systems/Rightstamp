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

add_library(rightstamp_engine STATIC
	atomicFileWriter.cpp
	atomicFileWriter.hpp
	pipeline.cpp
	pipeline.hpp
)
add_library(rightstamp::engine ALIAS rightstamp_engine)

target_link_libraries(rightstamp_engine
	PUBLIC
		rightstamp::config
		rightstamp::document
		rightstamp::git
		rightstamp::style
		rightstamp::templating
		rightstamp::util
	PRIVATE
		rightstamp_warnings
		$<$<PLATFORM_ID:Windows>:bcrypt>
)
