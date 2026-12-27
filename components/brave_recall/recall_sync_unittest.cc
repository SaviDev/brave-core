// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#include "brave/components/brave_recall/recall_sync.h"

#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "brave/components/brave_recall/recall_database.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace brave_recall {

namespace {

SyncPage MakePage(const std::string& url, const std::string& text) {
  SyncPage page;
  page.url = url;
  page.title = "Title";
  page.first_visited_at = 1000;
  page.last_visited_at = 2000;
  page.text = text;
  page.text_updated_at = 2000;
  page.indexed = true;
  ChunkInput chunk;
  chunk.text = text;
  chunk.vector.assign(kVectorBytes, 3);
  page.chunks.push_back(chunk);
  return page;
}

}  // namespace

class RecallSyncTest : public testing::Test {
 public:
  RecallSyncTest() {
    CHECK(dir_.CreateUniqueTempDir());
    db_ = std::make_unique<RecallDatabase>(
        dir_.GetPath().AppendASCII("recall.db"));
  }

 protected:
  // Stands in for the app: hands out `outgoing_` once and records what it gets.
  SyncReply Answer(const SyncRequest& request) {
    SyncReply reply;
    reply.status = status_;
    if (request.push) {
      std::string json;
      CHECK(base::ReadFileToString(request.file, &json));
      pushed_.push_back(*DecodeSyncBatch(json));
      return reply;
    }
    const bool is_new = request.epoch != "app" || request.after < next_;
    CHECK(base::WriteFile(request.file,
                          EncodeSyncBatch(is_new ? outgoing_ : SyncBatch())));
    reply.epoch = "app";
    reply.next = next_;
    return reply;
  }

  bool SyncAll(const std::vector<std::string>& excluded = {}) {
    for (int i = 0; i < 10; ++i) {
      SyncStep step = RunSyncStep(
          *db_,
          base::BindRepeating(&RecallSyncTest::Answer, base::Unretained(this)),
          excluded);
      if (step.status != SyncStatus::kOk) {
        return false;
      }
      if (!step.more) {
        return true;
      }
    }
    return false;
  }

  base::ScopedTempDir dir_;
  std::unique_ptr<RecallDatabase> db_;
  SyncStatus status_ = SyncStatus::kOk;
  SyncBatch outgoing_;
  int64_t next_ = 1;
  std::vector<SyncBatch> pushed_;
};

TEST_F(RecallSyncTest, SavedVisitsKeepTheirText) {
  EXPECT_TRUE(db_->SaveVisit("https://a.com/", "a.com", "a.com", "A", {"one"},
                             5000, true));
  EXPECT_TRUE(db_->SaveVisit("https://a.com/", "a.com", "a.com", "A", {"two"},
                             6000, false));
  std::vector<PendingPage> pending = db_->GetPendingPages(10);
  ASSERT_EQ(pending.size(), 1u);
  EXPECT_EQ(pending[0].text, "one\ntwo");
}

TEST_F(RecallSyncTest, ReceivesPagesWithVectorsWithoutSendingThemBack) {
  outgoing_.pages.push_back(MakePage("https://b.com", "text of b"));
  outgoing_.pages.push_back(MakePage("https://bank.com/x", "secret"));
  ASSERT_TRUE(SyncAll({"bank.com"}));

  std::vector<PageRecord> pages = db_->RecentPages(10, 0);
  ASSERT_EQ(pages.size(), 1u);
  EXPECT_EQ(pages[0].url, "https://b.com/");
  EXPECT_FALSE(pages[0].pending);
  EXPECT_EQ(db_->AllVectors(0).size(), 1u);
  EXPECT_TRUE(pushed_.empty());
}

TEST_F(RecallSyncTest, SendsPagesSavedBeforeAndAfterTheFirstSync) {
  ASSERT_TRUE(db_->SaveVisit("https://a.com/", "a.com", "a.com", "A", {"one"},
                             5000, true));
  ASSERT_TRUE(SyncAll());
  ASSERT_EQ(pushed_.size(), 1u);
  ASSERT_EQ(pushed_[0].pages.size(), 1u);
  EXPECT_EQ(pushed_[0].pages[0].text, "one");

  ASSERT_TRUE(SyncAll());
  EXPECT_EQ(pushed_.size(), 1u);

  ASSERT_TRUE(db_->SaveVisit("https://c.com/", "c.com", "c.com", "C", {"new"},
                             6000, true));
  ASSERT_TRUE(SyncAll());
  ASSERT_EQ(pushed_.size(), 2u);
  EXPECT_EQ(pushed_[1].pages[0].url, "https://c.com/");
}

TEST_F(RecallSyncTest, DeletionsTravelBothWays) {
  outgoing_.pages.push_back(MakePage("https://a.com/1", "one"));
  outgoing_.pages.push_back(MakePage("https://b.com/2", "two"));
  outgoing_.pages.push_back(MakePage("https://b.com/3", "three"));
  ASSERT_TRUE(SyncAll());

  // Deleted here.
  ASSERT_TRUE(db_->DeleteSite("a.com"));
  // Deleted there, one of them before it was opened again here.
  outgoing_ = SyncBatch();
  outgoing_.deletions.push_back({"https://b.com/2", 3000});
  outgoing_.deletions.push_back({"https://b.com/3", 1500});
  next_ = 2;
  ASSERT_TRUE(SyncAll());

  std::vector<PageRecord> pages = db_->RecentPages(10, 0);
  ASSERT_EQ(pages.size(), 1u);
  EXPECT_EQ(pages[0].url, "https://b.com/3");
  ASSERT_EQ(pushed_.size(), 1u);
  ASSERT_EQ(pushed_[0].deletions.size(), 1u);
  EXPECT_EQ(pushed_[0].deletions[0].url, "https://a.com/1");
  EXPECT_GT(pushed_[0].deletions[0].deleted_at, 1'700'000'000'000);
}

TEST_F(RecallSyncTest, KeepsNoRecordOfChangesWhenTurnedOff) {
  outgoing_.pages.push_back(MakePage("https://a.com/1", "one"));
  ASSERT_TRUE(SyncAll());
  status_ = SyncStatus::kDisabled;
  EXPECT_FALSE(SyncAll());
  EXPECT_FALSE(db_->GetSyncCursors().has_value());
  EXPECT_EQ(db_->RecentPages(10, 0).size(), 1u);
}

TEST_F(RecallSyncTest, MergeJoinsDifferentTextsAndKeepsReadyVectors) {
  SyncPage local = MakePage("https://a.com/", "one\nmine");
  SyncPage merged =
      MergeSyncPages(local, MakePage("https://a.com/", "one\nz\nb"), 9000);
  EXPECT_EQ(merged.text, "one\nmine\nz\nb");
  EXPECT_FALSE(merged.indexed);
  EXPECT_TRUE(HasSameContent(MergeSyncPages(merged, local, 9999), merged));

  local.indexed = false;
  local.chunks.clear();
  merged = MergeSyncPages(local, MakePage("https://a.com/", "one\nmine"), 9000);
  EXPECT_TRUE(merged.indexed);
  EXPECT_EQ(merged.chunks.size(), 1u);
}

}  // namespace brave_recall
