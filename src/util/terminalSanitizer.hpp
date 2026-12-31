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

#include <string>
#include <string_view>

namespace rightstamp::util {

/// Escapes control characters, line/paragraph separators, bidirectional controls,
/// and invalid UTF-8 bytes so untrusted paths and diagnostics can be printed
/// safely on a single line without forging output lines or injecting terminal escapes.
[[nodiscard]] std::string sanitizeForDisplay(std::string_view text);

} // namespace rightstamp::util
