// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#ifndef BRAVE_COMPONENTS_BRAVE_RECALL_RECALL_MODEL_MANAGER_H_
#define BRAVE_COMPONENTS_BRAVE_RECALL_RECALL_MODEL_MANAGER_H_

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/task/sequenced_task_runner.h"
#include "brave/components/brave_recall/recall_types.h"

namespace network {
class SharedURLLoaderFactory;
class SimpleURLLoader;
}  // namespace network

namespace brave_recall {

// Downloads, verifies, stores, and reads the optional local EmbeddingGemma-300M
// ONNX int8 model files inside <Profile>/Recall/model/.
class RecallModelManager {
 public:
  using ProgressCallback = base::RepeatingCallback<void(const DownloadProgress&)>;
  using CompleteCallback = base::RepeatingCallback<void(bool success)>;
  using ReadCallback = base::OnceCallback<void(std::string data)>;

  RecallModelManager(
      const base::FilePath& model_dir,
      scoped_refptr<network::SharedURLLoaderFactory> url_loader_factory,
      scoped_refptr<base::SequencedTaskRunner> file_task_runner);
  RecallModelManager(const RecallModelManager&) = delete;
  RecallModelManager& operator=(const RecallModelManager&) = delete;
  ~RecallModelManager();

  // Checks synchronously whether all 3 pinned model files exist with exact
  // expected byte sizes (safe to call asynchronously via CheckFilesReady).
  void CheckFilesReady(base::OnceCallback<void(bool)> callback);

  bool StartDownload(ProgressCallback on_progress, CompleteCallback on_complete);
  void CancelDownload();
  void DeleteModel(base::OnceClosure on_done);

  // Maps relative model filename ("model_quantized.onnx",
  // "model_quantized.onnx_data", or "tokenizer.json") and reads its bytes on
  // `file_task_runner_`.
  void ReadModelFile(const std::string& filename, ReadCallback callback);

  const DownloadProgress& progress() const { return progress_; }

 private:
  void DownloadStep(size_t index, int64_t completed_bytes);
  void OnFileDownloaded(size_t index,
                        int64_t completed_bytes,
                        base::FilePath temp_path);
  void OnFileMoved(size_t index,
                   int64_t completed_bytes,
                   bool ok);

  base::FilePath model_dir_;
  scoped_refptr<network::SharedURLLoaderFactory> url_loader_factory_;
  scoped_refptr<base::SequencedTaskRunner> file_task_runner_;
  std::unique_ptr<network::SimpleURLLoader> active_loader_;
  DownloadProgress progress_;
  ProgressCallback on_progress_;
  CompleteCallback on_complete_;
  base::WeakPtrFactory<RecallModelManager> weak_factory_{this};
};

}  // namespace brave_recall

#endif  // BRAVE_COMPONENTS_BRAVE_RECALL_RECALL_MODEL_MANAGER_H_
