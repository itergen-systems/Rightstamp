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

	if (endYear < startYear) {
		endYear = startYear;
	}

	std::string formatted = (startYear == endYear)
								? std::to_string(startYear)
								: (std::to_string(startYear) + "-" + std::to_string(endYear));

	return YearRange{startYear, endYear, std::move(formatted)};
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
