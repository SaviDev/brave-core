// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#include "brave/browser/brave_recall/recall_tab_helper.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/strings/utf_string_conversions.h"
#include "base/time/time.h"
#include "brave/browser/brave_recall/recall_service_factory.h"
#include "brave/components/brave_recall/recall_service.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/common/chrome_isolated_world_ids.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"

namespace brave_recall {

namespace {

constexpr base::TimeDelta kSettleDelay = base::Milliseconds(2500);
constexpr base::TimeDelta kFollowupDelay = base::Milliseconds(10000);

// Extracts rendered visible body text; C++ enforces tab visibility / hide flush.
// document.body.innerText omits input values, passwords, scripts, and hidden
// nodes.
constexpr char16_t kExtractVisibleTextJs[] = u"document?.body?.innerText || ''";

}  // namespace

// static
std::unique_ptr<RecallTabHelper> RecallTabHelper::MaybeCreate(
    tabs::TabInterface& tab) {
  content::WebContents* contents = tab.GetContents();
  if (!contents) {
    return nullptr;
  }
  Profile* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
  if (!profile || profile->IsOffTheRecord()) {
    return nullptr;
  }
  RecallService* service = RecallServiceFactory::GetForProfile(profile);
  if (!service) {
    return nullptr;
  }
  return std::make_unique<RecallTabHelper>(tab, service);
}

RecallTabHelper::RecallTabHelper(tabs::TabInterface& tab,
                                 RecallService* service)
    : tabs::ContentsObservingTabFeature(tab), service_(service) {
  if (web_contents()) {
    was_visible_ =
        web_contents()->GetVisibility() == content::Visibility::VISIBLE;
  }
}

RecallTabHelper::~RecallTabHelper() {
  CancelTimers();
}

void RecallTabHelper::CancelTimers() {
  settle_timer_.Stop();
  followup_timer_.Stop();
}

void RecallTabHelper::OnDiscardContents(tabs::TabInterface* tab,
                                        content::WebContents* old_contents,
                                        content::WebContents* new_contents) {
  CancelTimers();
  observed_url_ = GURL();
  last_captured_text_.clear();
  pending_first_of_load_ = true;
  tabs::ContentsObservingTabFeature::OnDiscardContents(tab, old_contents,
                                                       new_contents);
  was_visible_ =
      web_contents() &&
      web_contents()->GetVisibility() == content::Visibility::VISIBLE;
}

void RecallTabHelper::DidFinishNavigation(
    content::NavigationHandle* navigation_handle) {
  if (!service_ || !navigation_handle->IsInPrimaryMainFrame() ||
      !navigation_handle->HasCommitted() ||
      navigation_handle->IsErrorPage()) {
    return;
  }

  const GURL& url = navigation_handle->GetURL();
  if (!navigation_handle->IsSameDocument()) {
    // Capture any scrolled additions from the outgoing page wasn't trivial once
    // swapped, so reset cleanly for the new document.
    CancelTimers();
    observed_url_ = url;
    last_captured_text_.clear();
    pending_first_of_load_ = true;
    if (service_->ShouldInspectUrl(url)) {
      ScheduleCapture(/*first_of_load=*/true, /*include_followup=*/false);
    }
    return;
  }

  // SPA / history navigation within the same document.
  if (url != observed_url_) {
    observed_url_ = url;
    last_captured_text_.clear();
    pending_first_of_load_ = true;
  }
  if (service_->ShouldInspectUrl(url)) {
    ScheduleCapture(pending_first_of_load_, /*include_followup=*/true);
  }
}

void RecallTabHelper::DocumentOnLoadCompletedInPrimaryMainFrame() {
  if (!service_ || !web_contents()) {
    return;
  }
  const GURL& url = web_contents()->GetLastCommittedURL();
  if (url != observed_url_) {
    observed_url_ = url;
    last_captured_text_.clear();
    pending_first_of_load_ = true;
  }
  if (service_->ShouldInspectUrl(url)) {
    ScheduleCapture(pending_first_of_load_, /*include_followup=*/true);
  }
}

void RecallTabHelper::OnVisibilityChanged(content::Visibility visibility) {
  bool visible = visibility == content::Visibility::VISIBLE;
  if (visible && !was_visible_) {
    was_visible_ = true;
    if (service_ && web_contents() &&
        service_->ShouldInspectUrl(web_contents()->GetLastCommittedURL())) {
      ScheduleCapture(pending_first_of_load_, /*include_followup=*/false);
    }
    return;
  }
  if (!visible && was_visible_) {
    // Flush any newly scrolled/lazy-rendered text before the tab hides.
    if (service_ && web_contents() &&
        web_contents()->IsDocumentOnLoadCompletedInPrimaryMainFrame() &&
        service_->ShouldInspectUrl(web_contents()->GetLastCommittedURL())) {
      CaptureNow(pending_first_of_load_, /*allow_hidden_flush=*/true);
    }
    was_visible_ = false;
  }
}

void RecallTabHelper::ScheduleCapture(bool first_of_load,
                                      bool include_followup) {
  settle_timer_.Start(
      FROM_HERE, kSettleDelay,
      base::BindOnce(&RecallTabHelper::CaptureNow, weak_factory_.GetWeakPtr(),
                     first_of_load, false));
  if (include_followup) {
    followup_timer_.Start(
        FROM_HERE, kFollowupDelay,
        base::BindOnce(&RecallTabHelper::CaptureNow, weak_factory_.GetWeakPtr(),
                       false, false));
  }
}

void RecallTabHelper::CaptureNow(bool first_of_load, bool allow_hidden_flush) {
  if (!service_ || !web_contents()) {
    return;
  }
  if (!allow_hidden_flush &&
      web_contents()->GetVisibility() != content::Visibility::VISIBLE) {
    return;
  }
  const GURL& url = web_contents()->GetLastCommittedURL();
  if (!service_->ShouldInspectUrl(url)) {
    return;
  }
  content::RenderFrameHost* rfh = web_contents()->GetPrimaryMainFrame();
  if (!rfh || !rfh->IsRenderFrameLive()) {
    return;
  }
  std::string title = base::UTF16ToUTF8(web_contents()->GetTitle());
  rfh->ExecuteJavaScriptInIsolatedWorld(
      kExtractVisibleTextJs,
      base::BindOnce(&RecallTabHelper::OnTextExtracted,
                     weak_factory_.GetWeakPtr(), url, std::move(title),
                     first_of_load),
      ISOLATED_WORLD_ID_BRAVE_INTERNAL);
}

void RecallTabHelper::OnTextExtracted(const GURL& url,
                                      const std::string& title,
                                      bool first_of_load,
                                      base::Value value) {
  if (!service_ || !web_contents() || !value.is_string()) {
    return;
  }
  if (web_contents()->GetLastCommittedURL() != url) {
    return;
  }
  const std::string& raw_text = value.GetString();
  if (raw_text.empty() || raw_text == last_captured_text_) {
    return;
  }
  last_captured_text_ = raw_text;
  bool record_visit = first_of_load || pending_first_of_load_;
  pending_first_of_load_ = false;
  service_->RecordPageCapture(url, title, raw_text, record_visit);
}

}  // namespace brave_recall
