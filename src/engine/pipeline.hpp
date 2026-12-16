#pragma once

#include "config/config.hpp"
#include "git/historyProvider.hpp"
#include "util/result.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rightstamp::engine {

enum class RunMode : std::uint8_t {
	Check,
	Fix,
	FixDryRun,
};

enum class FileStatus : std::uint8_t {
	Unchanged,
	Updated,
	NeedsUpdate,
	SkippedExcluded,
	SkippedUnmatched,
	SkippedUnsupported,
	SkippedBinary,
	SkippedEmpty,
	SkippedForeignLicense,
	SkippedSymlink,
	Error,
};

struct FileReport {
	std::string repoRelativePath;
	FileStatus status = FileStatus::Unchanged;
	std::string detail;
};

struct PipelineOptions {
	std::filesystem::path repoRoot;
	std::filesystem::path workingDir;
	RunMode mode = RunMode::Check;
	bool allowShallow = false;
	bool hasExplicitSeparator = false;
	std::vector<std::string> explicitPaths;
	std::optional<int> currentYearOverride;
};

struct PipelineSummary {
	std::vector<FileReport> reports;
	std::size_t checked = 0;
	std::size_t updated = 0;
	std::size_t needsUpdate = 0;
	std::size_t unchanged = 0;
	std::size_t skipped = 0;
	std::size_t errors = 0;
};

/// Human-readable label for a skipped FileStatus (used in verbose output).
[[nodiscard]] std::string_view skipReasonLabel(FileStatus status) noexcept;

/// Executes the end-to-end copyright header pipeline against a repository.
/// `repoFiles` provides the repository's known file list (used for full-repo scans
/// and for filtering expanded directories when `config.git.respectGitignore` is true).
[[nodiscard]] util::Result<PipelineSummary, std::string> runPipeline(const config::Config& config,
                                                                     git::HistoryProvider& historyProvider,
                                                                     const PipelineOptions& options,
                                                                     std::span<const std::string> repoFiles = {});

} // namespace rightstamp::engine
