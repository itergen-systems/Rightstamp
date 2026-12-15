#include "util/pathUtil.hpp"

#include <cstddef>
#include <string>
#include <string_view>

namespace rightstamp::util {

std::string normalizeRepoPath(std::string_view path) {
	std::string result;
	result.reserve(path.size());

	std::size_t index = 0;
	while (index < path.size()) {
		while (index < path.size() && (path[index] == '/' || path[index] == '\\')) {
			++index;
		}
		if (index >= path.size()) {
			break;
		}

		const std::size_t segStart = index;
		while (index < path.size() && path[index] != '/' && path[index] != '\\') {
			++index;
		}

		const std::string_view segment = path.substr(segStart, index - segStart);
		if (segment == ".") {
			continue;
		}

		if (!result.empty()) {
			result.push_back('/');
		}
		result.append(segment);
	}

	return result;
}

} // namespace rightstamp::util
