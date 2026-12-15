#include "app.hpp"

#include <cstddef>
#include <iostream>
#include <span>
#include <string_view>
#include <vector>

int main(int argc, char** argv) {
	const std::size_t count = argc > 0 ? static_cast<std::size_t>(argc) : std::size_t{0};
	const std::span<char*> rawArgs(argv, count);

	std::vector<std::string_view> args;
	if (rawArgs.size() > 1) {
		args.reserve(rawArgs.size() - 1);
		for (const char* arg : rawArgs.subspan(1)) {
			args.emplace_back(arg);
		}
	}

	return static_cast<int>(rightstamp::run(args, std::cout, std::cerr));
}
