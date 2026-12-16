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

#include "config/config.hpp"

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace rightstamp::config {

enum class ScopeOutcome : std::uint8_t {
	Matched,
	ExcludedImplicit,
	ExcludedGlobal,
	Unmatched,
};

struct ScopeMatch {
	ScopeOutcome outcome = ScopeOutcome::Unmatched;
	const LicenseRule* license = nullptr;
	std::size_t licenseIndex = 0;

	[[nodiscard]] bool isMatched() const noexcept {
		return outcome == ScopeOutcome::Matched && license != nullptr;
	}
};

/// Resolves which [[license]] rule applies to a repository-relative path.
/// The referenced Config must outlive the ScopeResolver.
class ScopeResolver {
  public:
	explicit ScopeResolver(const Config& configuration) noexcept : config(&configuration) {}

	/// Resolves a repository-relative path (normalised automatically).
	/// Precedence:
	///   1. Implicit `.git` / `.git/**` exclusion
	///   2. Global `excludes`
	///   3. First matching `[[license]]` in declaration order
	[[nodiscard]] ScopeMatch resolve(std::string_view repoRelativePath) const;

	/// Returns the merged property map for a matched license (license props override global props).
	[[nodiscard]] PropertyMap effectiveProps(const LicenseRule& license) const;

  private:
	const Config* config;
};

} // namespace rightstamp::config
