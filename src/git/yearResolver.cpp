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

#include "git/yearResolver.hpp"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace rightstamp::git {

int systemCurrentYear() {
	const auto now = std::chrono::system_clock::now();
	const std::time_t nowTime = std::chrono::system_clock::to_time_t(now);
	std::tm localTm{};
#ifdef _WIN32
	localtime_s(&localTm, &nowTime);
#else
	localtime_r(&nowTime, &localTm);
#endif
	return localTm.tm_year + 1900;
}

YearRange resolveYears(const FileHistory& history, int currentYear, YearMode mode) {
	const bool isUntracked = !history.firstCommitYear.has_value();
	const int startYear = history.firstCommitYear.value_or(currentYear);

	int endYear = currentYear;
	if (!isUntracked && !history.hasLocalChanges && mode == YearMode::CheckOrClean) {
		endYear = history.lastCommitYear.value_or(currentYear);
	}

	endYear = std::max(endYear, startYear);

	return YearRange{.startYear = startYear, .endYear = endYear};
}

std::vector<std::string> resolveAuthors(const FileHistory& history, const std::optional<std::string>& currentUserName) {
	std::vector<std::string> result;
	std::set<std::string_view> seen;

	for (const std::string& author : history.authors) {
		if (!author.empty() && seen.insert(author).second) {
			result.push_back(author);
		}
	}

	const bool includeCurrentUser = !history.firstCommitYear.has_value() || history.hasLocalChanges;
	if (includeCurrentUser && currentUserName.has_value() && !currentUserName->empty()) {
		if (seen.insert(*currentUserName).second) {
			result.push_back(*currentUserName);
		}
	}

	return result;
}

} // namespace rightstamp::git
