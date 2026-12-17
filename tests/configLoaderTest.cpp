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

#include "config/configLoader.hpp"

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace {

struct TempDir {
	std::filesystem::path path;

	explicit TempDir(std::string_view suffix) {
		path = std::filesystem::temp_directory_path() / ("rightstamp_test_" + std::string{suffix});
		std::filesystem::remove_all(path);
		std::filesystem::create_directories(path);
	}

	~TempDir() {
		std::error_code ec;
		std::filesystem::remove_all(path, ec);
	}

	TempDir(const TempDir&) = delete;
	TempDir& operator=(const TempDir&) = delete;
	TempDir(TempDir&&) = delete;
	TempDir& operator=(TempDir&&) = delete;
};

void writeFile(const std::filesystem::path& filePath, std::string_view content) {
	std::filesystem::create_directories(filePath.parent_path());
	std::ofstream out(filePath, std::ios::binary);
	out.write(content.data(), static_cast<std::streamsize>(content.size()));
}

} // namespace

TEST_CASE("loadConfigFromString parses a full multi-scope configuration", "[config][loader]") {
	constexpr std::string_view tomlText = R"toml(
excludes = ["vendor/**", "node_modules/**", "regex:\\.generated\\."]

[git]
follow_renames = true
respect_gitignore = false

[props]
owner = "Itergen Systems Ltd."
internal = true
year_floor = 2020
tags = ["core", "cpp"]

[[license]]
name = "oss-lib"
includes = ["modules/oss-lib/**"]
text = """
Copyright (c) {{ startYear }}{% if endYear > startYear %}-{{ endYear }}{% endif %} {{ props.owner }}.
SPDX-License-Identifier: MIT
"""

[license.props]
owner = "OSS Contributors"
spdx = "MIT"

[[license]]
name = "proprietary"
includes = ["**/*"]
excludes = ["docs/**"]
text = "Copyright (c) {{ startYear }}{% if endYear > startYear %}-{{ endYear }}{% endif %} {{ props.owner }}. All rights reserved.\n"
replaces = ['(?i)copyright \(c\) \d{4}(-\d{4})? Itergen']

[[style]]
extensions = [".php", "js", "ts"]
filenames = ["Makefile"]
style = "slashstar"
accept = ["slashstar", "javadoc", "doubleslash"]

[comment_styles.custom_sql]
line = "-- "

[comment_styles.custom_block]
open = "(*"
line = " * "
close = " *)"
)toml";

	const auto result = rightstamp::config::loadConfigFromString(tomlText);
	REQUIRE(result.hasValue());

	const auto& cfg = result.value();
	REQUIRE(cfg.excludes.size() == 3);
	REQUIRE(cfg.git.followRenames);
	REQUIRE_FALSE(cfg.git.respectGitignore);

	REQUIRE(std::get<std::string>(cfg.props.at("owner")) == "Itergen Systems Ltd.");
	REQUIRE(std::get<bool>(cfg.props.at("internal")) == true);
	REQUIRE(std::get<std::int64_t>(cfg.props.at("year_floor")) == 2020);
	REQUIRE(std::get<std::vector<std::string>>(cfg.props.at("tags")) == std::vector<std::string>{"core", "cpp"});

	REQUIRE(cfg.licenses.size() == 2);
	REQUIRE(cfg.licenses[0].name == "oss-lib");
	REQUIRE(std::get<std::string>(cfg.licenses[0].props.at("owner")) == "OSS Contributors");
	REQUIRE(cfg.licenses[1].name == "proprietary");
	REQUIRE(cfg.licenses[1].replaces.size() == 1);
	REQUIRE(cfg.licenses[1].replaces[0].matches("Copyright (c) 2023-2026 Itergen Systems"));

	REQUIRE(cfg.styles.size() == 1);
	REQUIRE(cfg.styles[0].extensions == std::vector<std::string>{"php", "js", "ts"});
	REQUIRE(cfg.styles[0].filenames == std::vector<std::string>{"Makefile"});
	REQUIRE(cfg.styles[0].style == "slashstar");
	REQUIRE(cfg.styles[0].accept.size() == 3);

	REQUIRE(cfg.commentStyles.size() == 2);
	REQUIRE(cfg.commentStyles.at("custom_sql").line == "-- ");
	REQUIRE(cfg.commentStyles.at("custom_block").open == "(*");
	REQUIRE(cfg.commentStyles.at("custom_block").close == " *)");

	const auto styleRegistry = rightstamp::config::buildStyleRegistry(cfg);
	const auto phpStyle = styleRegistry.resolveForPath("src/index.php");
	REQUIRE(phpStyle.has_value());
	REQUIRE(phpStyle->primary.name == "slashstar");
	const auto makeStyle = styleRegistry.resolveForPath("Makefile");
	REQUIRE(makeStyle.has_value());
	REQUIRE(makeStyle->primary.name == "slashstar");
}

TEST_CASE("loadConfigFromFile resolves relative license file templates", "[config][loader]") {
	const TempDir temp{"config_loader_file"};
	writeFile(temp.path / "headers" / "mit.txt", "Copyright (c) {{ startYear }} {{ props.owner }}.\r\nMIT\r\n");
	writeFile(temp.path / "rightstamp.toml", R"toml(
[[license]]
name = "mit"
includes = ["src/**"]
file = "headers/mit.txt"
)toml");

	const auto result = rightstamp::config::loadConfigFromFile(temp.path / "rightstamp.toml");
	REQUIRE(result.hasValue());
	REQUIRE(result.value().configPath == temp.path / "rightstamp.toml");
	REQUIRE(result.value().licenses.size() == 1);
	REQUIRE(result.value().licenses[0].text == "Copyright (c) {{ startYear }} {{ props.owner }}.\nMIT\n");
	REQUIRE(result.value().licenses[0].sourceFile.has_value());
}

TEST_CASE("loadConfigFromString validates strictly and collects multiple diagnostics", "[config][loader]") {
	SECTION("unknown keys and invalid fields are all reported in one pass") {
		constexpr std::string_view badToml = R"toml(
unknown_top = true

[git]
follow_rename = true

[props]
ratio = 3.14

[[license]]
name = "dup"
includes = []
text = "hi"
file = "other.txt"
replaces = ["[invalid"]
unknown_lic = 1

[[license]]
name = "dup"
includes = ["src/{unclosed"]
extra_bad = "x"

[[style]]
filenames = ["dir/Makefile"]
unknown_style_key = true

[comment_styles.broken]
open = "/*"
)toml";

		const auto result = rightstamp::config::loadConfigFromString(badToml);
		REQUIRE_FALSE(result.hasValue());

		const auto& diags = result.error();
		// Expect at least: unknown_top, follow_rename, float prop, empty includes,
		// mutually exclusive text/file, bad regex, unknown_lic, duplicate name,
		// unclosed brace glob, missing text/file, unknown key in license[1],
		// bad filename separator, missing style, unknown_style_key, broken comment_style
		REQUIRE(diags.size() >= 10);

		const auto hasDiag = [&](std::string_view section, std::string_view key) {
			return std::any_of(diags.begin(), diags.end(),
			    [&](const rightstamp::config::Diagnostic& d) { return d.section == section && d.key == key; });
		};

		REQUIRE(hasDiag("root", "unknown_top"));
		REQUIRE(hasDiag("git", "follow_rename"));
		REQUIRE(hasDiag("props", "ratio"));
		REQUIRE(hasDiag("license[0]", "includes"));
		REQUIRE(hasDiag("license[0]", "file"));
		REQUIRE(hasDiag("license[0]", "replaces[0]"));
		REQUIRE(hasDiag("license[1]", "name"));
		REQUIRE(hasDiag("license[1]", "includes[0]"));
		REQUIRE(hasDiag("style[0]", "style"));
		REQUIRE(hasDiag("comment_styles.broken", ""));
	}

	SECTION("missing license block is rejected") {
		const auto result = rightstamp::config::loadConfigFromString("[git]\nfollow_renames = true\n");
		REQUIRE_FALSE(result.hasValue());
		REQUIRE(result.error().size() == 1);
		REQUIRE(result.error()[0].key == "license");
	}

	SECTION("TOML syntax error returns diagnostic with line number") {
		const auto result = rightstamp::config::loadConfigFromString("[[license]]\nname = \n");
		REQUIRE_FALSE(result.hasValue());
		REQUIRE(result.error().size() == 1);
		REQUIRE(result.error()[0].line.has_value());
		REQUIRE_FALSE(result.error()[0].format().empty());
	}

	SECTION("missing referenced license file fails validation") {
		const TempDir temp{"config_loader_missing_file"};
		writeFile(temp.path / "rightstamp.toml", R"toml(
[[license]]
name = "missing"
includes = ["**/*"]
file = "does-not-exist.txt"
)toml");

		const auto result = rightstamp::config::loadConfigFromFile(temp.path / "rightstamp.toml");
		REQUIRE_FALSE(result.hasValue());
		REQUIRE(result.error().size() == 1);
		REQUIRE(result.error()[0].key == "file");
	}

	SECTION("unknown style names in [[style]] fail validation while custom styles pass") {
		constexpr std::string_view unknownStyleToml = R"toml(
[[license]]
name = "main"
includes = ["**/*"]
text = "Copyright"

[[style]]
extensions = ["php"]
style = "slashstarr"
accept = ["slashstar", "nonexistent"]
)toml";

		const auto bad = rightstamp::config::loadConfigFromString(unknownStyleToml);
		REQUIRE_FALSE(bad.hasValue());
		REQUIRE(bad.error().size() == 2);
		REQUIRE(bad.error()[0].key == "style");
		REQUIRE(bad.error()[1].key == "accept[1]");

		// Custom style declared AFTER [[style]] must still validate cleanly
		constexpr std::string_view customOrderToml = R"toml(
[[license]]
name = "main"
includes = ["**/*"]
text = "Copyright"

[[style]]
extensions = ["ml"]
style = "ocaml"

[comment_styles.ocaml]
open = "(*"
line = " * "
close = " *)"
)toml";

		const auto ok = rightstamp::config::loadConfigFromString(customOrderToml);
		REQUIRE(ok.hasValue());
	}

	SECTION("invalid template syntax in [[license]].text is rejected eagerly on load") {
		constexpr std::string_view badTemplateToml = R"toml(
[[license]]
name = "broken"
includes = ["**/*"]
text = "Copyright (c) {{ years } {% if props.spdx %}MIT"
)toml";

		const auto result = rightstamp::config::loadConfigFromString(badTemplateToml);
		REQUIRE_FALSE(result.hasValue());
		REQUIRE(result.error().size() == 1);
		REQUIRE(result.error()[0].section == "license[0]");
		REQUIRE(result.error()[0].key == "text");
	}
}

TEST_CASE("loadConfigFromString enforces min_version and short-circuits on older binaries", "[config][loader]") {
	SECTION("satisfied by exact, newer, rc, and dev versions sharing numeric X.Y.Z core") {
		constexpr std::string_view tomlText = R"toml(
min_version = "0.2.0"

[[license]]
name = "main"
includes = ["src/**"]
text = "Copyright (c) {{ startYear }} Itergen Systems Ltd."
)toml";

		for (const std::string_view running :
		    {"0.2.0", "0.2.1", "0.3.0", "1.0.0", "0.2.0-rc.1", "0.2.0-dev.3+abcdef1234", "0.2.0-dev+5397008848"}) {
			const auto res = rightstamp::config::loadConfigFromString(tomlText, std::nullopt, running);
			REQUIRE(res.hasValue());
			REQUIRE(res.value().minVersion == "0.2.0");
		}
	}

	SECTION("older binary short-circuits before unknown keys or newer template filters") {
		constexpr std::string_view futureToml = R"toml(
min_version = "0.3.0"
future_top_level_key = true

[[license]]
name = "future"
includes = ["src/**"]
text = "Copyright {{ startYear | futureFilterThatDoesNotExist }}"
)toml";

		const auto res = rightstamp::config::loadConfigFromString(futureToml, std::nullopt, "0.2.1");
		REQUIRE_FALSE(res.hasValue());
		REQUIRE(res.error().size() == 1);
		REQUIRE(res.error()[0].section == "root");
		REQUIRE(res.error()[0].key == "min_version");
		REQUIRE(res.error()[0].message.find(">= 0.3.0") != std::string::npos);
		REQUIRE(res.error()[0].message.find("0.2.1") != std::string::npos);
	}

	SECTION("malformed min_version values are rejected") {
		const std::array<std::string_view, 6> badSpecs{
		    "min_version = 2",
		    "min_version = \"v0.2.0\"",
		    "min_version = \"0.2\"",
		    "min_version = \"0.2.0-rc.1\"",
		    "min_version = \"01.2.0\"",
		    "min_version = \"\"",
		};
		for (const std::string_view badSpec : badSpecs) {
			const std::string doc =
			    std::string{badSpec} + "\n[[license]]\nname = \"x\"\nincludes = [\"**/*\"]\ntext = \"Copyright\"\n";
			const auto res = rightstamp::config::loadConfigFromString(doc, std::nullopt, "1.0.0");
			REQUIRE_FALSE(res.hasValue());
			REQUIRE(res.error().size() == 1);
			REQUIRE(res.error()[0].section == "root");
			REQUIRE(res.error()[0].key == "min_version");
		}
	}
}
