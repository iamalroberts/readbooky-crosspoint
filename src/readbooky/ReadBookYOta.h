#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

namespace readbooky {

struct OtaReleaseManifest {
  std::string releaseId;
  std::string version;
  int versionCode = 0;
  std::string crosspointBaseVersion;
  std::string channel;  // "stable" or "beta"
  std::string device;   // "x4pro"
  std::string board;    // "x4pro"
  std::string chip;     // "esp32s3"
  uint16_t chipId = 0;
  uint64_t size = 0;
  std::string sha256;
  std::string signature;
  std::string signatureAlg;
  std::string keyId;
  int signedPayloadVersion = 1;
  std::string releaseNotes;
  std::string downloadUrl;
  int64_t downloadUrlExpiresAtMs = 0;
  bool required = false;
  std::string minVersion;
  int64_t publishedAtMs = 0;

  bool isValid() const {
    return !releaseId.empty() && !version.empty() && versionCode > 0 && size > 0 && sha256.size() == 64 &&
           !signature.empty() && !keyId.empty() && !downloadUrl.empty();
  }
};

struct OtaPersistedState {
  int64_t lastCheckEpochSec = 0;
  std::string lastCheckedChannel;
  bool hasAvailableRelease = false;
  OtaReleaseManifest available;
  std::string dismissedReleaseId;
  std::string failedReleaseId;
  std::string rolledBackNotice;
};

enum class OtaCheckStatus : uint8_t {
  UpToDate = 0,
  UpdateAvailable,
  AuthRequiredForBeta,
  BetaAccessDenied,
  NetworkError,
  InvalidManifest,
  SkippedThrottled,
};

enum class OtaInstallStage : uint8_t {
  Preparing = 0,
  Downloading,
  Verifying,
  Flashing,
  Done,
  Failed,
};

using OtaProgressCallback =
    std::function<void(OtaInstallStage stage, uint64_t doneBytes, uint64_t totalBytes, const char* detail)>;

// ReadBooky-owned OTA firmware manager for XTEINK X4 Pro.
//
// Security & reliability guarantees:
//  - Fetches metadata strictly from `https://readbooky.social/device/v1/firmware/latest?device=x4pro&channel=<channel>`
//    over verified HTTPS (`ReadBookYClient` + platform CA bundle; NEVER `setInsecure()`).
//  - `stable` checks work without ReadBooky/Firebase authentication; `beta` requires authenticated/authorized access.
//  - Stages binary to SD (`/.readbooky/ota/firmware.bin`) via resumable verified-HTTPS download and validates
//    exact size, partition fit, streaming SHA-256, ECDSA P-256 signature against pinned public key,
//    ESP image integrity, chip_id, `CROSSPOINT-BOARD-V1:x4pro;`, and `READBOOKY-FIRMWARE-V1:x4pro;`
//    BEFORE erasing a single flash sector.
//  - Tears down Wi-Fi before flashing, writes inactive OTA slot via `esp_ota_*`, and relies on deferred
//    ESP-IDF bootloader rollback (`verifyRollbackLater() = true`) with explicit healthy-boot confirmation.
//  - Never installs silently; passive checks run at most once per 24h ONLY while Wi-Fi is already connected.
class ReadBookYOta {
 public:
  static ReadBookYOta& getInstance();

  // Initializes OTA rollback/health state from NVS + `esp_ota_ops` + `/.readbooky/ota/state.json`.
  void begin();

  // Called after first live UI frame renders during boot.
  void markUiFrameRendered();

  // Called from main `loop()`. Confirms `ESP_OTA_IMG_PENDING_VERIFY` via
  // `esp_ota_mark_app_valid_cancel_rollback()` once all healthy-boot invariants hold.
  void tickHealthConfirmation();

  // Current channel name ("stable" or "beta") derived from `SETTINGS.readbookyOtaChannel`.
  static const char* activeChannelName();

  // Builds the canonical `readbooky-fw-v1` signing payload shared with backend/CLI.
  static std::string buildCanonicalPayload(const std::string& device, const std::string& board,
                                           const std::string& chip, const std::string& version, int versionCode,
                                           uint64_t size, const std::string& sha256LowerHex);

  // Compares a manifest version/versionCode against the running ReadBooky firmware version.
  static bool isReleaseNewer(const OtaReleaseManifest& manifest);

  // Verifies ASN.1 DER Base64 ECDSA P-256 (SHA-256) signature against pinned ReadBooky key table
  // (or an explicit DER SPKI public key buffer when provided).
  static bool verifySignature(const std::string& canonicalPayload, const std::string& signatureBase64,
                              const std::string& keyId, std::string& errorOut,
                              const uint8_t* overrideSpkiDer = nullptr, size_t overrideSpkiDerLen = 0);

  // Checks the ReadBooky firmware endpoint for the active channel (`stable` or `beta`).
  // Never downloads or installs firmware.
  OtaCheckStatus checkForUpdate(bool manual, OtaReleaseManifest& outManifest, std::string& errorOut);

  // Runs a bounded passive check at most once per 24h ONLY while Wi-Fi is already connected.
  // Never enables Wi-Fi and never installs firmware.
  void maybePassiveCheckWhileOnline();

  // Downloads, verifies (size + partition fit + SHA-256 + ECDSA P-256 + ESP image + dual tags),
  // shuts down Wi-Fi, and flashes the inactive OTA slot. Caller restarts on `true`.
  bool installRelease(const OtaReleaseManifest& manifest, const OtaProgressCallback& onProgress,
                      std::string& errorOut);

  // Cached state accessors for UI banners and Software settings screen
  bool loadState(OtaPersistedState& outState) const;
  bool hasPendingPrompt(OtaReleaseManifest& outManifest) const;
  void dismissReleasePrompt(const std::string& releaseId);
  void clearCachedUpdate();

  // Rollback notice surfaced once after an automatic bootloader rollback
  std::string consumeRollbackNotice();
  std::string peekRollbackNotice() const;

  // Running OTA slot & verification state info for Software screen
  std::string runningSlotLabel() const;
  std::string otaHealthSummary() const;
  bool isPendingVerify() const { return pendingVerify_; }

 private:
  ReadBookYOta() = default;

  bool saveStateLocked(const OtaPersistedState& state) const;
  bool loadStateLocked(OtaPersistedState& outState) const;
  void recordPendingOtaNvs(const OtaReleaseManifest& manifest) const;
  void clearPendingOtaNvs() const;
  bool readPendingOtaNvs(std::string& pendingVerOut, std::string& pendingRelOut) const;
  static bool verifyStagedBinary(const OtaReleaseManifest& manifest, size_t partitionSize, std::string& errorOut);

  mutable std::mutex mutex_;
  bool initialized_ = false;
  bool pendingVerify_ = false;
  bool uiFrameRendered_ = false;
  bool confirmedThisBoot_ = false;
  unsigned long bootMarkMs_ = 0;
  bool passiveCheckInFlight_ = false;
};

#define READBOOKY_OTA readbooky::ReadBookYOta::getInstance()

}  // namespace readbooky
