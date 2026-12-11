// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#ifndef BRAVE_BROWSER_UI_WEBUI_BRAVE_RECALL_BRAVE_RECALL_UI_H_
#define BRAVE_BROWSER_UI_WEBUI_BRAVE_RECALL_BRAVE_RECALL_UI_H_

#include "brave/components/constants/webui_url_constants.h"
#include "content/public/browser/web_ui_controller.h"
#include "content/public/browser/webui_config.h"
#include "content/public/common/url_constants.h"

class BraveRecallUI;

class BraveRecallUIConfig
    : public content::DefaultWebUIConfig<BraveRecallUI> {
 public:
  BraveRecallUIConfig()
      : DefaultWebUIConfig(content::kChromeUIScheme, kBraveRecallHost) {}

  bool IsWebUIEnabled(content::BrowserContext* browser_context) override;
};

class BraveRecallUI : public content::WebUIController {
 public:
  explicit BraveRecallUI(content::WebUI* web_ui);
  BraveRecallUI(const BraveRecallUI&) = delete;
  BraveRecallUI& operator=(const BraveRecallUI&) = delete;
  ~BraveRecallUI() override;
};

#endif  // BRAVE_BROWSER_UI_WEBUI_BRAVE_RECALL_BRAVE_RECALL_UI_H_
