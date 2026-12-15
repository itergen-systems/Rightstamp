#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <variant>
#include <vector>

namespace rightstamp::util {

using PropertyValue = std::variant<std::string, bool, std::int64_t, std::vector<std::string>>;
using PropertyMap = std::map<std::string, PropertyValue, std::less<>>;

} // namespace rightstamp::util
