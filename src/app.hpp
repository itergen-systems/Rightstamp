#pragma once

#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <optional>
#include <span>
#include <string_view>

namespace rightstamp {

enum class ExitCode : std::uint8_t {
	Ok = 0,
	ChangesNeeded = 1,
	Error = 2,
};

[[nodiscard]] constexpr std::string_view version() noexcept {
	return RIGHTSTAMP_VERSION;
}

[[nodiscard]] ExitCode run(std::span<const std::string_view> args, std::ostream& out, std::ostream& err);

[[nodiscard]] ExitCode run(std::span<const std::string_view> args, const std::filesystem::path& workingDir,
                           std::ostream& out, std::ostream& err, std::optional<int> currentYearOverride = std::nullopt);

} // namespace rightstamp
