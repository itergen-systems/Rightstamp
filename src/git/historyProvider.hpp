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

#include "util/result.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rightstamp::git {

struct FileHistory {
	std::optional<int> firstCommitYear;
	std::optional<int> lastCommitYear;
	std::vector<std::string> authors;
	bool hasLocalChanges = false;
};

class HistoryProvider {
  public:
	virtual ~HistoryProvider() = default;

	HistoryProvider(const HistoryProvider&) = delete;
	HistoryProvider& operator=(const HistoryProvider&) = delete;
	HistoryProvider(HistoryProvider&&) = delete;
	HistoryProvider& operator=(HistoryProvider&&) = delete;

	[[nodiscard]] virtual util::Result<FileHistory, std::string> fileHistory(
	    std::string_view repoRelativePath) const = 0;

	[[nodiscard]] virtual util::Result<bool, std::string> isShallowRepository() const = 0;

	[[nodiscard]] virtual std::optional<std::string> currentUserName() const = 0;

	/// Optional bulk-loading hook for repo-wide runs to avoid per-file git invocations.
	[[nodiscard]] virtual util::Result<bool, std::string> preloadAll() {
		return util::Result<bool, std::string>::ok(true);
	}

  protected:
	HistoryProvider() = default;
};

} // namespace rightstamp::git
