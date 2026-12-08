#pragma once

#include <cstdint>
#include <string>

namespace HalSystem {
struct StackFrame {
  uint32_t sp;
  uint32_t spp[8];
};

// Lock-free RTC-retained diagnostic breadcrumb written in normal task context
// before/after network operations so panics/aborts preserve exact pre-crash state.
struct CrashBreadcrumb {
  uint32_t magic;
  uint32_t internalFreeBytes;
  uint32_t largestInternalBlockBytes;
  uint32_t psramFreeBytes;
  int32_t lastEspErr;
  int32_t lastTlsErr;
  char firmwareVersion[24];
  char lastRequestId[16];
  char lastErrorCode[24];
  char lastStage[24];
  char lastTaskName[20];
};

void begin();

// Stock EEGO UID from the factory MAC; leaves uid unchanged if unavailable.
bool getEegoUid(uint32_t& uid);

// Dump panic info to SD card if necessary
void checkPanic();
void clearPanic();

// Record pre-crash diagnostic context in RTC_NOINIT RAM (lock-free, no heap allocs).
void updateCrashBreadcrumb(const char* firmwareVersion, const char* requestId, const char* errorCode,
                           const char* stage, int32_t espErr, int32_t tlsErr, uint32_t internalFreeBytes,
                           uint32_t largestInternalBlockBytes, uint32_t psramFreeBytes, const char* taskName);
bool getCrashBreadcrumb(CrashBreadcrumb& out);
int getPanicCore();
uint32_t getPanicPc();
std::string getResetReasonName();
size_t extractPanicCodePcs(uint32_t* outPcs, size_t maxCount);

std::string getPanicInfo(bool full = false);
bool isRebootFromPanic();
}  // namespace HalSystem
