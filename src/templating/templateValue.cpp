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

#include "templating/templateValue.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace rightstamp::templating {

TemplateValue TemplateValue::fromPropertyValue(const util::PropertyValue& prop) {
	return std::visit([](const auto& val) -> TemplateValue { return TemplateValue{val}; }, prop);
}

bool TemplateValue::isTruthy() const noexcept {
	if (const auto* val = std::get_if<bool>(&storage); val != nullptr) {
		return *val;
	}
	if (const auto* val = std::get_if<std::int64_t>(&storage); val != nullptr) {
		return *val != 0;
	}
	if (const auto* val = std::get_if<std::string>(&storage); val != nullptr) {
		return !val->empty();
	}
	if (const auto* val = std::get_if<std::vector<std::string>>(&storage); val != nullptr) {
		return !val->empty();
	}
	return false;
}

bool TemplateValue::isEmptyOrUndefined() const noexcept {
	if (isUndefined()) {
		return true;
	}
	if (const auto* val = std::get_if<std::string>(&storage); val != nullptr) {
		return val->empty();
	}
	if (const auto* val = std::get_if<std::vector<std::string>>(&storage); val != nullptr) {
		return val->empty();
	}
	return false;
}

std::optional<std::string> TemplateValue::toString() const {
	if (isUndefined()) {
		return std::nullopt;
	}
	if (const auto* val = std::get_if<std::string>(&storage); val != nullptr) {
		return *val;
	}
	if (const auto* val = std::get_if<bool>(&storage); val != nullptr) {
		return *val ? std::string{"true"} : std::string{"false"};
	}
	if (const auto* val = std::get_if<std::int64_t>(&storage); val != nullptr) {
		return std::to_string(*val);
	}

	const auto* list = std::get_if<std::vector<std::string>>(&storage);
	if (list == nullptr) {
		return std::nullopt;
	}
	std::string joined;
	for (std::size_t i = 0; i < list->size(); ++i) {
		if (i > 0) {
			joined.append(", ");
		}
		joined.append((*list)[i]);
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
	if (const auto* lhs = std::get_if<std::string>(&storage); lhs != nullptr) {
		const auto* rhs = std::get_if<std::string>(&other.storage);
		return rhs != nullptr && *lhs == *rhs;
	}
	if (const auto* lhs = std::get_if<bool>(&storage); lhs != nullptr) {
		const auto* rhs = std::get_if<bool>(&other.storage);
		return rhs != nullptr && *lhs == *rhs;
	}
	if (const auto* lhs = std::get_if<std::int64_t>(&storage); lhs != nullptr) {
		const auto* rhs = std::get_if<std::int64_t>(&other.storage);
		return rhs != nullptr && *lhs == *rhs;
	}
	const auto* lhs = std::get_if<std::vector<std::string>>(&storage);
	const auto* rhs = std::get_if<std::vector<std::string>>(&other.storage);
	return lhs != nullptr && rhs != nullptr && *lhs == *rhs;
}

std::optional<int> TemplateValue::compare(const TemplateValue& other) const noexcept {
	if (const auto* lhs = std::get_if<std::int64_t>(&storage); lhs != nullptr) {
		const auto* rhs = std::get_if<std::int64_t>(&other.storage);
		if (rhs == nullptr) {
			return std::nullopt;
		}
		if (*lhs < *rhs) {
			return -1;
		}
		if (*lhs > *rhs) {
			return 1;
		}
		return 0;
	}
	if (const auto* lhs = std::get_if<std::string>(&storage); lhs != nullptr) {
		const auto* rhs = std::get_if<std::string>(&other.storage);
		if (rhs == nullptr) {
			return std::nullopt;
		}
		const int cmp = lhs->compare(*rhs);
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
