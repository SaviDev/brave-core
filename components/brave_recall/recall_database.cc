// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#include "brave/components/brave_recall/recall_database.h"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "base/files/file_util.h"
#include "base/i18n/case_conversion.h"
#include "base/logging.h"
#include "base/strings/utf_string_conversions.h"
#include "brave/components/brave_recall/recall_sync.h"
#include "brave/components/brave_recall/recall_text_utils.h"
#include "sql/statement.h"
#include "sql/transaction.h"

namespace brave_recall {

namespace {

// About 2 MB of JSON. A single page is never split.
constexpr size_t kSyncBatchBytes = 1'500'000;
constexpr size_t kSyncPageOverhead = 300;

std::string ToLowerUtf8(std::string_view text) {
  std::u16string utf16;
  if (base::UTF8ToUTF16(text.data(), text.size(), &utf16)) {
    return base::UTF16ToUTF8(base::i18n::ToLower(utf16));
  }
  return {};
}

std::string MakeSnippet(std::string_view text, size_t match_pos) {
  constexpr size_t kBefore = 80;
  constexpr size_t kSnippetBytes = 240;
  size_t start = match_pos > kBefore ? match_pos - kBefore : 0;
  while (start > 0 && (static_cast<unsigned char>(text[start]) & 0xC0) == 0x80) {
    --start;
  }
  size_t len = std::min(kSnippetBytes, text.size() - start);
  while (len > 0 && start + len < text.size() &&
         (static_cast<unsigned char>(text[start + len]) & 0xC0) == 0x80) {
    --len;
  }
  std::string out(text.substr(start, len));
  std::replace(out.begin(), out.end(), '\n', ' ');
  return out;
}

PageRecord ReadPageRow(sql::Statement& s) {
  PageRecord row;
  row.id = s.ColumnInt64(0);
  row.url = s.ColumnString(1);
  row.host = s.ColumnString(2);
  row.site = s.ColumnString(3);
  row.title = s.ColumnString(4);
  row.first_visited_at = s.ColumnInt64(5);
  row.last_visited_at = s.ColumnInt64(6);
  row.visit_count = s.ColumnInt64(7);
  row.pending = s.ColumnInt(8) != 0;
  return row;
}

}  // namespace

RecallDatabase::RecallDatabase(const base::FilePath& db_path)
    : db_path_(db_path),
      db_(sql::DatabaseOptions()
              .set_page_size(4096)
              .set_cache_size(1000)
              .set_enable_triggers(true),
          sql::Database::Tag("RecallDatabase")) {
  DETACH_FROM_SEQUENCE(sequence_checker_);
}

RecallDatabase::~RecallDatabase() = default;

bool RecallDatabase::EnsureInit() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (initialized_) {
    return db_.is_open();
  }
  initialized_ = true;
  if (!db_path_.DirName().empty()) {
    base::CreateDirectory(db_path_.DirName());
  }
  if (!db_.Open(db_path_)) {
    LOG(ERROR) << "Brave Recall failed to open SQLite DB";
    return false;
  }
  std::ignore = db_.Execute("PRAGMA foreign_keys = ON;");
  return CreateSchema();
}

bool RecallDatabase::CreateSchema() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return db_.Execute(
      "CREATE TABLE IF NOT EXISTS pages ("
      "id INTEGER PRIMARY KEY AUTOINCREMENT,"
      "url TEXT NOT NULL UNIQUE,"
      "host TEXT NOT NULL,"
      "site TEXT NOT NULL,"
      "title TEXT NOT NULL DEFAULT '',"
      "first_visited_at INTEGER NOT NULL,"
      "last_visited_at INTEGER NOT NULL,"
      "visit_count INTEGER NOT NULL DEFAULT 1,"
      "pending INTEGER NOT NULL DEFAULT 0);"
      "CREATE INDEX IF NOT EXISTS idx_pages_last_visited "
      "ON pages(last_visited_at DESC);"
      "CREATE INDEX IF NOT EXISTS idx_pages_pending ON pages(pending);"
      "CREATE INDEX IF NOT EXISTS idx_pages_site ON pages(site);"
      "CREATE TABLE IF NOT EXISTS texts ("
      "page_id INTEGER PRIMARY KEY,"
      "text TEXT NOT NULL,"
      "updated_at INTEGER NOT NULL,"
      "FOREIGN KEY(page_id) REFERENCES pages(id) ON DELETE CASCADE);"
      "CREATE TABLE IF NOT EXISTS chunks ("
      "id INTEGER PRIMARY KEY AUTOINCREMENT,"
      "page_id INTEGER NOT NULL,"
      "position INTEGER NOT NULL,"
      "text TEXT NOT NULL,"
      "vector BLOB NOT NULL,"
      "FOREIGN KEY(page_id) REFERENCES pages(id) ON DELETE CASCADE);"
      "CREATE INDEX IF NOT EXISTS idx_chunks_page_id ON chunks(page_id);");
}

bool RecallDatabase::SaveVisit(const std::string& url,
                               const std::string& host,
                               const std::string& site,
                               const std::string& title,
                               const std::vector<std::string>& lines,
                               int64_t now_ms,
                               bool count_visit) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!EnsureInit() || lines.empty()) {
    return false;
  }

  sql::Transaction tx(&db_);
  if (!tx.Begin()) {
    return false;
  }

  int64_t page_id = 0;
  std::optional<std::string> existing_text;

  {
    sql::Statement sel(db_.GetCachedStatement(
        SQL_FROM_HERE, "SELECT id, title FROM pages WHERE url = ?"));
    sel.BindString(0, url);
    if (sel.Step()) {
      page_id = sel.ColumnInt64(0);
    }
  }

  if (page_id == 0) {
    sql::Statement ins(db_.GetCachedStatement(
        SQL_FROM_HERE,
        "INSERT INTO pages "
        "(url, host, site, title, first_visited_at, last_visited_at, "
        "visit_count, pending) VALUES (?, ?, ?, ?, ?, ?, 1, 0)"));
    ins.BindString(0, url);
    ins.BindString(1, host);
    ins.BindString(2, site);
    ins.BindString(3, title);
    ins.BindInt64(4, now_ms);
    ins.BindInt64(5, now_ms);
    if (!ins.Run()) {
      return false;
    }
    page_id = db_.GetLastInsertRowId();
  } else {
    sql::Statement upd(db_.GetCachedStatement(
        SQL_FROM_HERE,
        "UPDATE pages SET "
        "visit_count = visit_count + ?, "
        "last_visited_at = CASE WHEN ? THEN ? ELSE last_visited_at END, "
        "title = CASE WHEN ? != '' THEN ? ELSE title END "
        "WHERE id = ?"));
    upd.BindInt64(0, count_visit ? 1 : 0);
    upd.BindInt(1, count_visit ? 1 : 0);
    upd.BindInt64(2, now_ms);
    upd.BindString(3, title);
    upd.BindString(4, title);
    upd.BindInt64(5, page_id);
    if (!upd.Run()) {
      return false;
    }

    sql::Statement sel_text(db_.GetCachedStatement(
        SQL_FROM_HERE, "SELECT text FROM texts WHERE page_id = ?"));
    sel_text.BindInt64(0, page_id);
    if (sel_text.Step()) {
      existing_text = sel_text.ColumnString(0);
    }
  }

  std::string merged = MergeText(existing_text, lines);
  bool changed = !merged.empty() &&
                 (!existing_text.has_value() || merged != *existing_text);
  if (changed) {
    sql::Statement upsert_text(db_.GetCachedStatement(
        SQL_FROM_HERE,
        // Chromium builds SQLite without upsert support.
        "INSERT OR REPLACE INTO texts (page_id, text, updated_at) "
        "VALUES (?, ?, ?)"));
    upsert_text.BindInt64(0, page_id);
    upsert_text.BindString(1, merged);
    upsert_text.BindInt64(2, now_ms);
    if (!upsert_text.Run()) {
      return false;
    }

    sql::Statement mark_pending(db_.GetCachedStatement(
        SQL_FROM_HERE, "UPDATE pages SET pending = 1 WHERE id = ?"));
    mark_pending.BindInt64(0, page_id);
    if (!mark_pending.Run()) {
      return false;
    }
  }

  return tx.Commit();
}

std::vector<PageRecord> RecallDatabase::RecentPages(int limit, int64_t from_ms) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  std::vector<PageRecord> out;
  if (!EnsureInit()) {
    return out;
  }
  sql::Statement sel(db_.GetCachedStatement(
      SQL_FROM_HERE,
      "SELECT id, url, host, site, title, first_visited_at, last_visited_at, "
      "visit_count, pending FROM pages "
      "WHERE last_visited_at >= ? "
      "ORDER BY last_visited_at DESC LIMIT ?"));
  sel.BindInt64(0, from_ms);
  sel.BindInt(1, limit);
  while (sel.Step()) {
    out.push_back(ReadPageRow(sel));
  }
  return out;
}

std::vector<PageRecord> RecallDatabase::FindNamedPages(const std::string& query,
                                                       int64_t from_ms,
                                                       int limit) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  std::vector<PageRecord> out;
  if (!EnsureInit()) {
    return out;
  }
  std::string needle = ToLowerUtf8(query);
  if (needle.empty()) {
    return out;
  }
  sql::Statement sel(db_.GetCachedStatement(
      SQL_FROM_HERE,
      "SELECT id, url, host, site, title, first_visited_at, last_visited_at, "
      "visit_count, pending FROM pages "
      "WHERE last_visited_at >= ? "
      "ORDER BY last_visited_at DESC"));
  sel.BindInt64(0, from_ms);
  while (sel.Step() && static_cast<int>(out.size()) < limit) {
    PageRecord row = ReadPageRow(sel);
    if (ToLowerUtf8(row.title).find(needle) != std::string::npos ||
        ToLowerUtf8(row.url).find(needle) != std::string::npos ||
        ToLowerUtf8(row.site).find(needle) != std::string::npos) {
      out.push_back(std::move(row));
    }
  }
  return out;
}

std::vector<SearchHit> RecallDatabase::SearchKeyword(const std::string& query,
                                                     int64_t from_ms,
                                                     int limit) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  std::vector<SearchHit> out;
  if (!EnsureInit()) {
    return out;
  }
  std::string needle = ToLowerUtf8(query);
  if (needle.empty()) {
    return out;
  }

  std::vector<PageRecord> named = FindNamedPages(query, from_ms, limit);
  std::vector<int64_t> seen_ids;
  seen_ids.reserve(named.size());
  for (auto& p : named) {
    seen_ids.push_back(p.id);
    SearchHit hit;
    hit.page = std::move(p);
    hit.score = 1.0;
    out.push_back(std::move(hit));
  }

  if (static_cast<int>(out.size()) >= limit) {
    return out;
  }

  sql::Statement sel(db_.GetCachedStatement(
      SQL_FROM_HERE,
      "SELECT p.id, p.url, p.host, p.site, p.title, p.first_visited_at, "
      "p.last_visited_at, p.visit_count, p.pending, t.text "
      "FROM pages p JOIN texts t ON p.id = t.page_id "
      "WHERE p.last_visited_at >= ? "
      "ORDER BY p.last_visited_at DESC"));
  sel.BindInt64(0, from_ms);
  while (sel.Step() && static_cast<int>(out.size()) < limit) {
    int64_t id = sel.ColumnInt64(0);
    if (std::find(seen_ids.begin(), seen_ids.end(), id) != seen_ids.end()) {
      continue;
    }
    std::string text = sel.ColumnString(9);
    std::string lower_text = ToLowerUtf8(text);
    size_t pos = lower_text.find(needle);
    if (pos != std::string::npos) {
      SearchHit hit;
      hit.page = ReadPageRow(sel);
      hit.snippet = MakeSnippet(text, pos);
      hit.score = 0.5;
      out.push_back(std::move(hit));
    }
  }
  return out;
}

std::vector<VectorEntry> RecallDatabase::AllVectors(int64_t from_ms) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  std::vector<VectorEntry> out;
  if (!EnsureInit()) {
    return out;
  }
  sql::Statement sel(db_.GetCachedStatement(
      SQL_FROM_HERE,
      "SELECT c.id, c.page_id, p.last_visited_at, c.vector "
      "FROM chunks c JOIN pages p ON c.page_id = p.id "
      "WHERE p.last_visited_at >= ?"));
  sel.BindInt64(0, from_ms);
  while (sel.Step()) {
    auto blob = sel.ColumnBlob(3);
    if (blob.size() != kVectorBytes) {
      continue;
    }
    VectorEntry entry;
    entry.chunk_id = sel.ColumnInt64(0);
    entry.page_id = sel.ColumnInt64(1);
    entry.last_visited_at = sel.ColumnInt64(2);
    entry.vector.assign(blob.begin(), blob.end());
    out.push_back(std::move(entry));
  }
  return out;
}

std::vector<ResolvedHit> RecallDatabase::ResolveChunks(
    const std::vector<ChunkLookup>& lookups) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  std::vector<ResolvedHit> out;
  if (!EnsureInit()) {
    return out;
  }
  for (const auto& lookup : lookups) {
    sql::Statement sel(db_.GetCachedStatement(
        SQL_FROM_HERE,
        "SELECT p.id, p.url, p.host, p.site, p.title, p.first_visited_at, "
        "p.last_visited_at, p.visit_count, p.pending, c.text "
        "FROM chunks c JOIN pages p ON c.page_id = p.id "
        "WHERE c.id = ? AND p.id = ?"));
    sel.BindInt64(0, lookup.chunk_id);
    sel.BindInt64(1, lookup.page_id);
    if (sel.Step()) {
      ResolvedHit hit;
      hit.page = ReadPageRow(sel);
      hit.snippet = sel.ColumnString(9);
      out.push_back(std::move(hit));
    }
  }
  return out;
}

std::vector<PendingPage> RecallDatabase::GetPendingPages(int limit) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  std::vector<PendingPage> out;
  if (!EnsureInit()) {
    return out;
  }
  sql::Statement sel(db_.GetCachedStatement(
      SQL_FROM_HERE,
      "SELECT p.id, p.title, t.text, t.updated_at "
      "FROM pages p JOIN texts t ON p.id = t.page_id "
      "WHERE p.pending = 1 ORDER BY p.last_visited_at DESC LIMIT ?"));
  sel.BindInt(0, limit);
  while (sel.Step()) {
    PendingPage item;
    item.id = sel.ColumnInt64(0);
    item.title = sel.ColumnString(1);
    item.text = sel.ColumnString(2);
    item.updated_at = sel.ColumnInt64(3);
    out.push_back(std::move(item));
  }
  return out;
}

bool RecallDatabase::ReplaceChunks(int64_t page_id,
                                   int64_t text_updated_at,
                                   const std::vector<ChunkInput>& chunks) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!EnsureInit()) {
    return false;
  }
  sql::Transaction tx(&db_);
  if (!tx.Begin()) {
    return false;
  }

  {
    sql::Statement del(db_.GetCachedStatement(
        SQL_FROM_HERE, "DELETE FROM chunks WHERE page_id = ?"));
    del.BindInt64(0, page_id);
    if (!del.Run()) {
      return false;
    }
  }

  for (size_t i = 0; i < chunks.size(); ++i) {
    if (chunks[i].vector.size() != kVectorBytes) {
      continue;
    }
    sql::Statement ins(db_.GetCachedStatement(
        SQL_FROM_HERE,
        "INSERT INTO chunks (page_id, position, text, vector) "
        "VALUES (?, ?, ?, ?)"));
    ins.BindInt64(0, page_id);
    ins.BindInt64(1, static_cast<int64_t>(i));
    ins.BindString(2, chunks[i].text);
    ins.BindBlob(3, chunks[i].vector);
    if (!ins.Run()) {
      return false;
    }
  }

  {
    sql::Statement check(db_.GetCachedStatement(
        SQL_FROM_HERE, "SELECT updated_at FROM texts WHERE page_id = ?"));
    check.BindInt64(0, page_id);
    if (check.Step() && check.ColumnInt64(0) == text_updated_at) {
      sql::Statement clr(db_.GetCachedStatement(
          SQL_FROM_HERE, "UPDATE pages SET pending = 0 WHERE id = ?"));
      clr.BindInt64(0, page_id);
      if (!clr.Run()) {
        return false;
      }
    }
  }

  return tx.Commit();
}

SyncStep RecallDatabase::SyncWithPeer(
    SyncPeer peer,
    const std::vector<std::string>& excluded_sites) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return RunSyncStep(*this, peer, excluded_sites);
}

std::optional<SyncCursors> RecallDatabase::GetSyncCursors() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!EnsureInit() || !db_.DoesTableExist("sync_state")) {
    return std::nullopt;
  }
  sql::Statement sel(db_.GetUniqueStatement(
      "SELECT epoch, pulled, pushed FROM sync_state"));
  if (!sel.Step()) {
    return std::nullopt;
  }
  return SyncCursors{sel.ColumnString(0), sel.ColumnInt64(1),
                     sel.ColumnInt64(2)};
}

bool RecallDatabase::StartSync(const std::string& epoch) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!EnsureInit()) {
    return false;
  }
  sql::Transaction tx(&db_);
  if (!tx.Begin() || !StopSync()) {
    return false;
  }
  // Delete and insert rather than replace: the statement that fires a trigger
  // decides how its conflicts are solved.
  if (!db_.Execute(
          "CREATE TABLE sync_state ("
          "epoch TEXT NOT NULL,"
          "pulled INTEGER NOT NULL DEFAULT 0,"
          "pushed INTEGER NOT NULL DEFAULT 0);"
          "CREATE TABLE sync_journal ("
          "seq INTEGER PRIMARY KEY AUTOINCREMENT,"
          "url TEXT NOT NULL UNIQUE,"
          "deleted_at INTEGER);"
          "INSERT INTO sync_journal (url) SELECT url FROM pages;"
          "CREATE TRIGGER sync_page_added AFTER INSERT ON pages BEGIN "
          "DELETE FROM sync_journal WHERE url = NEW.url;"
          "INSERT INTO sync_journal (url) VALUES (NEW.url); END;"
          "CREATE TRIGGER sync_page_changed AFTER UPDATE ON pages BEGIN "
          "DELETE FROM sync_journal WHERE url = NEW.url;"
          "INSERT INTO sync_journal (url) VALUES (NEW.url); END;"
          "CREATE TRIGGER sync_page_deleted AFTER DELETE ON pages BEGIN "
          "DELETE FROM sync_journal WHERE url = OLD.url;"
          "INSERT INTO sync_journal (url, deleted_at) VALUES (OLD.url, "
          "CAST((julianday('now') - 2440587.5) * 86400000 AS INTEGER)); "
          "END;")) {
    return false;
  }
  sql::Statement ins(
      db_.GetUniqueStatement("INSERT INTO sync_state (epoch) VALUES (?)"));
  ins.BindString(0, epoch);
  return ins.Run() && tx.Commit();
}

bool RecallDatabase::StopSync() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return EnsureInit() &&
         db_.Execute(
             "DROP TRIGGER IF EXISTS sync_page_added;"
             "DROP TRIGGER IF EXISTS sync_page_changed;"
             "DROP TRIGGER IF EXISTS sync_page_deleted;"
             "DROP TABLE IF EXISTS sync_journal;"
             "DROP TABLE IF EXISTS sync_state;");
}

std::optional<SyncPage> RecallDatabase::FindSyncPage(const std::string& url,
                                                     int64_t* page_id) {
  sql::Statement sel(db_.GetCachedStatement(
      SQL_FROM_HERE,
      "SELECT p.id, p.url, p.title, p.first_visited_at, p.last_visited_at, "
      "p.visit_count, p.pending, t.text, t.updated_at "
      "FROM pages p LEFT JOIN texts t ON t.page_id = p.id WHERE p.url = ?"));
  sel.BindString(0, url);
  if (!sel.Step()) {
    return std::nullopt;
  }
  *page_id = sel.ColumnInt64(0);
  SyncPage page;
  page.url = sel.ColumnString(1);
  page.title = sel.ColumnString(2);
  page.first_visited_at = sel.ColumnInt64(3);
  page.last_visited_at = sel.ColumnInt64(4);
  page.visit_count = sel.ColumnInt64(5);
  page.text = sel.ColumnString(7);
  page.text_updated_at = sel.ColumnInt64(8);
  page.indexed = sel.ColumnInt(6) == 0 && !page.text.empty();

  sql::Statement chunks(db_.GetCachedStatement(
      SQL_FROM_HERE,
      "SELECT text, vector FROM chunks WHERE page_id = ? ORDER BY position"));
  chunks.BindInt64(0, *page_id);
  while (chunks.Step()) {
    ChunkInput chunk;
    chunk.text = chunks.ColumnString(0);
    auto blob = chunks.ColumnBlob(1);
    chunk.vector.assign(blob.begin(), blob.end());
    page.chunks.push_back(std::move(chunk));
  }
  return page;
}

bool RecallDatabase::WriteSyncPage(const SyncPage& page,
                                   const SyncPage* existing,
                                   int64_t page_id) {
  const bool text_changed =
      !page.text.empty() &&
      (!existing || existing->text != page.text ||
       existing->indexed != page.indexed);
  const bool pending = !page.text.empty() && !page.indexed;
  if (existing) {
    sql::Statement upd(db_.GetCachedStatement(
        SQL_FROM_HERE,
        "UPDATE pages SET title = ?, first_visited_at = ?, "
        "last_visited_at = ?, visit_count = ?, pending = ? WHERE id = ?"));
    upd.BindString(0, page.title);
    upd.BindInt64(1, page.first_visited_at);
    upd.BindInt64(2, page.last_visited_at);
    upd.BindInt64(3, page.visit_count);
    upd.BindInt(4, pending ? 1 : 0);
    upd.BindInt64(5, page_id);
    if (!upd.Run()) {
      return false;
    }
  } else {
    sql::Statement ins(db_.GetCachedStatement(
        SQL_FROM_HERE,
        "INSERT INTO pages "
        "(url, host, site, title, first_visited_at, last_visited_at, "
        "visit_count, pending) VALUES (?, ?, ?, ?, ?, ?, ?, ?)"));
    ins.BindString(0, page.url);
    ins.BindString(1, page.host);
    ins.BindString(2, page.site);
    ins.BindString(3, page.title);
    ins.BindInt64(4, page.first_visited_at);
    ins.BindInt64(5, page.last_visited_at);
    ins.BindInt64(6, page.visit_count);
    ins.BindInt(7, pending ? 1 : 0);
    if (!ins.Run()) {
      return false;
    }
    page_id = db_.GetLastInsertRowId();
  }
  if (!text_changed) {
    return true;
  }

  sql::Statement text(db_.GetCachedStatement(
      SQL_FROM_HERE,
      "INSERT OR REPLACE INTO texts (page_id, text, updated_at) "
      "VALUES (?, ?, ?)"));
  text.BindInt64(0, page_id);
  text.BindString(1, page.text);
  text.BindInt64(2, page.text_updated_at);
  if (!text.Run()) {
    return false;
  }
  if (!page.indexed) {
    // The old vectors keep the page searchable until it is indexed again.
    return true;
  }
  sql::Statement del(db_.GetCachedStatement(
      SQL_FROM_HERE, "DELETE FROM chunks WHERE page_id = ?"));
  del.BindInt64(0, page_id);
  if (!del.Run()) {
    return false;
  }
  for (size_t i = 0; i < page.chunks.size(); ++i) {
    sql::Statement chunk(db_.GetCachedStatement(
        SQL_FROM_HERE,
        "INSERT INTO chunks (page_id, position, text, vector) "
        "VALUES (?, ?, ?, ?)"));
    chunk.BindInt64(0, page_id);
    chunk.BindInt64(1, static_cast<int64_t>(i));
    chunk.BindString(2, page.chunks[i].text);
    chunk.BindBlob(3, page.chunks[i].vector);
    if (!chunk.Run()) {
      return false;
    }
  }
  return true;
}

bool RecallDatabase::ForgetSyncChange(const std::string& url) {
  sql::Statement del(
      db_.GetUniqueStatement("DELETE FROM sync_journal WHERE url = ?"));
  del.BindString(0, url);
  return del.Run();
}

bool RecallDatabase::ApplySyncBatch(const SyncBatch& batch,
                                    int64_t now_ms,
                                    int64_t pulled,
                                    bool* changed) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  *changed = false;
  if (!EnsureInit()) {
    return false;
  }
  sql::Transaction tx(&db_);
  if (!tx.Begin()) {
    return false;
  }
  bool any = false;
  for (const SyncDeletion& deletion : batch.deletions) {
    int64_t page_id = 0;
    std::optional<SyncPage> page = FindSyncPage(deletion.url, &page_id);
    // Opened again after it was deleted there: it is a new memory, keep it.
    if (!page || page->last_visited_at > deletion.deleted_at) {
      continue;
    }
    if (!DeletePage(page_id) || !ForgetSyncChange(deletion.url)) {
      return false;
    }
    any = true;
  }
  for (const SyncPage& incoming : batch.pages) {
    int64_t page_id = 0;
    std::optional<SyncPage> existing = FindSyncPage(incoming.url, &page_id);
    const SyncPage merged =
        existing ? MergeSyncPages(*existing, incoming, now_ms) : incoming;
    if (!existing || !HasSameContent(merged, *existing)) {
      if (!WriteSyncPage(merged, existing ? &*existing : nullptr, page_id)) {
        return false;
      }
      any = true;
    }
    // The app already has exactly this: nothing to send back.
    if (HasSameContent(merged, incoming) && !ForgetSyncChange(incoming.url)) {
      return false;
    }
  }
  sql::Statement upd(
      db_.GetUniqueStatement("UPDATE sync_state SET pulled = ?"));
  upd.BindInt64(0, pulled);
  if (!upd.Run() || !tx.Commit()) {
    return false;
  }
  *changed = any;
  return true;
}

std::optional<SyncChanges> RecallDatabase::GetSyncChanges() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  std::optional<SyncCursors> cursors = GetSyncCursors();
  if (!cursors) {
    return std::nullopt;
  }
  SyncChanges changes;
  changes.last = cursors->pushed;
  size_t size = 0;
  sql::Statement sel(db_.GetUniqueStatement(
      "SELECT seq, url, deleted_at FROM sync_journal WHERE seq > ? "
      "ORDER BY seq"));
  sel.BindInt64(0, cursors->pushed);
  while (size < kSyncBatchBytes && sel.Step()) {
    changes.last = sel.ColumnInt64(0);
    std::string url = sel.ColumnString(1);
    size += url.size() + kSyncPageOverhead;
    if (sel.GetColumnType(2) != sql::ColumnType::kNull) {
      changes.batch.deletions.push_back({std::move(url), sel.ColumnInt64(2)});
      continue;
    }
    int64_t page_id = 0;
    if (std::optional<SyncPage> page = FindSyncPage(url, &page_id)) {
      size += page->text.size();
      for (const ChunkInput& chunk : page->chunks) {
        size += chunk.text.size() + chunk.vector.size() * 4 / 3;
      }
      changes.batch.pages.push_back(std::move(*page));
    }
  }
  if (!sel.Succeeded()) {
    return std::nullopt;
  }
  return changes;
}

bool RecallDatabase::MarkSyncChangesSent(int64_t last) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  sql::Transaction tx(&db_);
  if (!EnsureInit() || !tx.Begin()) {
    return false;
  }
  sql::Statement upd(
      db_.GetUniqueStatement("UPDATE sync_state SET pushed = ?"));
  upd.BindInt64(0, last);
  sql::Statement del(db_.GetUniqueStatement(
      "DELETE FROM sync_journal WHERE deleted_at IS NOT NULL AND seq <= ?"));
  del.BindInt64(0, last);
  return upd.Run() && del.Run() && tx.Commit();
}

bool RecallDatabase::DeletePage(int64_t page_id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!EnsureInit()) {
    return false;
  }
  sql::Transaction tx(&db_);
  if (!tx.Begin()) {
    return false;
  }
  sql::Statement c(db_.GetCachedStatement(
      SQL_FROM_HERE, "DELETE FROM chunks WHERE page_id = ?"));
  c.BindInt64(0, page_id);
  std::ignore = c.Run();

  sql::Statement t(db_.GetCachedStatement(
      SQL_FROM_HERE, "DELETE FROM texts WHERE page_id = ?"));
  t.BindInt64(0, page_id);
  std::ignore = t.Run();

  sql::Statement p(db_.GetCachedStatement(
      SQL_FROM_HERE, "DELETE FROM pages WHERE id = ?"));
  p.BindInt64(0, page_id);
  if (!p.Run()) {
    return false;
  }
  return tx.Commit();
}

bool RecallDatabase::DeleteSite(const std::string& site) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!EnsureInit()) {
    return false;
  }
  sql::Transaction tx(&db_);
  if (!tx.Begin()) {
    return false;
  }
  sql::Statement c(db_.GetCachedStatement(
      SQL_FROM_HERE,
      "DELETE FROM chunks WHERE page_id IN "
      "(SELECT id FROM pages WHERE site = ?)"));
  c.BindString(0, site);
  std::ignore = c.Run();

  sql::Statement t(db_.GetCachedStatement(
      SQL_FROM_HERE,
      "DELETE FROM texts WHERE page_id IN "
      "(SELECT id FROM pages WHERE site = ?)"));
  t.BindString(0, site);
  std::ignore = t.Run();

  sql::Statement p(db_.GetCachedStatement(
      SQL_FROM_HERE, "DELETE FROM pages WHERE site = ?"));
  p.BindString(0, site);
  if (!p.Run()) {
    return false;
  }
  return tx.Commit();
}

bool RecallDatabase::DeleteOlderThan(int64_t cutoff_ms) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!EnsureInit()) {
    return false;
  }
  sql::Transaction tx(&db_);
  if (!tx.Begin()) {
    return false;
  }
  sql::Statement c(db_.GetCachedStatement(
      SQL_FROM_HERE,
      "DELETE FROM chunks WHERE page_id IN "
      "(SELECT id FROM pages WHERE last_visited_at < ?)"));
  c.BindInt64(0, cutoff_ms);
  std::ignore = c.Run();

  sql::Statement t(db_.GetCachedStatement(
      SQL_FROM_HERE,
      "DELETE FROM texts WHERE page_id IN "
      "(SELECT id FROM pages WHERE last_visited_at < ?)"));
  t.BindInt64(0, cutoff_ms);
  std::ignore = t.Run();

  sql::Statement p(db_.GetCachedStatement(
      SQL_FROM_HERE, "DELETE FROM pages WHERE last_visited_at < ?"));
  p.BindInt64(0, cutoff_ms);
  if (!p.Run()) {
    return false;
  }
  return tx.Commit();
}

bool RecallDatabase::ClearAll() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!EnsureInit()) {
    return false;
  }
  sql::Transaction tx(&db_);
  if (!tx.Begin()) {
    return false;
  }
  if (!db_.Execute("DELETE FROM chunks; DELETE FROM texts; DELETE FROM pages;")) {
    return false;
  }
  return tx.Commit();
}

RecallStats RecallDatabase::GetStats() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  RecallStats stats;
  if (!EnsureInit()) {
    return stats;
  }
  {
    sql::Statement s(
        db_.GetCachedStatement(SQL_FROM_HERE, "SELECT COUNT(*) FROM pages"));
    if (s.Step()) {
      stats.pages = s.ColumnInt64(0);
    }
  }
  {
    sql::Statement s(db_.GetCachedStatement(
        SQL_FROM_HERE, "SELECT COUNT(*) FROM pages WHERE pending = 1"));
    if (s.Step()) {
      stats.pending = s.ColumnInt64(0);
    }
  }
  {
    sql::Statement s(
        db_.GetCachedStatement(SQL_FROM_HERE, "SELECT COUNT(*) FROM chunks"));
    if (s.Step()) {
      stats.chunks = s.ColumnInt64(0);
    }
  }
  return stats;
}

}  // namespace brave_recall
