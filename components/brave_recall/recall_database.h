// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#ifndef BRAVE_COMPONENTS_BRAVE_RECALL_RECALL_DATABASE_H_
#define BRAVE_COMPONENTS_BRAVE_RECALL_RECALL_DATABASE_H_

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/sequence_checker.h"
#include "brave/components/brave_recall/recall_types.h"
#include "sql/database.h"

namespace brave_recall {

// Owns the SQLite persistence layer for Recall on a dedicated background
// sequence: pages, merged full-page text, and 260-byte quantized chunks.
class RecallDatabase {
 public:
  explicit RecallDatabase(const base::FilePath& db_path);
  RecallDatabase(const RecallDatabase&) = delete;
  RecallDatabase& operator=(const RecallDatabase&) = delete;
  ~RecallDatabase();

  bool SaveVisit(const std::string& url,
                 const std::string& host,
                 const std::string& site,
                 const std::string& title,
                 const std::vector<std::string>& lines,
                 int64_t now_ms,
                 bool count_visit);

  std::vector<PageRecord> RecentPages(int limit, int64_t from_ms);
  std::vector<SearchHit> SearchKeyword(const std::string& query,
                                       int64_t from_ms,
                                       int limit);
  std::vector<PageRecord> FindNamedPages(const std::string& query,
                                         int64_t from_ms,
                                         int limit);
  std::vector<VectorEntry> AllVectors(int64_t from_ms);
  std::vector<ResolvedHit> ResolveChunks(
      const std::vector<ChunkLookup>& lookups);

  std::vector<PendingPage> GetPendingPages(int limit);
  bool ReplaceChunks(int64_t page_id,
                     int64_t text_updated_at,
                     const std::vector<ChunkInput>& chunks);

  // Exchange with the Recall app, see recall_sync.h. While it is on, triggers
  // list every changed or deleted page. Deleted addresses stay listed only until
  // the app has been told.
  SyncStep SyncWithPeer(SyncPeer peer,
                        const std::vector<std::string>& excluded_sites);
  std::optional<SyncCursors> GetSyncCursors();
  bool StartSync(const std::string& epoch);
  bool StopSync();
  bool ApplySyncBatch(const SyncBatch& batch,
                      int64_t now_ms,
                      int64_t pulled,
                      bool* changed);
  std::optional<SyncChanges> GetSyncChanges();
  bool MarkSyncChangesSent(int64_t last);

  bool DeletePage(int64_t page_id);
  bool DeleteSite(const std::string& site);
  bool DeleteOlderThan(int64_t cutoff_ms);
  bool ClearAll();
  RecallStats GetStats();

 private:
  bool EnsureInit();
  bool CreateSchema();
  std::optional<SyncPage> FindSyncPage(const std::string& url,
                                       int64_t* page_id);
  bool WriteSyncPage(const SyncPage& page,
                     const SyncPage* existing,
                     int64_t page_id);
  bool ForgetSyncChange(const std::string& url);

  base::FilePath db_path_;
  sql::Database db_;
  bool initialized_ = false;
  SEQUENCE_CHECKER(sequence_checker_);
};

}  // namespace brave_recall

#endif  // BRAVE_COMPONENTS_BRAVE_RECALL_RECALL_DATABASE_H_
