#include "app.hpp"
#include "git/historyProvider.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <filesystem>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

namespace {

class StubHistoryProvider final : public rightstamp::git::HistoryProvider {
public:
	explicit StubHistoryProvider(std::optional<int> year) : commitYear(year) {}

	[[nodiscard]] std::optional<int> firstCommitYear(const std::filesystem::path& /*filePath*/) const override {
		return commitYear;
	}

private:
	std::optional<int> commitYear;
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
	const StubHistoryProvider tracked{2023};
	const StubHistoryProvider untracked{std::nullopt};

	REQUIRE(tracked.firstCommitYear("src/main.cpp") == 2023);
	REQUIRE_FALSE(untracked.firstCommitYear("new_file.cpp").has_value());
}
