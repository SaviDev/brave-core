// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#include "brave/browser/brave_recall/recall_service_factory.h"

#include "brave/components/brave_recall/recall_service.h"
#include "build/build_config.h"
#include "chrome/browser/profiles/profile.h"
#include "components/keyed_service/content/browser_context_dependency_manager.h"
#include "components/user_prefs/user_prefs.h"
#include "content/public/browser/storage_partition.h"

#if BUILDFLAG(IS_ANDROID)
#include "base/functional/bind.h"
#include "brave/browser/brave_recall/recall_sync_peer_android.h"
#endif

namespace brave_recall {

// static
RecallServiceFactory* RecallServiceFactory::GetInstance() {
  static base::NoDestructor<RecallServiceFactory> instance;
  return instance.get();
}

// static
RecallService* RecallServiceFactory::GetForProfile(Profile* profile) {
  return GetForBrowserContext(profile);
}

// static
RecallService* RecallServiceFactory::GetForBrowserContext(
    content::BrowserContext* context) {
  if (!context || context->IsOffTheRecord()) {
    return nullptr;
  }
  return static_cast<RecallService*>(
      GetInstance()->GetServiceForBrowserContext(context, true));
}

RecallServiceFactory::RecallServiceFactory()
    : BrowserContextKeyedServiceFactory(
          "RecallService",
          BrowserContextDependencyManager::GetInstance()) {}

RecallServiceFactory::~RecallServiceFactory() = default;

std::unique_ptr<KeyedService>
RecallServiceFactory::BuildServiceInstanceForBrowserContext(
    content::BrowserContext* context) const {
  Profile* profile = Profile::FromBrowserContext(context);
  if (!profile || profile->IsOffTheRecord() || !profile->IsRegularProfile()) {
    return nullptr;
  }
  auto service = std::make_unique<RecallService>(
      context->GetPath(), user_prefs::UserPrefs::Get(context),
      context->GetDefaultStoragePartition()
          ->GetURLLoaderFactoryForBrowserProcess());
#if BUILDFLAG(IS_ANDROID)
  service->SetSyncPeer(base::BindRepeating(&ExchangeWithRecallApp));
#endif
  return service;
}

}  // namespace brave_recall
