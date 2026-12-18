#ifdef READBOOKY_NOTIF_STANDALONE_TEST
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace standalone_test {
struct TestCase {
  const char* suite;
  const char* name;
  std::function<void()> fn;
};
inline std::vector<TestCase>& registry() {
  static std::vector<TestCase> cases;
  return cases;
}
struct Registrar {
  Registrar(const char* s, const char* n, std::function<void()> fn) {
    registry().push_back({s, n, std::move(fn)});
  }
};
inline int gFailures = 0;
inline void fail(const char* file, int line, const std::string& msg) {
  ++gFailures;
  std::cerr << "FAIL " << file << ":" << line << ": " << msg << "\n";
}
}  // namespace standalone_test

#define TEST(suite, name)                                                                       \
  static void suite##_##name##_impl();                                                          \
  static standalone_test::Registrar suite##_##name##_reg(#suite, #name, suite##_##name##_impl); \
  static void suite##_##name##_impl()

#define EXPECT_TRUE(cond) \
  do { if (!(cond)) standalone_test::fail(__FILE__, __LINE__, "EXPECT_TRUE failed: " #cond); } while (0)
#define EXPECT_FALSE(cond) \
  do { if (cond) standalone_test::fail(__FILE__, __LINE__, "EXPECT_FALSE failed: " #cond); } while (0)
#define EXPECT_EQ(a, b)                                                                         \
  do {                                                                                          \
    const auto _a = (a);                                                                        \
    const auto _b = (b);                                                                        \
    if (!(_a == _b)) {                                                                          \
      std::ostringstream _oss;                                                                  \
      _oss << "EXPECT_EQ failed (" #a " vs " #b ")";                                            \
      standalone_test::fail(__FILE__, __LINE__, _oss.str());                                    \
    }                                                                                           \
  } while (0)
#define EXPECT_NE(a, b) \
  do { if ((a) == (b)) standalone_test::fail(__FILE__, __LINE__, "EXPECT_NE failed: " #a " != " #b); } while (0)
#define ASSERT_TRUE(cond) \
  do { const bool _ok = static_cast<bool>(cond); EXPECT_TRUE(_ok); if (!_ok) return; } while (0)
#define ASSERT_EQ(a, b) \
  do { const auto _aa = (a); const auto _bb = (b); EXPECT_EQ(_aa, _bb); if (!(_aa == _bb)) return; } while (0)
#else
#include <gtest/gtest.h>
#endif

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "ReadBookYErrors.h"
#include "ReadBookYNotifications.h"

namespace {

namespace fs = std::filesystem;
using namespace readbooky;

struct TempDirGuard {
  fs::path dir;
  explicit TempDirGuard(const std::string& tag) {
    dir = fs::temp_directory_path() / ("rby_notif_test_" + tag);
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
  }
  ~TempDirGuard() {
    std::error_code ec;
    fs::remove_all(dir, ec);
  }
};

NotificationFsOps makeHostFs(const fs::path& rootDir) {
  NotificationFsOps ops;
  ops.ensureDir = [rootDir]() {
    std::error_code ec;
    fs::create_directories(rootDir, ec);
    return !ec;
  };
  ops.exists = [](const std::string& p) {
    std::error_code ec;
    return fs::exists(p, ec);
  };
  ops.readFile = [](const std::string& p, const size_t maxBytes, std::string& out) {
    out.clear();
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    std::string buf((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (buf.size() > maxBytes) buf.resize(maxBytes);
    out = std::move(buf);
    return true;
  };
  ops.writeAtomic = [](const std::string& p, const std::string& content) {
    const std::string tmp = p + ".tmp";
    {
      std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
      if (!f) return false;
      f.write(content.data(), static_cast<std::streamsize>(content.size()));
      f.flush();
      if (!f) return false;
    }
    std::error_code ec;
    fs::remove(p, ec);
    ec.clear();
    fs::rename(tmp, p, ec);
    return !ec;
  };
  ops.renameFile = [](const std::string& from, const std::string& to) {
    std::error_code ec;
    fs::rename(from, to, ec);
    return !ec;
  };
  ops.removeFile = [](const std::string& p) {
    std::error_code ec;
    fs::remove(p, ec);
    return !ec;
  };
  return ops;
}

}  // namespace

TEST(ReadBookYNotificationsTest, ParseServerBatchNormalizesPunctuationAndCounts) {
  const std::string payload = R"json({
    "notifications": [
      {
        "id": "j1",
        "journeyId": "j1",
        "bookId": "book1",
        "journeyTitle": "Queen of Shadows",
        "type": "reply",
        "actorUid": "u_al",
        "actorName": "Al",
        "anchorId": "anc_1",
        "highlightId": "hl_1",
        "commentId": "cmt_2",
        "replyId": "cmt_2",
        "spineIndex": 12,
        "chapterLabel": "Chapter 12",
        "count": 2,
        "read": false,
        "createdAtMs": 1700000001000,
        "updatedAtMs": 1700000002000,
        "title": "Al replied to your comment",
        "preview": "Exactly \u2014 that\u2019s what I thought\u2026"
      },
      {
        "id": "j2",
        "journeyId": "j2",
        "bookId": "book2",
        "journeyTitle": "Dune",
        "type": "comment",
        "actorUid": "u_sam",
        "actorName": "Sam",
        "anchorId": "anc_9",
        "highlightId": "hl_9",
        "commentId": "cmt_9",
        "replyId": null,
        "spineIndex": 4,
        "chapterLabel": "Chapter 4",
        "count": 1,
        "read": false,
        "createdAtMs": 1700000000500,
        "updatedAtMs": 1700000000500,
        "title": "Sam commented on your highlight",
        "preview": "Great catch."
      }
    ],
    "activeUnreadIds": ["j1", "j2"],
    "nextCursor": "1700000002000:j1",
    "hasMore": false,
    "unreadCount": 3,
    "unreadItemCount": 2,
    "serverTimeMs": 1700000005000
  })json";

  ServerNotificationBatch batch;
  ASSERT_TRUE(parseServerNotificationBatchJson(payload, batch));
  ASSERT_EQ(batch.notifications.size(), 2U);
  EXPECT_EQ(batch.notifications[0].id, "j1");
  EXPECT_EQ(batch.notifications[0].type, "reply");
  EXPECT_EQ(batch.notifications[0].count, 2);
  EXPECT_FALSE(batch.notifications[0].read);
  EXPECT_EQ(batch.notifications[0].preview, "Exactly - that's what I thought...");
  EXPECT_EQ(batch.notifications[1].replyId, "");
  EXPECT_TRUE(batch.hasActiveUnreadIds);
  EXPECT_EQ(batch.activeUnreadIds.size(), 2U);
  EXPECT_EQ(batch.nextCursor, "1700000002000:j1");
  EXPECT_EQ(batch.serverUnreadCount, 3);
}

TEST(ReadBookYNotificationsTest, SyncDoesNotMarkReadAndReconcilesWebReadsAndRebootPersistence) {
  TempDirGuard tmp("sync_reconcile");
  const std::string itemsPath = (tmp.dir / "items.json").string();
  const std::string statePath = (tmp.dir / "state.json").string();

  NotificationStore store(itemsPath, statePath, makeHostFs(tmp.dir));
  ASSERT_TRUE(store.load());

  // 1. Initial fetch: 2 unread notifications (j1 count=2 reply, j2 count=1 comment -> total 3)
  ServerNotificationBatch b1;
  NotificationItem n1;
  n1.id = "j1";
  n1.journeyId = "j1";
  n1.journeyTitle = "Queen of Shadows";
  n1.type = "reply";
  n1.actorName = "Al";
  n1.count = 2;
  n1.read = false;
  n1.updatedAtMs = 2000;
  n1.title = "Al replied to your comment";
  n1.preview = "Exactly.";

  NotificationItem n2;
  n2.id = "j2";
  n2.journeyId = "j2";
  n2.journeyTitle = "Dune";
  n2.type = "comment";
  n2.actorName = "Sam";
  n2.count = 1;
  n2.read = false;
  n2.updatedAtMs = 3000;  // Newer than n1 -> must sort first!
  n2.title = "Sam commented on your highlight";
  n2.preview = "Love this chapter.";

  b1.notifications = {n1, n2};
  b1.activeUnreadIds = {"j1", "j2"};
  b1.hasActiveUnreadIds = true;
  b1.nextCursor = "3000:j2";

  NotificationSyncSummary sum1;
  store.reconcileServerFetch(b1, 3500, sum1);

  // Sync MUST NOT mark notifications read automatically
  EXPECT_EQ(store.totalUnreadCount(), 3U);
  EXPECT_EQ(store.unreadCountForJourney("j1"), 2U);
  EXPECT_EQ(store.unreadCountForJourney("j2"), 1U);
  EXPECT_EQ(sum1.newNotifications, 3);
  EXPECT_EQ(sum1.newReplies, 2);
  EXPECT_EQ(sum1.newComments, 1);
  // Newest-first sorting (j2 @ 3000 before j1 @ 2000)
  ASSERT_EQ(store.items().size(), 2U);
  EXPECT_EQ(store.items()[0].id, "j2");
  EXPECT_EQ(store.items()[1].id, "j1");

  // 2. Simulate reboot: fresh NotificationStore loads persisted unread indicators cleanly
  {
    NotificationStore reloaded(itemsPath, statePath, makeHostFs(tmp.dir));
    bool corrupt = true;
    ASSERT_TRUE(reloaded.load(&corrupt));
    EXPECT_FALSE(corrupt);
    EXPECT_EQ(reloaded.totalUnreadCount(), 3U);
    EXPECT_EQ(reloaded.unreadCountForJourney("j1"), 2U);
    EXPECT_EQ(reloaded.cursor(), "3000:j2");
  }

  // 3. User read j2 on the web app (deleted on server -> absent from activeUnreadIds!)
  ServerNotificationBatch b2;
  b2.activeUnreadIds = {"j1"};
  b2.hasActiveUnreadIds = true;
  b2.nextCursor = "3000:j2";
  NotificationSyncSummary sum2;
  store.reconcileServerFetch(b2, 4000, sum2);

  EXPECT_EQ(store.totalUnreadCount(), 2U);
  EXPECT_EQ(store.unreadCountForJourney("j2"), 0U);
  EXPECT_EQ(store.unreadCountForJourney("j1"), 2U);
  EXPECT_EQ(sum2.newNotifications, 0);
  // j2 remains in local read history
  EXPECT_EQ(store.items().size(), 2U);
}

TEST(ReadBookYNotificationsTest, OfflineMarkReadQueuePreventsClobberingNewerCommentAndSyncsCleanly) {
  TempDirGuard tmp("offline_read");
  const std::string itemsPath = (tmp.dir / "items.json").string();
  const std::string statePath = (tmp.dir / "state.json").string();

  NotificationStore store(itemsPath, statePath, makeHostFs(tmp.dir));
  ASSERT_TRUE(store.load());

  ServerNotificationBatch b1;
  NotificationItem n1;
  n1.id = "j1";
  n1.journeyId = "j1";
  n1.count = 1;
  n1.read = false;
  n1.updatedAtMs = 1000;
  n1.title = "Al commented";
  b1.notifications = {n1};
  b1.activeUnreadIds = {"j1"};
  b1.hasActiveUnreadIds = true;
  NotificationSyncSummary sum;
  store.reconcileServerFetch(b1, 1500, sum);
  ASSERT_EQ(store.totalUnreadCount(), 1U);

  // User opens j1 offline -> marked read locally + durable pending op queued
  EXPECT_TRUE(store.markReadLocal("j1", 1600));
  EXPECT_EQ(store.totalUnreadCount(), 0U);
  EXPECT_EQ(store.pendingReadOpCount(), 1U);

  // Build request JSON and verify seenUpdatedAtById is included
  const std::string reqJson = buildNotifReadRequestJson(store.state().pendingReadOps, "dev-x4pro");
  EXPECT_NE(reqJson.find("\"notificationIds\":[\"j1\"]"), std::string::npos);
  EXPECT_NE(reqJson.find("\"j1\":1000"), std::string::npos);

  // If server still returns the SAME timestamp (1000) before read-flush succeeded, keep read locally!
  NotificationSyncSummary sumSame;
  store.reconcileServerFetch(b1, 1700, sumSame);
  EXPECT_EQ(store.totalUnreadCount(), 0U);
  EXPECT_EQ(sumSame.newNotifications, 0);

  // If a BRAND NEW comment arrives at updatedAtMs=5000 (> 1000), surface it as unread!
  ServerNotificationBatch bNew;
  n1.updatedAtMs = 5000;
  n1.count = 1;
  bNew.notifications = {n1};
  bNew.activeUnreadIds = {"j1"};
  bNew.hasActiveUnreadIds = true;
  NotificationSyncSummary sumNew;
  store.reconcileServerFetch(bNew, 5100, sumNew);
  EXPECT_EQ(store.totalUnreadCount(), 1U);
  EXPECT_EQ(sumNew.newNotifications, 1);

  // Mark all read and acknowledge server response
  EXPECT_TRUE(store.markAllReadLocal(5200));
  EXPECT_EQ(store.totalUnreadCount(), 0U);
  ServerNotifReadResponse ack;
  ASSERT_TRUE(parseServerNotifReadResponseJson(
      "{\"ok\":true,\"markedIds\":[\"j1\"],\"alreadyReadIds\":[],\"skippedNewerIds\":[],\"activeUnreadIds\":[],\"unreadCount\":0}",
      ack));
  store.acknowledgeReadSync(ack, true);
  EXPECT_EQ(store.pendingReadOpCount(), 0U);
}

TEST(ReadBookYNotificationsTest, CorruptCacheQuarantineAndBoundedRetention) {
  TempDirGuard tmp("corrupt_bound");
  const std::string itemsPath = (tmp.dir / "items.json").string();
  const std::string statePath = (tmp.dir / "state.json").string();

  // Write malformed JSON files
  {
    std::ofstream f(itemsPath, std::ios::binary);
    f << "{corrupt-items";
  }
  {
    std::ofstream f(statePath, std::ios::binary);
    f << "{corrupt-state";
  }

  NotificationStore store(itemsPath, statePath, makeHostFs(tmp.dir), /*maxReadHistory=*/5, /*maxTotalItems=*/10);
  bool recovered = false;
  ASSERT_TRUE(store.load(&recovered));
  EXPECT_TRUE(recovered);
  EXPECT_TRUE(fs::exists(itemsPath + ".corrupt"));
  EXPECT_TRUE(fs::exists(statePath + ".corrupt"));
  EXPECT_EQ(store.items().size(), 0U);

  // Test bounded retention: 3 unread + 8 read -> keeps ALL 3 unread + 5 newest read = 8 total!
  ServerNotificationBatch batch;
  for (int i = 0; i < 3; ++i) {
    NotificationItem u;
    u.id = "u" + std::to_string(i);
    u.journeyId = u.id;
    u.read = false;
    u.count = 1;
    u.updatedAtMs = 100 + i;
    batch.notifications.push_back(u);
    batch.activeUnreadIds.push_back(u.id);
  }
  for (int i = 0; i < 8; ++i) {
    NotificationItem r;
    r.id = "r" + std::to_string(i);
    r.journeyId = r.id;
    r.read = true;
    r.count = 0;
    r.updatedAtMs = 200 + i;
    batch.notifications.push_back(r);
  }
  batch.hasActiveUnreadIds = true;

  NotificationSyncSummary sum;
  store.reconcileServerFetch(batch, 1000, sum);
  EXPECT_EQ(store.totalUnreadCount(), 3U);
  EXPECT_EQ(store.items().size(), 8U);
}

TEST(ReadBookYNotificationsTest, NavigationResolverAndSyncCompleteFormattingAndErrorCodes) {
  // 1. Navigation resolver: resolves anchor -> highlightId + exact offset + downloaded EPUB
  ReadBookYBookMeta book;
  book.journeyId = "j1";
  book.bookId = "b1";
  book.editionId = "ed1";
  book.title = "Queen of Shadows";
  book.downloaded = true;
  book.localPath = "/Books/ReadBookY/Queen_of_Shadows.epub";

  ReadBookYBookCache cache;
  cache.journeyId = "j1";
  cache.bookId = "b1";
  cache.editionId = "ed1";
  ReadBookYAnchor anc;
  anc.id = "anc_1";
  anc.spineIndex = 12;
  anc.sourceStartOffset = 4321;
  cache.anchors.push_back(anc);
  ReadBookYHighlight hl;
  hl.id = "hl_1";
  hl.anchorId = "anc_1";
  hl.spineIndex = 12;
  hl.sourceStartOffset = 4321;
  cache.highlights.push_back(hl);

  NotificationItem item;
  item.id = "j1";
  item.journeyId = "j1";
  item.journeyTitle = "Queen of Shadows";
  item.anchorId = "anc_1";
  item.type = "reply";
  item.actorName = "Al";
  item.title = "Al replied to your comment";
  item.preview = "Exactly.";
  item.count = 1;
  item.read = false;

  const NotificationNavIntent nav = resolveNotificationNavigation(
      item, {book}, &cache, [](const std::string& p) { return p == "/Books/ReadBookY/Queen_of_Shadows.epub"; });
  EXPECT_TRUE(nav.canViewDiscussion);
  EXPECT_TRUE(nav.canGoToPassage);
  EXPECT_TRUE(nav.canOpenBook);
  EXPECT_EQ(nav.highlightId, "hl_1");
  EXPECT_EQ(nav.anchorId, "anc_1");
  EXPECT_EQ(nav.spineIndex, 12);
  EXPECT_TRUE(nav.hasSourceOffset);
  EXPECT_EQ(nav.sourceOffset, 4321U);

  // Missing book -> safe fallback (detail only if no anchor, never crashes!)
  NotificationItem orphan;
  orphan.id = "j_missing";
  orphan.journeyId = "j_missing";
  orphan.title = "Activity";
  const NotificationNavIntent orphanNav =
      resolveNotificationNavigation(orphan, {book}, nullptr, [](const std::string&) { return false; });
  EXPECT_FALSE(orphanNav.canViewDiscussion);
  EXPECT_FALSE(orphanNav.canGoToPassage);
  EXPECT_FALSE(orphanNav.canOpenBook);

  // 2. Sync-complete summary formatting: isolated notification failure STILL reports core sync succeeded!
  NotificationSyncSummary unavail;
  unavail.attempted = true;
  unavail.ok = false;
  unavail.notificationsUnavailable = true;
  unavail.errorCode = "RBY-NOTIF-701";
  const std::string unavailMsg = formatSyncCompleteBody(unavail, true, 0);
  EXPECT_NE(unavailMsg.find("Books and notes synced."), std::string::npos);
  EXPECT_NE(unavailMsg.find("Notifications unavailable (RBY-NOTIF-701)"), std::string::npos);

  NotificationSyncSummary fresh;
  fresh.attempted = true;
  fresh.ok = true;
  fresh.newNotifications = 3;
  fresh.newComments = 2;
  fresh.newReplies = 1;
  const std::string freshMsg = formatSyncCompleteBody(fresh, true, 0);
  EXPECT_NE(freshMsg.find("3 new notifications"), std::string::npos);
  EXPECT_NE(freshMsg.find("2 comments"), std::string::npos);
  EXPECT_NE(freshMsg.find("1 reply"), std::string::npos);

  // 3. Centralized RBY-NOTIF-* error taxonomy
  EXPECT_EQ(std::string(errorDescriptor(ErrorCode::NotifFetchFailed).codeStr), "RBY-NOTIF-701");
  EXPECT_EQ(std::string(errorDescriptor(ErrorCode::NotifReadSyncFailed).codeStr), "RBY-NOTIF-702");
  EXPECT_EQ(std::string(errorDescriptor(ErrorCode::NotifParseFailed).codeStr), "RBY-NOTIF-703");
  EXPECT_EQ(std::string(errorDescriptor(ErrorCode::NotifCacheCorrupt).codeStr), "RBY-NOTIF-704");
  EXPECT_EQ(parseErrorCodeString("RBY-NOTIF-701"), ErrorCode::NotifFetchFailed);
  EXPECT_EQ(std::string(categoryName(ErrorCategory::Notifications)), "NOTIF");
}

#ifdef READBOOKY_NOTIF_STANDALONE_TEST
int main() {
  int passed = 0;
  for (const auto& tc : standalone_test::registry()) {
    const int before = standalone_test::gFailures;
    tc.fn();
    if (standalone_test::gFailures == before) {
      ++passed;
      std::cout << "[PASS] " << tc.suite << "." << tc.name << "\n";
    } else {
      std::cout << "[FAIL] " << tc.suite << "." << tc.name << "\n";
    }
  }
  std::cout << "Summary: " << passed << "/" << standalone_test::registry().size() << " tests passed, "
            << standalone_test::gFailures << " assertion failure(s).\n";
  return standalone_test::gFailures == 0 ? 0 : 1;
}
#endif
