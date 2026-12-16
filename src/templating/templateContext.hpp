#pragma once

#include "templating/templateValue.hpp"
#include "util/propertyValue.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rightstamp::templating {

struct BuiltinVars {
	std::int64_t startYear = 0;
	std::int64_t endYear = 0;
	std::int64_t currentYear = 0;
	std::optional<std::int64_t> firstCommitYear;
	std::optional<std::int64_t> lastCommitYear;
	std::optional<std::string> originalComment;
	std::string repoRelativePath;
	std::string licenseName;
	std::string repoName;
	std::vector<std::string> authors;
};

class TemplateContext {
  public:
	[[nodiscard]] static TemplateContext build(const BuiltinVars& builtinVars, const util::PropertyMap& propMap = {});

	void setBuiltin(std::string name, TemplateValue value);
	void setProp(std::string name, TemplateValue value);

	/// Looks up a variable under `props.<name>`. Returns Undefined if absent.
	[[nodiscard]] TemplateValue lookupProp(std::string_view name) const;

	/// Looks up a top-level variable (built-ins take precedence, falling back to props).
	[[nodiscard]] TemplateValue lookupTopLevel(std::string_view name) const;

  private:
	std::map<std::string, TemplateValue, std::less<>> builtins;
	std::map<std::string, TemplateValue, std::less<>> props;
};

} // namespace rightstamp::templating
