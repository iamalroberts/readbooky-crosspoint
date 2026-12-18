#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "ReadBookYConfig.h"
#include "ReadBookYErrors.h"
#include "ReadBookYModels.h"

namespace readbooky {

// Explicit notification record synced from the ReadBookY backend (`/device/v1/notifications`).
// The backend/web system is the single source of truth for eligibility and spoiler safety;
// the firmware NEVER manufactures notifications from raw comments or highlights.
struct NotificationItem {
  std::string id;
  std::string journeyId;
  std::string bookId;
  std::string journeyTitle;
  std::string type = "comment";  // "comment" | "reply" | "reaction" | "highlight" | "activity"
  std::string actorUid;
  std::string actorName;
  std::string anchorId;
  std::string highlightId;
  std::string commentId;
  std::string replyId;
  int spineIndex = -1;
  std::string chapterLabel;
  int count = 0;  // Aggregated unread count on this notification (0 when read)
  bool read = false;
  int64_t createdAtMs = 0;
  int64_t updatedAtMs = 0;
  std::string title;
  std::string preview;
};

// Durable offline read-state queue record kept strictly separate from the social content outbox
// so notification read failures can never block comments, highlights, or progress sync.
struct PendingNotifReadOp {
  std::string id;               // Notification ID (empty only when markAll == true)
  int64_t seenUpdatedAtMs = 0;  // Prevents clobbering a newer comment arriving while offline
  int64_t queuedAtMs = 0;
  bool markAll = false;
};

struct NotificationStoreState {
  std::string cursor;
  std::vector<PendingNotifReadOp> pendingReadOps;
};

struct ServerNotificationBatch {
  std::vector<NotificationItem> notifications;
  std::vector<std::string> activeUnreadIds;
  bool hasActiveUnreadIds = false;
  std::string nextCursor;
  bool hasMore = false;
  int serverUnreadCount = 0;
  int serverUnreadItemCount = 0;
  int64_t serverTimeMs = 0;
};

struct ServerNotifReadResponse {
  bool ok = false;
  std::vector<std::string> markedIds;
  std::vector<std::string> alreadyReadIds;
  std::vector<std::string> skippedNewerIds;
  std::vector<std::string> activeUnreadIds;
  bool hasActiveUnreadIds = false;
  int serverUnreadCount = 0;
};

struct NotificationSyncSummary {
  bool attempted = false;
  bool ok = false;
  bool notificationsUnavailable = false;
  std::string requestId;
  std::string errorCode;
  int httpStatus = 0;
  size_t returnedCount = 0;
  int newNotifications = 0;
  int newComments = 0;
  int newReplies = 0;
  int newReactions = 0;
  int newHighlights = 0;
  int newOther = 0;
  int totalUnread = 0;
  ReadBookYError error;
};

struct NotificationNavIntent {
  bool canViewDiscussion = false;
  bool canGoToPassage = false;
  bool canOpenBook = false;
  std::string localBookPath;
  ReadBookYSidecar sidecar;
  std::string anchorId;
  std::string highlightId;
  int spineIndex = -1;
  bool hasSourceOffset = false;
  uint32_t sourceOffset = 0;
};

// Injectable filesystem operations for deterministic host unit testing & atomic ESP32 SD persistence.
struct NotificationFsOps {
  std::function<bool()> ensureDir;
  std::function<bool(const std::string& path)> exists;
  std::function<bool(const std::string& path, size_t maxBytes, std::string& out)> readFile;
  std::function<bool(const std::string& path, const std::string& content)> writeAtomic;
  std::function<bool(const std::string& from, const std::string& to)> renameFile;
  std::function<bool(const std::string& path)> removeFile;
};

// Pure C++17 JSON codecs & formatting helpers (shared identically by host tests and X4 Pro firmware).
bool parseServerNotificationBatchJson(const std::string& json, ServerNotificationBatch& out);
bool parseServerNotifReadResponseJson(const std::string& json, ServerNotifReadResponse& out);
std::string buildNotifReadRequestJson(const std::vector<PendingNotifReadOp>& ops, const std::string& deviceId = "");

std::string serializeNotificationItemsJson(const std::vector<NotificationItem>& items);
bool parseNotificationItemsJson(const std::string& json, std::vector<NotificationItem>& out);
std::string serializeNotificationStateJson(const NotificationStoreState& state);
bool parseNotificationStateJson(const std::string& json, NotificationStoreState& out);

// Pure navigation destination resolver (reuses existing ReadBookY sidecar/cache/book data; never crashes).
NotificationNavIntent resolveNotificationNavigation(const NotificationItem& item,
                                                    const std::vector<ReadBookYBookMeta>& library,
                                                    const ReadBookYBookCache* bookCache = nullptr,
                                                    const std::function<bool(const std::string&)>& fileExists = nullptr);

// Pure e-ink ASCII UI formatters.
std::string formatNotificationRowLabel(const NotificationItem& item);
std::string formatNotificationRowSubtitle(const NotificationItem& item);
std::string formatNotificationRowValue(const NotificationItem& item, int64_t nowSec = 0);
std::string formatNotificationDetailBody(const NotificationItem& item);
std::string formatSyncCompleteBody(const NotificationSyncSummary& notifSummary, bool coreSyncOk,
                                   size_t pendingOutboxRemaining);

// Pure, freestanding local cache, reconciliation engine, and offline read-state queue.
class NotificationStore {
 public:
  NotificationStore(std::string itemsPath, std::string statePath, NotificationFsOps ops,
                    size_t maxReadHistory = MAX_NOTIF_READ_HISTORY, size_t maxTotalItems = MAX_NOTIF_CACHE_ITEMS);

  // Loads items & state from disk; recovers cleanly from corrupt files by quarantining to `*.corrupt`.
  bool load(bool* corruptRecoveredOut = nullptr);
  bool save() const;

  // Read-only accessors
  const std::vector<NotificationItem>& items() const { return items_; }
  const NotificationStoreState& state() const { return state_; }
  size_t totalUnreadCount() const;
  size_t unreadItemCount() const;
  size_t unreadCountForJourney(const std::string& journeyId) const;
  size_t pendingReadOpCount() const { return state_.pendingReadOps.size(); }
  std::string cursor() const { return state_.cursor; }

  // Local user actions (always work offline; immediately update local unread counts & queue read op).
  bool markReadLocal(const std::string& notifId, int64_t nowMs);
  bool markAllReadLocal(int64_t nowMs);

  // Server reconciliation (NEVER auto-marks unread items read; reconciles web-side reads cleanly).
  void reconcileServerFetch(const ServerNotificationBatch& batch, int64_t nowMs, NotificationSyncSummary& summaryOut);
  void acknowledgeReadSync(const ServerNotifReadResponse& resp, bool sentMarkAll);

  void clearAll();

 private:
  void sortAndTrimLocked();
  bool isCoveredByPendingReadLocked(const NotificationItem& item) const;
  void quarantineFile(const std::string& path) const;

  std::string itemsPath_;
  std::string statePath_;
  NotificationFsOps ops_;
  size_t maxReadHistory_;
  size_t maxTotalItems_;
  std::vector<NotificationItem> items_;
  NotificationStoreState state_;
};

#if defined(ENABLE_READBOOKY) && defined(ESP_PLATFORM)
// Thread-safe ESP32 singleton managing the local offline notification cache under
// `/.readbooky/notifications/` and syncing with `/device/v1/notifications` and `/device/v1/notifications/read`.
class ReadBookYNotifications {
 public:
  static ReadBookYNotifications& getInstance();

  void begin();

  // Cached offline-safe accessors (never touch network or wake Wi-Fi).
  std::vector<NotificationItem> items() const;
  size_t totalUnreadCount() const;
  size_t unreadItemCount() const;
  size_t unreadCountForJourney(const std::string& journeyId) const;
  size_t pendingReadOpCount() const;

  // Local immediate mark-as-read + durable offline read queue.
  bool markReadLocal(const std::string& notifId);
  bool markAllReadLocal();

  // Online sync helpers (called during ReadBookYSync::syncAllNow or manual Activity refresh).
  // Failures are isolated and NEVER fail core comment/highlight/progress sync.
  bool flushPendingReadsNow(std::string& errorOut, ReadBookYError* diagErrOut = nullptr);
  bool syncNotificationsNow(NotificationSyncSummary& summaryOut, std::string& errorOut);

  // Best-effort non-blocking flush of queued read-state ops ONLY when Wi-Fi is already up
  // and internal heap is healthy. Never wakes Wi-Fi and never blocks offline UI.
  void triggerBackgroundReadFlushIfOnline();

  void clearCache();

 private:
  ReadBookYNotifications();
  void ensureLoadedLocked() const;
  static void backgroundReadFlushTask(void* param);
  static int64_t currentEpochMs();

  mutable std::mutex mutex_;
  mutable bool loaded_ = false;
  mutable NotificationStore store_;
  std::atomic<bool> flushTaskRunning_{false};
};

#define READBOOKY_NOTIFS readbooky::ReadBookYNotifications::getInstance()
#endif

}  // namespace readbooky
