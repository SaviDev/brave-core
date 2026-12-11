// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#ifndef BRAVE_COMPONENTS_BRAVE_RECALL_RECALL_PREF_NAMES_H_
#define BRAVE_COMPONENTS_BRAVE_RECALL_RECALL_PREF_NAMES_H_

namespace brave_recall::prefs {

inline constexpr char kPaused[] = "brave.recall.paused";
inline constexpr char kSaveAiOverview[] = "brave.recall.save_ai_overview";
inline constexpr char kExcludedSites[] = "brave.recall.excluded_sites";
inline constexpr char kRetentionMonths[] = "brave.recall.retention_months";
inline constexpr char kModelReady[] = "brave.recall.model_ready";

}  // namespace brave_recall::prefs

#endif  // BRAVE_COMPONENTS_BRAVE_RECALL_RECALL_PREF_NAMES_H_
