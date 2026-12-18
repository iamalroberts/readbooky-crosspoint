#include "ReadBookYNotificationsActivity.h"

#ifdef ENABLE_READBOOKY

#include <GfxRenderer.h>
#include <HalStorage.h>
#include <TrustedTime.h>

#include <memory>
#include <vector>

#include "MappedInputManager.h"
#include "ReadBookYDiscussionActivity.h"
#include "activities/ActivityManager.h"
#include "activities/reader/EpubReaderActivity.h"
#include "components/UITheme.h"
#include "readbooky/ReadBookYStorage.h"

namespace fui = freeink::ui;

namespace readbooky {

ReadBookYNotificationsActivity::ReadBookYNotificationsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : UiListActivity("ReadBookYActivity", renderer, mappedInput) {}

void ReadBookYNotificationsActivity::onEnter() {
  UiListActivity::onEnter();
  READBOOKY_NOTIFS.begin();
  reloadNotifications();
}

int ReadBookYNotificationsActivity::listCount() const { return static_cast<int>(rows_.size()); }

const char* ReadBookYNotificationsActivity::headerTitle() const { return "Activity"; }

bool ReadBookYNotificationsActivity::handleCustomInput() {
  return popup_.handleInput(mappedInput, [this] { requestUpdate(); });
}

void ReadBookYNotificationsActivity::reloadNotifications() {
  items_ = READBOOKY_NOTIFS.items();
  rows_.clear();

  const size_t totalUnread = READBOOKY_NOTIFS.totalUnreadCount();
  const int64_t nowSec = trustedtime::trustedNow();

  if (totalUnread > 0) {
    rows_.push_back({RowKind::MarkAllRead, 0, "Mark All as Read", "Clear all unread notification indicators",
                     std::to_string(totalUnread) + " unread"});
  }

  if (items_.empty()) {
    rows_.push_back({RowKind::Empty, 0, "No activity yet", "Sync ReadBooky to check for new comments and replies.", ""});
  } else {
    for (size_t i = 0; i < items_.size(); ++i) {
      const auto& item = items_[i];
      rows_.push_back({RowKind::Notification, i, formatNotificationRowLabel(item), formatNotificationRowSubtitle(item),
                       formatNotificationRowValue(item, nowSec)});
    }
  }

  rowItems_.resize(rows_.size());
  for (size_t i = 0; i < rows_.size(); ++i) {
    rowItems_[i] = {};
    rowItems_[i].label = rows_[i].label.c_str();
    rowItems_[i].subtitle = rows_[i].subtitle.empty() ? nullptr : rows_[i].subtitle.c_str();
    rowItems_[i].value = rows_[i].value.empty() ? nullptr : rows_[i].value.c_str();
    rowItems_[i].actionValue = static_cast<int16_t>(i);
  }
}

void ReadBookYNotificationsActivity::buildScreen(UiScreen& screen) {
  reloadNotifications();
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

  fui::ListProps props;
  props.items = rowItems_.data();
  props.count = static_cast<uint16_t>(rowItems_.size());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  syncListViewport(screen, props);
  screen.list(props);
}

void ReadBookYNotificationsActivity::render(RenderLock&& lock) {
  if (popup_.processRender(renderer, mappedInput)) return;
  UiListActivity::render(std::move(lock));
}

void ReadBookYNotificationsActivity::openNotification(const size_t notifIndex) {
  if (notifIndex >= items_.size()) return;
  const NotificationItem item = items_[notifIndex];

  // Meaningful open -> immediately mark read locally, update UI, and queue/flush server read state.
  if (!item.read) {
    READBOOKY_NOTIFS.markReadLocal(item.id);
    READBOOKY_NOTIFS.triggerBackgroundReadFlushIfOnline();
    reloadNotifications();
  }

  std::vector<ReadBookYBookMeta> lib;
  ReadBookYStorage::loadLibraryCache(lib);

  ReadBookYBookCache bookCache;
  const ReadBookYBookCache* cachePtr = nullptr;
  if (!item.journeyId.empty() && ReadBookYStorage::loadBookCache(item.journeyId, bookCache)) {
    cachePtr = &bookCache;
  }

  const NotificationNavIntent intent = resolveNotificationNavigation(
      item, lib, cachePtr, [](const std::string& p) { return Storage.exists(p.c_str()); });

  const char* optionLabels[4] = {};
  int actionCodes[4] = {};
  int optionCount = 0;

  if (intent.canViewDiscussion) {
    optionLabels[optionCount] = "View Discussion";
    actionCodes[optionCount] = 0;
    ++optionCount;
  }
  if (intent.canGoToPassage) {
    optionLabels[optionCount] = "Go to Passage";
    actionCodes[optionCount] = 1;
    ++optionCount;
  } else if (intent.canOpenBook) {
    optionLabels[optionCount] = "Open Book";
    actionCodes[optionCount] = 2;
    ++optionCount;
  }
  optionLabels[optionCount] = "Close";
  actionCodes[optionCount] = 3;
  ++optionCount;

  const std::string title = item.journeyTitle.empty() ? "Notification" : sanitizeDiagAscii(item.journeyTitle, 40);
  const std::string body = formatNotificationDetailBody(item);
  std::vector<int> codes(actionCodes, actionCodes + optionCount);

  popup_.showMessage(title.c_str(), body.c_str(), optionLabels, optionCount, 0,
                     [this, codes, intent](const int choice) {
                       if (choice < 0 || choice >= static_cast<int>(codes.size())) {
                         requestUpdate();
                         return;
                       }
                       const int action = codes[static_cast<size_t>(choice)];
                       if (action == 0 && intent.canViewDiscussion) {
                         startActivityForResult(std::make_unique<ReadBookYDiscussionActivity>(
                                                    renderer, mappedInput, intent.sidecar, intent.highlightId,
                                                    intent.anchorId),
                                                [this](const ActivityResult&) { requestUpdate(); });
                         return;
                       }
                       if (action == 1 && intent.canGoToPassage) {
                         EpubReaderActivity::setPendingReadBookYJump(intent.localBookPath, intent.spineIndex,
                                                                     intent.hasSourceOffset, intent.sourceOffset);
                         activityManager.goToReader(intent.localBookPath);
                         return;
                       }
                       if (action == 2 && intent.canOpenBook) {
                         activityManager.goToReader(intent.localBookPath);
                         return;
                       }
                       requestUpdate();
                     });
  requestUpdate();
}

void ReadBookYNotificationsActivity::activateIndex(const int index) {
  if (popup_.isActive() || index < 0 || index >= static_cast<int>(rows_.size())) return;
  app.clearTapFlash();

  const RowEntry entry = rows_[static_cast<size_t>(index)];
  if (entry.kind == RowKind::MarkAllRead) {
    READBOOKY_NOTIFS.markAllReadLocal();
    READBOOKY_NOTIFS.triggerBackgroundReadFlushIfOnline();
    reloadNotifications();
    requestUpdate();
    return;
  }
  if (entry.kind == RowKind::Notification) {
    openNotification(entry.notifIndex);
  }
}

}  // namespace readbooky

#endif  // ENABLE_READBOOKY
