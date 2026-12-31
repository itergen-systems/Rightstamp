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

#include "git/gitCliHistoryProvider.hpp"

#include "git/processRunner.hpp"
#include "util/pathUtil.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rightstamp::git {

namespace {

std::string_view trimWhitespace(std::string_view text) {
	while (!text.empty() &&
	    (text.front() == ' ' || text.front() == '\t' || text.front() == '\r' || text.front() == '\n')) {
		text.remove_prefix(1);
	}
	while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r' || text.back() == '\n')) {
		text.remove_suffix(1);
	}
	return text;
}

std::optional<int> parseIsoYear(std::string_view isoDate) {
	const std::string_view trimmed = trimWhitespace(isoDate);
	if (trimmed.size() < 4) {
		return std::nullopt;
	}
	int year = 0;
	for (const char ch : trimmed.substr(0, 4)) {
		if (std::isdigit(static_cast<unsigned char>(ch)) == 0) {
			return std::nullopt;
		}
		year = (year * 10) + (ch - '0');
	}
	return year;
}

std::vector<std::string_view> splitNullSeparated(std::string_view data) {
	std::vector<std::string_view> tokens;
	std::size_t pos = 0;
	while (pos < data.size()) {
		const std::size_t nulPos = data.find('\0', pos);
		if (nulPos == std::string_view::npos) {
			tokens.push_back(data.substr(pos));
			break;
		}
		tokens.push_back(data.substr(pos, nulPos - pos));
		pos = nulPos + 1;
	}
	return tokens;
}

std::vector<std::string> buildChronologicalAuthors(const std::vector<std::string>& newestFirstAuthors) {
	std::vector<std::string> chronological;
	std::set<std::string_view> seen;
	for (const std::string& author : std::views::reverse(newestFirstAuthors)) {
		if (!author.empty() && seen.insert(author).second) {
			chronological.push_back(author);
		}
	}
	return chronological;
}

util::Result<ProcessOutput, std::string> runGit(
    const std::filesystem::path& repoRoot, std::vector<std::string> gitArgs) {
	std::vector<std::string> fullArgs;
	fullArgs.reserve(gitArgs.size() + 4);
	fullArgs.emplace_back("git");
	fullArgs.emplace_back("--literal-pathspecs");
	fullArgs.emplace_back("-c");
	fullArgs.emplace_back("core.quotepath=false");
	for (std::string& arg : gitArgs) {
		fullArgs.push_back(std::move(arg));
	}
	return runProcess(ProcessRequest{.args = std::move(fullArgs), .workingDirectory = repoRoot, .envOverrides = {}});
}

void parsePorcelainStatus(std::string_view statusOutput, std::set<std::string, std::less<>>& localChangedPaths,
    std::map<std::string, std::string, std::less<>>& stagedRenameSources) {
	const auto records = splitNullSeparated(statusOutput);
	for (std::size_t i = 0; i < records.size(); ++i) {
		const std::string_view record = records[i];
		if (record.size() < 4 || record[2] != ' ') {
			continue;
		}

		const char indexStatus = record[0];
		const char worktreeStatus = record[1];
		const std::string path = util::normalizeRepoPath(record.substr(3));
		if (!path.empty()) {
			localChangedPaths.insert(path);
		}

		// In `git status --porcelain=v1 -z`, renames/copies emit a second NUL-terminated
		// token holding the source (old) path immediately after the destination (new) path.
		if (indexStatus == 'R' || indexStatus == 'C' || worktreeStatus == 'R' || worktreeStatus == 'C') {
			if (i + 1 < records.size()) {
				const std::string sourcePath = util::normalizeRepoPath(records[i + 1]);
				++i;
				if (!path.empty() && !sourcePath.empty() && (indexStatus == 'R' || indexStatus == 'C')) {
					stagedRenameSources.insert_or_assign(path, sourcePath);
				}
			}
		}
	}
}

struct BulkEntry {
	std::string headPath;
	std::optional<int> minYear;
	std::optional<int> maxYear;
	std::vector<std::string> revAuthors;
};

struct Transition {
	char kind = '\0';
	std::string oldPath;
	std::string newPath;
};

using AliasMap = std::map<std::string, std::vector<std::size_t>, std::less<>>;

void recordCommitTouch(const std::string& path, int commitYear, const std::string& author,
    const AliasMap& activeAliases, std::vector<BulkEntry>& entries) {
	const auto it = activeAliases.find(path);
	if (it == activeAliases.end()) {
		return;
	}
	for (const std::size_t entryIdx : it->second) {
		BulkEntry& entry = entries[entryIdx];
		if (!entry.minYear.has_value() || commitYear < *entry.minYear) {
			entry.minYear = commitYear;
		}
		if (!entry.maxYear.has_value() || commitYear > *entry.maxYear) {
			entry.maxYear = commitYear;
		}
		if (!author.empty()) {
			entry.revAuthors.push_back(author);
		}
	}
}

void applyCommitTransitions(const std::vector<Transition>& transitions, AliasMap& activeAliases) {
	std::vector<std::pair<std::string, std::vector<std::size_t>>> additionsToOldPaths;
	for (const Transition& tr : transitions) {
		if (tr.kind == 'R' || tr.kind == 'C') {
			if (const auto it = activeAliases.find(tr.newPath); it != activeAliases.end()) {
				additionsToOldPaths.emplace_back(tr.oldPath, it->second);
				if (tr.kind == 'R') {
					activeAliases.erase(it);
				}
			}
		}
	}

	for (const Transition& tr : transitions) {
		if (tr.kind == 'A') {
			activeAliases.erase(tr.newPath);
		}
	}

	for (const auto& [oldPath, movedIndices] : additionsToOldPaths) {
		auto& targetVec = activeAliases[oldPath];
		for (const std::size_t idx : movedIndices) {
			if (std::ranges::find(targetVec, idx) == targetVec.end()) {
				targetVec.push_back(idx);
			}
		}
	}
}

void consumeStatusToken(const std::vector<std::string_view>& tokens, std::size_t& tokIdx, int commitYear,
    const std::string& author, bool followRenames, const AliasMap& activeAliases, std::vector<BulkEntry>& entries,
    std::vector<Transition>& transitions) {
	std::string_view statusTok = tokens[tokIdx++];
	while (!statusTok.empty() && (statusTok.front() == '\n' || statusTok.front() == '\r')) {
		statusTok.remove_prefix(1);
	}
	if (statusTok.empty()) {
		return;
	}

	const char statusCode = statusTok.front();
	if (statusCode == 'R' || statusCode == 'C') {
		if (tokIdx + 1 >= tokens.size()) {
			tokIdx = tokens.size();
			return;
		}
		std::string oldPath = util::normalizeRepoPath(tokens[tokIdx++]);
		std::string newPath = util::normalizeRepoPath(tokens[tokIdx++]);
		recordCommitTouch(newPath, commitYear, author, activeAliases, entries);
		if (followRenames) {
			transitions.push_back(
			    Transition{.kind = statusCode, .oldPath = std::move(oldPath), .newPath = std::move(newPath)});
		}
		return;
	}

	if (tokIdx >= tokens.size()) {
		return;
	}
	std::string path = util::normalizeRepoPath(tokens[tokIdx++]);
	recordCommitTouch(path, commitYear, author, activeAliases, entries);
	if (statusCode == 'A') {
		transitions.push_back(Transition{.kind = 'A', .oldPath = {}, .newPath = std::move(path)});
	}
}

void processBulkCommitChunk(
    std::string_view chunk, bool followRenames, AliasMap& activeAliases, std::vector<BulkEntry>& entries) {
	const std::size_t usPos = chunk.find('\x1f');
	const std::size_t gsPos = chunk.find('\x1d');
	if (usPos == std::string_view::npos || gsPos == std::string_view::npos || gsPos <= usPos) {
		return;
	}

	const auto yearOpt = parseIsoYear(chunk.substr(0, usPos));
	if (!yearOpt.has_value()) {
		return;
	}
	const int commitYear = *yearOpt;
	const std::string author{trimWhitespace(chunk.substr(usPos + 1, gsPos - (usPos + 1)))};

	std::string_view diffPart = chunk.substr(gsPos + 1);
	while (!diffPart.empty() && (diffPart.front() == '\0' || diffPart.front() == '\n' || diffPart.front() == '\r')) {
		diffPart.remove_prefix(1);
	}
	if (diffPart.empty()) {
		return;
	}

	const auto tokens = splitNullSeparated(diffPart);
	std::vector<Transition> transitions;
	std::size_t tokIdx = 0;

	while (tokIdx < tokens.size()) {
		consumeStatusToken(tokens, tokIdx, commitYear, author, followRenames, activeAliases, entries, transitions);
	}

	applyCommitTransitions(transitions, activeAliases);
}

void parseSingleLogLine(std::string_view line, FileHistory& history, std::vector<std::string>& revAuthors) {
	const std::size_t sep = line.find('\x1f');
	if (sep == std::string_view::npos) {
		return;
	}

	const auto yearOpt = parseIsoYear(line.substr(0, sep));
	if (!yearOpt.has_value()) {
		return;
	}

	const int year = *yearOpt;
	if (!history.firstCommitYear.has_value() || year < *history.firstCommitYear) {
		history.firstCommitYear = year;
	}
	if (!history.lastCommitYear.has_value() || year > *history.lastCommitYear) {
		history.lastCommitYear = year;
	}

	const std::string_view author = trimWhitespace(line.substr(sep + 1));
	if (!author.empty()) {
		revAuthors.emplace_back(author);
	}
}

} // namespace

GitCliHistoryProvider::GitCliHistoryProvider(std::filesystem::path root, bool follow)
    : repoRoot(std::move(root)), followRenames(follow) {}

util::Result<std::unique_ptr<GitCliHistoryProvider>, std::string> GitCliHistoryProvider::create(
    const std::filesystem::path& repoRoot, bool followRenames) {
	auto checkRepo = runGit(repoRoot, {"rev-parse", "--is-inside-work-tree"});
	if (!checkRepo) {
		return util::Result<std::unique_ptr<GitCliHistoryProvider>, std::string>::err(checkRepo.error());
	}
	if (checkRepo.value().exitCode != 0 || trimWhitespace(checkRepo.value().stdoutData) != "true") {
		return util::Result<std::unique_ptr<GitCliHistoryProvider>, std::string>::err(
		    "directory is not a git repository: '" + repoRoot.string() + "'");
	}

	auto provider = std::unique_ptr<GitCliHistoryProvider>(new GitCliHistoryProvider{repoRoot, followRenames});

	// Check if HEAD exists (handles brand-new unborn repos cleanly).
	auto headCheck = runGit(repoRoot, {"rev-parse", "--verify", "--quiet", "HEAD"});
	if (!headCheck) {
		return util::Result<std::unique_ptr<GitCliHistoryProvider>, std::string>::err(headCheck.error());
	}
	provider->hasHead = (headCheck.value().exitCode == 0);

	// Cache configured git user.name (optional).
	auto userRes = runGit(repoRoot, {"config", "user.name"});
	if (userRes.hasValue() && userRes.value().exitCode == 0) {
		const std::string_view trimmed = trimWhitespace(userRes.value().stdoutData);
		if (!trimmed.empty()) {
			provider->cachedUserName = std::string{trimmed};
		}
	}

	// Capture local dirty/staged/untracked status and staged renames in one call.
	auto statusRes = runGit(repoRoot, {"status", "--porcelain=v1", "-z", "--untracked-files=all"});
	if (!statusRes) {
		return util::Result<std::unique_ptr<GitCliHistoryProvider>, std::string>::err(statusRes.error());
	}
	if (statusRes.value().exitCode != 0) {
		return util::Result<std::unique_ptr<GitCliHistoryProvider>, std::string>::err(
		    "git status failed: " + std::string{trimWhitespace(statusRes.value().stderrData)});
	}

	parsePorcelainStatus(statusRes.value().stdoutData, provider->localChangedPaths, provider->stagedRenameSources);
	return util::Result<std::unique_ptr<GitCliHistoryProvider>, std::string>::ok(std::move(provider));
}

util::Result<bool, std::string> GitCliHistoryProvider::isShallowRepository() const {
	auto res = runGit(repoRoot, {"rev-parse", "--is-shallow-repository"});
	if (!res) {
		return util::Result<bool, std::string>::err(res.error());
	}
	if (res.value().exitCode != 0) {
		return util::Result<bool, std::string>::err(
		    "git rev-parse --is-shallow-repository failed: " + std::string{trimWhitespace(res.value().stderrData)});
	}
	return util::Result<bool, std::string>::ok(trimWhitespace(res.value().stdoutData) == "true");
}

std::optional<std::string> GitCliHistoryProvider::currentUserName() const {
	return cachedUserName;
}

util::Result<bool, std::string> GitCliHistoryProvider::preloadAll() {
	preloadedHistory.clear();
	if (!hasHead) {
		preloaded = true;
		return util::Result<bool, std::string>::ok(true);
	}

	auto treeRes = runGit(repoRoot, {"ls-tree", "-r", "--name-only", "-z", "HEAD"});
	if (!treeRes) {
		return util::Result<bool, std::string>::err(treeRes.error());
	}
	if (treeRes.value().exitCode != 0) {
		return util::Result<bool, std::string>::err(
		    "git ls-tree failed: " + std::string{trimWhitespace(treeRes.value().stderrData)});
	}

	std::vector<BulkEntry> entries;
	AliasMap activeAliases;

	for (const std::string_view rawPath : splitNullSeparated(treeRes.value().stdoutData)) {
		const std::string normalized = util::normalizeRepoPath(rawPath);
		if (normalized.empty()) {
			continue;
		}
		const std::size_t idx = entries.size();
		entries.push_back(
		    BulkEntry{.headPath = normalized, .minYear = std::nullopt, .maxYear = std::nullopt, .revAuthors = {}});
		activeAliases[normalized].push_back(idx);
	}

	if (entries.empty()) {
		preloaded = true;
		return util::Result<bool, std::string>::ok(true);
	}

	std::vector<std::string> logArgs{
	    "log",
	    "--format=%x1e%aI%x1f%aN%x1d",
	    "--name-status",
	    "-z",
	    followRenames ? "-M" : "--no-renames",
	    "HEAD",
	};

	auto logRes = runGit(repoRoot, std::move(logArgs));
	if (!logRes) {
		return util::Result<bool, std::string>::err(logRes.error());
	}
	if (logRes.value().exitCode != 0) {
		return util::Result<bool, std::string>::err(
		    "git log failed: " + std::string{trimWhitespace(logRes.value().stderrData)});
	}

	const std::string_view output = logRes.value().stdoutData;
	std::size_t commitStart = output.find('\x1e');

	while (commitStart != std::string_view::npos && !activeAliases.empty()) {
		const std::size_t nextCommit = output.find('\x1e', commitStart + 1);
		const std::string_view chunk = (nextCommit == std::string_view::npos)
		    ? output.substr(commitStart + 1)
		    : output.substr(commitStart + 1, nextCommit - (commitStart + 1));
		commitStart = nextCommit;
		processBulkCommitChunk(chunk, followRenames, activeAliases, entries);
	}

	for (const BulkEntry& entry : entries) {
		FileHistory hist;
		hist.firstCommitYear = entry.minYear;
		hist.lastCommitYear = entry.maxYear;
		hist.authors = buildChronologicalAuthors(entry.revAuthors);
		hist.hasLocalChanges = localChangedPaths.contains(entry.headPath);
		preloadedHistory.insert_or_assign(entry.headPath, std::move(hist));
	}

	preloaded = true;
	return util::Result<bool, std::string>::ok(true);
}

util::Result<FileHistory, std::string> GitCliHistoryProvider::querySingleFileHistory(
    std::string_view normalizedPath) const {
	FileHistory history;
	history.hasLocalChanges = localChangedPaths.contains(normalizedPath);

	if (!hasHead) {
		history.hasLocalChanges = true;
		return util::Result<FileHistory, std::string>::ok(std::move(history));
	}

	std::string queryPath{normalizedPath};
	if (followRenames) {
		if (const auto renameIt = stagedRenameSources.find(normalizedPath); renameIt != stagedRenameSources.end()) {
			queryPath = renameIt->second;
		}
	}

	std::vector<std::string> args{"log", "--format=%aI%x1f%aN"};
	if (followRenames) {
		args.emplace_back("--follow");
	}
	args.emplace_back("--");
	args.push_back(std::move(queryPath));

	auto res = runGit(repoRoot, std::move(args));
	if (!res) {
		return util::Result<FileHistory, std::string>::err(res.error());
	}
	if (res.value().exitCode != 0) {
		return util::Result<FileHistory, std::string>::err("git log failed for '" + std::string{normalizedPath} +
		    "': " + std::string{trimWhitespace(res.value().stderrData)});
	}

	std::vector<std::string> revAuthors;
	const std::string_view stdoutView = res.value().stdoutData;
	std::size_t pos = 0;

	while (pos < stdoutView.size()) {
		const std::size_t lfPos = stdoutView.find('\n', pos);
		const std::size_t lineEnd = (lfPos == std::string_view::npos) ? stdoutView.size() : lfPos;
		std::string_view line = stdoutView.substr(pos, lineEnd - pos);
		if (!line.empty() && line.back() == '\r') {
			line.remove_suffix(1);
		}
		pos = (lfPos == std::string_view::npos) ? stdoutView.size() : (lfPos + 1);
		parseSingleLogLine(line, history, revAuthors);
	}

	history.authors = buildChronologicalAuthors(revAuthors);
	return util::Result<FileHistory, std::string>::ok(std::move(history));
}

util::Result<FileHistory, std::string> GitCliHistoryProvider::fileHistory(std::string_view repoRelativePath) const {
	const std::string normalized = util::normalizeRepoPath(repoRelativePath);
	if (normalized.empty()) {
		return util::Result<FileHistory, std::string>::err("file path cannot be empty");
	}

	if (preloaded) {
		std::string lookupPath = normalized;
		if (followRenames) {
			if (const auto renameIt = stagedRenameSources.find(normalized); renameIt != stagedRenameSources.end()) {
				lookupPath = renameIt->second;
			}
		}

		if (const auto it = preloadedHistory.find(lookupPath); it != preloadedHistory.end()) {
			FileHistory hist = it->second;
			hist.hasLocalChanges = localChangedPaths.contains(normalized);
			return util::Result<FileHistory, std::string>::ok(std::move(hist));
		}

		FileHistory fresh;
		fresh.hasLocalChanges = true;
		return util::Result<FileHistory, std::string>::ok(std::move(fresh));
	}

	return querySingleFileHistory(normalized);
}

util::Result<std::vector<std::string>, std::string> GitCliHistoryProvider::listRepositoryFiles(
    bool respectGitignore) const {
	std::vector<std::string> args{"ls-files", "-z", "--cached", "--others"};
	if (respectGitignore) {
		args.emplace_back("--exclude-standard");
	}

	auto res = runGit(repoRoot, std::move(args));
	if (!res) {
		return util::Result<std::vector<std::string>, std::string>::err(res.error());
	}
	if (res.value().exitCode != 0) {
		return util::Result<std::vector<std::string>, std::string>::err(
		    "git ls-files failed: " + std::string{trimWhitespace(res.value().stderrData)});
	}

	std::set<std::string, std::less<>> uniquePaths;
	for (const std::string_view raw : splitNullSeparated(res.value().stdoutData)) {
		const std::string normalized = util::normalizeRepoPath(raw);
		if (!normalized.empty()) {
			uniquePaths.insert(normalized);
		}
	}

	return util::Result<std::vector<std::string>, std::string>::ok(
	    std::vector<std::string>{uniquePaths.begin(), uniquePaths.end()});
}

} // namespace rightstamp::git
