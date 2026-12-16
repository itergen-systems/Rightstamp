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

#include "templating/templateContext.hpp"

#include "util/pathUtil.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

namespace rightstamp::templating {

TemplateContext TemplateContext::build(const BuiltinVars& builtinVars, const util::PropertyMap& propMap) {
	TemplateContext ctx;

	for (const auto& [key, val] : propMap) {
		ctx.setProp(key, TemplateValue::fromPropertyValue(val));
	}

	const std::string normalizedPath = util::normalizeRepoPath(builtinVars.repoRelativePath);
	std::string dir;
	std::string filename = normalizedPath;

	if (const std::size_t slashPos = normalizedPath.rfind('/'); slashPos != std::string::npos) {
		dir = normalizedPath.substr(0, slashPos);
		filename = normalizedPath.substr(slashPos + 1);
	}

	std::string fileStem = filename;
	std::string fileExt;
	if (const std::size_t dotPos = filename.rfind('.');
	    dotPos != std::string_view::npos && dotPos > 0 && dotPos + 1 < filename.size()) {
		fileStem = filename.substr(0, dotPos);
		fileExt = filename.substr(dotPos + 1);
	}

	std::string projectName = builtinVars.repoName;
	if (const auto propIt = ctx.props.find("project"); propIt != ctx.props.end()) {
		if (auto projectStr = propIt->second.toString(); projectStr.has_value() && !projectStr->empty()) {
			projectName = std::move(*projectStr);
		}
	}

	ctx.setBuiltin("startYear", TemplateValue{builtinVars.startYear});
	ctx.setBuiltin("endYear", TemplateValue{builtinVars.endYear});
	ctx.setBuiltin("currentYear", TemplateValue{builtinVars.currentYear});
	ctx.setBuiltin("firstCommitYear",
	    builtinVars.firstCommitYear.has_value() ? TemplateValue{*builtinVars.firstCommitYear}
	                                            : TemplateValue::undefined());
	ctx.setBuiltin("lastCommitYear",
	    builtinVars.lastCommitYear.has_value() ? TemplateValue{*builtinVars.lastCommitYear}
	                                           : TemplateValue::undefined());
	ctx.setBuiltin("originalComment",
	    builtinVars.originalComment.has_value() ? TemplateValue{*builtinVars.originalComment}
	                                            : TemplateValue::undefined());
	ctx.setBuiltin("filepath", TemplateValue{normalizedPath});
	ctx.setBuiltin("dir", TemplateValue{std::move(dir)});
	ctx.setBuiltin("filename", TemplateValue{std::move(filename)});
	ctx.setBuiltin("fileStem", TemplateValue{std::move(fileStem)});
	ctx.setBuiltin("fileExt", TemplateValue{std::move(fileExt)});
	ctx.setBuiltin("license", TemplateValue{builtinVars.licenseName});
	ctx.setBuiltin("project", TemplateValue{std::move(projectName)});
	ctx.setBuiltin("authors", TemplateValue{builtinVars.authors});

	return ctx;
}

void TemplateContext::setBuiltin(std::string name, TemplateValue value) {
	builtins.insert_or_assign(std::move(name), std::move(value));
}

void TemplateContext::setProp(std::string name, TemplateValue value) {
	props.insert_or_assign(std::move(name), std::move(value));
}

TemplateValue TemplateContext::lookupProp(std::string_view name) const {
	if (const auto it = props.find(name); it != props.end()) {
		return it->second;
	}
	return TemplateValue::undefined();
}

TemplateValue TemplateContext::lookupTopLevel(std::string_view name) const {
	if (const auto it = builtins.find(name); it != builtins.end()) {
		return it->second;
	}
	if (const auto it = props.find(name); it != props.end()) {
		return it->second;
	}
	return TemplateValue::undefined();
}

} // namespace rightstamp::templating
