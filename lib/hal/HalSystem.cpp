#include "HalSystem.h"

#include <BoardConfig.h>

#include <string>

#if FREEINK_DEVICE_EEGO_A4
#include <esp_mac.h>
#endif

#include "Arduino.h"
#include "HalStorage.h"
#include "Logging.h"
#include "esp_debug_helpers.h"
#include "esp_memory_utils.h"
#include "esp_private/esp_cpu_internal.h"
#include "esp_private/esp_system_attr.h"
#include "esp_private/panic_internal.h"
#if !__riscv
#include <xtensa_context.h>  // XtExcFrame for the stack capture below
#endif

#define MAX_PANIC_STACK_DEPTH 32
#define PANIC_CAPTURE_MAGIC 0x50414E49u
#define CRASH_BREADCRUMB_MAGIC 0x52425943u

RTC_NOINIT_ATTR char panicMessage[256];
RTC_NOINIT_ATTR HalSystem::StackFrame panicStack[MAX_PANIC_STACK_DEPTH];
RTC_NOINIT_ATTR int32_t panicCore;
RTC_NOINIT_ATTR uint32_t panicPc;
RTC_NOINIT_ATTR uint32_t panicA0;
RTC_NOINIT_ATTR HalSystem::CrashBreadcrumb crashBreadcrumb;
// RTC_NOINIT is uninitialized on cold boot, so only this exact marker proves a
// panic diagnostic was captured before the reset.
RTC_NOINIT_ATTR volatile uint32_t panicCaptureMarker;

extern "C" {

void __real_panic_abort(const char* message);
void __real_panic_print_backtrace(const void* frame, int core);

static DRAM_ATTR const char PANIC_REASON_UNKNOWN[] = "(unknown panic reason)";
void IRAM_ATTR __wrap_panic_abort(const char* message) {
  if (!message) message = PANIC_REASON_UNKNOWN;
  // IRAM-safe bounded copy (strncpy is not IRAM-safe in panic context)
  int i = 0;
  for (; i < (int)sizeof(panicMessage) - 1 && message[i]; i++) {
    panicMessage[i] = message[i];
  }
  panicMessage[i] = '\0';
  panicCaptureMarker = PANIC_CAPTURE_MAGIC;

  __real_panic_abort(message);
}

void IRAM_ATTR __wrap_panic_print_backtrace(const void* frame, int core) {
  if (!frame) {
    __real_panic_print_backtrace(frame, core);
    return;
  }

  for (size_t i = 0; i < MAX_PANIC_STACK_DEPTH; i++) {
    panicStack[i].sp = 0;
  }
  panicCore = core;

  // Stack window dump, mirroring components/esp_system/port/arch/*/panic_arch.c.
  // Hardware exceptions never reach __wrap_panic_abort, so on both
  // architectures this dump is the only diagnostic a crash leaves on-device.
#if __riscv
  const uint32_t sp = (uint32_t)((RvExcFrame*)frame)->sp;
  panicPc = (uint32_t)((RvExcFrame*)frame)->mepc;
  panicA0 = (uint32_t)((RvExcFrame*)frame)->ra;
#else
  const uint32_t sp = (uint32_t)((XtExcFrame*)frame)->a1;
  panicPc = (uint32_t)((XtExcFrame*)frame)->pc;
  panicA0 = (uint32_t)((XtExcFrame*)frame)->a0;
#endif
  constexpr uint32_t captureBytes = 1024;
  if (!esp_stack_ptr_is_sane(sp) || sp > UINT32_MAX - captureBytes ||
      !esp_ptr_in_dram(reinterpret_cast<const void*>(sp + captureBytes - 1))) {
    __real_panic_print_backtrace(frame, core);
    return;
  }
  const int per_line = 8;
  int depth = 0;
  for (int x = 0; x < captureBytes; x += per_line * sizeof(uint32_t)) {
    uint32_t* spp = (uint32_t*)(sp + x);
    panicStack[depth].sp = sp + x;
    for (int y = 0; y < per_line; y++) {
      panicStack[depth].spp[y] = spp[y];
    }

    depth++;
    if (depth >= MAX_PANIC_STACK_DEPTH) {
      break;
    }
  }
  panicCaptureMarker = PANIC_CAPTURE_MAGIC;

  __real_panic_print_backtrace(frame, core);
}
}

namespace HalSystem {

bool getEegoUid(uint32_t& uid) {
#if FREEINK_DEVICE_EEGO_A4
  uint8_t mac[6] = {};
  if (esp_efuse_mac_get_default(mac) != ESP_OK) {
    LOG_ERR("SYS", "Failed to read EEGO factory UID");
    return false;
  }
  uid = static_cast<uint32_t>(mac[3]) << 16 | static_cast<uint32_t>(mac[4]) << 8 | mac[5];
  return true;
#else
  return false;
#endif
}

void begin() {
  // On a panic reboot, preserve diagnostics until checkPanic() has tried to write them to the SD card.
  // Ordinary boots clear any stale retained diagnostics.
  if (!isRebootFromPanic()) {
    clearPanic();
  } else {
    // Panic reboot: preserve logs and panic info, but clamp logHead in case the
    // panic occurred before begin() ever ran (e.g. in a static constructor).
    // If logHead was out of range, logMessages is also garbage — clear it so
    // getLastLogs() does not dump corrupt data into the crash report.
    if (sanitizeLogHead()) {
      clearLastLogs();
    }
  }
}

void checkPanic() {
  if (isRebootFromPanic()) {
    auto panicInfo = getPanicInfo(true);
    auto file = Storage.open("/crash_report.txt", O_WRITE | O_CREAT | O_TRUNC);
    if (file) {
      const size_t written = file.write(panicInfo.c_str(), panicInfo.size());
      file.close();
      if (written == panicInfo.size()) {
        // Keep the crash data for CrashActivity, but mark it consumed so a
        // later watchdog reset cannot be mistaken for this panic.
        panicCaptureMarker = 0;
        LOG_INF("SYS", "Dumped panic info to SD card");
      } else {
        LOG_ERR("SYS", "Failed to write complete crash report (%zu of %zu bytes)", written, panicInfo.size());
      }
    } else {
      LOG_ERR("SYS", "Failed to open crash_report.txt for writing");
    }
  }
}

void clearPanic() {
  panicCaptureMarker = 0;
  crashBreadcrumb.magic = 0;
  panicMessage[0] = '\0';
  panicCore = -1;
  panicPc = 0;
  panicA0 = 0;
  for (size_t i = 0; i < MAX_PANIC_STACK_DEPTH; i++) {
    panicStack[i].sp = 0;
  }
  clearLastLogs();
}

static void copyBoundedAscii(char* dst, const size_t dstSize, const char* src) {
  if (!dst || dstSize == 0) return;
  if (!src) {
    dst[0] = '\0';
    return;
  }
  size_t i = 0;
  for (; i + 1 < dstSize && src[i] != '\0'; ++i) {
    const unsigned char c = static_cast<unsigned char>(src[i]);
    dst[i] = (c >= 0x20 && c <= 0x7E) ? static_cast<char>(c) : '?';
  }
  dst[i] = '\0';
}

void updateCrashBreadcrumb(const char* firmwareVersion, const char* requestId, const char* errorCode,
                           const char* stage, const int32_t espErr, const int32_t tlsErr,
                           const uint32_t internalFreeBytes, const uint32_t largestInternalBlockBytes,
                           const uint32_t psramFreeBytes, const char* taskName) {
  crashBreadcrumb.magic = 0;  // Mark in-progress while updating fields
  crashBreadcrumb.internalFreeBytes = internalFreeBytes;
  crashBreadcrumb.largestInternalBlockBytes = largestInternalBlockBytes;
  crashBreadcrumb.psramFreeBytes = psramFreeBytes;
  crashBreadcrumb.lastEspErr = espErr;
  crashBreadcrumb.lastTlsErr = tlsErr;
  if (firmwareVersion) {
    copyBoundedAscii(crashBreadcrumb.firmwareVersion, sizeof(crashBreadcrumb.firmwareVersion), firmwareVersion);
  }
  if (requestId) {
    copyBoundedAscii(crashBreadcrumb.lastRequestId, sizeof(crashBreadcrumb.lastRequestId), requestId);
  }
  if (errorCode) {
    copyBoundedAscii(crashBreadcrumb.lastErrorCode, sizeof(crashBreadcrumb.lastErrorCode), errorCode);
  }
  if (stage) {
    copyBoundedAscii(crashBreadcrumb.lastStage, sizeof(crashBreadcrumb.lastStage), stage);
  }
  if (taskName) {
    copyBoundedAscii(crashBreadcrumb.lastTaskName, sizeof(crashBreadcrumb.lastTaskName), taskName);
  }
  crashBreadcrumb.magic = CRASH_BREADCRUMB_MAGIC;
}

bool getCrashBreadcrumb(CrashBreadcrumb& out) {
  if (crashBreadcrumb.magic != CRASH_BREADCRUMB_MAGIC) {
    out = {};
    return false;
  }
  out = crashBreadcrumb;
  out.firmwareVersion[sizeof(out.firmwareVersion) - 1] = '\0';
  out.lastRequestId[sizeof(out.lastRequestId) - 1] = '\0';
  out.lastErrorCode[sizeof(out.lastErrorCode) - 1] = '\0';
  out.lastStage[sizeof(out.lastStage) - 1] = '\0';
  out.lastTaskName[sizeof(out.lastTaskName) - 1] = '\0';
  return true;
}

int getPanicCore() { return (panicCore == 0 || panicCore == 1) ? static_cast<int>(panicCore) : -1; }

uint32_t getPanicPc() { return panicPc; }

static bool isLikelyEsp32CodeAddr(const uint32_t addr) {
  // ESP32-S3 IRAM (0x40370000..0x403E0000) and XIP Flash .text (0x42000000..0x43000000).
  return (addr >= 0x40370000u && addr < 0x403E0000u) || (addr >= 0x42000000u && addr < 0x43000000u);
}

static uint32_t normalizeXtensaCallPc(const uint32_t raw) {
  // Xtensa windowed CALL4/8/12 return addresses encode the window increment in top 2 bits (0x40/0x80/0xC0).
  const uint32_t masked = (raw & 0x3FFFFFFFu) | 0x40000000u;
  return isLikelyEsp32CodeAddr(masked) ? masked : 0u;
}

size_t extractPanicCodePcs(uint32_t* outPcs, const size_t maxCount) {
  if (!outPcs || maxCount == 0) return 0;
  size_t count = 0;
  auto pushUnique = [&](const uint32_t addr) {
    if (addr == 0 || count >= maxCount) return;
    for (size_t i = 0; i < count; ++i) {
      if (outPcs[i] == addr) return;
    }
    outPcs[count++] = addr;
  };

  if (isLikelyEsp32CodeAddr(panicPc)) pushUnique(panicPc);
  pushUnique(normalizeXtensaCallPc(panicA0));
  for (size_t i = 0; i < MAX_PANIC_STACK_DEPTH && count < maxCount; ++i) {
    if (panicStack[i].sp == 0) break;
    for (size_t j = 0; j < 8 && count < maxCount; ++j) {
      const uint32_t norm = normalizeXtensaCallPc(panicStack[i].spp[j]);
      if (norm != 0) pushUnique(norm);
    }
  }
  return count;
}

static const char* resetReasonName(esp_reset_reason_t reason) {
  switch (reason) {
    case ESP_RST_PANIC:
      return "PANIC (exception/abort)";
    case ESP_RST_CPU_LOCKUP:
      return "CPU_LOCKUP";
    case ESP_RST_INT_WDT:
      return "INT_WDT";
    case ESP_RST_TASK_WDT:
      return "TASK_WDT";
    case ESP_RST_WDT:
      return "WDT (other)";
    case ESP_RST_BROWNOUT:
      return "BROWNOUT";
    case ESP_RST_POWERON:
      return "POWERON";
    case ESP_RST_SW:
      return "SW";
    case ESP_RST_DEEPSLEEP:
      return "DEEPSLEEP";
    default:
      return "OTHER";
  }
}

std::string getResetReasonName() { return resetReasonName(esp_reset_reason()); }

std::string getPanicInfo(bool full) {
  if (!full) {
    return panicMessage;
  } else {
    std::string info;

    info += "CrossPoint version: " CROSSPOINT_VERSION;
#ifdef READBOOKY_FIRMWARE_VERSION
    info += "\nReadBooky version: " READBOOKY_FIRMWARE_VERSION;
#endif
    // A lockup or hardware watchdog resets without running any panic hook, so
    // the reason and stack come back empty; the reset cause is then the only
    // way to tell those apart from a true panic.
    info += "\n\nReset reason: " + std::string(resetReasonName(esp_reset_reason()));
    if (panicCore == 0 || panicCore == 1) {
      info += "\nCore: " + std::to_string(panicCore);
    }
    if (panicPc != 0) {
      char buf[32];
      snprintf(buf, sizeof(buf), "\nPC: 0x%08X  A0: 0x%08X", static_cast<unsigned>(panicPc),
               static_cast<unsigned>(panicA0));
      info += buf;
    }
    info += "\n\nPanic reason: " + std::string(panicMessage);

    CrashBreadcrumb bc;
    if (getCrashBreadcrumb(bc)) {
      char bcBuf[256];
      snprintf(bcBuf, sizeof(bcBuf),
               "\n\nLast ReadBooky Context:\nFW: %s\nTask: %s\nReq: %s\nError: %s\nStage: %s\n"
               "ESP: 0x%04X  TLS: 0x%04X\nInternal free: %u B  Largest block: %u B  PSRAM free: %u B",
               bc.firmwareVersion, bc.lastTaskName, bc.lastRequestId, bc.lastErrorCode, bc.lastStage,
               static_cast<unsigned>(bc.lastEspErr), static_cast<unsigned>(bc.lastTlsErr),
               static_cast<unsigned>(bc.internalFreeBytes), static_cast<unsigned>(bc.largestInternalBlockBytes),
               static_cast<unsigned>(bc.psramFreeBytes));
      info += bcBuf;
    }

    uint32_t btPcs[6] = {};
    const size_t btCount = extractPanicCodePcs(btPcs, 6);
    if (btCount > 0) {
      info += "\n\nBacktrace PCs:";
      for (size_t i = 0; i < btCount; ++i) {
        char buf[16];
        snprintf(buf, sizeof(buf), " 0x%08X", static_cast<unsigned>(btPcs[i]));
        info += buf;
      }
    }

    info += "\n\nLast logs:\n" + getLastLogs();
    info += "\n\nStack memory:\n";

    auto toHex = [](uint32_t value) {
      char buffer[9];
      snprintf(buffer, sizeof(buffer), "%08X", value);
      return std::string(buffer);
    };
    for (size_t i = 0; i < MAX_PANIC_STACK_DEPTH; i++) {
      if (panicStack[i].sp == 0) {
        break;
      }
      info += "0x" + toHex(panicStack[i].sp) + ": ";
      for (size_t j = 0; j < 8; j++) {
        info += "0x" + toHex(panicStack[i].spp[j]) + " ";
      }
      info += "\n";
    }

    return info;
  }
}

bool isRebootFromPanic() {
  const auto resetReason = esp_reset_reason();
  if (resetReason == ESP_RST_PANIC || resetReason == ESP_RST_CPU_LOCKUP) {
    return true;
  }

  const bool watchdogReset =
      resetReason == ESP_RST_INT_WDT || resetReason == ESP_RST_TASK_WDT || resetReason == ESP_RST_WDT;
  return watchdogReset && panicCaptureMarker == PANIC_CAPTURE_MAGIC;
}

}  // namespace HalSystem
