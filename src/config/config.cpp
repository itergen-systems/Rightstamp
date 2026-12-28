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
	style::StyleRegistry registry =
	    style::StyleRegistry::withDefaults(config.preambleBlankLines, config.headerBlankLines);

	for (const auto& [name, custom] : config.commentStyles) {
		registry.registerCustomStyle(style::CommentStyle{.name = custom.name,
		    .open = custom.open,
		    .line = custom.line,
		    .close = custom.close,
		    .padTop = custom.padTop,
		    .padBottom = custom.padBottom});
	}

	for (const StyleRule& rule : config.styles) {
		registry.addRule(
		    rule.extensions, rule.filenames, rule.style, rule.accept, rule.preambleBlankLines, rule.headerBlankLines);
	}

	return registry;
}

} // namespace rightstamp::config
