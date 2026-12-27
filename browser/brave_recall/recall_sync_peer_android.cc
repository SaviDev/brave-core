// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#include "brave/browser/brave_recall/recall_sync_peer_android.h"

#include <string>
#include <vector>

#include "base/android/jni_android.h"
#include "base/android/jni_array.h"
#include "base/android/jni_string.h"
#include "base/strings/string_number_conversions.h"
#include "base/threading/scoped_blocking_call.h"
#include "brave/browser/brave_recall/android/jni_headers/RecallSyncBridge_jni.h"

namespace brave_recall {

SyncReply ExchangeWithRecallApp(const SyncRequest& request) {
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::WILL_BLOCK);
  JNIEnv* env = base::android::AttachCurrentThread();
  std::vector<std::string> fields;
  base::android::AppendJavaStringArrayToStringVector(
      env,
      Java_RecallSyncBridge_exchange(
          env, request.push,
          base::android::ConvertUTF8ToJavaString(env, request.epoch),
          request.after,
          base::android::ConvertUTF8ToJavaString(env, request.file.value())),
      &fields);
  SyncReply reply;
  if (fields.size() != 4 || !base::StringToInt64(fields[2], &reply.next)) {
    return reply;
  }
  if (fields[0] == "ok") {
    reply.status = SyncStatus::kOk;
  } else if (fields[0] == "disabled") {
    reply.status = SyncStatus::kDisabled;
  } else if (fields[0] == "unavailable") {
    reply.status = SyncStatus::kUnavailable;
  }
  reply.epoch = fields[1];
  reply.more = fields[3] == "true";
  return reply;
}

}  // namespace brave_recall

DEFINE_JNI(RecallSyncBridge)
