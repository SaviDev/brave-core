// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#include "brave/components/brave_recall/recall_text_utils.h"

#include "testing/gtest/include/gtest/gtest.h"
#include "url/gurl.h"

namespace brave_recall {

TEST(RecallTextUtilsTest, CanonicalAndBlockingRules) {
  EXPECT_EQ(CanonicalUrl(GURL("https://example.com/path?a=1#frag")),
            "https://example.com/path?a=1");
  EXPECT_EQ(SiteOf("shop.news.example.com"), "example.com");

  EXPECT_TRUE(IsBlockedUrl(GURL("chrome://settings"), {}, false));
  EXPECT_TRUE(IsBlockedUrl(GURL("http://localhost:8080/app"), {}, false));
  EXPECT_TRUE(IsBlockedUrl(GURL("https://www.google.com/search?q=test"), {}, false));
  EXPECT_TRUE(IsBlockedUrl(GURL("https://duckduckgo.com/?q=test"), {}, false));
  EXPECT_TRUE(IsBlockedUrl(GURL("https://bank.example.com/login"),
                           {"example.com"}, false));
  EXPECT_TRUE(IsBlockedUrl(GURL("https://en.wikipedia.org/wiki/Rust"), {}, true));
  EXPECT_FALSE(
      IsBlockedUrl(GURL("https://en.wikipedia.org/wiki/Rust"), {}, false));
}

TEST(RecallTextUtilsTest, GoogleAiOverviewExtraction) {
  GURL search_url("https://www.google.it/search?q=quanti+pianeti");
  EXPECT_TRUE(IsGoogleSearchUrl(search_url));

  std::vector<std::string> lines = {
      "Tutti",
      "Immagini",
      "Overview dell'AI",
      "Ci sono otto pianeti nel sistema solare.",
      "Mostra di più",
      "Risultato normale non desiderato",
  };
  auto captured = ExtractGoogleAiCapture(search_url, lines, true);
  ASSERT_TRUE(captured.has_value());
  EXPECT_EQ(captured->canonical_url,
            "https://www.google.com/search?q=quanti+pianeti");
  ASSERT_EQ(captured->lines.size(), 1u);
  EXPECT_EQ(captured->lines[0], "Ci sono otto pianeti nel sistema solare.");
}

TEST(RecallTextUtilsTest, MergeTextDeduplicatesPreservingOrder) {
  std::string merged = MergeText("Prima riga\nSeconda riga",
                                 {"Seconda riga", "Terza riga"});
  EXPECT_EQ(merged, "Prima riga\nSeconda riga\nTerza riga");
}

}  // namespace brave_recall
