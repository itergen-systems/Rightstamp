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

#include <type_traits>
#include <utility>
#include <variant>

namespace rightstamp::util {

template <typename T, typename E> class Result {
  public:
	[[nodiscard]] static Result ok(T value) {
		return Result{std::in_place_index<0>, std::move(value)};
	}

	[[nodiscard]] static Result err(E error) {
		return Result{std::in_place_index<1>, std::move(error)};
	}

	[[nodiscard]] bool hasValue() const noexcept {
		return storage.index() == 0;
	}

	[[nodiscard]] explicit operator bool() const noexcept {
		return hasValue();
	}

	[[nodiscard]] const T& value() const& {
		return std::get<0>(storage);
	}

	[[nodiscard]] T& value() & {
		return std::get<0>(storage);
	}

	[[nodiscard]] T&& value() && {
		return std::get<0>(std::move(storage));
	}

	[[nodiscard]] const E& error() const& {
		return std::get<1>(storage);
	}

	[[nodiscard]] E& error() & {
		return std::get<1>(storage);
	}

	[[nodiscard]] E&& error() && {
		return std::get<1>(std::move(storage));
	}

	template <typename U> [[nodiscard]] T valueOr(U&& defaultValue) const& {
		if (hasValue()) {
			return value();
		}
		return static_cast<T>(std::forward<U>(defaultValue));
	}

	template <typename U> [[nodiscard]] T valueOr(U&& defaultValue) && {
		if (hasValue()) {
			return std::move(*this).value();
		}
		return static_cast<T>(std::forward<U>(defaultValue));
	}

  private:
	template <std::size_t Index, typename Arg>
	explicit Result(std::in_place_index_t<Index> tag, Arg&& arg) : storage(tag, std::forward<Arg>(arg)) {}

	std::variant<T, E> storage;
};

template <typename E> class Result<void, E> {
  public:
	[[nodiscard]] static Result ok() {
		return Result{std::in_place_index<0>, std::monostate{}};
	}

	[[nodiscard]] static Result err(E error) {
		return Result{std::in_place_index<1>, std::move(error)};
	}

	[[nodiscard]] bool hasValue() const noexcept {
		return storage.index() == 0;
	}

	[[nodiscard]] explicit operator bool() const noexcept {
		return hasValue();
	}

	[[nodiscard]] const E& error() const& {
		return std::get<1>(storage);
	}

	[[nodiscard]] E& error() & {
		return std::get<1>(storage);
	}

	[[nodiscard]] E&& error() && {
		return std::get<1>(std::move(storage));
	}

  private:
	template <std::size_t Index, typename Arg>
	explicit Result(std::in_place_index_t<Index> tag, Arg&& arg) : storage(tag, std::forward<Arg>(arg)) {}

	std::variant<std::monostate, E> storage;
};

} // namespace rightstamp::util
