#include "engine/pipeline.hpp"

#include "config/scopeResolver.hpp"
#include "document/documentProcessor.hpp"
#include "engine/atomicFileWriter.hpp"
#include "git/yearResolver.hpp"
#include "style/styleRegistry.hpp"
#include "templating/templateContext.hpp"
#include "templating/templateEngine.hpp"
#include "util/pathUtil.hpp"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace rightstamp::engine {

namespace {

constexpr std::size_t bulkPreloadThreshold = 16;

std::filesystem::path normalizeExistingRoot(const std::filesystem::path& path) {
	std::error_code ec;
	auto canonical = std::filesystem::weakly_canonical(path, ec);
	if (ec) {
		return path.lexically_normal();
	}
	return canonical;
}

std::optional<std::string> toRepoRelativeIfInside(const std::filesystem::path& candidatePath,
												  const std::filesystem::path& canonicalRoot) {
	// Canonicalise parent without dereferencing a potential leaf symlink.
	std::error_code ec;
	const std::filesystem::path parent = candidatePath.parent_path();
	const std::filesystem::path resolvedParent =
		parent.empty() ? canonicalRoot : normalizeExistingRoot(parent);
	const std::filesystem::path resolvedPath = resolvedParent / candidatePath.filename();

	const std::filesystem::path rel = resolvedPath.lexically_relative(canonicalRoot);
	if (rel.empty() || rel.is_absolute()) {
		return std::nullopt;
	}

	const std::string relStr = rel.generic_string();
	if (relStr == ".." || relStr.starts_with("../")) {
		return std::nullopt;
	}

	return util::normalizeRepoPath(relStr);
}

util::Result<std::string, std::string> readBinaryFile(const std::filesystem::path& path) {
	std::ifstream stream(path, std::ios::binary);
	if (!stream.is_open()) {
		return util::Result<std::string, std::string>::err("failed to open file '" + path.string() + "'");
	}
	std::ostringstream buffer;
	buffer << stream.rdbuf();
	if (stream.bad()) {
		return util::Result<std::string, std::string>::err("failed to read file '" + path.string() + "'");
	}
	return util::Result<std::string, std::string>::ok(buffer.str());
}

void recordReport(PipelineSummary& summary, std::string path, FileStatus status, std::string detail = {}) {
	switch (status) {
		case FileStatus::Unchanged:
			++summary.checked;
			++summary.unchanged;
			break;
		case FileStatus::Updated:
			++summary.checked;
			++summary.updated;
			break;
		case FileStatus::NeedsUpdate:
			++summary.checked;
			++summary.needsUpdate;
			break;
		case FileStatus::SkippedExcluded:
		case FileStatus::SkippedUnmatched:
		case FileStatus::SkippedUnsupported:
		case FileStatus::SkippedBinary:
		case FileStatus::SkippedEmpty:
		case FileStatus::SkippedForeignLicense:
		case FileStatus::SkippedSymlink:
			++summary.skipped;
			break;
		case FileStatus::Error:
			++summary.errors;
			break;
	}
	summary.reports.push_back(FileReport{std::move(path), status, std::move(detail)});
}

} // namespace

std::string_view skipReasonLabel(FileStatus status) noexcept {
	switch (status) {
		case FileStatus::SkippedExcluded:
			return "excluded";
		case FileStatus::SkippedUnmatched:
			return "unmatched";
		case FileStatus::SkippedUnsupported:
			return "unsupported file type";
		case FileStatus::SkippedBinary:
			return "binary";
		case FileStatus::SkippedEmpty:
			return "empty";
		case FileStatus::SkippedForeignLicense:
			return "foreign license";
		case FileStatus::SkippedSymlink:
			return "symlink";
		default:
			return "skipped";
	}
}

util::Result<PipelineSummary, std::string> runPipeline(const config::Config& config,
													   git::HistoryProvider& historyProvider,
													   const PipelineOptions& options,
													   std::span<const std::string> repoFiles) {
	// 1. Shallow repository guard
	if (!options.allowShallow) {
		auto shallowRes = historyProvider.isShallowRepository();
		if (!shallowRes) {
			return util::Result<PipelineSummary, std::string>::err(shallowRes.error());
		}
		if (shallowRes.value()) {
			return util::Result<PipelineSummary, std::string>::err(
				"shallow git repository detected; full commit history is required for accurate copyright years "
				"(in CI, use 'fetch-depth: 0', or pass '--allow-shallow' to override)");
		}
	}

	PipelineSummary summary;

	// 2. Clean no-op when explicit `--` separator is given with zero paths (e.g. macOS xargs -0 on empty diff)
	if (options.hasExplicitSeparator && options.explicitPaths.empty()) {
		return util::Result<PipelineSummary, std::string>::ok(std::move(summary));
	}

	// 3. Pre-parse all license templates once
	std::vector<templating::Template> compiledTemplates;
	compiledTemplates.reserve(config.licenses.size());
	for (const config::LicenseRule& license : config.licenses) {
		auto parsed = templating::Template::parse(license.text);
		if (!parsed) {
			return util::Result<PipelineSummary, std::string>::err(
				"failed to parse template for license '" + license.name + "': " + parsed.error().format());
		}
		compiledTemplates.push_back(std::move(parsed).value());
	}

	const std::filesystem::path canonicalRoot = normalizeExistingRoot(options.repoRoot);
	const std::filesystem::path baseWorkingDir =
		options.workingDir.empty() ? canonicalRoot : normalizeExistingRoot(options.workingDir);
	const std::string repoName = canonicalRoot.filename().string();

	// 4. Resolve target file list
	std::vector<std::string> targetFiles;
	std::set<std::string, std::less<>> seenTargets;
	bool shouldPreload = false;

	if (options.explicitPaths.empty()) {
		// Full repository scan
		shouldPreload = true;
		for (const std::string& raw : repoFiles) {
			const std::string norm = util::normalizeRepoPath(raw);
			if (!norm.empty() && seenTargets.insert(norm).second) {
				targetFiles.push_back(norm);
			}
		}
	} else {
		std::set<std::string, std::less<>> allowedRepoFiles;
		if (config.git.respectGitignore && !repoFiles.empty()) {
			for (const std::string& raw : repoFiles) {
				allowedRepoFiles.insert(util::normalizeRepoPath(raw));
			}
		}

		for (const std::string& rawArg : options.explicitPaths) {
			std::filesystem::path candidate{rawArg};
			if (candidate.is_relative()) {
				candidate = baseWorkingDir / candidate;
			}

			std::error_code ec;
			const auto symStatus = std::filesystem::symlink_status(candidate, ec);
			if (ec || !std::filesystem::exists(symStatus)) {
				recordReport(summary, rawArg, FileStatus::Error, "path does not exist");
				continue;
			}

			if (std::filesystem::is_symlink(symStatus)) {
				const auto relOpt = toRepoRelativeIfInside(candidate, canonicalRoot);
				recordReport(summary, relOpt.value_or(rawArg), FileStatus::SkippedSymlink);
				continue;
			}

			if (std::filesystem::is_directory(symStatus)) {
				const std::filesystem::path canonicalDir = normalizeExistingRoot(candidate);
				const std::filesystem::path dirRel = canonicalDir.lexically_relative(canonicalRoot);
				const std::string dirRelStr = dirRel.generic_string();
				if (dirRel.is_absolute() || dirRelStr == ".." || dirRelStr.starts_with("../")) {
					recordReport(summary, rawArg, FileStatus::Error, "path is outside repository root");
					continue;
				}

				std::error_code iterEc;
				std::filesystem::recursive_directory_iterator it(
					canonicalDir, std::filesystem::directory_options::skip_permission_denied, iterEc);
				const std::filesystem::recursive_directory_iterator end;
				for (; !iterEc && it != end; it.increment(iterEc)) {
					const auto entryStatus = it->symlink_status(iterEc);
					if (iterEc) {
						iterEc.clear();
						continue;
					}
					if (std::filesystem::is_directory(entryStatus)) {
						if (it->path().filename() == ".git") {
							it.disable_recursion_pending();
						}
						continue;
					}
					if (std::filesystem::is_symlink(entryStatus) || !std::filesystem::is_regular_file(entryStatus)) {
						continue;
					}
					const std::string entryRel =
						util::normalizeRepoPath(it->path().lexically_relative(canonicalRoot).generic_string());
					if (entryRel.empty()) {
						continue;
					}
					if (!allowedRepoFiles.empty() && !allowedRepoFiles.contains(entryRel)) {
						continue;
					}
					if (seenTargets.insert(entryRel).second) {
						targetFiles.push_back(entryRel);
					}
				}
				continue;
			}

			const auto relOpt = toRepoRelativeIfInside(candidate, canonicalRoot);
			if (!relOpt.has_value() || relOpt->empty()) {
				recordReport(summary, rawArg, FileStatus::Error, "path is outside repository root");
				continue;
			}

			if (seenTargets.insert(*relOpt).second) {
				targetFiles.push_back(*relOpt);
			}
		}

		if (targetFiles.size() > bulkPreloadThreshold) {
			shouldPreload = true;
		}
	}

	if (shouldPreload && !targetFiles.empty()) {
		if (auto preloadRes = historyProvider.preloadAll(); !preloadRes) {
			return util::Result<PipelineSummary, std::string>::err(preloadRes.error());
		}
	}

	// 5. Process each target file
	const config::ScopeResolver scopeResolver{config};
	const style::StyleRegistry styleRegistry = config::buildStyleRegistry(config);
	const int currentYear = options.currentYearOverride.value_or(git::systemCurrentYear());
	const std::optional<std::string> currentUser = historyProvider.currentUserName();

	for (const std::string& relPath : targetFiles) {
		const config::ScopeMatch scopeMatch = scopeResolver.resolve(relPath);
		if (scopeMatch.outcome == config::ScopeOutcome::ExcludedImplicit ||
			scopeMatch.outcome == config::ScopeOutcome::ExcludedGlobal) {
			recordReport(summary, relPath, FileStatus::SkippedExcluded);
			continue;
		}
		if (!scopeMatch.isMatched()) {
			recordReport(summary, relPath, FileStatus::SkippedUnmatched);
			continue;
		}

		const auto resolvedStyle = styleRegistry.resolveForPath(relPath);
		if (!resolvedStyle.has_value()) {
			recordReport(summary, relPath, FileStatus::SkippedUnsupported);
			continue;
		}

		const std::filesystem::path fullPath = canonicalRoot / std::filesystem::path{relPath};
		std::error_code statusEc;
		const auto symStatus = std::filesystem::symlink_status(fullPath, statusEc);
		if (statusEc || !std::filesystem::exists(symStatus)) {
			recordReport(summary, relPath, FileStatus::Error, "file no longer exists on disk");
			continue;
		}
		if (std::filesystem::is_symlink(symStatus)) {
			recordReport(summary, relPath, FileStatus::SkippedSymlink);
			continue;
		}

		auto contentRes = readBinaryFile(fullPath);
		if (!contentRes) {
			recordReport(summary, relPath, FileStatus::Error, contentRes.error());
			continue;
		}

		auto historyRes = historyProvider.fileHistory(relPath);
		if (!historyRes) {
			recordReport(summary, relPath, FileStatus::Error, historyRes.error());
			continue;
		}

		const config::LicenseRule& license = *scopeMatch.license;
		const templating::Template& compiledTemplate = compiledTemplates[scopeMatch.licenseIndex];
		const util::PropertyMap mergedProps = scopeResolver.effectiveProps(license);
		const git::FileHistory& history = historyRes.value();
		const std::vector<std::string> authors = git::resolveAuthors(history, currentUser);
		const std::optional<std::string> originalComment =
			document::extractOriginalComment(contentRes.value(), resolvedStyle->accept);

		const auto evaluateWithMode =
			[&](git::YearMode yearMode) -> util::Result<document::DocumentResult, std::string> {
			const git::YearRange years = git::resolveYears(history, currentYear, yearMode);

			templating::BuiltinVars builtins;
			builtins.startYear = years.startYear;
			builtins.endYear = years.endYear;
			builtins.currentYear = currentYear;
			if (history.firstCommitYear.has_value()) {
				builtins.firstCommitYear = *history.firstCommitYear;
			}
			if (history.lastCommitYear.has_value()) {
				builtins.lastCommitYear = *history.lastCommitYear;
			}
			builtins.originalComment = originalComment;
			builtins.repoRelativePath = relPath;
			builtins.licenseName = license.name;
			builtins.repoName = repoName;
			builtins.authors = authors;

			const auto ctx = templating::TemplateContext::build(builtins, mergedProps);
			auto rendered = compiledTemplate.render(ctx);
			if (!rendered) {
				return util::Result<document::DocumentResult, std::string>::err(
					"template render error: " + rendered.error().format());
			}

			return util::Result<document::DocumentResult, std::string>::ok(document::processDocument(
				document::ProcessRequest{contentRes.value(), resolvedStyle, rendered.value(), license.replaces}));
		};

		auto docRes = evaluateWithMode(git::YearMode::CheckOrClean);
		if (!docRes) {
			recordReport(summary, relPath, FileStatus::Error, docRes.error());
			continue;
		}

		const document::DocumentResult& firstPass = docRes.value();
		switch (firstPass.status) {
			case document::DocumentStatus::Unchanged:
				recordReport(summary, relPath, FileStatus::Unchanged);
				break;
			case document::DocumentStatus::SkippedBinary:
				recordReport(summary, relPath, FileStatus::SkippedBinary);
				break;
			case document::DocumentStatus::SkippedEmpty:
				recordReport(summary, relPath, FileStatus::SkippedEmpty);
				break;
			case document::DocumentStatus::SkippedUnsupported:
				recordReport(summary, relPath, FileStatus::SkippedUnsupported);
				break;
			case document::DocumentStatus::SkippedForeignLicense:
				recordReport(summary, relPath, FileStatus::SkippedForeignLicense);
				break;
			case document::DocumentStatus::Updated: {
				if (options.mode == RunMode::Check || options.mode == RunMode::FixDryRun) {
					recordReport(summary, relPath, FileStatus::NeedsUpdate);
					break;
				}

				// Fix mode: if this is a clean tracked file being modified for the first time
				// (e.g. migration), re-render with ForceCurrentOnWrite so committing matches CI.
				std::string finalContent = firstPass.content;
				if (!history.hasLocalChanges && history.firstCommitYear.has_value()) {
					auto writePass = evaluateWithMode(git::YearMode::ForceCurrentOnWrite);
					if (!writePass) {
						recordReport(summary, relPath, FileStatus::Error, writePass.error());
						break;
					}
					if (writePass.value().status == document::DocumentStatus::Updated) {
						finalContent = std::move(writePass.value().content);
					}
				}

				auto writeRes = atomicWriteFile(fullPath, finalContent);
				if (!writeRes) {
					recordReport(summary, relPath, FileStatus::Error, writeRes.error());
					break;
				}

				recordReport(summary, relPath, FileStatus::Updated);
				break;
			}
		}
	}

	return util::Result<PipelineSummary, std::string>::ok(std::move(summary));
}

} // namespace rightstamp::engine
