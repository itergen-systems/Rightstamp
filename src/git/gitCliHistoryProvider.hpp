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

#include "git/historyProvider.hpp"
#include "util/result.hpp"

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace rightstamp::git {

class GitCliHistoryProvider final : public HistoryProvider {
  public:
	[[nodiscard]] static util::Result<std::unique_ptr<GitCliHistoryProvider>, std::string> create(
	    const std::filesystem::path& repoRoot, bool followRenames = true);

	[[nodiscard]] util::Result<FileHistory, std::string> fileHistory(std::string_view repoRelativePath) const override;

	[[nodiscard]] util::Result<bool, std::string> isShallowRepository() const override;

	[[nodiscard]] std::optional<std::string> currentUserName() const override;

	[[nodiscard]] util::Result<bool, std::string> preloadAll() override;

	/// Returns all repository-relative files known to git (tracked + optionally untracked
	/// non-ignored files when respectGitignore is true, or all untracked files when false).
	[[nodiscard]] util::Result<std::vector<std::string>, std::string> listRepositoryFiles(bool respectGitignore) const;

	[[nodiscard]] bool hasHeadCommit() const noexcept {
		return hasHead;
	}

  private:
	GitCliHistoryProvider(std::filesystem::path root, bool follow);

	[[nodiscard]] util::Result<FileHistory, std::string> querySingleFileHistory(std::string_view normalizedPath) const;

	std::filesystem::path repoRoot;
	bool followRenames = true;
	bool hasHead = false;
	bool preloaded = false;
	std::optional<std::string> cachedUserName;
	std::set<std::string, std::less<>> localChangedPaths;
	std::map<std::string, std::string, std::less<>> stagedRenameSources;
	std::map<std::string, FileHistory, std::less<>> preloadedHistory;
};

} // namespace rightstamp::git
