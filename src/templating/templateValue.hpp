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

#include "util/propertyValue.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace rightstamp::templating {

class TemplateValue {
  public:
	using Storage = std::variant<std::monostate, std::string, bool, std::int64_t, std::vector<std::string>>;

	TemplateValue() = default;
	explicit TemplateValue(std::string value) : storage(std::move(value)) {}
	explicit TemplateValue(const char* value) : storage(std::string{value}) {}
	explicit TemplateValue(bool value) : storage(value) {}
	explicit TemplateValue(std::int64_t value) : storage(value) {}
	explicit TemplateValue(std::vector<std::string> value) : storage(std::move(value)) {}

	[[nodiscard]] static TemplateValue undefined() noexcept {
		return TemplateValue{};
	}

	[[nodiscard]] static TemplateValue fromPropertyValue(const util::PropertyValue& prop);

	[[nodiscard]] bool isUndefined() const noexcept {
		return std::holds_alternative<std::monostate>(storage);
	}

	[[nodiscard]] bool isString() const noexcept {
		return std::holds_alternative<std::string>(storage);
	}

	[[nodiscard]] bool isBool() const noexcept {
		return std::holds_alternative<bool>(storage);
	}

	[[nodiscard]] bool isInt() const noexcept {
		return std::holds_alternative<std::int64_t>(storage);
	}

	[[nodiscard]] bool isList() const noexcept {
		return std::holds_alternative<std::vector<std::string>>(storage);
	}

	[[nodiscard]] bool isTruthy() const noexcept;
	[[nodiscard]] bool isEmptyOrUndefined() const noexcept;

	[[nodiscard]] const std::string& asString() const {
		return std::get<std::string>(storage);
	}

	[[nodiscard]] bool asBool() const {
		return std::get<bool>(storage);
	}

	[[nodiscard]] std::int64_t asInt() const {
		return std::get<std::int64_t>(storage);
	}

	[[nodiscard]] const std::vector<std::string>& asList() const {
		return std::get<std::vector<std::string>>(storage);
	}

	/// Formats a defined value as a string (lists join with ", ").
	/// Returns std::nullopt if the value is Undefined.
	[[nodiscard]] std::optional<std::string> toString() const;

	[[nodiscard]] bool equals(const TemplateValue& other) const noexcept;

	/// Compares two values for ordering (<, <=, >, >=).
	/// Returns -1, 0, or 1 if comparable; std::nullopt if types cannot be ordered.
	[[nodiscard]] std::optional<int> compare(const TemplateValue& other) const noexcept;

  private:
	Storage storage;
};

} // namespace rightstamp::templating
