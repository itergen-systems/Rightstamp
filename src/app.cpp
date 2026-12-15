#include "app.hpp"

#include <ostream>

namespace rightstamp {

namespace {

void printUsage(std::ostream& out) {
	out << "Usage: rightstamp [options]\n"
		<< "\n"
		<< "Options:\n"
		<< "  -h, --help     Show this help message\n"
		<< "  -V, --version  Show the Rightstamp version\n";
}

} // namespace

ExitCode run(std::span<const std::string_view> args, std::ostream& out, std::ostream& err) {
	if (args.empty()) {
		printUsage(out);
		return ExitCode::Ok;
	}

	const std::string_view first = args.front();
	if (first == "-V" || first == "--version") {
		out << "rightstamp " << version() << '\n';
		return ExitCode::Ok;
	}

	if (first == "-h" || first == "--help") {
		printUsage(out);
		return ExitCode::Ok;
	}

	err << "rightstamp: unknown option '" << first << "'\n";
	return ExitCode::Error;
}

} // namespace rightstamp
