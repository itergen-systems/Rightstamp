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

#include "config/configDiscovery.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <system_error>

namespace rightstamp::config {

namespace {

std::filesystem::path resolveDirectory(const std::filesystem::path& dir) {
	std::error_code ec;
	auto canonical = std::filesystem::weakly_canonical(dir, ec);
	if (ec) {
		return dir.lexically_normal();
	}
	return canonical;
}

bool isRegularFile(const std::filesystem::path& path) {
	std::error_code ec;
	return std::filesystem::is_regular_file(path, ec) && !ec;
}

bool existsEntry(const std::filesystem::path& path) {
	std::error_code ec;
	return std::filesystem::exists(path, ec) && !ec;
}

} // namespace

std::optional<std::filesystem::path> findGitRoot(const std::filesystem::path& startDir) {
	std::filesystem::path current = resolveDirectory(startDir);
	std::error_code ec;
	if (std::filesystem::is_regular_file(current, ec) && !ec) {
		current = current.parent_path();
	}

	while (!current.empty()) {
		if (existsEntry(current / ".git")) {
			return current;
		}

		const std::filesystem::path parent = current.parent_path();
		if (parent == current) {
			break;
		}
		current = parent;
	}

	return std::nullopt;
}

util::Result<DiscoveredConfig, std::string> discoverConfig(
    const std::filesystem::path& startDir, const std::optional<std::filesystem::path>& explicitConfigPath) {
	if (explicitConfigPath.has_value()) {
		std::filesystem::path candidate = *explicitConfigPath;
		if (candidate.is_relative()) {
			candidate = startDir / candidate;
		}
		candidate = resolveDirectory(candidate);

		if (!existsEntry(candidate)) {
			return util::Result<DiscoveredConfig, std::string>::err(
			    "config file not found: '" + candidate.string() + "'");
		}
		if (!isRegularFile(candidate)) {
			return util::Result<DiscoveredConfig, std::string>::err(
			    "config path is not a regular file: '" + candidate.string() + "'");
		}

		const std::filesystem::path configDir = candidate.parent_path();
		const std::filesystem::path rootDir = findGitRoot(configDir).value_or(configDir);
		return util::Result<DiscoveredConfig, std::string>::ok(
		    DiscoveredConfig{.configPath = candidate, .rootDir = rootDir});
	}

	const std::filesystem::path normalizedStart = resolveDirectory(startDir);
	const std::filesystem::path searchDir = findGitRoot(normalizedStart).value_or(normalizedStart);

	for (const std::string_view filename : defaultConfigFilenames) {
		const std::filesystem::path candidate = searchDir / filename;
		if (isRegularFile(candidate)) {
			return util::Result<DiscoveredConfig, std::string>::ok(
			    DiscoveredConfig{.configPath = candidate, .rootDir = searchDir});
		}
	}

	return util::Result<DiscoveredConfig, std::string>::err(
	    "no rightstamp.toml or .rightstamp.toml found in '" + searchDir.string() + "'");
}

} // namespace rightstamp::config
