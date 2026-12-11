// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#ifndef BRAVE_COMPONENTS_BRAVE_RECALL_RECALL_TEXT_UTILS_H_
#define BRAVE_COMPONENTS_BRAVE_RECALL_RECALL_TEXT_UTILS_H_

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "url/gurl.h"

namespace brave_recall {

inline constexpr size_t kMaxPageChars = 200000;

// Returns the user-facing site grouping (eTLD+1 with fallback, stripped of
// "www."). E.g. "shop.example.com" -> "example.com".
std::string SiteOf(std::string_view host);

// Normalizes user-entered site/URL strings into a canonical domain via SiteOf.
std::optional<std::string> NormalizeSiteInput(std::string_view raw_input);

// Strips URL fragment (#...) and empty trailing '?'.
std::string CanonicalUrl(const GURL& url);

// Returns true if the URL/host is ignored by Recall (non-HTTP/S, search
// engines, local hosts, captive portals, or user-excluded sites).
bool IsBlockedUrl(const GURL& url,
                  const std::vector<std::string>& excluded_sites,
                  bool paused);

// Extracts normalized visible lines from raw document.body.innerText output.
std::vector<std::string> NormalizeVisibleLines(std::string_view raw_text);

// Merges new lines into existing stored page text while preserving order,
// deduplicating exact lines, and capping at kMaxPageChars.
std::string MergeText(std::optional<std::string_view> existing_text,
                      const std::vector<std::string>& new_lines);

struct GoogleAiCapture {
  std::string canonical_url;
  std::string title;
  std::vector<std::string> lines;
};

// If `url` is a Google Search page and `save_ai_overview` is enabled, extracts
// only the AI Overview / AI Mode answer lines and canonical search URL.
// Returns std::nullopt if no AI Overview was present or URL is not Google.
bool IsGoogleSearchUrl(const GURL& url);
std::optional<GoogleAiCapture> ExtractGoogleAiCapture(
    const GURL& url,
    const std::vector<std::string>& lines,
    bool save_ai_overview);

}  // namespace brave_recall

#endif  // BRAVE_COMPONENTS_BRAVE_RECALL_RECALL_TEXT_UTILS_H_
