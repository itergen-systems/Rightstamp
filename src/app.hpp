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

#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <optional>
#include <span>
#include <string_view>

namespace rightstamp {

enum class ExitCode : std::uint8_t {
	Ok = 0,
	ChangesNeeded = 1,
	Error = 2,
};

[[nodiscard]] constexpr std::string_view version() noexcept {
	return RIGHTSTAMP_VERSION;
}

[[nodiscard]] ExitCode run(std::span<const std::string_view> args, std::ostream& out, std::ostream& err);

[[nodiscard]] ExitCode run(std::span<const std::string_view> args, const std::filesystem::path& workingDir,
    std::ostream& out, std::ostream& err, std::optional<int> currentYearOverride = std::nullopt);

} // namespace rightstamp
