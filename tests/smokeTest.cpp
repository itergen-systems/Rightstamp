#include "app.hpp"
#include "git/historyProvider.hpp"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

namespace {

class StubHistoryProvider final : public rightstamp::git::HistoryProvider {
  public:
	explicit StubHistoryProvider(rightstamp::git::FileHistory fileHist) : stubHistory(std::move(fileHist)) {}

	[[nodiscard]] rightstamp::util::Result<rightstamp::git::FileHistory, std::string> fileHistory(
	    std::string_view /*repoRelativePath*/) const override {
		return rightstamp::util::Result<rightstamp::git::FileHistory, std::string>::ok(stubHistory);
	}

	[[nodiscard]] rightstamp::util::Result<bool, std::string> isShallowRepository() const override {
		return rightstamp::util::Result<bool, std::string>::ok(false);
	}

	[[nodiscard]] std::optional<std::string> currentUserName() const override {
		return std::string{"Test User"};
	}

  private:
	rightstamp::git::FileHistory stubHistory;
};

} // namespace

TEST_CASE("rightstamp exposes a non-empty version", "[app]") {
	REQUIRE_FALSE(rightstamp::version().empty());
}

TEST_CASE("rightstamp CLI prints version and help", "[app]") {
	std::ostringstream out;
	std::ostringstream err;

	SECTION("--version succeeds and writes version") {
		const std::array<std::string_view, 1> args{"--version"};
		const auto code = rightstamp::run(args, out, err);

		REQUIRE(code == rightstamp::ExitCode::Ok);
		REQUIRE(out.str() == std::string{"rightstamp "} + std::string{rightstamp::version()} + "\n");
		REQUIRE(err.str().empty());
	}

	SECTION("unknown option returns error") {
		const std::array<std::string_view, 1> args{"--does-not-exist"};
		const auto code = rightstamp::run(args, out, err);

		REQUIRE(code == rightstamp::ExitCode::Error);
		REQUIRE(out.str().empty());
		REQUIRE_FALSE(err.str().empty());
	}
}

TEST_CASE("HistoryProvider interface supports swappable implementations", "[git]") {
	const StubHistoryProvider tracked{rightstamp::git::FileHistory{2023, 2025, {"Alice"}, false}};
	const StubHistoryProvider untracked{rightstamp::git::FileHistory{std::nullopt, std::nullopt, {}, true}};

	const auto trackedRes = tracked.fileHistory("src/main.cpp");
	REQUIRE(trackedRes.hasValue());
	REQUIRE(trackedRes.value().firstCommitYear == 2023);
	REQUIRE(trackedRes.value().lastCommitYear == 2025);

	const auto untrackedRes = untracked.fileHistory("new_file.cpp");
	REQUIRE(untrackedRes.hasValue());
	REQUIRE_FALSE(untrackedRes.value().firstCommitYear.has_value());
}
