// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#ifndef BRAVE_COMPONENTS_BRAVE_RECALL_RECALL_SYNC_H_
#define BRAVE_COMPONENTS_BRAVE_RECALL_RECALL_SYNC_H_

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "brave/components/brave_recall/recall_types.h"

// Keeps the pages saved here and in the standalone Recall app the same. The
// rules below mirror SyncPage.kt and HistorySync.kt in the app: both sides must
// agree on them for the two copies to settle.
namespace brave_recall {

class RecallDatabase;

// Applying the same page twice changes nothing, and text is only ever added.
SyncPage MergeSyncPages(const SyncPage& local,
                        const SyncPage& incoming,
                        int64_t now_ms);

// Ignores how the address is written and who computed the vectors.
bool HasSameContent(const SyncPage& a, const SyncPage& b);

std::string EncodeSyncBatch(const SyncBatch& batch);
std::optional<SyncBatch> DecodeSyncBatch(std::string_view json);

// One exchange with the app: receives a batch of its changes or, when there are
// no more, sends a batch of ours. Blocks; runs on the database sequence, one
// step at a time so that searches can run in between.
SyncStep RunSyncStep(RecallDatabase& database,
                     const SyncPeer& peer,
                     const std::vector<std::string>& excluded_sites);

}  // namespace brave_recall

#endif  // BRAVE_COMPONENTS_BRAVE_RECALL_RECALL_SYNC_H_
