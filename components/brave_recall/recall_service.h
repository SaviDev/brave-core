// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#ifndef BRAVE_COMPONENTS_BRAVE_RECALL_RECALL_SERVICE_H_
#define BRAVE_COMPONENTS_BRAVE_RECALL_RECALL_SERVICE_H_

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "base/containers/flat_map.h"
#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/observer_list.h"
#include "base/observer_list_types.h"
#include "base/threading/sequence_bound.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "brave/components/brave_recall/recall_database.h"
#include "brave/components/brave_recall/recall_model_manager.h"
#include "brave/components/brave_recall/recall_types.h"
#include "components/keyed_service/core/keyed_service.h"

class GURL;
class PrefService;

namespace network {
class SharedURLLoaderFactory;
}  // namespace network

namespace user_prefs {
class PrefRegistrySyncable;
}  // namespace user_prefs

namespace brave_recall {

class RecallService : public KeyedService {
 public:
  class Observer : public base::CheckedObserver {
   public:
    virtual void OnStateChanged() {}
    virtual void OnPagesChanged() {}
    virtual void OnDownloadProgress(const DownloadProgress& progress) {}
    virtual void OnDownloadFinished(bool success) {}
  };

  RecallService(
      const base::FilePath& profile_path,
      PrefService* prefs,
      scoped_refptr<network::SharedURLLoaderFactory> url_loader_factory);
  RecallService(const RecallService&) = delete;
  RecallService& operator=(const RecallService&) = delete;
  ~RecallService() override;

  static void RegisterProfilePrefs(user_prefs::PrefRegistrySyncable* registry);

  void AddObserver(Observer* observer);
  void RemoveObserver(Observer* observer);

  base::WeakPtr<RecallService> AsWeakPtr() {
    return weak_factory_.GetWeakPtr();
  }

  RecallSettings GetSettings() const;
  void UpdateSettings(std::optional<bool> paused,
                      std::optional<bool> save_ai_overview,
                      std::optional<int> retention_months);
  bool SetSiteExcluded(const std::string& raw_site, bool excluded);
  void SetModelVerified(bool verified);

  // Called by RecallTabHelper for visible non-incognito tabs.
  bool ShouldInspectUrl(const GURL& url) const;
  void RecordPageCapture(const GURL& url,
                         const std::string& title,
                         const std::string& raw_text,
                         bool first_of_load);

  // Database queries/mutations invoked by the brave://recall WebUI.
  void GetStatsAndModelState(
      base::OnceCallback<void(RecallStats, bool model_files_ready)> callback);
  void RecentPages(int limit,
                   int64_t from_ms,
                   base::OnceCallback<void(std::vector<PageRecord>)> callback);
  void SearchKeyword(const std::string& query,
                     int64_t from_ms,
                     int limit,
                     base::OnceCallback<void(std::vector<SearchHit>)> callback);
  void GetSearchCandidates(
      const std::string& query,
      int64_t from_ms,
      int name_limit,
      base::OnceCallback<void(std::vector<PageRecord> named,
                              std::vector<VectorEntry> vectors)> callback);
  void ResolveChunks(
      std::vector<ChunkLookup> lookups,
      base::OnceCallback<void(std::vector<ResolvedHit>)> callback);
  void GetPendingPages(
      int limit,
      base::OnceCallback<void(std::vector<PendingPage>)> callback);
  void ReplaceChunks(int64_t page_id,
                     int64_t text_updated_at,
                     std::vector<ChunkInput> chunks,
                     base::OnceCallback<void(bool)> callback);
  void DeletePage(int64_t page_id, base::OnceClosure callback);

  // Exchange with the standalone Recall app, where there is one.
  void SetSyncPeer(SyncPeer peer);
  bool has_sync_peer() const { return !sync_peer_.is_null(); }
  SyncStatus sync_status() const { return sync_status_; }
  base::Time last_synced() const { return last_synced_; }
  void SyncNow();
  void ClearAll(base::OnceClosure callback);

  // Optional AI model lifecycle (~329 MB).
  bool StartModelDownload();
  void CancelModelDownload();
  void DeleteModel(base::OnceClosure callback);
  void ReadModelFile(const std::string& filename,
                     RecallModelManager::ReadCallback callback);
  const DownloadProgress& download_progress() const {
    return model_manager_.progress();
  }

 private:
  void RunRetentionCleanup();
  void OnSavedVisit(bool changed);
  // Waits for a pause, so that a burst of changes travels together.
  void SyncSoon();
  void OnSyncStep(SyncStep step);
  void NotifyStateChanged();
  void NotifyPagesChanged();
  void OnDownloadProgress(const DownloadProgress& progress);
  void OnDownloadFinished(bool success);

  raw_ptr<PrefService> prefs_;
  base::SequenceBound<RecallDatabase> database_;
  RecallModelManager model_manager_;
  base::flat_map<std::string, int64_t> last_visit_by_url_;
  base::RepeatingTimer retention_timer_;
  SyncPeer sync_peer_;
  SyncStatus sync_status_ = SyncStatus::kUnknown;
  base::Time last_synced_;
  bool syncing_ = false;
  bool sync_again_ = false;
  bool sync_changed_pages_ = false;
  base::OneShotTimer sync_timer_;
  base::ObserverList<Observer> observers_;
  base::WeakPtrFactory<RecallService> weak_factory_{this};
};

}  // namespace brave_recall

#endif  // BRAVE_COMPONENTS_BRAVE_RECALL_RECALL_SERVICE_H_
