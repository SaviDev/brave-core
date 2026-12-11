// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#include "brave/components/brave_recall/recall_model_manager.h"

#include <array>
#include <optional>
#include <string_view>
#include <utility>

#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "services/network/public/mojom/fetch_api.mojom-shared.h"
#include "url/gurl.h"

namespace brave_recall {

namespace {

struct ModelSpec {
  std::string_view local_name;
  std::string_view remote_path;
  int64_t expected_bytes;
};

constexpr std::string_view kRepoBase =
    "https://huggingface.co/onnx-community/embeddinggemma-300m-ONNX/"
    "resolve/5090578d9565bb06545b4552f76e6bc2c93e4a66/";

constexpr std::array<ModelSpec, 3> kModelFiles = {{
    {"model_quantized.onnx", "onnx/model_quantized.onnx", 567874},
    {"tokenizer.json", "tokenizer.json", 20323312},
    {"model_quantized.onnx_data", "onnx/model_quantized.onnx_data", 308890624},
}};

constexpr int64_t kTotalModelBytes = 567874LL + 20323312LL + 308890624LL;

constexpr net::NetworkTrafficAnnotationTag kRecallModelAnnotation =
    net::DefineNetworkTrafficAnnotation("brave_recall_model_download", R"(
      semantics {
        sender: "Brave Recall"
        description:
          "Downloads the optional local EmbeddingGemma-300M int8 ONNX model so "
          "Brave Recall can run offline semantic history search."
        trigger:
          "User clicks 'Download model' on brave://recall."
        data: "Static GET requests to Hugging Face for pinned model artifacts. "
              "No user browsing history or credentials are sent."
        destination: WEBSITE
      }
      policy {
        cookies_allowed: NO
        setting:
          "Users can skip downloading the model (keyword search works without "
          "it) or delete it at any time from brave://recall."
      }
    )");

bool AreAllFilesReadyOnDisk(const base::FilePath& model_dir) {
  for (const auto& spec : kModelFiles) {
    base::FilePath path = model_dir.AppendASCII(spec.local_name);
    std::optional<int64_t> size = base::GetFileSize(path);
    if (!size.has_value() || *size != spec.expected_bytes) {
      return false;
    }
  }
  return true;
}

bool MoveAndVerifyFileOnDisk(const base::FilePath& model_dir,
                             const base::FilePath& temp_path,
                             std::string_view local_name,
                             int64_t expected_bytes) {
  if (!base::CreateDirectory(model_dir)) {
    base::DeleteFile(temp_path);
    return false;
  }
  std::optional<int64_t> temp_size = base::GetFileSize(temp_path);
  if (!temp_size.has_value() || *temp_size != expected_bytes) {
    base::DeleteFile(temp_path);
    return false;
  }
  base::FilePath dest = model_dir.AppendASCII(local_name);
  if (!base::Move(temp_path, dest)) {
    base::DeleteFile(temp_path);
    return false;
  }
  return true;
}

std::string ReadAllowedModelFileOnDisk(const base::FilePath& model_dir,
                                       std::string filename) {
  for (const auto& spec : kModelFiles) {
    if (filename == spec.local_name) {
      std::string data;
      if (base::ReadFileToString(model_dir.AppendASCII(spec.local_name),
                                 &data)) {
        return data;
      }
      return {};
    }
  }
  return {};
}

}  // namespace

RecallModelManager::RecallModelManager(
    const base::FilePath& model_dir,
    scoped_refptr<network::SharedURLLoaderFactory> url_loader_factory,
    scoped_refptr<base::SequencedTaskRunner> file_task_runner)
    : model_dir_(model_dir),
      url_loader_factory_(std::move(url_loader_factory)),
      file_task_runner_(std::move(file_task_runner)) {}

RecallModelManager::~RecallModelManager() = default;

void RecallModelManager::CheckFilesReady(
    base::OnceCallback<void(bool)> callback) {
  file_task_runner_->PostTaskAndReplyWithResult(
      FROM_HERE, base::BindOnce(&AreAllFilesReadyOnDisk, model_dir_),
      std::move(callback));
}

bool RecallModelManager::StartDownload(ProgressCallback on_progress,
                                       CompleteCallback on_complete) {
  if (active_loader_ || !url_loader_factory_) {
    return false;
  }
  on_progress_ = std::move(on_progress);
  on_complete_ = std::move(on_complete);
  progress_ = DownloadProgress{
      .state = DownloadProgress::State::kDownloading,
      .downloaded_bytes = 0,
      .total_bytes = kTotalModelBytes,
      .error = "",
  };
  if (on_progress_) {
    on_progress_.Run(progress_);
  }
  DownloadStep(0, 0);
  return true;
}

void RecallModelManager::CancelDownload() {
  active_loader_.reset();
  progress_ = DownloadProgress{
      .state = DownloadProgress::State::kIdle,
      .downloaded_bytes = 0,
      .total_bytes = kTotalModelBytes,
      .error = "",
  };
  if (on_progress_) {
    on_progress_.Run(progress_);
  }
}

void RecallModelManager::DeleteModel(base::OnceClosure on_done) {
  CancelDownload();
  file_task_runner_->PostTaskAndReply(
      FROM_HERE,
      base::BindOnce(
          [](const base::FilePath& dir) {
            base::DeletePathRecursively(dir);
          },
          model_dir_),
      std::move(on_done));
}

void RecallModelManager::ReadModelFile(const std::string& filename,
                                       ReadCallback callback) {
  file_task_runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(&ReadAllowedModelFileOnDisk, model_dir_, filename),
      std::move(callback));
}

void RecallModelManager::DownloadStep(size_t index, int64_t completed_bytes) {
  if (index >= kModelFiles.size()) {
    active_loader_.reset();
    progress_.state = DownloadProgress::State::kIdle;
    progress_.downloaded_bytes = kTotalModelBytes;
    if (on_progress_) {
      on_progress_.Run(progress_);
    }
    if (on_complete_) {
      on_complete_.Run(true);
    }
    return;
  }

  const auto& spec = kModelFiles[index];
  auto request = std::make_unique<network::ResourceRequest>();
  request->url = GURL(std::string(kRepoBase) + std::string(spec.remote_path));
  request->credentials_mode = network::mojom::CredentialsMode::kOmit;

  active_loader_ = network::SimpleURLLoader::Create(std::move(request),
                                                    kRecallModelAnnotation);
  active_loader_->DownloadToTempFile(
      url_loader_factory_.get(),
      base::BindOnce(&RecallModelManager::OnFileDownloaded,
                     weak_factory_.GetWeakPtr(), index, completed_bytes));
}

void RecallModelManager::OnFileDownloaded(size_t index,
                                          int64_t completed_bytes,
                                          base::FilePath temp_path) {
  if (progress_.state != DownloadProgress::State::kDownloading) {
    if (!temp_path.empty()) {
      file_task_runner_->PostTask(
          FROM_HERE, base::BindOnce(
                         [](const base::FilePath& path) {
                           base::DeleteFile(path);
                         },
                         temp_path));
    }
    return;
  }

  active_loader_.reset();
  if (temp_path.empty()) {
    progress_.state = DownloadProgress::State::kError;
    progress_.error = "Download failed. Check your connection and try again.";
    if (on_progress_) {
      on_progress_.Run(progress_);
    }
    if (on_complete_) {
      on_complete_.Run(false);
    }
    return;
  }

  const auto& spec = kModelFiles[index];
  file_task_runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(&MoveAndVerifyFileOnDisk, model_dir_, std::move(temp_path),
                     spec.local_name, spec.expected_bytes),
      base::BindOnce(&RecallModelManager::OnFileMoved,
                     weak_factory_.GetWeakPtr(), index,
                     completed_bytes + spec.expected_bytes));
}

void RecallModelManager::OnFileMoved(size_t index,
                                     int64_t completed_bytes,
                                     bool ok) {
  if (progress_.state != DownloadProgress::State::kDownloading) {
    return;
  }
  if (!ok) {
    progress_.state = DownloadProgress::State::kError;
    progress_.error = "Model file verification failed.";
    if (on_progress_) {
      on_progress_.Run(progress_);
    }
    if (on_complete_) {
      on_complete_.Run(false);
    }
    return;
  }
  progress_.downloaded_bytes = completed_bytes;
  if (on_progress_) {
    on_progress_.Run(progress_);
  }
  DownloadStep(index + 1, completed_bytes);
}

}  // namespace brave_recall
