#include "config/config.hpp"

#include <sstream>
#include <string>

namespace rightstamp::config {

std::string Diagnostic::format() const {
	std::ostringstream out;
	if (line.has_value()) {
		out << "line " << *line << ": ";
	}
	if (!section.empty()) {
		out << "[" << section << "]";
		if (!key.empty()) {
			out << "." << key;
		}
		out << ": ";
	} else if (!key.empty()) {
		out << key << ": ";
	}
	out << message;
	return out.str();
}

style::StyleRegistry buildStyleRegistry(const Config& config) {
	style::StyleRegistry registry = style::StyleRegistry::withDefaults();

	for (const auto& [name, custom] : config.commentStyles) {
		registry.registerCustomStyle(
		    style::CommentStyle{.name = custom.name, .open = custom.open, .line = custom.line, .close = custom.close});
	}

	for (const StyleRule& rule : config.styles) {
		registry.addRule(rule.extensions, rule.filenames, rule.style, rule.accept);
	}

	return registry;
}

} // namespace rightstamp::config
