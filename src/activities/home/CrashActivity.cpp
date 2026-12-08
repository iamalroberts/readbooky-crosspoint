#include "CrashActivity.h"

#include <GfxRenderer.h>
#include <HalSystem.h>
#include <I18n.h>

#include <cstdio>

#include "components/UITheme.h"
#include "fontIds.h"
#ifdef ENABLE_READBOOKY
#include "readbooky/ReadBookYConfig.h"
#include "readbooky/ReadBookYErrors.h"
#endif

void CrashActivity::onEnter() {
  Activity::onEnter();

  std::string rawPanic = HalSystem::getPanicInfo(false);
  if (rawPanic.empty()) {
    rawPanic = tr(STR_CRASH_NO_REASON);
  }
#ifdef ENABLE_READBOOKY
  readbooky::CrashSummaryInput input;
  input.firmwareVersion = READBOOKY_FIRMWARE_VERSION;
  input.resetReason = HalSystem::getResetReasonName();
  input.panicMessage = rawPanic;
  input.core = HalSystem::getPanicCore();
  input.pc = HalSystem::getPanicPc();
  input.backtraceCount = HalSystem::extractPanicCodePcs(input.backtracePcs, 6);
  HalSystem::CrashBreadcrumb bc;
  if (HalSystem::getCrashBreadcrumb(bc)) {
    input.taskName = bc.lastTaskName;
    input.internalFreeBytes = bc.internalFreeBytes;
    input.largestInternalBlockBytes = bc.largestInternalBlockBytes;
    input.psramFreeBytes = bc.psramFreeBytes;
    input.lastRequestId = bc.lastRequestId;
    input.lastErrorCode = bc.lastErrorCode;
    input.lastStage = bc.lastStage;
    input.lastEspErr = bc.lastEspErr;
    input.lastTlsErr = bc.lastTlsErr;
  }
  panicMessage = readbooky::formatCrashSummaryForScreen(input);
#else
  panicMessage = rawPanic;
#endif

  requestUpdateAndWait();
}

void CrashActivity::loop() {
  int x = 0;
  int y = 0;
  if (mappedInput.wasPressed(MappedInputManager::Button::Back) || mappedInput.wasScreenTapped(x, y)) {
    finish();
  }
}

void CrashActivity::render(RenderLock&&) {
  renderer.clearScreen();

  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto pageWidth = renderer.getScreenWidth();
  const auto contentWidth = pageWidth - 2 * metrics.contentSidePadding;
  const auto x = metrics.contentSidePadding;
  const auto lineHeight = renderer.getLineHeight(UI_10_FONT_ID);

  // Crash report is a dead end, not a pushed screen: no back button.
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, tr(STR_CRASH_TITLE), nullptr,
                 false);

  const auto smallLineHeight = renderer.getLineHeight(SMALL_FONT_ID);
  int y = metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing;

  auto descLines = renderer.wrappedText(SMALL_FONT_ID, tr(STR_CRASH_DESCRIPTION), contentWidth, 4);
  for (const auto& line : descLines) {
    renderer.drawText(SMALL_FONT_ID, x, y, line.c_str());
    y += smallLineHeight;
  }

  y += metrics.verticalSpacing;
  renderer.drawText(UI_10_FONT_ID, x, y, tr(STR_CRASH_REASON));
  y += lineHeight + metrics.verticalSpacing;

  const int maxY = renderer.getScreenHeight() - metrics.buttonHintsHeight - smallLineHeight;
  size_t pos = 0;
  while (pos < panicMessage.size() && y <= maxY) {
    const size_t nl = panicMessage.find('\n', pos);
    const std::string para =
        (nl == std::string::npos) ? panicMessage.substr(pos) : panicMessage.substr(pos, nl - pos);
    pos = (nl == std::string::npos) ? panicMessage.size() : (nl + 1);
    if (para.empty()) {
      y += smallLineHeight / 2;
      continue;
    }
    auto wrapped = renderer.wrappedText(SMALL_FONT_ID, para.c_str(), contentWidth, 4);
    for (const auto& line : wrapped) {
      if (y > maxY) break;
      renderer.drawText(SMALL_FONT_ID, x, y, line.c_str());
      y += smallLineHeight;
    }
  }

  const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);

  renderer.displayBuffer();
}
