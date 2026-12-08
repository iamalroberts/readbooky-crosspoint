#include "ReadBookYRecentErrorsActivity.h"

#ifdef ENABLE_READBOOKY

#include <GfxRenderer.h>
#include <Memory.h>

#include <cstdio>
#include <ctime>

#include "MappedInputManager.h"
#include "activities/reader/DictionaryDefinitionActivity.h"
#include "components/UITheme.h"
#include "readbooky/ReadBookYDiagnostics.h"
#include "readbooky/ReadBookYErrors.h"

namespace fui = freeink::ui;

namespace readbooky {

namespace {

std::string formatLocalShortTime(const int64_t epochSec, const uint64_t uptimeMs) {
  if (epochSec > 0) {
    const time_t t = static_cast<time_t>(epochSec);
    struct tm tmBuf {};
    if (localtime_r(&t, &tmBuf)) {
      char buf[32];
      snprintf(buf, sizeof(buf), "%02d-%02d %02d:%02d:%02d", tmBuf.tm_mon + 1, tmBuf.tm_mday, tmBuf.tm_hour,
               tmBuf.tm_min, tmBuf.tm_sec);
      return buf;
    }
  }
  return "up " + DiagnosticLogEngine::formatUptime(uptimeMs);
}

std::string formatErrorDetailDocument(const DiagnosticLogRecord& rec) {
  const ErrorCode ec = parseErrorCodeString(rec.errorCode);
  const ErrorDescriptor& desc = errorDescriptor(ec);

  std::string doc;
  doc += "ERROR DETAILS\n";
  doc += "Code: " + (rec.errorCode.empty() ? std::string("UNKNOWN") : rec.errorCode) + "\n";
  if (ec != ErrorCode::None) {
    doc += "Summary: " + std::string(desc.shortSummary) + "\n";
    doc += "Info: " + std::string(desc.defaultExplanation) + "\n";
  }
  if (!rec.requestId.empty()) {
    doc += "Request ID: " + rec.requestId + "\n";
  }
  doc += "\nEVENT CONTEXT\n";
  doc += "Category: " + rec.category + "\n";
  doc += "Event: " + rec.event + "\n";
  if (!rec.endpoint.empty()) doc += "Endpoint: " + rec.endpoint + "\n";
  if (!rec.stage.empty()) doc += "Stage: " + rec.stage + "\n";
  if (rec.httpStatus > 0) doc += "HTTP Status: " + std::to_string(rec.httpStatus) + "\n";
  if (rec.elapsedMs > 0) doc += "Elapsed: " + formatElapsedShort(rec.elapsedMs) + "\n";
  if (!rec.result.empty()) doc += "Detail: " + sanitizeDiagAscii(rec.result, 96) + "\n";

  doc += "\nTIMING\n";
  if (rec.timestampSec > 0) {
    doc += "UTC: " + DiagnosticLogEngine::formatUtcTimestamp(rec.timestampSec) + "\n";
  } else {
    doc += "Clock: UNTRUSTED\n";
  }
  doc += "Uptime: " + DiagnosticLogEngine::formatUptime(rec.uptimeMs) + "\n";

  if (rec.espErr != 0 || rec.sockErrno != 0 || rec.tlsErr != 0 || rec.mbedtlsErr != 0) {
    doc += "\nLOW-LEVEL CODES\n";
    doc += "esp=" + formatHexCode(rec.espErr) + "  errno=" + std::to_string(rec.sockErrno) +
           "  tls=" + formatHexCode(rec.tlsErr) + "\n";
    if (rec.mbedtlsErr != 0) {
      doc += "mbedtls=" + formatHexCode(rec.mbedtlsErr, true) + "\n";
    }
  }

  doc += "\nPhotograph this screen and share the Error Code and Request ID with ReadBooky support.\n";
  return doc;
}

}  // namespace

ReadBookYRecentErrorsActivity::ReadBookYRecentErrorsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : UiListActivity("ReadBookYRecentErrors", renderer, mappedInput) {}

void ReadBookYRecentErrorsActivity::onEnter() {
  UiListActivity::onEnter();
  reloadErrors();
}

int ReadBookYRecentErrorsActivity::listCount() const { return static_cast<int>(records_.size()); }

const char* ReadBookYRecentErrorsActivity::headerTitle() const { return "Recent Errors"; }

void ReadBookYRecentErrorsActivity::reloadErrors() {
  records_.clear();
  READBOOKY_LOG.readRecentErrors(records_, DIAG_RECENT_ERRORS_LIMIT);
}

void ReadBookYRecentErrorsActivity::provideRowTrampoline(void* ctx, const uint16_t index, fui::ListItem& item) {
  static_cast<ReadBookYRecentErrorsActivity*>(ctx)->provideRow(index, item);
}

void ReadBookYRecentErrorsActivity::provideRow(const uint16_t index, fui::ListItem& item) {
  if (index >= records_.size()) return;
  const DiagnosticLogRecord& rec = records_[index];
  const ErrorCode ec = parseErrorCodeString(rec.errorCode);
  const ErrorDescriptor& desc = errorDescriptor(ec);

  scratchLabel_ = rec.errorCode.empty() ? rec.event : (rec.errorCode + " - " + desc.shortSummary);
  scratchSubtitle_ = formatLocalShortTime(rec.timestampSec, rec.uptimeMs);
  if (!rec.endpoint.empty()) {
    scratchSubtitle_ += " | " + rec.endpoint;
  } else if (!rec.stage.empty()) {
    scratchSubtitle_ += " | " + rec.stage;
  }
  scratchValue_ = rec.requestId;

  item = {};
  item.label = scratchLabel_.c_str();
  item.subtitle = scratchSubtitle_.c_str();
  item.value = scratchValue_.empty() ? nullptr : scratchValue_.c_str();
  item.actionValue = static_cast<int16_t>(index);
}

void ReadBookYRecentErrorsActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  screen.setContentMarginFromScreen(fui::Insets{
      static_cast<int16_t>(safe.y + metrics.topPadding + metrics.headerHeight),
      static_cast<int16_t>(renderer.getScreenWidth() - (safe.x + safe.width)),
      static_cast<int16_t>(renderer.getScreenHeight() - (safe.y + safe.height)), static_cast<int16_t>(safe.x)});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

  if (records_.empty()) {
    screen.centeredText("No recent errors recorded.", screen.theme().bodyText);
    return;
  }

  listProps_ = {};
  listProps_.rowProvider = &ReadBookYRecentErrorsActivity::provideRowTrampoline;
  listProps_.rowProviderCtx = this;
  listProps_.count = static_cast<uint16_t>(records_.size());
  listProps_.action = ACTION_ROW;
  listProps_.inputMask = fui::InputTouch;
  listProps_.valueInset = 8;
  listProps_.balanceWrappedLabelWithValue = false;
  listProps_.labelText = screen.theme().smallText;
  listProps_.labelText.maxLines = 2;
  listProps_.subtitleText = screen.theme().smallText;
  listProps_.subtitleText.maxLines = 1;
  listProps_.rowPaddingY = 6;
  listProps_.separatorPaint = fui::Paint::dither(fui::Color::LightGray);

  syncListViewport(screen, listProps_);
  screen.list(listProps_);
}

void ReadBookYRecentErrorsActivity::openErrorDetail(const size_t index) {
  if (index >= records_.size()) return;
  const DiagnosticLogRecord& rec = records_[index];
  const std::string title = rec.errorCode.empty() ? "Error Detail" : rec.errorCode;
  auto viewer = makeUniqueNoThrow<DictionaryDefinitionActivity>(renderer, mappedInput, title,
                                                                formatErrorDetailDocument(rec));
  if (viewer) {
    startActivityForResult(std::move(viewer), [this](const ActivityResult&) { requestUpdate(); });
  }
}

void ReadBookYRecentErrorsActivity::activateIndex(const int index) {
  if (index < 0 || static_cast<size_t>(index) >= records_.size()) return;
  app.clearTapFlash();
  openErrorDetail(static_cast<size_t>(index));
}

}  // namespace readbooky

#endif  // ENABLE_READBOOKY
