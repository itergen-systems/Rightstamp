#pragma once

#include <iosfwd>
#include <span>
#include <string_view>

namespace rightstamp {

enum class ExitCode : int {
	Ok = 0,
	ChangesNeeded = 1,
	Error = 2,
};

[[nodiscard]] constexpr std::string_view version() noexcept {
	return RIGHTSTAMP_VERSION;
}

[[nodiscard]] ExitCode run(std::span<const std::string_view> args, std::ostream& out, std::ostream& err);

} // namespace rightstamp
