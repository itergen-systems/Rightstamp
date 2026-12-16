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

struct CompiledProgram;

class Template {
  public:
	[[nodiscard]] static util::Result<Template, TemplateError> parse(std::string_view source);

	[[nodiscard]] util::Result<std::string, TemplateError> render(const TemplateContext& context) const;

  private:
	explicit Template(std::shared_ptr<const CompiledProgram> compiledProgram);

	std::shared_ptr<const CompiledProgram> program;
};

} // namespace rightstamp::templating
