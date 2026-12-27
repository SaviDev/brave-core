// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#include "brave/components/brave_recall/recall_sync.h"

#include <algorithm>
#include <set>
#include <utility>

#include "base/base64.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/numerics/safe_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/time/time.h"
#include "base/values.h"
#include "brave/components/brave_recall/recall_database.h"
#include "brave/components/brave_recall/recall_text_utils.h"
#include "url/gurl.h"

namespace brave_recall {

namespace {

constexpr size_t kMaxBatchBytes = 256 * 1024 * 1024;

std::set<std::string_view> LinesOf(std::string_view text) {
  std::set<std::string_view> lines;
  for (std::string_view line : base::SplitStringPiece(
           text, "\n", base::KEEP_WHITESPACE, base::SPLIT_WANT_NONEMPTY)) {
    if (!base::TrimWhitespaceASCII(line, base::TRIM_ALL).empty()) {
      lines.insert(line);
    }
  }
  return lines;
}

int64_t FindInt64(const base::DictValue& dict, std::string_view key) {
  return base::saturated_cast<int64_t>(dict.FindDouble(key).value_or(0));
}

std::string FindText(const base::DictValue& dict, std::string_view key) {
  const std::string* text = dict.FindString(key);
  return text ? *text : std::string();
}

// Writes addresses the way live capture does and drops pages that live capture
// would not save.
void KeepAllowedPages(SyncBatch& batch,
                      const std::vector<std::string>& excluded_sites) {
  std::erase_if(batch.pages, [&](SyncPage& page) {
    GURL url(page.url);
    if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS()) {
      return true;
    }
    // Saved AI answers keep their search address.
    if (!IsGoogleSearchUrl(url)) {
      if (IsBlockedUrl(url, excluded_sites, /*paused=*/false)) {
        return true;
      }
      page.url = CanonicalUrl(url);
    }
    page.host = std::string(url.host());
    if (page.host.starts_with("www.")) {
      page.host = page.host.substr(4);
    }
    page.site = SiteOf(page.host);
    return false;
  });
  for (SyncDeletion& deletion : batch.deletions) {
    // The app keeps one page per fragment, so deleting one of those is not
    // deleting the page known here.
    GURL url(deletion.url);
    if (url.is_valid() && !url.has_ref() && !IsGoogleSearchUrl(url)) {
      deletion.url = CanonicalUrl(url);
    }
  }
}

}  // namespace

bool HasSameContent(const SyncPage& a, const SyncPage& b) {
  return a.title == b.title && a.first_visited_at == b.first_visited_at &&
         a.last_visited_at == b.last_visited_at &&
         a.visit_count == b.visit_count && a.text == b.text &&
         a.indexed == b.indexed;
}

SyncPage MergeSyncPages(const SyncPage& local,
                        const SyncPage& incoming,
                        int64_t now_ms) {
  SyncPage merged = local;
  if (!incoming.title.empty() &&
      (local.title.empty() ||
       incoming.last_visited_at > local.last_visited_at)) {
    merged.title = incoming.title;
  }
  merged.first_visited_at =
      std::min(local.first_visited_at, incoming.first_visited_at);
  merged.last_visited_at =
      std::max(local.last_visited_at, incoming.last_visited_at);
  merged.visit_count = std::max(local.visit_count, incoming.visit_count);

  const std::set<std::string_view> mine = LinesOf(local.text);
  const std::set<std::string_view> theirs = LinesOf(incoming.text);
  const bool theirs_has_all = std::ranges::includes(theirs, mine);
  const bool mine_has_all = std::ranges::includes(mine, theirs);
  if (theirs_has_all &&
      (!mine_has_all || (incoming.indexed && !local.indexed))) {
    merged.text = incoming.text;
    merged.text_updated_at = incoming.text_updated_at;
    merged.indexed = incoming.indexed;
    merged.chunks = incoming.chunks;
  } else if (!mine_has_all) {
    // MergeText() skips repeated lines and keeps the order of both texts.
    std::string text =
        MergeText(local.text,
                  base::SplitString(incoming.text, "\n", base::KEEP_WHITESPACE,
                                    base::SPLIT_WANT_NONEMPTY));
    if (text != local.text) {
      merged.text = std::move(text);
      merged.text_updated_at = now_ms;
      merged.indexed = false;
    }
  }
  return merged;
}

std::string EncodeSyncBatch(const SyncBatch& batch) {
  base::ListValue pages;
  for (const SyncPage& page : batch.pages) {
    base::ListValue chunks;
    for (const ChunkInput& chunk : page.chunks) {
      chunks.Append(base::DictValue()
                        .Set("text", chunk.text)
                        .Set("vector", base::Base64Encode(chunk.vector)));
    }
    pages.Append(
        base::DictValue()
            .Set("url", page.url)
            .Set("title", page.title)
            .Set("firstVisitedAt", static_cast<double>(page.first_visited_at))
            .Set("lastVisitedAt", static_cast<double>(page.last_visited_at))
            .Set("visitCount", static_cast<double>(page.visit_count))
            .Set("text", page.text)
            .Set("textUpdatedAt", static_cast<double>(page.text_updated_at))
            .Set("indexed", page.indexed)
            .Set("chunks", std::move(chunks)));
  }
  base::ListValue deletions;
  for (const SyncDeletion& deletion : batch.deletions) {
    deletions.Append(
        base::DictValue()
            .Set("url", deletion.url)
            .Set("deletedAt", static_cast<double>(deletion.deleted_at)));
  }
  return base::WriteJsonWithOptions(
             base::DictValue()
                 .Set("pages", std::move(pages))
                 .Set("deleted", std::move(deletions)),
             base::JSONWriter::OPTIONS_OMIT_DOUBLE_TYPE_PRESERVATION)
      .value_or(std::string());
}

std::optional<SyncBatch> DecodeSyncBatch(std::string_view json) {
  std::optional<base::DictValue> root =
      base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  const base::ListValue* pages = root ? root->FindList("pages") : nullptr;
  const base::ListValue* deletions = root ? root->FindList("deleted") : nullptr;
  if (!pages || !deletions) {
    return std::nullopt;
  }

  SyncBatch batch;
  for (const base::Value& value : *pages) {
    const base::DictValue* dict = value.GetIfDict();
    if (!dict) {
      return std::nullopt;
    }
    SyncPage page;
    page.url = FindText(*dict, "url");
    page.title = FindText(*dict, "title");
    page.first_visited_at = FindInt64(*dict, "firstVisitedAt");
    page.last_visited_at = FindInt64(*dict, "lastVisitedAt");
    page.visit_count = std::max<int64_t>(1, FindInt64(*dict, "visitCount"));
    page.text = FindText(*dict, "text");
    page.text_updated_at = FindInt64(*dict, "textUpdatedAt");
    page.indexed = dict->FindBool("indexed").value_or(false);
    if (const base::ListValue* chunks = dict->FindList("chunks")) {
      for (const base::Value& item : *chunks) {
        const base::DictValue* chunk_dict = item.GetIfDict();
        if (!chunk_dict) {
          return std::nullopt;
        }
        std::optional<std::vector<uint8_t>> vector =
            base::Base64Decode(FindText(*chunk_dict, "vector"));
        if (!vector || vector->size() != kVectorBytes) {
          continue;
        }
        ChunkInput chunk;
        chunk.text = FindText(*chunk_dict, "text");
        chunk.vector = std::move(*vector);
        page.chunks.push_back(std::move(chunk));
      }
    }
    batch.pages.push_back(std::move(page));
  }
  for (const base::Value& value : *deletions) {
    const base::DictValue* dict = value.GetIfDict();
    if (!dict) {
      return std::nullopt;
    }
    batch.deletions.push_back(
        {FindText(*dict, "url"), FindInt64(*dict, "deletedAt")});
  }
  return batch;
}

SyncStep RunSyncStep(RecallDatabase& database,
                     const SyncPeer& peer,
                     const std::vector<std::string>& excluded_sites) {
  SyncStep step;
  base::ScopedTempDir dir;
  if (!dir.CreateUniqueTempDir()) {
    return step;
  }
  const base::FilePath file = dir.GetPath().AppendASCII("pages.json");

  // Receive.
  const std::optional<SyncCursors> cursors = database.GetSyncCursors();
  SyncRequest request;
  request.file = file;
  if (cursors) {
    request.epoch = cursors->epoch;
    request.after = cursors->pulled;
  }
  SyncReply reply = peer.Run(request);
  step.status = reply.status;
  if (reply.status != SyncStatus::kOk) {
    if (reply.status != SyncStatus::kError) {
      // Not installed or turned off: keep no record of changes nobody will ask
      // for. Everything is compared again if the app comes back.
      database.StopSync();
    }
    return step;
  }
  step.status = SyncStatus::kError;
  if (!cursors || cursors->epoch != reply.epoch) {
    if (!database.StartSync(reply.epoch)) {
      return step;
    }
  }
  std::string json;
  if (!base::ReadFileToStringWithMaxSize(file, &json, kMaxBatchBytes)) {
    return step;
  }
  std::optional<SyncBatch> received = DecodeSyncBatch(json);
  if (!received) {
    return step;
  }
  KeepAllowedPages(*received, excluded_sites);
  if (!database.ApplySyncBatch(*received,
                               base::Time::Now().InMillisecondsSinceUnixEpoch(),
                               reply.next, &step.changed)) {
    return step;
  }
  if (reply.more) {
    step.status = SyncStatus::kOk;
    step.more = true;
    return step;
  }

  // Send.
  const std::optional<SyncChanges> changes = database.GetSyncChanges();
  if (!changes) {
    return step;
  }
  if (!changes->batch.pages.empty() || !changes->batch.deletions.empty()) {
    if (!base::WriteFile(file, EncodeSyncBatch(changes->batch))) {
      return step;
    }
    request.push = true;
    reply = peer.Run(request);
    if (reply.status != SyncStatus::kOk) {
      step.status = reply.status;
      return step;
    }
    // Comes back once more to receive what the app made of these pages.
    step.more = true;
  }
  if (!database.MarkSyncChangesSent(changes->last)) {
    step.more = false;
    return step;
  }
  step.status = SyncStatus::kOk;
  return step;
}

}  // namespace brave_recall
