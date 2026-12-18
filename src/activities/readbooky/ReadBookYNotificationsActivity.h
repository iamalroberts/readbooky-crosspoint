#pragma once

#include <string>
#include <vector>

#include "activities/UiListActivity.h"
#include "components/OptionPopup.h"
#include "readbooky/ReadBookYNotifications.h"

namespace readbooky {

// Offline-capable ReadBookY Activity / Notifications screen.
// Displays explicit, backend-verified spoiler-safe notifications newest-first,
// supports individual read-state sync and optional Mark All as Read, and reuses
// existing ReadBookYDiscussionActivity and EpubReaderActivity navigation.
class ReadBookYNotificationsActivity final : public UiListActivity {
 public:
  ReadBookYNotificationsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;
  void render(RenderLock&& lock) override;

 protected:
  int listCount() const override;
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  bool handleCustomInput() override;
  const char* headerTitle() const override;

 private:
  enum class RowKind : uint8_t { MarkAllRead, Notification, Empty };
  struct RowEntry {
    RowKind kind = RowKind::Empty;
    size_t notifIndex = 0;
    std::string label;
    std::string subtitle;
    std::string value;
  };

  void reloadNotifications();
  void openNotification(size_t notifIndex);

  std::vector<NotificationItem> items_;
  std::vector<RowEntry> rows_;
  std::vector<freeink::ui::ListItem> rowItems_;
  OptionPopup popup_;
};

}  // namespace readbooky
