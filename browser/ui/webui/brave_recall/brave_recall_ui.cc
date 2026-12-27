// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#include "brave/browser/ui/webui/brave_recall/brave_recall_ui.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/base64.h"
#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/ref_counted_memory.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/values.h"
#include "brave/browser/brave_recall/recall_service_factory.h"
#include "brave/browser/ui/webui/brave_webui_source.h"
#include "brave/components/brave_recall/recall_service.h"
#include "brave/components/brave_recall/recall_types.h"
#include "brave/components/brave_recall/resources/grit/brave_recall_generated_map.h"
#include "brave/components/constants/webui_url_constants.h"
#include "build/build_config.h"
#include "chrome/browser/profiles/profile.h"
#include "components/grit/brave_components_resources.h"
#include "content/public/browser/browser_context.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_ui.h"
#include "content/public/browser/web_ui_data_source.h"
#include "content/public/browser/web_ui_message_handler.h"
#include "services/network/public/mojom/content_security_policy.mojom.h"
#include "ui/base/mojom/window_open_disposition.mojom.h"
#include "ui/base/page_transition_types.h"
#include "url/gurl.h"

namespace {

std::optional<std::string> ModelFilenameForPath(const std::string& path) {
  if (path == "model/model_quantized.onnx") {
    return "model_quantized.onnx";
  }
  if (path == "model/model_quantized.onnx_data") {
    return "model_quantized.onnx_data";
  }
  if (path == "model/tokenizer.json") {
    return "tokenizer.json";
  }
  return std::nullopt;
}

void HandleModelFileRequest(
    base::WeakPtr<brave_recall::RecallService> service,
    const std::string& path,
    content::WebUIDataSource::GotDataCallback callback) {
  auto filename = ModelFilenameForPath(path);
  if (!service || !filename.has_value()) {
    std::move(callback).Run(nullptr);
    return;
  }
  service->ReadModelFile(
      *filename,
      base::BindOnce(
          [](content::WebUIDataSource::GotDataCallback cb, std::string data) {
            if (data.empty()) {
              std::move(cb).Run(nullptr);
              return;
            }
            std::move(cb).Run(
                base::MakeRefCounted<base::RefCountedString>(std::move(data)));
          },
          std::move(callback)));
}

base::DictValue PageToDict(const brave_recall::PageRecord& page) {
  base::DictValue d;
  d.Set("id", static_cast<double>(page.id));
  d.Set("url", page.url);
  d.Set("host", page.host);
  d.Set("site", page.site);
  if (page.title.empty()) {
    d.Set("title", base::Value());
  } else {
    d.Set("title", page.title);
  }
  d.Set("firstVisitedAt", static_cast<double>(page.first_visited_at));
  d.Set("lastVisitedAt", static_cast<double>(page.last_visited_at));
  d.Set("visitCount", static_cast<double>(page.visit_count));
  return d;
}

base::DictValue DownloadToDict(const brave_recall::DownloadProgress& p) {
  base::DictValue d;
  switch (p.state) {
    case brave_recall::DownloadProgress::State::kIdle:
      d.Set("state", "idle");
      break;
    case brave_recall::DownloadProgress::State::kDownloading:
      d.Set("state", "downloading");
      break;
    case brave_recall::DownloadProgress::State::kError:
      d.Set("state", "error");
      break;
  }
  d.Set("downloadedBytes", static_cast<double>(p.downloaded_bytes));
  d.Set("totalBytes", static_cast<double>(p.total_bytes));
  if (!p.error.empty()) {
    d.Set("error", p.error);
  }
  return d;
}

base::DictValue SettingsToDict(const brave_recall::RecallSettings& s) {
  base::DictValue d;
  d.Set("paused", s.paused);
  d.Set("saveAiOverview", s.save_ai_overview);
  d.Set("retentionMonths", s.retention_months);
  d.Set("modelReady", s.model_ready);
  base::ListValue excluded;
  for (const auto& site : s.excluded_sites) {
    excluded.Append(site);
  }
  d.Set("excludedSites", std::move(excluded));
  return d;
}

std::string_view SyncStatusToString(brave_recall::SyncStatus status) {
  switch (status) {
    case brave_recall::SyncStatus::kUnknown:
      return "unknown";
    case brave_recall::SyncStatus::kUnavailable:
      return "unavailable";
    case brave_recall::SyncStatus::kDisabled:
      return "disabled";
    case brave_recall::SyncStatus::kError:
      return "error";
    case brave_recall::SyncStatus::kOk:
      return "ok";
  }
}

class BraveRecallDOMHandler : public content::WebUIMessageHandler,
                              public brave_recall::RecallService::Observer {
 public:
  explicit BraveRecallDOMHandler(brave_recall::RecallService* service)
      : service_(service) {}
  BraveRecallDOMHandler(const BraveRecallDOMHandler&) = delete;
  BraveRecallDOMHandler& operator=(const BraveRecallDOMHandler&) = delete;
  ~BraveRecallDOMHandler() override = default;

  void RegisterMessages() override {
    web_ui()->RegisterMessageCallback(
        "brave_recall.getState",
        base::BindRepeating(&BraveRecallDOMHandler::HandleGetState,
                            base::Unretained(this)));
    web_ui()->RegisterMessageCallback(
        "brave_recall.updateSettings",
        base::BindRepeating(&BraveRecallDOMHandler::HandleUpdateSettings,
                            base::Unretained(this)));
    web_ui()->RegisterMessageCallback(
        "brave_recall.setSiteExcluded",
        base::BindRepeating(&BraveRecallDOMHandler::HandleSetSiteExcluded,
                            base::Unretained(this)));
    web_ui()->RegisterMessageCallback(
        "brave_recall.setModelVerified",
        base::BindRepeating(&BraveRecallDOMHandler::HandleSetModelVerified,
                            base::Unretained(this)));
    web_ui()->RegisterMessageCallback(
        "brave_recall.recent",
        base::BindRepeating(&BraveRecallDOMHandler::HandleRecent,
                            base::Unretained(this)));
    web_ui()->RegisterMessageCallback(
        "brave_recall.searchKeyword",
        base::BindRepeating(&BraveRecallDOMHandler::HandleSearchKeyword,
                            base::Unretained(this)));
    web_ui()->RegisterMessageCallback(
        "brave_recall.getSearchCandidates",
        base::BindRepeating(&BraveRecallDOMHandler::HandleGetSearchCandidates,
                            base::Unretained(this)));
    web_ui()->RegisterMessageCallback(
        "brave_recall.resolveChunks",
        base::BindRepeating(&BraveRecallDOMHandler::HandleResolveChunks,
                            base::Unretained(this)));
    web_ui()->RegisterMessageCallback(
        "brave_recall.getPendingPages",
        base::BindRepeating(&BraveRecallDOMHandler::HandleGetPendingPages,
                            base::Unretained(this)));
    web_ui()->RegisterMessageCallback(
        "brave_recall.replaceChunks",
        base::BindRepeating(&BraveRecallDOMHandler::HandleReplaceChunks,
                            base::Unretained(this)));
    web_ui()->RegisterMessageCallback(
        "brave_recall.syncNow",
        base::BindRepeating(&BraveRecallDOMHandler::HandleSyncNow,
                            base::Unretained(this)));
    web_ui()->RegisterMessageCallback(
        "brave_recall.deletePage",
        base::BindRepeating(&BraveRecallDOMHandler::HandleDeletePage,
                            base::Unretained(this)));
    web_ui()->RegisterMessageCallback(
        "brave_recall.clearAll",
        base::BindRepeating(&BraveRecallDOMHandler::HandleClearAll,
                            base::Unretained(this)));
    web_ui()->RegisterMessageCallback(
        "brave_recall.downloadModel",
        base::BindRepeating(&BraveRecallDOMHandler::HandleDownloadModel,
                            base::Unretained(this)));
    web_ui()->RegisterMessageCallback(
        "brave_recall.cancelModelDownload",
        base::BindRepeating(&BraveRecallDOMHandler::HandleCancelModelDownload,
                            base::Unretained(this)));
    web_ui()->RegisterMessageCallback(
        "brave_recall.deleteModel",
        base::BindRepeating(&BraveRecallDOMHandler::HandleDeleteModel,
                            base::Unretained(this)));
    web_ui()->RegisterMessageCallback(
        "brave_recall.openUrl",
        base::BindRepeating(&BraveRecallDOMHandler::HandleOpenUrl,
                            base::Unretained(this)));
  }

  void OnJavascriptAllowed() override {
    if (service_) {
      observer_.Observe(service_.get());
    }
  }

  void OnJavascriptDisallowed() override { observer_.Reset(); }

  void OnStateChanged() override { EmitEvent("stateChanged", base::DictValue()); }
  void OnPagesChanged() override { EmitEvent("pagesChanged", base::DictValue()); }
  void OnDownloadProgress(
      const brave_recall::DownloadProgress& progress) override {
    EmitEvent("downloadProgress", DownloadToDict(progress));
  }
  void OnDownloadFinished(bool success) override {
    if (success) {
      EmitEvent("downloadComplete", base::DictValue());
    } else if (service_) {
      EmitEvent("downloadProgress",
                DownloadToDict(service_->download_progress()));
    }
  }

 private:
  void EmitEvent(const std::string& name, base::DictValue payload) {
    if (!IsJavascriptAllowed()) {
      return;
    }
    CallJavascriptFunction("braveRecallBridge.onEvent", base::Value(name),
                           std::move(payload));
  }

  void RespondOk(int req_id, base::Value result) {
    if (!IsJavascriptAllowed()) {
      return;
    }
    CallJavascriptFunction("braveRecallBridge.onResponse", base::Value(req_id),
                           base::Value(true), std::move(result));
  }

  void RespondErr(int req_id, const std::string& message) {
    if (!IsJavascriptAllowed()) {
      return;
    }
    CallJavascriptFunction("braveRecallBridge.onResponse", base::Value(req_id),
                           base::Value(false), base::Value(message));
  }

  static int ExtractReqId(const base::ListValue& args) {
    if (args.empty() || !args[0].is_int()) {
      return 0;
    }
    return args[0].GetInt();
  }

  static const base::DictValue* ExtractPayload(const base::ListValue& args) {
    if (args.size() < 2 || !args[1].is_dict()) {
      return nullptr;
    }
    return &args[1].GetDict();
  }

  void HandleGetState(const base::ListValue& args) {
    AllowJavascript();
    int req_id = ExtractReqId(args);
    if (!service_) {
      RespondErr(req_id, "Recall service unavailable");
      return;
    }
    service_->GetStatsAndModelState(base::BindOnce(
        &BraveRecallDOMHandler::OnGotStats, weak_factory_.GetWeakPtr(), req_id));
  }

  void OnGotStats(int req_id,
                  brave_recall::RecallStats stats,
                  bool model_files_ready) {
    if (!service_) {
      RespondErr(req_id, "Recall service unavailable");
      return;
    }
    base::DictValue stats_dict;
    stats_dict.Set("pages", static_cast<double>(stats.pages));
    stats_dict.Set("pending", static_cast<double>(stats.pending));
    stats_dict.Set("chunks", static_cast<double>(stats.chunks));

    base::DictValue out;
    out.Set("settings", SettingsToDict(service_->GetSettings()));
    out.Set("stats", std::move(stats_dict));
    out.Set("modelFilesPresent", model_files_ready);
    out.Set("download", DownloadToDict(service_->download_progress()));
    if (service_->has_sync_peer()) {
      out.Set("sync",
              base::DictValue()
                  .Set("status", SyncStatusToString(service_->sync_status()))
                  .Set("lastSyncedAt",
                       service_->last_synced()
                           .InMillisecondsFSinceUnixEpochIgnoringNull()));
    }
    RespondOk(req_id, base::Value(std::move(out)));
  }

  void HandleUpdateSettings(const base::ListValue& args) {
    AllowJavascript();
    int req_id = ExtractReqId(args);
    const base::DictValue* dict = ExtractPayload(args);
    if (!service_ || !dict) {
      RespondErr(req_id, "Invalid arguments");
      return;
    }
    service_->UpdateSettings(dict->FindBool("paused"),
                             dict->FindBool("saveAiOverview"),
                             dict->FindInt("retentionMonths"));
    RespondOk(req_id, base::Value(true));
  }

  void HandleSetSiteExcluded(const base::ListValue& args) {
    AllowJavascript();
    int req_id = ExtractReqId(args);
    const base::DictValue* dict = ExtractPayload(args);
    if (!service_ || !dict) {
      RespondErr(req_id, "Invalid arguments");
      return;
    }
    const std::string* site = dict->FindString("site");
    std::optional<bool> excluded = dict->FindBool("excluded");
    if (!site || !excluded.has_value()) {
      RespondErr(req_id, "Missing site or excluded flag");
      return;
    }
    bool ok = service_->SetSiteExcluded(*site, *excluded);
    RespondOk(req_id, base::Value(ok));
  }

  void HandleSetModelVerified(const base::ListValue& args) {
    AllowJavascript();
    int req_id = ExtractReqId(args);
    const base::DictValue* dict = ExtractPayload(args);
    if (!service_ || !dict) {
      RespondErr(req_id, "Invalid arguments");
      return;
    }
    bool verified = dict->FindBool("verified").value_or(false);
    service_->SetModelVerified(verified);
    RespondOk(req_id, base::Value(true));
  }

  void HandleRecent(const base::ListValue& args) {
    AllowJavascript();
    int req_id = ExtractReqId(args);
    const base::DictValue* dict = ExtractPayload(args);
    if (!service_) {
      RespondErr(req_id, "Recall service unavailable");
      return;
    }
    int limit = dict ? dict->FindInt("limit").value_or(50) : 50;
    int64_t from_ms =
        dict ? static_cast<int64_t>(dict->FindDouble("fromMs").value_or(0.0))
             : 0;
    service_->RecentPages(
        limit, from_ms,
        base::BindOnce(
            [](base::WeakPtr<BraveRecallDOMHandler> self, int id,
               std::vector<brave_recall::PageRecord> pages) {
              if (!self) {
                return;
              }
              base::ListValue list;
              for (const auto& p : pages) {
                list.Append(PageToDict(p));
              }
              self->RespondOk(id, base::Value(std::move(list)));
            },
            weak_factory_.GetWeakPtr(), req_id));
  }

  void HandleSearchKeyword(const base::ListValue& args) {
    AllowJavascript();
    int req_id = ExtractReqId(args);
    const base::DictValue* dict = ExtractPayload(args);
    if (!service_ || !dict) {
      RespondErr(req_id, "Invalid arguments");
      return;
    }
    const std::string* query = dict->FindString("query");
    if (!query) {
      RespondErr(req_id, "Missing query");
      return;
    }
    int64_t from_ms =
        static_cast<int64_t>(dict->FindDouble("fromMs").value_or(0.0));
    int limit = dict->FindInt("limit").value_or(30);
    service_->SearchKeyword(
        *query, from_ms, limit,
        base::BindOnce(
            [](base::WeakPtr<BraveRecallDOMHandler> self, int id,
               std::vector<brave_recall::SearchHit> hits) {
              if (!self) {
                return;
              }
              base::ListValue list;
              for (const auto& h : hits) {
                base::DictValue item;
                item.Set("page", PageToDict(h.page));
                if (h.snippet.empty()) {
                  item.Set("snippet", base::Value());
                } else {
                  item.Set("snippet", h.snippet);
                }
                item.Set("score", h.score);
                list.Append(std::move(item));
              }
              self->RespondOk(id, base::Value(std::move(list)));
            },
            weak_factory_.GetWeakPtr(), req_id));
  }

  void HandleGetSearchCandidates(const base::ListValue& args) {
    AllowJavascript();
    int req_id = ExtractReqId(args);
    const base::DictValue* dict = ExtractPayload(args);
    if (!service_ || !dict) {
      RespondErr(req_id, "Invalid arguments");
      return;
    }
    const std::string* query = dict->FindString("query");
    if (!query) {
      RespondErr(req_id, "Missing query");
      return;
    }
    int64_t from_ms =
        static_cast<int64_t>(dict->FindDouble("fromMs").value_or(0.0));
    int name_limit = dict->FindInt("nameLimit").value_or(30);
    service_->GetSearchCandidates(
        *query, from_ms, name_limit,
        base::BindOnce(
            [](base::WeakPtr<BraveRecallDOMHandler> self, int id,
               std::vector<brave_recall::PageRecord> named,
               std::vector<brave_recall::VectorEntry> vectors) {
              if (!self) {
                return;
              }
              base::ListValue named_list;
              for (const auto& p : named) {
                named_list.Append(PageToDict(p));
              }
              base::ListValue vec_list;
              for (const auto& v : vectors) {
                base::DictValue d;
                d.Set("chunkId", static_cast<double>(v.chunk_id));
                d.Set("pageId", static_cast<double>(v.page_id));
                d.Set("lastVisitedAt", static_cast<double>(v.last_visited_at));
                d.Set("vectorB64", base::Base64Encode(v.vector));
                vec_list.Append(std::move(d));
              }
              base::DictValue out;
              out.Set("named", std::move(named_list));
              out.Set("vectors", std::move(vec_list));
              self->RespondOk(id, base::Value(std::move(out)));
            },
            weak_factory_.GetWeakPtr(), req_id));
  }

  void HandleResolveChunks(const base::ListValue& args) {
    AllowJavascript();
    int req_id = ExtractReqId(args);
    const base::DictValue* dict = ExtractPayload(args);
    if (!service_ || !dict) {
      RespondErr(req_id, "Invalid arguments");
      return;
    }
    const base::ListValue* items = dict->FindList("items");
    if (!items) {
      RespondErr(req_id, "Missing items");
      return;
    }
    std::vector<brave_recall::ChunkLookup> lookups;
    for (const base::Value& entry : *items) {
      if (!entry.is_dict()) {
        continue;
      }
      const auto& d = entry.GetDict();
      brave_recall::ChunkLookup lookup;
      lookup.page_id = static_cast<int64_t>(d.FindDouble("pageId").value_or(0));
      lookup.chunk_id =
          static_cast<int64_t>(d.FindDouble("chunkId").value_or(0));
      if (lookup.page_id > 0 && lookup.chunk_id > 0) {
        lookups.push_back(lookup);
      }
    }
    service_->ResolveChunks(
        std::move(lookups),
        base::BindOnce(
            [](base::WeakPtr<BraveRecallDOMHandler> self, int id,
               std::vector<brave_recall::ResolvedHit> resolved) {
              if (!self) {
                return;
              }
              base::ListValue list;
              for (const auto& r : resolved) {
                base::DictValue d;
                d.Set("page", PageToDict(r.page));
                d.Set("snippet", r.snippet);
                list.Append(std::move(d));
              }
              self->RespondOk(id, base::Value(std::move(list)));
            },
            weak_factory_.GetWeakPtr(), req_id));
  }

  void HandleGetPendingPages(const base::ListValue& args) {
    AllowJavascript();
    int req_id = ExtractReqId(args);
    const base::DictValue* dict = ExtractPayload(args);
    if (!service_) {
      RespondErr(req_id, "Recall service unavailable");
      return;
    }
    int limit = dict ? dict->FindInt("limit").value_or(2) : 2;
    service_->GetPendingPages(
        limit,
        base::BindOnce(
            [](base::WeakPtr<BraveRecallDOMHandler> self, int id,
               std::vector<brave_recall::PendingPage> pending) {
              if (!self) {
                return;
              }
              base::ListValue list;
              for (const auto& p : pending) {
                base::DictValue d;
                d.Set("id", static_cast<double>(p.id));
                if (p.title.empty()) {
                  d.Set("title", base::Value());
                } else {
                  d.Set("title", p.title);
                }
                d.Set("text", p.text);
                d.Set("updatedAt", static_cast<double>(p.updated_at));
                list.Append(std::move(d));
              }
              self->RespondOk(id, base::Value(std::move(list)));
            },
            weak_factory_.GetWeakPtr(), req_id));
  }

  void HandleReplaceChunks(const base::ListValue& args) {
    AllowJavascript();
    int req_id = ExtractReqId(args);
    const base::DictValue* dict = ExtractPayload(args);
    if (!service_ || !dict) {
      RespondErr(req_id, "Invalid arguments");
      return;
    }
    int64_t page_id =
        static_cast<int64_t>(dict->FindDouble("pageId").value_or(0));
    int64_t text_updated_at =
        static_cast<int64_t>(dict->FindDouble("textUpdatedAt").value_or(0));
    const base::ListValue* chunks_val = dict->FindList("chunks");
    if (page_id <= 0 || !chunks_val) {
      RespondErr(req_id, "Missing pageId or chunks");
      return;
    }
    std::vector<brave_recall::ChunkInput> chunks;
    for (const base::Value& entry : *chunks_val) {
      if (!entry.is_dict()) {
        continue;
      }
      const auto& d = entry.GetDict();
      const std::string* text = d.FindString("text");
      const std::string* vector_b64 = d.FindString("vectorB64");
      if (!text || !vector_b64) {
        continue;
      }
      std::optional<std::vector<uint8_t>> decoded =
          base::Base64Decode(*vector_b64);
      if (!decoded || decoded->size() != brave_recall::kVectorBytes) {
        continue;
      }
      brave_recall::ChunkInput chunk;
      chunk.text = *text;
      chunk.vector = std::move(*decoded);
      chunks.push_back(std::move(chunk));
    }
    service_->ReplaceChunks(
        page_id, text_updated_at, std::move(chunks),
        base::BindOnce(
            [](base::WeakPtr<BraveRecallDOMHandler> self, int id, bool ok) {
              if (!self) {
                return;
              }
              self->RespondOk(id, base::Value(ok));
            },
            weak_factory_.GetWeakPtr(), req_id));
  }

  void HandleSyncNow(const base::ListValue& args) {
    AllowJavascript();
    if (service_) {
      service_->SyncNow();
    }
    RespondOk(ExtractReqId(args), base::Value(true));
  }

  void HandleDeletePage(const base::ListValue& args) {
    AllowJavascript();
    int req_id = ExtractReqId(args);
    const base::DictValue* dict = ExtractPayload(args);
    if (!service_ || !dict) {
      RespondErr(req_id, "Invalid arguments");
      return;
    }
    int64_t page_id =
        static_cast<int64_t>(dict->FindDouble("id").value_or(0));
    service_->DeletePage(
        page_id,
        base::BindOnce(
            [](base::WeakPtr<BraveRecallDOMHandler> self, int id) {
              if (!self) {
                return;
              }
              self->RespondOk(id, base::Value(true));
            },
            weak_factory_.GetWeakPtr(), req_id));
  }

  void HandleClearAll(const base::ListValue& args) {
    AllowJavascript();
    int req_id = ExtractReqId(args);
    if (!service_) {
      RespondErr(req_id, "Recall service unavailable");
      return;
    }
    service_->ClearAll(base::BindOnce(
        [](base::WeakPtr<BraveRecallDOMHandler> self, int id) {
          if (!self) {
            return;
          }
          self->RespondOk(id, base::Value(true));
        },
        weak_factory_.GetWeakPtr(), req_id));
  }

  void HandleDownloadModel(const base::ListValue& args) {
    AllowJavascript();
    int req_id = ExtractReqId(args);
    if (!service_) {
      RespondErr(req_id, "Recall service unavailable");
      return;
    }
    bool started = service_->StartModelDownload();
    RespondOk(req_id, base::Value(started));
  }

  void HandleCancelModelDownload(const base::ListValue& args) {
    AllowJavascript();
    int req_id = ExtractReqId(args);
    if (!service_) {
      RespondErr(req_id, "Recall service unavailable");
      return;
    }
    service_->CancelModelDownload();
    RespondOk(req_id, base::Value(true));
  }

  void HandleDeleteModel(const base::ListValue& args) {
    AllowJavascript();
    int req_id = ExtractReqId(args);
    if (!service_) {
      RespondErr(req_id, "Recall service unavailable");
      return;
    }
    service_->DeleteModel(base::BindOnce(
        [](base::WeakPtr<BraveRecallDOMHandler> self, int id) {
          if (!self) {
            return;
          }
          self->RespondOk(id, base::Value(true));
        },
        weak_factory_.GetWeakPtr(), req_id));
  }

  void HandleOpenUrl(const base::ListValue& args) {
    AllowJavascript();
    int req_id = ExtractReqId(args);
    const base::DictValue* dict = ExtractPayload(args);
    if (!dict) {
      RespondErr(req_id, "Invalid arguments");
      return;
    }
    const std::string* url_str = dict->FindString("url");
    if (!url_str) {
      RespondErr(req_id, "Missing url");
      return;
    }
    GURL url(*url_str);
    if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS()) {
      RespondErr(req_id, "Blocked URL scheme");
      return;
    }
    web_ui()->GetWebContents()->OpenURL(
        {url, content::Referrer(),
         ui::mojom::WindowOpenDisposition::kNewForegroundTab,
         ui::PAGE_TRANSITION_LINK, false},
        /*navigation_handle_callback=*/{});
    RespondOk(req_id, base::Value(true));
  }

  raw_ptr<brave_recall::RecallService> service_;
  base::ScopedObservation<brave_recall::RecallService,
                          brave_recall::RecallService::Observer>
      observer_{this};
  base::WeakPtrFactory<BraveRecallDOMHandler> weak_factory_{this};
};

}  // namespace

bool BraveRecallUIConfig::IsWebUIEnabled(
    content::BrowserContext* browser_context) {
  return browser_context && !browser_context->IsOffTheRecord();
}

BraveRecallUI::BraveRecallUI(content::WebUI* web_ui)
    : content::WebUIController(web_ui) {
  Profile* profile = Profile::FromWebUI(web_ui);
  auto* service = brave_recall::RecallServiceFactory::GetForProfile(profile);

  content::WebUIDataSource* source = CreateAndAddWebUIDataSource(
      web_ui, kBraveRecallHost, kBraveRecallGenerated, IDR_BRAVE_RECALL_HTML);

  source->OverrideCrossOriginOpenerPolicy("same-origin");
  source->OverrideCrossOriginEmbedderPolicy("require-corp");
  source->OverrideContentSecurityPolicy(
      network::mojom::CSPDirectiveName::DefaultSrc, "default-src 'none';");
  source->OverrideContentSecurityPolicy(
      network::mojom::CSPDirectiveName::ScriptSrc,
      "script-src 'self' 'wasm-unsafe-eval';");
  source->OverrideContentSecurityPolicy(
      network::mojom::CSPDirectiveName::WorkerSrc, "worker-src 'self';");
  source->OverrideContentSecurityPolicy(
      network::mojom::CSPDirectiveName::StyleSrc,
      "style-src 'self' 'unsafe-inline';");
  source->OverrideContentSecurityPolicy(
      network::mojom::CSPDirectiveName::ConnectSrc, "connect-src 'self';");
  source->OverrideContentSecurityPolicy(
      network::mojom::CSPDirectiveName::ImgSrc, "img-src 'self' data:;");
  source->OverrideContentSecurityPolicy(
      network::mojom::CSPDirectiveName::BaseURI, "base-uri 'none';");
  source->OverrideContentSecurityPolicy(
      network::mojom::CSPDirectiveName::FormAction, "form-action 'none';");
  source->OverrideContentSecurityPolicy(
      network::mojom::CSPDirectiveName::FrameAncestors,
      "frame-ancestors 'none';");

  source->SetRequestFilter(
      base::BindRepeating([](const std::string& path) {
        return ModelFilenameForPath(path).has_value();
      }),
      base::BindRepeating(&HandleModelFileRequest,
                          service ? service->AsWeakPtr() : nullptr));

  web_ui->AddMessageHandler(std::make_unique<BraveRecallDOMHandler>(service));
}

BraveRecallUI::~BraveRecallUI() = default;
