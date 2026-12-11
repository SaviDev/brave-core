// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#ifndef BRAVE_COMPONENTS_BRAVE_RECALL_RECALL_TYPES_H_
#define BRAVE_COMPONENTS_BRAVE_RECALL_RECALL_TYPES_H_

#include <cstdint>
#include <string>
#include <vector>

namespace brave_recall {

inline constexpr size_t kVectorBytes = 260;

struct PageRecord {
  int64_t id = 0;
  std::string url;
  std::string host;
  std::string site;
  std::string title;
  int64_t first_visited_at = 0;
  int64_t last_visited_at = 0;
  int64_t visit_count = 1;
  bool pending = false;

  PageRecord();
  PageRecord(const PageRecord&);
  PageRecord(PageRecord&&);
  PageRecord& operator=(const PageRecord&);
  PageRecord& operator=(PageRecord&&);
  ~PageRecord();
};

struct SearchHit {
  PageRecord page;
  std::string snippet;
  double score = 1.0;

  SearchHit();
  SearchHit(const SearchHit&);
  SearchHit(SearchHit&&);
  SearchHit& operator=(const SearchHit&);
  SearchHit& operator=(SearchHit&&);
  ~SearchHit();
};

struct PendingPage {
  int64_t id = 0;
  std::string title;
  std::string text;
  int64_t updated_at = 0;

  PendingPage();
  PendingPage(const PendingPage&);
  PendingPage(PendingPage&&);
  PendingPage& operator=(const PendingPage&);
  PendingPage& operator=(PendingPage&&);
  ~PendingPage();
};

struct ChunkInput {
  std::string text;
  std::vector<uint8_t> vector;

  ChunkInput();
  ChunkInput(const ChunkInput&);
  ChunkInput(ChunkInput&&);
  ChunkInput& operator=(const ChunkInput&);
  ChunkInput& operator=(ChunkInput&&);
  ~ChunkInput();
};

struct VectorEntry {
  int64_t chunk_id = 0;
  int64_t page_id = 0;
  int64_t last_visited_at = 0;
  std::vector<uint8_t> vector;

  VectorEntry();
  VectorEntry(const VectorEntry&);
  VectorEntry(VectorEntry&&);
  VectorEntry& operator=(const VectorEntry&);
  VectorEntry& operator=(VectorEntry&&);
  ~VectorEntry();
};

struct ChunkLookup {
  int64_t page_id = 0;
  int64_t chunk_id = 0;
};

struct ResolvedHit {
  PageRecord page;
  std::string snippet;

  ResolvedHit();
  ResolvedHit(const ResolvedHit&);
  ResolvedHit(ResolvedHit&&);
  ResolvedHit& operator=(const ResolvedHit&);
  ResolvedHit& operator=(ResolvedHit&&);
  ~ResolvedHit();
};

struct RecallStats {
  int64_t pages = 0;
  int64_t pending = 0;
  int64_t chunks = 0;
};

struct RecallSettings {
  bool paused = false;
  bool save_ai_overview = true;
  std::vector<std::string> excluded_sites;
  int retention_months = 0;
  bool model_ready = false;

  RecallSettings();
  RecallSettings(const RecallSettings&);
  RecallSettings(RecallSettings&&);
  RecallSettings& operator=(const RecallSettings&);
  RecallSettings& operator=(RecallSettings&&);
  ~RecallSettings();
};

struct DownloadProgress {
  enum class State {
    kIdle,
    kDownloading,
    kError,
  };

  State state = State::kIdle;
  int64_t downloaded_bytes = 0;
  int64_t total_bytes = 0;
  std::string error;
};

}  // namespace brave_recall

#endif  // BRAVE_COMPONENTS_BRAVE_RECALL_RECALL_TYPES_H_
