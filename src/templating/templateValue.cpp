#include "templating/templateValue.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace rightstamp::templating {

TemplateValue TemplateValue::fromPropertyValue(const config::PropertyValue& prop) {
	return std::visit(
		[](const auto& val) -> TemplateValue {
			return TemplateValue{val};
		},
		prop);
}

bool TemplateValue::isTruthy() const noexcept {
	if (isUndefined()) {
		return false;
	}
	if (isBool()) {
		return asBool();
	}
	if (isInt()) {
		return asInt() != 0;
	}
	if (isString()) {
		return !asString().empty();
	}
	return !asList().empty();
}

bool TemplateValue::isEmptyOrUndefined() const noexcept {
	if (isUndefined()) {
		return true;
	}
	if (isString()) {
		return asString().empty();
	}
	if (isList()) {
		return asList().empty();
	}
	return false;
}

std::optional<std::string> TemplateValue::toString() const {
	if (isUndefined()) {
		return std::nullopt;
	}
	if (isString()) {
		return asString();
	}
	if (isBool()) {
		return asBool() ? std::string{"true"} : std::string{"false"};
	}
	if (isInt()) {
		return std::to_string(asInt());
	}

	const auto& list = asList();
	std::string joined;
	for (std::size_t i = 0; i < list.size(); ++i) {
		if (i > 0) {
			joined.append(", ");
		}
		joined.append(list[i]);
	}
	return joined;
}

bool TemplateValue::equals(const TemplateValue& other) const noexcept {
	if (storage.index() != other.storage.index()) {
		return false;
	}
	if (isUndefined()) {
		return true;
	}
	if (isString()) {
		return asString() == other.asString();
	}
	if (isBool()) {
		return asBool() == other.asBool();
	}
	if (isInt()) {
		return asInt() == other.asInt();
	}
	return asList() == other.asList();
}

std::optional<int> TemplateValue::compare(const TemplateValue& other) const noexcept {
	if (isInt() && other.isInt()) {
		if (asInt() < other.asInt()) {
			return -1;
		}
		if (asInt() > other.asInt()) {
			return 1;
		}
		return 0;
	}
	if (isString() && other.isString()) {
		const int cmp = asString().compare(other.asString());
		if (cmp < 0) {
			return -1;
		}
		if (cmp > 0) {
			return 1;
		}
		return 0;
	}
	return std::nullopt;
}

} // namespace rightstamp::templating
