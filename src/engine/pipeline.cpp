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

#include "engine/pipeline.hpp"

#include "config/scopeResolver.hpp"
#include "document/documentProcessor.hpp"
#include "document/preamble.hpp"
#include "engine/atomicFileWriter.hpp"
#include "git/yearResolver.hpp"
#include "style/styleRegistry.hpp"
#include "templating/templateContext.hpp"
#include "templating/templateEngine.hpp"
#include "util/confinedFileReader.hpp"
#include "util/pathUtil.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <array>
#include <cerrno>
#include <fcntl.h>
#include <sys/param.h>
#include <unistd.h>
#endif

namespace rightstamp::engine {

namespace {

constexpr std::size_t bulkPreloadThreshold = 16;
constexpr std::string_view utf8Bom = "\xEF\xBB\xBF";

void appendUniqueDenyToken(std::vector<std::string>& denyTokens, std::string_view token) {
	if (std::ranges::find(denyTokens, token) == denyTokens.end()) {
		denyTokens.emplace_back(token);
	}
}

std::filesystem::path normalizeExistingRoot(const std::filesystem::path& path) {
	std::error_code ec;
	auto canonical = std::filesystem::weakly_canonical(path, ec);
	if (ec) {
		return path.lexically_normal();
	}
	return canonical;
}

#ifdef _WIN32
constexpr DWORD reparseTagNameSurrogateBit = 0x20000000UL;
constexpr DWORD shareAll = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

class FindHandleGuard {
  public:
	explicit FindHandleGuard(HANDLE rawHandle = INVALID_HANDLE_VALUE) noexcept : handle(rawHandle) {}

	~FindHandleGuard() {
		if (handle != INVALID_HANDLE_VALUE && handle != nullptr) {
			(void)FindClose(handle);
		}
	}

	FindHandleGuard(const FindHandleGuard&) = delete;
	FindHandleGuard& operator=(const FindHandleGuard&) = delete;
	FindHandleGuard(FindHandleGuard&&) = delete;
	FindHandleGuard& operator=(FindHandleGuard&&) = delete;

	[[nodiscard]] bool isValid() const noexcept {
		return handle != INVALID_HANDLE_VALUE && handle != nullptr;
	}

  private:
	HANDLE handle = INVALID_HANDLE_VALUE;
};

bool isWindowsNameSurrogateReparsePoint(const std::filesystem::path& path) {
	const std::wstring wide = path.wstring();
	const DWORD attrs = GetFileAttributesW(wide.c_str());
	if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT) == 0UL) {
		return false;
	}
	const HANDLE rawHandle = CreateFileW(wide.c_str(), FILE_READ_ATTRIBUTES, shareAll, nullptr, OPEN_EXISTING,
	    FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
	if (rawHandle == INVALID_HANDLE_VALUE) {
		// Fail closed if the entry is a reparse point whose tag cannot be inspected.
		return true;
	}
	FILE_ATTRIBUTE_TAG_INFO tagInfo{};
	const BOOL queried = GetFileInformationByHandleEx(rawHandle, FileAttributeTagInfo, &tagInfo, sizeof(tagInfo));
	(void)CloseHandle(rawHandle);
	if (queried == 0) {
		return true;
	}
	return (tagInfo.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0UL &&
	    (tagInfo.ReparseTag & reparseTagNameSurrogateBit) != 0UL;
}

std::optional<std::filesystem::path> resolveOnDiskLeafName(
    const std::filesystem::path& resolvedParent, const std::filesystem::path& leaf) {
	const std::wstring leafWide = leaf.wstring();
	if (leafWide.empty() || leafWide.find_first_of(L":*?") != std::wstring::npos) {
		return std::nullopt;
	}

	std::wstring query = (resolvedParent / leaf).wstring();
	if (query.size() >= MAX_PATH && !query.starts_with(L"\\\\?\\")) {
		if (query.starts_with(L"\\\\")) {
			query = L"\\\\?\\UNC\\" + query.substr(2U);
		} else {
			query = L"\\\\?\\" + query;
		}
	}

	WIN32_FIND_DATAW findData{};
	const FindHandleGuard findGuard{
	    FindFirstFileExW(query.c_str(), FindExInfoBasic, &findData, FindExSearchNameMatch, nullptr, 0U)};
	if (!findGuard.isValid()) {
		return std::nullopt;
	}
	return std::filesystem::path{std::data(findData.cFileName)};
}
#elif defined(__APPLE__)
std::optional<std::filesystem::path> resolveOnDiskLeafName(
    const std::filesystem::path& resolvedParent, const std::filesystem::path& leaf) {
	const std::string fullPath = (resolvedParent / leaf).string();
	int fd = -1;
	while (true) {
		fd = ::open(fullPath.c_str(), O_RDONLY | O_SYMLINK | O_CLOEXEC | O_NONBLOCK);
		if (fd >= 0 || errno != EINTR) {
			break;
		}
	}
	if (fd < 0) {
		return leaf;
	}

	std::array<char, MAXPATHLEN> pathBuf{};
	const int rc = ::fcntl(fd, F_GETPATH, pathBuf.data());
	(void)::close(fd);
	if (rc == -1) {
		return leaf;
	}
	pathBuf.back() = '\0';
	const std::filesystem::path actualName = std::filesystem::path{pathBuf.data()}.filename();
	if (actualName.empty() || actualName == "." || actualName == "..") {
		return leaf;
	}
	return actualName;
}
#else
std::optional<std::filesystem::path> resolveOnDiskLeafName(
    [[maybe_unused]] const std::filesystem::path& resolvedParent, const std::filesystem::path& leaf) {
	return leaf;
}
#endif

bool isSymlinkOrJunction([[maybe_unused]] const std::filesystem::path& path, std::filesystem::file_status symStatus) {
#ifdef _WIN32
	return std::filesystem::is_symlink(symStatus) || isWindowsNameSurrogateReparsePoint(path);
#else
	return std::filesystem::is_symlink(symStatus);
#endif
}

bool hasUnsafeRelativePath(std::string_view relPath) {
	if (relPath.empty() || relPath.find('\0') != std::string_view::npos) {
		return true;
	}
	const std::filesystem::path path{relPath};
	if (path.is_absolute() || path.has_root_name() || path.has_root_directory()) {
		return true;
	}
	return std::ranges::any_of(path, [](const std::filesystem::path& part) { return part == ".."; });
}

bool hasSymlinkOrJunctionAncestor(const std::filesystem::path& canonicalRoot, std::string_view relPath) {
	const std::filesystem::path relParent = std::filesystem::path{relPath}.parent_path();
	std::filesystem::path current = canonicalRoot;
	for (const std::filesystem::path& part : relParent) {
		if (part.empty() || part == ".") {
			continue;
		}
		current /= part;
		std::error_code ec;
		const auto status = std::filesystem::symlink_status(current, ec);
		if (ec) {
			return true;
		}
		if (isSymlinkOrJunction(current, status)) {
			return true;
		}
	}
	return false;
}

std::optional<std::string> toRepoRelativeIfInside(
    const std::filesystem::path& candidatePath, const std::filesystem::path& canonicalRoot) {
	const std::filesystem::path filename = candidatePath.filename();
	if (filename.empty() || filename == "." || filename == "..") {
		return std::nullopt;
	}

	const std::filesystem::path parent = candidatePath.parent_path();
	std::filesystem::path resolvedParent;
	if (parent.empty()) {
		resolvedParent = canonicalRoot;
	} else {
		std::error_code ec;
		resolvedParent = std::filesystem::canonical(parent, ec);
		if (ec) {
			return std::nullopt;
		}
	}
	const auto resolvedLeaf = resolveOnDiskLeafName(resolvedParent, filename);
	if (!resolvedLeaf.has_value() || resolvedLeaf->empty() || *resolvedLeaf == "." || *resolvedLeaf == "..") {
		return std::nullopt;
	}
	const std::filesystem::path resolvedPath = resolvedParent / *resolvedLeaf;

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
	return util::readRegularFile(path, false);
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
		case FileStatus::SkippedLfsPointer:
		case FileStatus::SkippedEmpty:
		case FileStatus::SkippedForeignLicense:
		case FileStatus::SkippedSymlink:
			++summary.skipped;
			break;
		case FileStatus::Error:
			++summary.errors;
			break;
	}
	summary.reports.push_back(
	    FileReport{.repoRelativePath = std::move(path), .status = status, .detail = std::move(detail)});
}

void expandDirectoryTargets(const std::filesystem::path& candidate, const std::string& rawArg,
    const std::filesystem::path& canonicalRoot, const std::set<std::string, std::less<>>& allowedRepoFiles,
    std::set<std::string, std::less<>>& seenTargets, std::vector<std::string>& targetFiles, PipelineSummary& summary) {
	std::error_code dirEc;
	const std::filesystem::path canonicalDir = std::filesystem::canonical(candidate, dirEc);
	if (dirEc) {
		recordReport(summary, rawArg, FileStatus::Error, "path is outside repository root");
		return;
	}
	const std::filesystem::path dirRel = canonicalDir.lexically_relative(canonicalRoot);
	const std::string dirRelStr = dirRel.generic_string();
	if (dirRel.empty() || dirRel.is_absolute() || dirRelStr == ".." || dirRelStr.starts_with("../")) {
		recordReport(summary, rawArg, FileStatus::Error, "path is outside repository root");
		return;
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
		if (isSymlinkOrJunction(it->path(), entryStatus)) {
			it.disable_recursion_pending();
			continue;
		}
		if (std::filesystem::is_directory(entryStatus)) {
			if (it->path().filename() == ".git") {
				it.disable_recursion_pending();
			}
			continue;
		}
		if (!std::filesystem::is_regular_file(entryStatus)) {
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
}

struct TargetResolution {
	std::vector<std::string> files;
	bool shouldPreload = false;
};

void resolveSingleExplicitPath(const std::string& rawArg, const std::filesystem::path& canonicalRoot,
    const std::filesystem::path& baseWorkingDir, const std::set<std::string, std::less<>>& allowedRepoFiles,
    std::set<std::string, std::less<>>& seenTargets, std::vector<std::string>& targetFiles, PipelineSummary& summary) {
	std::filesystem::path candidate{rawArg};
	if (candidate.is_relative()) {
		candidate = baseWorkingDir / candidate;
	}

#ifdef _WIN32
	if (candidate.filename().wstring().find(L':') != std::wstring::npos) {
		recordReport(summary, rawArg, FileStatus::Error, "alternate data streams are not allowed");
		return;
	}
#endif

	std::error_code ec;
	const auto symStatus = std::filesystem::symlink_status(candidate, ec);
	if (ec || !std::filesystem::exists(symStatus)) {
		recordReport(summary, rawArg, FileStatus::Error, "path does not exist");
		return;
	}
	if (isSymlinkOrJunction(candidate, symStatus)) {
		const auto relOpt = toRepoRelativeIfInside(candidate, canonicalRoot);
		recordReport(summary, relOpt.value_or(rawArg), FileStatus::SkippedSymlink);
		return;
	}
	if (std::filesystem::is_directory(symStatus)) {
		expandDirectoryTargets(candidate, rawArg, canonicalRoot, allowedRepoFiles, seenTargets, targetFiles, summary);
		return;
	}

	const auto relOpt = toRepoRelativeIfInside(candidate, canonicalRoot);
	if (!relOpt.has_value() || relOpt->empty()) {
		recordReport(summary, rawArg, FileStatus::Error, "path is outside repository root");
		return;
	}
	if (!std::filesystem::is_regular_file(symStatus)) {
		recordReport(summary, *relOpt, FileStatus::Error, "path is not a regular file");
		return;
	}
	if (seenTargets.insert(*relOpt).second) {
		targetFiles.push_back(*relOpt);
	}
}

TargetResolution resolveTargetFiles(const config::Config& config, const PipelineOptions& options,
    const std::filesystem::path& canonicalRoot, const std::filesystem::path& baseWorkingDir,
    std::span<const std::string> repoFiles, PipelineSummary& summary) {
	TargetResolution resolved;
	std::set<std::string, std::less<>> seenTargets;

	if (options.explicitPaths.empty()) {
		resolved.shouldPreload = true;
		for (const std::string& raw : repoFiles) {
			const std::string norm = util::normalizeRepoPath(raw);
			if (!norm.empty() && seenTargets.insert(norm).second) {
				resolved.files.push_back(norm);
			}
		}
		return resolved;
	}

	std::set<std::string, std::less<>> allowedRepoFiles;
	if (config.git.respectGitignore && !repoFiles.empty()) {
		for (const std::string& raw : repoFiles) {
			allowedRepoFiles.insert(util::normalizeRepoPath(raw));
		}
	}

	for (const std::string& rawArg : options.explicitPaths) {
		resolveSingleExplicitPath(
		    rawArg, canonicalRoot, baseWorkingDir, allowedRepoFiles, seenTargets, resolved.files, summary);
	}

	resolved.shouldPreload = resolved.files.size() > bulkPreloadThreshold;
	return resolved;
}

struct FileExecutionContext {
	const config::ScopeResolver* scopeResolver = nullptr;
	const style::StyleRegistry* styleRegistry = nullptr;
	const std::vector<templating::Template>* compiledTemplates = nullptr;
	git::HistoryProvider* historyProvider = nullptr;
	const std::filesystem::path* canonicalRoot = nullptr;
	const std::string* repoName = nullptr;
	const std::optional<std::string>* currentUser = nullptr;
	RunMode mode = RunMode::Check;
	int currentYear = 0;
};

util::Result<document::DocumentResult, std::string> evaluateDocumentPass(const FileExecutionContext& ctx,
    const std::string& relPath, const std::string& fileContent, const style::ResolvedStyle& resolvedStyle,
    const config::LicenseRule& license, const templating::Template& compiledTemplate,
    const util::PropertyMap& mergedProps, const git::FileHistory& history, const std::vector<std::string>& authors,
    const std::optional<std::string>& originalComment, document::PreambleOptions preambleOptions,
    git::YearMode yearMode) {
	const git::YearRange years = git::resolveYears(history, ctx.currentYear, yearMode);

	templating::BuiltinVars builtins;
	builtins.startYear = years.startYear;
	builtins.endYear = years.endYear;
	builtins.currentYear = ctx.currentYear;
	if (history.firstCommitYear.has_value()) {
		builtins.firstCommitYear = *history.firstCommitYear;
	}
	if (history.lastCommitYear.has_value()) {
		builtins.lastCommitYear = *history.lastCommitYear;
	}
	builtins.originalComment = originalComment;
	builtins.repoRelativePath = relPath;
	builtins.licenseName = license.name;
	builtins.repoName = *ctx.repoName;
	builtins.authors = authors;

	const auto tplCtx = templating::TemplateContext::build(builtins, mergedProps);
	auto rendered = compiledTemplate.render(tplCtx);
	if (!rendered) {
		return util::Result<document::DocumentResult, std::string>::err(
		    "template render error: " + rendered.error().format());
	}

	// The rendered text can carry values taken from git history or from the file itself. Writing
	// one that ends the comment early would turn the rest of the header into live code.
	if (const auto hazard = resolvedStyle.primary.headerTextHazard(rendered.value(), resolvedStyle.denyTokens);
	    hazard.has_value()) {
		return util::Result<document::DocumentResult, std::string>::err("rendered header contains " + *hazard +
		    ", which cannot be written safely in comment style '" + resolvedStyle.primary.name +
		    "' (check the values the template prints, such as authors, originalComment and filepath)");
	}

	return util::Result<document::DocumentResult, std::string>::ok(
	    document::processDocument(document::ProcessRequest{.content = fileContent,
	        .resolvedStyle = resolvedStyle,
	        .renderedHeader = rendered.value(),
	        .replaces = license.replaces,
	        .preambleOptions = preambleOptions}));
}

FileStatus mapNonUpdatedStatus(document::DocumentStatus status) noexcept {
	switch (status) {
		case document::DocumentStatus::Unchanged:
			return FileStatus::Unchanged;
		case document::DocumentStatus::SkippedBinary:
			return FileStatus::SkippedBinary;
		case document::DocumentStatus::SkippedLfsPointer:
			return FileStatus::SkippedLfsPointer;
		case document::DocumentStatus::SkippedEmpty:
			return FileStatus::SkippedEmpty;
		case document::DocumentStatus::SkippedUnsupported:
			return FileStatus::SkippedUnsupported;
		case document::DocumentStatus::SkippedForeignLicense:
			return FileStatus::SkippedForeignLicense;
		case document::DocumentStatus::Updated:
			return FileStatus::NeedsUpdate;
	}
	return FileStatus::Error;
}

std::optional<std::filesystem::path> resolveConfinedTargetPath(const std::filesystem::path& canonicalRoot,
    const std::string& relPath, const config::ScopeResolver& scopeResolver, PipelineSummary& summary) {
	std::filesystem::path fullPath = canonicalRoot / std::filesystem::path{relPath};
	std::error_code statusEc;
	const auto symStatus = std::filesystem::symlink_status(fullPath, statusEc);
	if (statusEc || !std::filesystem::exists(symStatus)) {
		recordReport(summary, relPath, FileStatus::Error, "file no longer exists on disk");
		return std::nullopt;
	}

	const auto resolvedRelOpt = toRepoRelativeIfInside(fullPath, canonicalRoot);
	if (!resolvedRelOpt.has_value() || resolvedRelOpt->empty()) {
		recordReport(summary, relPath, FileStatus::Error, "path is outside repository root");
		return std::nullopt;
	}

	if (isSymlinkOrJunction(fullPath, symStatus) || hasSymlinkOrJunctionAncestor(canonicalRoot, relPath)) {
		recordReport(summary, relPath, FileStatus::SkippedSymlink);
		return std::nullopt;
	}

	if (!std::filesystem::is_regular_file(symStatus)) {
		recordReport(summary, relPath, FileStatus::Error, "path is not a regular file");
		return std::nullopt;
	}

	if (*resolvedRelOpt != relPath) {
		const config::ScopeMatch resolvedScope = scopeResolver.resolve(*resolvedRelOpt);
		if (resolvedScope.outcome == config::ScopeOutcome::ExcludedImplicit ||
		    resolvedScope.outcome == config::ScopeOutcome::ExcludedGlobal) {
			recordReport(summary, *resolvedRelOpt, FileStatus::SkippedExcluded);
			return std::nullopt;
		}
		if (!resolvedScope.isMatched()) {
			recordReport(summary, *resolvedRelOpt, FileStatus::SkippedUnmatched);
			return std::nullopt;
		}
	}

	return fullPath;
}

void processSingleFile(const FileExecutionContext& ctx, const std::string& relPath, PipelineSummary& summary) {
	if (hasUnsafeRelativePath(relPath)) {
		recordReport(summary, relPath, FileStatus::Error, "path is outside repository root");
		return;
	}

	const config::ScopeMatch scopeMatch = ctx.scopeResolver->resolve(relPath);
	if (scopeMatch.outcome == config::ScopeOutcome::ExcludedImplicit ||
	    scopeMatch.outcome == config::ScopeOutcome::ExcludedGlobal) {
		recordReport(summary, relPath, FileStatus::SkippedExcluded);
		return;
	}
	if (!scopeMatch.isMatched()) {
		recordReport(summary, relPath, FileStatus::SkippedUnmatched);
		return;
	}

	const auto resolvedStyle = ctx.styleRegistry->resolveForPath(relPath);
	if (!resolvedStyle.has_value()) {
		recordReport(summary, relPath, FileStatus::SkippedUnsupported);
		return;
	}

	const auto fullPathOpt = resolveConfinedTargetPath(*ctx.canonicalRoot, relPath, *ctx.scopeResolver, summary);
	if (!fullPathOpt.has_value()) {
		return;
	}
	const std::filesystem::path& fullPath = *fullPathOpt;

	auto contentRes = readBinaryFile(fullPath);
	if (!contentRes) {
		recordReport(summary, relPath, FileStatus::Error, contentRes.error());
		return;
	}

	auto historyRes = ctx.historyProvider->fileHistory(relPath);
	if (!historyRes) {
		recordReport(summary, relPath, FileStatus::Error, historyRes.error());
		return;
	}

	const config::LicenseRule& license = *scopeMatch.license;
	const templating::Template& compiledTemplate = (*ctx.compiledTemplates)[scopeMatch.licenseIndex];
	const util::PropertyMap mergedProps = ctx.scopeResolver->effectiveProps(license);
	const git::FileHistory& history = historyRes.value();
	const std::vector<std::string> authors = git::resolveAuthors(history, *ctx.currentUser);
	const document::PreambleOptions preambleOptions{.dockerDirectives = document::isDockerfilePath(relPath)};
	const std::size_t bomOffset = contentRes.value().starts_with(utf8Bom) ? utf8Bom.size() : 0;
	const document::PreambleSpan preamble = document::scanPreamble(contentRes.value(), bomOffset, preambleOptions);
	style::ResolvedStyle effectiveStyle = *resolvedStyle;
	if (preamble.hasPhpOpenTag) {
		appendUniqueDenyToken(effectiveStyle.denyTokens, "?>");
	}
	if (preamble.hasXmlDeclaration && effectiveStyle.primary.isBlock()) {
		appendUniqueDenyToken(effectiveStyle.denyTokens, "--");
	}
	const std::optional<std::string> originalComment =
	    document::extractOriginalComment(contentRes.value(), effectiveStyle.accept, preambleOptions);

	auto docRes = evaluateDocumentPass(ctx, relPath, contentRes.value(), effectiveStyle, license, compiledTemplate,
	    mergedProps, history, authors, originalComment, preambleOptions, git::YearMode::CheckOrClean);
	if (!docRes) {
		recordReport(summary, relPath, FileStatus::Error, docRes.error());
		return;
	}

	if (docRes.value().status != document::DocumentStatus::Updated) {
		recordReport(summary, relPath, mapNonUpdatedStatus(docRes.value().status));
		return;
	}

	if (ctx.mode == RunMode::Check || ctx.mode == RunMode::FixDryRun) {
		recordReport(summary, relPath, FileStatus::NeedsUpdate);
		return;
	}

	std::string finalContent = std::move(docRes.value().content);
	if (!history.hasLocalChanges && history.firstCommitYear.has_value()) {
		auto writePass =
		    evaluateDocumentPass(ctx, relPath, contentRes.value(), effectiveStyle, license, compiledTemplate,
		        mergedProps, history, authors, originalComment, preambleOptions, git::YearMode::ForceCurrentOnWrite);
		if (!writePass) {
			recordReport(summary, relPath, FileStatus::Error, writePass.error());
			return;
		}
		if (writePass.value().status == document::DocumentStatus::Updated) {
			finalContent = std::move(writePass.value().content);
		}
	}

	auto writeRes = atomicWriteFile(fullPath, finalContent);
	if (!writeRes) {
		recordReport(summary, relPath, FileStatus::Error, writeRes.error());
		return;
	}
	recordReport(summary, relPath, FileStatus::Updated);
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
		case FileStatus::SkippedLfsPointer:
			return "git lfs pointer";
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
    git::HistoryProvider& historyProvider, const PipelineOptions& options, std::span<const std::string> repoFiles) {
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
	if (options.hasExplicitSeparator && options.explicitPaths.empty()) {
		return util::Result<PipelineSummary, std::string>::ok(std::move(summary));
	}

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

	const TargetResolution targets =
	    resolveTargetFiles(config, options, canonicalRoot, baseWorkingDir, repoFiles, summary);

	if (targets.shouldPreload && !targets.files.empty()) {
		if (auto preloadRes = historyProvider.preloadAll(); !preloadRes) {
			return util::Result<PipelineSummary, std::string>::err(preloadRes.error());
		}
	}

	const config::ScopeResolver scopeResolver{config};
	const style::StyleRegistry styleRegistry = config::buildStyleRegistry(config);
	const int currentYear = options.currentYearOverride.value_or(git::systemCurrentYear());
	const std::optional<std::string> currentUser = historyProvider.currentUserName();

	const FileExecutionContext execCtx{
	    .scopeResolver = &scopeResolver,
	    .styleRegistry = &styleRegistry,
	    .compiledTemplates = &compiledTemplates,
	    .historyProvider = &historyProvider,
	    .canonicalRoot = &canonicalRoot,
	    .repoName = &repoName,
	    .currentUser = &currentUser,
	    .mode = options.mode,
	    .currentYear = currentYear,
	};

	for (const std::string& relPath : targets.files) {
		processSingleFile(execCtx, relPath, summary);
	}

	return util::Result<PipelineSummary, std::string>::ok(std::move(summary));
}

} // namespace rightstamp::engine
