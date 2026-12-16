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

} // namespace rightstamp::util
