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
#include "brave/components/brave_recall/recall_text_utils.h"
#include "sql/statement.h"
#include "sql/transaction.h"

namespace brave_recall {

namespace {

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
      db_(sql::DatabaseOptions().set_page_size(4096).set_cache_size(1000),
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
        "INSERT INTO texts (page_id, text, updated_at) VALUES (?, ?, ?) "
        "ON CONFLICT(page_id) DO UPDATE SET "
        "text = excluded.text, updated_at = excluded.updated_at"));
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
