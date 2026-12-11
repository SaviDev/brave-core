// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#ifndef BRAVE_BROWSER_BRAVE_RECALL_RECALL_SERVICE_FACTORY_H_
#define BRAVE_BROWSER_BRAVE_RECALL_RECALL_SERVICE_FACTORY_H_

#include <memory>

#include "base/no_destructor.h"
#include "components/keyed_service/content/browser_context_keyed_service_factory.h"

class Profile;

namespace brave_recall {

class RecallService;

class RecallServiceFactory : public BrowserContextKeyedServiceFactory {
 public:
  static RecallServiceFactory* GetInstance();
  static RecallService* GetForProfile(Profile* profile);
  static RecallService* GetForBrowserContext(content::BrowserContext* context);

  RecallServiceFactory(const RecallServiceFactory&) = delete;
  RecallServiceFactory& operator=(const RecallServiceFactory&) = delete;

 private:
  friend base::NoDestructor<RecallServiceFactory>;

  RecallServiceFactory();
  ~RecallServiceFactory() override;

  std::unique_ptr<KeyedService> BuildServiceInstanceForBrowserContext(
      content::BrowserContext* context) const override;
};

}  // namespace brave_recall

#endif  // BRAVE_BROWSER_BRAVE_RECALL_RECALL_SERVICE_FACTORY_H_
