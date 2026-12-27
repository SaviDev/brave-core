// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#ifndef BRAVE_BROWSER_BRAVE_RECALL_RECALL_SYNC_PEER_ANDROID_H_
#define BRAVE_BROWSER_BRAVE_RECALL_RECALL_SYNC_PEER_ANDROID_H_

#include "brave/components/brave_recall/recall_types.h"

namespace brave_recall {

// Reaches the Recall app installed on this phone. Must run where blocking is
// allowed.
SyncReply ExchangeWithRecallApp(const SyncRequest& request);

}  // namespace brave_recall

#endif  // BRAVE_BROWSER_BRAVE_RECALL_RECALL_SYNC_PEER_ANDROID_H_
