/*
 * Copyright (c) 2026 Itergen Systems Ltd.
 * SPDX-License-Identifier: Apache-2.0
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     https://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#pragma once

#include "cli/cliOptions.hpp"
#include "util/result.hpp"

#include <span>
#include <string>
#include <string_view>

namespace rightstamp::cli {

/// Parses command-line arguments (excluding argv[0]) into structured CliOptions.
[[nodiscard]] util::Result<CliOptions, std::string> parseCliArgs(std::span<const std::string_view> args);

/// Returns formatted CLI usage and help text.
[[nodiscard]] std::string usageText();

/// Returns formatted usage and help text for `rightstamp self`.
[[nodiscard]] std::string selfUsageText();

} // namespace rightstamp::cli
