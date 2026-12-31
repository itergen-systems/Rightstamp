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

#pragma once

#include "templating/templateContext.hpp"
#include "util/result.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>

namespace rightstamp::templating {

struct TemplateError {
	std::size_t line = 1;
	std::size_t column = 1;
	std::string message;

	[[nodiscard]] std::string format() const;
};

struct TemplateLimits {
	std::size_t maxBlockDepth = 64U;
	std::size_t maxExprDepth = 64U;
	std::size_t maxOutputBytes = std::size_t{1024U} * 1024U;
	std::size_t maxValueBytes = std::size_t{1024U} * 1024U;
	std::size_t maxTotalVariableBytes = std::size_t{4U} * 1024U * 1024U;
	std::size_t maxEvalSteps = 100'000U;
};

struct CompiledProgram;

class Template {
  public:
	[[nodiscard]] static util::Result<Template, TemplateError> parse(
	    std::string_view source, const TemplateLimits& limits = {});

	[[nodiscard]] util::Result<std::string, TemplateError> render(
	    const TemplateContext& context, const TemplateLimits& limits = {}) const;

  private:
	explicit Template(std::shared_ptr<const CompiledProgram> compiledProgram);

	std::shared_ptr<const CompiledProgram> program;
};

} // namespace rightstamp::templating
