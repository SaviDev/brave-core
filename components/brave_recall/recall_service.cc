// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#include "brave/components/brave_recall/recall_service.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/task/task_traits.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/values.h"
#include "brave/components/brave_recall/recall_pref_names.h"
#include "brave/components/brave_recall/recall_text_utils.h"
#include "components/pref_registry/pref_registry_syncable.h"
#include "components/prefs/pref_service.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "url/gurl.h"

namespace brave_recall {

namespace {

constexpr int64_t kVisitGapMs = 30LL * 60LL * 1000LL;
constexpr int64_t kDayMs = 86400000LL;
constexpr base::TimeDelta kSyncDelay = base::Seconds(10);

}  // namespace

RecallService::RecallService(
    const base::FilePath& profile_path,
    PrefService* prefs,
    scoped_refptr<network::SharedURLLoaderFactory> url_loader_factory)
    : prefs_(prefs),
      database_(base::ThreadPool::CreateSequencedTaskRunner(
                    {base::MayBlock(), base::TaskPriority::BEST_EFFORT,
                     base::TaskShutdownBehavior::BLOCK_SHUTDOWN}),
                profile_path.AppendASCII("Recall").AppendASCII("recall.db")),
      model_manager_(profile_path.AppendASCII("Recall").AppendASCII("model"),
                     std::move(url_loader_factory),
                     base::ThreadPool::CreateSequencedTaskRunner(
                         {base::MayBlock(), base::TaskPriority::USER_VISIBLE})) {
  RunRetentionCleanup();
  retention_timer_.Start(FROM_HERE, base::Hours(24), this,
                         &RecallService::RunRetentionCleanup);
}

RecallService::~RecallService() = default;

// static
void RecallService::RegisterProfilePrefs(
    user_prefs::PrefRegistrySyncable* registry) {
  registry->RegisterBooleanPref(prefs::kPaused, false);
  registry->RegisterBooleanPref(prefs::kSaveAiOverview, true);
  registry->RegisterListPref(prefs::kExcludedSites);
  registry->RegisterIntegerPref(prefs::kRetentionMonths, 0);
  registry->RegisterBooleanPref(prefs::kModelReady, false);
}

void RecallService::AddObserver(Observer* observer) {
  observers_.AddObserver(observer);
}

void RecallService::RemoveObserver(Observer* observer) {
  observers_.RemoveObserver(observer);
}

RecallSettings RecallService::GetSettings() const {
  RecallSettings out;
  out.paused = prefs_->GetBoolean(prefs::kPaused);
  out.save_ai_overview = prefs_->GetBoolean(prefs::kSaveAiOverview);
  out.retention_months = prefs_->GetInteger(prefs::kRetentionMonths);
  out.model_ready = prefs_->GetBoolean(prefs::kModelReady);
  for (const base::Value& item : prefs_->GetList(prefs::kExcludedSites)) {
    if (item.is_string()) {
      out.excluded_sites.push_back(item.GetString());
    }
  }
  return out;
}

void RecallService::UpdateSettings(std::optional<bool> paused,
                                   std::optional<bool> save_ai_overview,
                                   std::optional<int> retention_months) {
  if (paused.has_value()) {
    prefs_->SetBoolean(prefs::kPaused, *paused);
  }
  if (save_ai_overview.has_value()) {
    prefs_->SetBoolean(prefs::kSaveAiOverview, *save_ai_overview);
  }
  if (retention_months.has_value()) {
    prefs_->SetInteger(prefs::kRetentionMonths, *retention_months);
    RunRetentionCleanup();
  }
  NotifyStateChanged();
}

bool RecallService::SetSiteExcluded(const std::string& raw_site,
                                    bool excluded) {
  std::optional<std::string> normalized = NormalizeSiteInput(raw_site);
  std::string site = normalized.value_or(SiteOf(raw_site));
  if (site.empty()) {
    return false;
  }

  RecallSettings current = GetSettings();
  base::ListValue updated;
  bool exists = false;
  for (const auto& item : current.excluded_sites) {
    if (item == site) {
      exists = true;
      if (!excluded) {
        continue;
      }
    }
    updated.Append(item);
  }
  if (excluded && !exists) {
    updated.Append(site);
  }
  prefs_->SetList(prefs::kExcludedSites, std::move(updated));

  if (excluded) {
    SyncSoon();
    database_.AsyncCall(&RecallDatabase::DeleteSite)
        .WithArgs(site)
        .Then(base::BindOnce([](bool) {}));
  }
  NotifyStateChanged();
  return true;
}

void RecallService::SetModelVerified(bool verified) {
  prefs_->SetBoolean(prefs::kModelReady, verified);
  NotifyStateChanged();
}

bool RecallService::ShouldInspectUrl(const GURL& url) const {
  RecallSettings s = GetSettings();
  if (s.paused || !url.is_valid() || !url.SchemeIsHTTPOrHTTPS()) {
    return false;
  }
  if (s.save_ai_overview && IsGoogleSearchUrl(url)) {
    return true;
  }
  return !IsBlockedUrl(url, s.excluded_sites, s.paused);
}

void RecallService::RecordPageCapture(const GURL& url,
                                      const std::string& title,
                                      const std::string& raw_text,
                                      bool first_of_load) {
  RecallSettings settings = GetSettings();
  if (settings.paused || !url.is_valid() || !url.SchemeIsHTTPOrHTTPS()) {
    return;
  }

  std::vector<std::string> lines = NormalizeVisibleLines(raw_text);
  if (lines.empty()) {
    return;
  }

  std::string target_url;
  std::string target_title = title;
  if (IsGoogleSearchUrl(url)) {
    auto ai = ExtractGoogleAiCapture(url, lines, settings.save_ai_overview);
    if (!ai.has_value()) {
      return;
    }
    target_url = std::move(ai->canonical_url);
    target_title = std::move(ai->title);
    lines = std::move(ai->lines);
  } else {
    if (IsBlockedUrl(url, settings.excluded_sites, settings.paused)) {
      return;
    }
    target_url = CanonicalUrl(url);
  }

  if (target_url.empty()) {
    return;
  }

  GURL canonical_gurl(target_url);
  std::string host(canonical_gurl.host());
  if (host.starts_with("www.")) {
    host = host.substr(4);
  }
  std::string site = SiteOf(host);

  int64_t now_ms =
      static_cast<int64_t>(base::Time::Now().InMillisecondsSinceUnixEpoch());
  bool count_visit = false;
  if (first_of_load) {
    auto it = last_visit_by_url_.find(target_url);
    if (it == last_visit_by_url_.end() || now_ms - it->second >= kVisitGapMs) {
      count_visit = true;
      last_visit_by_url_[target_url] = now_ms;
    }
  }

  database_.AsyncCall(&RecallDatabase::SaveVisit)
      .WithArgs(target_url, host, site, target_title, std::move(lines), now_ms,
                count_visit)
      .Then(base::BindOnce(&RecallService::OnSavedVisit,
                           weak_factory_.GetWeakPtr()));
}

void RecallService::GetStatsAndModelState(
    base::OnceCallback<void(RecallStats, bool model_files_ready)> callback) {
  database_.AsyncCall(&RecallDatabase::GetStats)
      .Then(base::BindOnce(
          [](base::WeakPtr<RecallService> self,
             base::OnceCallback<void(RecallStats, bool)> cb,
             RecallStats stats) {
            if (!self) {
              return;
            }
            self->model_manager_.CheckFilesReady(
                base::BindOnce(std::move(cb), stats));
          },
          weak_factory_.GetWeakPtr(), std::move(callback)));
}

void RecallService::RecentPages(
    int limit,
    int64_t from_ms,
    base::OnceCallback<void(std::vector<PageRecord>)> callback) {
  database_.AsyncCall(&RecallDatabase::RecentPages)
      .WithArgs(limit, from_ms)
      .Then(std::move(callback));
}

void RecallService::SearchKeyword(
    const std::string& query,
    int64_t from_ms,
    int limit,
    base::OnceCallback<void(std::vector<SearchHit>)> callback) {
  database_.AsyncCall(&RecallDatabase::SearchKeyword)
      .WithArgs(query, from_ms, limit)
      .Then(std::move(callback));
}

void RecallService::GetSearchCandidates(
    const std::string& query,
    int64_t from_ms,
    int name_limit,
    base::OnceCallback<void(std::vector<PageRecord> named,
                            std::vector<VectorEntry> vectors)> callback) {
  database_.AsyncCall(&RecallDatabase::FindNamedPages)
      .WithArgs(query, from_ms, name_limit)
      .Then(base::BindOnce(
          [](base::WeakPtr<RecallService> self, int64_t from_ms_val,
             base::OnceCallback<void(std::vector<PageRecord>,
                                     std::vector<VectorEntry>)> cb,
             std::vector<PageRecord> named) {
            if (!self) {
              return;
            }
            self->database_.AsyncCall(&RecallDatabase::AllVectors)
                .WithArgs(from_ms_val)
                .Then(base::BindOnce(
                    [](base::OnceCallback<void(std::vector<PageRecord>,
                                               std::vector<VectorEntry>)> done,
                       std::vector<PageRecord> named_pages,
                       std::vector<VectorEntry> vectors) {
                      std::move(done).Run(std::move(named_pages),
                                          std::move(vectors));
                    },
                    std::move(cb), std::move(named)));
          },
          weak_factory_.GetWeakPtr(), from_ms, std::move(callback)));
}

void RecallService::ResolveChunks(
    std::vector<ChunkLookup> lookups,
    base::OnceCallback<void(std::vector<ResolvedHit>)> callback) {
  database_.AsyncCall(&RecallDatabase::ResolveChunks)
      .WithArgs(std::move(lookups))
      .Then(std::move(callback));
}

void RecallService::GetPendingPages(
    int limit,
    base::OnceCallback<void(std::vector<PendingPage>)> callback) {
  database_.AsyncCall(&RecallDatabase::GetPendingPages)
      .WithArgs(limit)
      .Then(std::move(callback));
}

void RecallService::ReplaceChunks(int64_t page_id,
                                  int64_t text_updated_at,
                                  std::vector<ChunkInput> chunks,
                                  base::OnceCallback<void(bool)> callback) {
  SyncSoon();
  database_.AsyncCall(&RecallDatabase::ReplaceChunks)
      .WithArgs(page_id, text_updated_at, std::move(chunks))
      .Then(std::move(callback));
}

void RecallService::SetSyncPeer(SyncPeer peer) {
  sync_peer_ = std::move(peer);
  SyncSoon();
}

void RecallService::SyncSoon() {
  if (has_sync_peer()) {
    sync_timer_.Start(FROM_HERE, kSyncDelay, this, &RecallService::SyncNow);
  }
}

void RecallService::SyncNow() {
  if (!has_sync_peer()) {
    return;
  }
  sync_timer_.Stop();
  if (syncing_) {
    sync_again_ = true;
    return;
  }
  syncing_ = true;
  sync_changed_pages_ = false;
  database_.AsyncCall(&RecallDatabase::SyncWithPeer)
      .WithArgs(sync_peer_, GetSettings().excluded_sites)
      .Then(base::BindOnce(&RecallService::OnSyncStep,
                           weak_factory_.GetWeakPtr()));
}

void RecallService::OnSyncStep(SyncStep step) {
  sync_changed_pages_ |= step.changed;
  if (step.more) {
    database_.AsyncCall(&RecallDatabase::SyncWithPeer)
        .WithArgs(sync_peer_, GetSettings().excluded_sites)
        .Then(base::BindOnce(&RecallService::OnSyncStep,
                             weak_factory_.GetWeakPtr()));
    return;
  }
  syncing_ = false;
  if (step.status == SyncStatus::kOk) {
    last_synced_ = base::Time::Now();
  }
  const bool status_changed = std::exchange(sync_status_, step.status) !=
                              step.status;
  if (sync_changed_pages_) {
    NotifyPagesChanged();
  } else if (status_changed) {
    NotifyStateChanged();
  }
  if (std::exchange(sync_again_, false)) {
    SyncNow();
  }
}

void RecallService::DeletePage(int64_t page_id, base::OnceClosure callback) {
  SyncSoon();
  database_.AsyncCall(&RecallDatabase::DeletePage)
      .WithArgs(page_id)
      .Then(base::BindOnce([](base::OnceClosure cb, bool) { std::move(cb).Run(); },
                           std::move(callback)));
}

void RecallService::ClearAll(base::OnceClosure callback) {
  SyncSoon();
  last_visit_by_url_.clear();
  database_.AsyncCall(&RecallDatabase::ClearAll)
      .Then(base::BindOnce(
          [](base::WeakPtr<RecallService> self, base::OnceClosure cb, bool) {
            std::move(cb).Run();
            if (self) {
              self->NotifyPagesChanged();
            }
          },
          weak_factory_.GetWeakPtr(), std::move(callback)));
}

bool RecallService::StartModelDownload() {
  return model_manager_.StartDownload(
      base::BindRepeating(&RecallService::OnDownloadProgress,
                          weak_factory_.GetWeakPtr()),
      base::BindRepeating(&RecallService::OnDownloadFinished,
                          weak_factory_.GetWeakPtr()));
}

void RecallService::CancelModelDownload() {
  model_manager_.CancelDownload();
}

void RecallService::DeleteModel(base::OnceClosure callback) {
  prefs_->SetBoolean(prefs::kModelReady, false);
  model_manager_.DeleteModel(base::BindOnce(
      [](base::WeakPtr<RecallService> self, base::OnceClosure cb) {
        std::move(cb).Run();
        if (self) {
          self->NotifyStateChanged();
        }
      },
      weak_factory_.GetWeakPtr(), std::move(callback)));
}

void RecallService::ReadModelFile(const std::string& filename,
                                  RecallModelManager::ReadCallback callback) {
  model_manager_.ReadModelFile(filename, std::move(callback));
}

void RecallService::RunRetentionCleanup() {
  int months = prefs_->GetInteger(prefs::kRetentionMonths);
  if (months <= 0) {
    return;
  }
  int64_t now_ms =
      static_cast<int64_t>(base::Time::Now().InMillisecondsSinceUnixEpoch());
  int64_t cutoff_ms = now_ms - static_cast<int64_t>(months) * 30LL * kDayMs;
  database_.AsyncCall(&RecallDatabase::DeleteOlderThan)
      .WithArgs(cutoff_ms)
      .Then(base::BindOnce([](bool) {}));
}

void RecallService::OnSavedVisit(bool changed) {
  if (changed) {
    NotifyPagesChanged();
    SyncSoon();
  }
}

void RecallService::NotifyStateChanged() {
  for (auto& observer : observers_) {
    observer.OnStateChanged();
  }
}

void RecallService::NotifyPagesChanged() {
  for (auto& observer : observers_) {
    observer.OnPagesChanged();
  }
}

void RecallService::OnDownloadProgress(const DownloadProgress& progress) {
  for (auto& observer : observers_) {
    observer.OnDownloadProgress(progress);
  }
}

void RecallService::OnDownloadFinished(bool success) {
  for (auto& observer : observers_) {
    observer.OnDownloadFinished(success);
  }
}

}  // namespace brave_recall
