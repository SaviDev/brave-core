// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#ifndef BRAVE_BROWSER_BRAVE_RECALL_RECALL_TAB_HELPER_H_
#define BRAVE_BROWSER_BRAVE_RECALL_RECALL_TAB_HELPER_H_

#include <memory>
#include <string>

#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "chrome/browser/ui/tabs/contents_observing_tab_feature.h"
#include "content/public/browser/visibility.h"
#include "url/gurl.h"

namespace content {
class NavigationHandle;
class WebContents;
}  // namespace content

namespace tabs {
class TabInterface;
}  // namespace tabs

namespace brave_recall {

class RecallService;

// Captures visible text from non-incognito pages after navigation settles and
// hands it to RecallService. Owned by BraveTabFeatures.
class RecallTabHelper final : public tabs::ContentsObservingTabFeature {
 public:
  static std::unique_ptr<RecallTabHelper> MaybeCreate(tabs::TabInterface& tab);

  RecallTabHelper(tabs::TabInterface& tab, RecallService* service);
  RecallTabHelper(const RecallTabHelper&) = delete;
  RecallTabHelper& operator=(const RecallTabHelper&) = delete;
  ~RecallTabHelper() override;

 private:
  void ScheduleCapture(bool first_of_load, bool include_followup);
  void CancelTimers();
  void CaptureNow(bool first_of_load, bool allow_hidden_flush);
  void OnTextExtracted(const GURL& url,
                       const std::string& title,
                       bool first_of_load,
                       base::Value value);

  // tabs::ContentsObservingTabFeature:
  void OnDiscardContents(tabs::TabInterface* tab,
                         content::WebContents* old_contents,
                         content::WebContents* new_contents) override;

  // content::WebContentsObserver:
  void DidFinishNavigation(
      content::NavigationHandle* navigation_handle) override;
  void DocumentOnLoadCompletedInPrimaryMainFrame() override;
  void OnVisibilityChanged(content::Visibility visibility) override;

  raw_ptr<RecallService> service_;
  GURL observed_url_;
  bool pending_first_of_load_ = true;
  bool was_visible_ = false;
  std::string last_captured_text_;
  base::OneShotTimer settle_timer_;
  base::OneShotTimer followup_timer_;
  base::WeakPtrFactory<RecallTabHelper> weak_factory_{this};
};

}  // namespace brave_recall

#endif  // BRAVE_BROWSER_BRAVE_RECALL_RECALL_TAB_HELPER_H_
