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
