#pragma once

#include <filesystem>
#include <optional>

namespace rightstamp::git {

class HistoryProvider {
public:
	virtual ~HistoryProvider() = default;

	HistoryProvider(const HistoryProvider&) = delete;
	HistoryProvider& operator=(const HistoryProvider&) = delete;
	HistoryProvider(HistoryProvider&&) = delete;
	HistoryProvider& operator=(HistoryProvider&&) = delete;

	[[nodiscard]] virtual std::optional<int> firstCommitYear(const std::filesystem::path& filePath) const = 0;

protected:
	HistoryProvider() = default;
};

} // namespace rightstamp::git
