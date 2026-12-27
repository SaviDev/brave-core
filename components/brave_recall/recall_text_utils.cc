// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#include "brave/components/brave_recall/recall_text_utils.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <string>
#include <string_view>
#include <unordered_set>

#include "base/i18n/case_conversion.h"
#include "base/strings/escape.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "brave/components/brave_recall/recall_types.h"
#include "net/base/registry_controlled_domains/registry_controlled_domain.h"
#include "net/base/url_util.h"

namespace brave_recall {

PageRecord::PageRecord() = default;
PageRecord::PageRecord(const PageRecord&) = default;
PageRecord::PageRecord(PageRecord&&) = default;
PageRecord& PageRecord::operator=(const PageRecord&) = default;
PageRecord& PageRecord::operator=(PageRecord&&) = default;
PageRecord::~PageRecord() = default;

SearchHit::SearchHit() = default;
SearchHit::SearchHit(const SearchHit&) = default;
SearchHit::SearchHit(SearchHit&&) = default;
SearchHit& SearchHit::operator=(const SearchHit&) = default;
SearchHit& SearchHit::operator=(SearchHit&&) = default;
SearchHit::~SearchHit() = default;

PendingPage::PendingPage() = default;
PendingPage::PendingPage(const PendingPage&) = default;
PendingPage::PendingPage(PendingPage&&) = default;
PendingPage& PendingPage::operator=(const PendingPage&) = default;
PendingPage& PendingPage::operator=(PendingPage&&) = default;
PendingPage::~PendingPage() = default;

SyncPage::SyncPage() = default;
SyncPage::SyncPage(const SyncPage&) = default;
SyncPage::SyncPage(SyncPage&&) = default;
SyncPage& SyncPage::operator=(const SyncPage&) = default;
SyncPage& SyncPage::operator=(SyncPage&&) = default;
SyncPage::~SyncPage() = default;

SyncBatch::SyncBatch() = default;
SyncBatch::SyncBatch(const SyncBatch&) = default;
SyncBatch::SyncBatch(SyncBatch&&) = default;
SyncBatch& SyncBatch::operator=(const SyncBatch&) = default;
SyncBatch& SyncBatch::operator=(SyncBatch&&) = default;
SyncBatch::~SyncBatch() = default;

ChunkInput::ChunkInput() = default;
ChunkInput::ChunkInput(const ChunkInput&) = default;
ChunkInput::ChunkInput(ChunkInput&&) = default;
ChunkInput& ChunkInput::operator=(const ChunkInput&) = default;
ChunkInput& ChunkInput::operator=(ChunkInput&&) = default;
ChunkInput::~ChunkInput() = default;

VectorEntry::VectorEntry() = default;
VectorEntry::VectorEntry(const VectorEntry&) = default;
VectorEntry::VectorEntry(VectorEntry&&) = default;
VectorEntry& VectorEntry::operator=(const VectorEntry&) = default;
VectorEntry& VectorEntry::operator=(VectorEntry&&) = default;
VectorEntry::~VectorEntry() = default;

ResolvedHit::ResolvedHit() = default;
ResolvedHit::ResolvedHit(const ResolvedHit&) = default;
ResolvedHit::ResolvedHit(ResolvedHit&&) = default;
ResolvedHit& ResolvedHit::operator=(const ResolvedHit&) = default;
ResolvedHit& ResolvedHit::operator=(ResolvedHit&&) = default;
ResolvedHit::~ResolvedHit() = default;

RecallSettings::RecallSettings() = default;
RecallSettings::RecallSettings(const RecallSettings&) = default;
RecallSettings::RecallSettings(RecallSettings&&) = default;
RecallSettings& RecallSettings::operator=(const RecallSettings&) = default;
RecallSettings& RecallSettings::operator=(RecallSettings&&) = default;
RecallSettings::~RecallSettings() = default;

namespace {

constexpr std::array<std::string_view, 13> kSearchEngineSuffixes = {
    "bing.com", "duckduckgo.com", "yahoo.com", "ecosia.org", "qwant.com",
    "startpage.com", "ask.com", "yandex.com", "yandex.ru", "ya.ru",
    "baidu.com", "brave.com", "msn.com",
};

constexpr std::array<std::string_view, 6> kCaptiveOrAuthHosts = {
    "connectivitycheck.gstatic.com", "msftconnecttest.com",
    "captive.apple.com", "routerlogin.net",
    "routerlogin.com", "tplinkwifi.net",
};

constexpr std::array<std::string_view, 14> kAiStarts = {
    "overview dell'ai", "overview dell’ai", "panoramica ai", "ai overview",
    "ai overviews", "ai 概览", "ai 摘要", "ai 概覽", "vista creada con ia",
    "resumen de ia", "aperçu ia", "aperçus ia", "übersicht mit ki",
    "visão geral criada por ia",
};

constexpr std::array<std::string_view, 6> kConversationStarts = {
    "hai detto:", "you said:", "risposta di ai mode per",
    "ai mode response for", "你说：", "你说:",
};

constexpr std::array<std::string_view, 21> kAiEnds = {
    "mostra di più",
    "mostra altro",
    "mostra meno",
    "show more",
    "show less",
    "le risposte dell'ai potrebbero contenere errori",
    "le risposte dell’ai potrebbero contenere errori",
    "ai responses may include mistakes",
    "risultati web",
    "web results",
    "le persone hanno chiesto anche",
    "people also ask",
    "dai un feedback",
    "feedback",
    "显示更多",
    "收起",
    "ai 的回答未必正确无误",
    "其他人还问了",
    "mostrar más",
    "afficher plus",
    "mehr anzeigen",
};

constexpr std::array<std::string_view, 20> kGoogleTabs = {
    "ai mode", "tutti", "all", "immagini", "images", "video", "videos",
    "notizie", "news", "shopping", "maps", "libri", "books", "web",
    "video brevi", "short videos", "forum", "forums", "altro", "more",
};

std::string StripWww(std::string_view host) {
  std::string lower = base::ToLowerASCII(base::TrimWhitespaceASCII(host, base::TRIM_ALL));
  if (lower.starts_with("www.")) {
    return lower.substr(4);
  }
  return lower;
}

bool MatchesSuffix(std::string_view host, std::string_view suffix) {
  return host == suffix ||
         (host.size() > suffix.size() &&
          host[host.size() - suffix.size() - 1] == '.' &&
          host.ends_with(suffix));
}

bool IsGoogleHost(std::string_view clean_host) {
  return clean_host == "google" || clean_host.starts_with("google.") ||
         clean_host.find(".google.") != std::string_view::npos ||
         clean_host.ends_with(".google");
}

std::string ToLowerUtf8(std::string_view text) {
  std::u16string utf16;
  if (base::UTF8ToUTF16(text.data(), text.size(), &utf16)) {
    return base::UTF16ToUTF8(base::i18n::ToLower(utf16));
  }
  return base::ToLowerASCII(text);
}

bool IsAiNoiseLine(std::string_view trimmed, std::string_view lower) {
  if (lower == "informazioni su questo risultato" ||
      lower == "about this result" || lower == "youtube" ||
      lower == "condividi" || lower == "share" ||
      lower == "altre opzioni per questa risposta" ||
      lower == "more options for this answer" ||
      lower.ends_with("risultati correlati") ||
      lower.ends_with("related results") ||
      lower.ends_with("visualizzazioni") ||
      lower.find("riproduzione su google") != std::string_view::npos ||
      lower.find(", video, guarda su") != std::string_view::npos ||
      lower.find("durata del segmento") != std::string_view::npos) {
    return true;
  }
  // Matches "(+N)" source count pills.
  for (size_t i = 0; i + 3 < trimmed.size(); ++i) {
    if (trimmed[i] == '(' && trimmed[i + 1] == '+' &&
        std::isdigit(static_cast<unsigned char>(trimmed[i + 2]))) {
      size_t j = i + 2;
      while (j < trimmed.size() &&
             std::isdigit(static_cast<unsigned char>(trimmed[j]))) {
        ++j;
      }
      if (j < trimmed.size() && trimmed[j] == ')') {
        return true;
      }
    }
  }
  return false;
}

std::string CollapseSpaces(std::string_view line) {
  std::string out;
  out.reserve(line.size());
  bool prev_space = true;
  for (char c : line) {
    if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v') {
      if (!prev_space) {
        out.push_back(' ');
        prev_space = true;
      }
    } else {
      out.push_back(c);
      prev_space = false;
    }
  }
  if (!out.empty() && out.back() == ' ') {
    out.pop_back();
  }
  return out;
}

std::string GoogleSearchQuery(const GURL& url, bool* is_ai_mode) {
  std::string query;
  if (is_ai_mode) {
    *is_ai_mode = false;
  }
  for (net::QueryIterator it(url); !it.IsAtEnd(); it.Advance()) {
    if (it.GetKey() == "q" && query.empty()) {
      query = std::string(base::TrimWhitespaceASCII(it.GetUnescapedValue(),
                                                    base::TRIM_ALL));
    } else if (is_ai_mode && it.GetKey() == "udm" &&
               it.GetValue() == "50") {
      *is_ai_mode = true;
    }
  }
  return query;
}

}  // namespace

std::string SiteOf(std::string_view host) {
  std::string clean = StripWww(host);
  if (clean.empty()) {
    return "";
  }
  std::string etld_plus_one =
      net::registry_controlled_domains::GetDomainAndRegistry(
          clean, net::registry_controlled_domains::INCLUDE_PRIVATE_REGISTRIES);
  if (!etld_plus_one.empty()) {
    return etld_plus_one;
  }
  // Fallback heuristic matching Recall's Sites.kt for private/unknown TLDs.
  std::vector<std::string_view> labels = base::SplitStringPiece(
      clean, ".", base::KEEP_WHITESPACE, base::SPLIT_WANT_NONEMPTY);
  if (labels.size() <= 2) {
    return base::JoinString(labels, ".");
  }
  std::string_view second_level = labels[labels.size() - 2];
  std::string_view top = labels.back();
  size_t take = (top.size() == 2 && second_level.size() <= 3) ? 3 : 2;
  take = std::min(take, labels.size());
  std::vector<std::string_view> tail(labels.end() - take, labels.end());
  return base::JoinString(tail, ".");
}

std::optional<std::string> NormalizeSiteInput(std::string_view raw_input) {
  std::string trimmed(base::TrimWhitespaceASCII(raw_input, base::TRIM_ALL));
  if (trimmed.empty()) {
    return std::nullopt;
  }
  std::string with_scheme =
      trimmed.find("://") != std::string::npos ? trimmed
                                               : ("https://" + trimmed);
  GURL parsed(with_scheme);
  if (!parsed.is_valid() || parsed.host().empty()) {
    return std::nullopt;
  }
  std::string host = StripWww(parsed.host());
  if (host.find('.') == std::string::npos) {
    return std::nullopt;
  }
  std::string site = SiteOf(host);
  return site.empty() ? std::nullopt : std::optional<std::string>(site);
}

std::string CanonicalUrl(const GURL& url) {
  if (!url.is_valid()) {
    return "";
  }
  GURL::Replacements rep;
  rep.ClearRef();
  if (url.has_query() && url.query().empty()) {
    rep.ClearQuery();
  }
  return url.ReplaceComponents(rep).spec();
}

bool IsGoogleSearchUrl(const GURL& url) {
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS()) {
    return false;
  }
  std::string host = StripWww(url.host());
  if (!(host == "google.com" || host.starts_with("google."))) {
    return false;
  }
  if (url.path() != "/search") {
    return false;
  }
  return !GoogleSearchQuery(url, nullptr).empty();
}

bool IsBlockedUrl(const GURL& url,
                  const std::vector<std::string>& excluded_sites,
                  bool paused) {
  if (paused || !url.is_valid() || !url.SchemeIsHTTPOrHTTPS()) {
    return true;
  }
  std::string clean = StripWww(url.host());
  if (clean.empty()) {
    return true;
  }
  if (IsGoogleHost(clean)) {
    return true;
  }
  for (std::string_view suffix : kSearchEngineSuffixes) {
    if (MatchesSuffix(clean, suffix)) {
      return true;
    }
  }
  for (std::string_view host : kCaptiveOrAuthHosts) {
    if (MatchesSuffix(clean, host)) {
      return true;
    }
  }
  if (clean == "localhost" || clean.starts_with("192.168.") ||
      clean.starts_with("10.") || clean.starts_with("127.") ||
      clean == "::1" || clean == "[::1]") {
    return true;
  }
  std::string lower_url = base::ToLowerASCII(url.spec());
  if (lower_url.find("/search?") != std::string::npos ||
      lower_url.find("/search/") != std::string::npos ||
      lower_url.find("/url?q=") != std::string::npos) {
    if (clean.find("google") != std::string::npos ||
        clean.find("search") != std::string::npos ||
        clean.find("bing") != std::string::npos ||
        clean.find("yahoo") != std::string::npos) {
      return true;
    }
  }
  std::string site = SiteOf(clean);
  for (const auto& excluded : excluded_sites) {
    if (site == excluded || MatchesSuffix(clean, excluded)) {
      return true;
    }
  }
  return false;
}

std::vector<std::string> NormalizeVisibleLines(std::string_view raw_text) {
  std::vector<std::string> lines;
  for (std::string_view piece : base::SplitStringPiece(
           raw_text, "\n", base::KEEP_WHITESPACE, base::SPLIT_WANT_ALL)) {
    std::string cleaned = CollapseSpaces(piece);
    if (!cleaned.empty()) {
      lines.push_back(std::move(cleaned));
    }
  }
  return lines;
}

std::string MergeText(std::optional<std::string_view> existing_text,
                      const std::vector<std::string>& new_lines) {
  std::unordered_set<std::string> seen;
  std::vector<std::string> ordered;
  if (existing_text.has_value()) {
    for (std::string_view piece :
         base::SplitStringPiece(*existing_text, "\n", base::KEEP_WHITESPACE,
                                base::SPLIT_WANT_NONEMPTY)) {
      std::string s(piece);
      if (seen.insert(s).second) {
        ordered.push_back(std::move(s));
      }
    }
  }
  for (const std::string& line : new_lines) {
    if (!line.empty() && seen.insert(line).second) {
      ordered.push_back(line);
    }
  }

  std::string out;
  for (const std::string& line : ordered) {
    if (out.size() + line.size() + 1 > kMaxPageChars) {
      break;
    }
    if (!out.empty()) {
      out.push_back('\n');
    }
    out.append(line);
  }
  return out;
}

std::optional<GoogleAiCapture> ExtractGoogleAiCapture(
    const GURL& url,
    const std::vector<std::string>& lines,
    bool save_ai_overview) {
  if (!save_ai_overview || !IsGoogleSearchUrl(url)) {
    return std::nullopt;
  }
  bool ai_mode = false;
  std::string query = GoogleSearchQuery(url, &ai_mode);
  if (query.empty()) {
    return std::nullopt;
  }

  std::string bubble = ai_mode ? ToLowerUtf8(query) : "";
  std::vector<std::string> out;
  bool collecting = false;
  for (const std::string& line : lines) {
    std::string_view trimmed = base::TrimWhitespaceASCII(line, base::TRIM_ALL);
    if (trimmed.empty()) {
      continue;
    }
    std::string lower = ToLowerUtf8(trimmed);

    bool is_start =
        std::find(kAiStarts.begin(), kAiStarts.end(), lower) !=
            kAiStarts.end() ||
        std::any_of(kConversationStarts.begin(), kConversationStarts.end(),
                    [&](std::string_view p) { return lower.starts_with(p); }) ||
        (!bubble.empty() && lower == bubble);
    if (is_start) {
      collecting = true;
      continue;
    }
    if (!collecting) {
      continue;
    }
    if (!bubble.empty() &&
        std::find(kGoogleTabs.begin(), kGoogleTabs.end(), lower) !=
            kGoogleTabs.end()) {
      continue;
    }
    if (std::any_of(kAiEnds.begin(), kAiEnds.end(), [&](std::string_view e) {
          return lower == e || lower.starts_with(e);
        })) {
      collecting = false;
      continue;
    }
    if (IsAiNoiseLine(trimmed, lower)) {
      continue;
    }
    out.push_back(line);
  }

  if (out.empty()) {
    return std::nullopt;
  }
  GoogleAiCapture capture;
  capture.canonical_url =
      "https://www.google.com/search?q=" +
      base::EscapeQueryParamValue(query, /*use_plus=*/true);
  capture.title = query;
  capture.lines = std::move(out);
  return capture;
}

}  // namespace brave_recall
