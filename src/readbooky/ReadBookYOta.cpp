#include "ReadBookYOta.h"

#ifdef ENABLE_READBOOKY

#include <Arduino.h>
#include <ArduinoJson.h>
#include <HalMemory.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <Logging.h>
#include <TrustedTime.h>
#include <WiFi.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <mbedtls/base64.h>
#include <mbedtls/md.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>
#include <nvs.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

#include "CrossPointSettings.h"
#include "ReadBookYAuth.h"
#include "ReadBookYClient.h"
#include "ReadBookYConfig.h"
#include "ReadBookYDiagnostics.h"
#include "ReadBookYFirmwareTag.h"
#include "ReadBookYJsonAlloc.h"
#include "ReadBookYLog.h"
#include "ReadBookYOtaKeys.h"
#include "ReadBookYStorage.h"
#include "network/FirmwareFlasher.h"

namespace readbooky {

namespace {

constexpr size_t MIN_OTA_IMAGE_BYTES = 64U * 1024U;
constexpr size_t FLASH_CHUNK_BYTES = 4096U;

std::string toLowerCopy(const std::string& in) {
  std::string out = in;
  for (char& c : out) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return out;
}

bool isHex64(const std::string& s) {
  if (s.size() != 64) return false;
  for (char c : s) {
    if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
  }
  return true;
}

bool parseSemverCore(const std::string& ver, int& maj, int& min, int& patch, bool& isPrerelease) {
  maj = 0;
  min = 0;
  patch = 0;
  isPrerelease = false;
  if (ver.empty()) return false;
  size_t start = (ver[0] == 'v' || ver[0] == 'V') ? 1 : 0;
  int parsed = sscanf(ver.c_str() + start, "%d.%d.%d", &maj, &min, &patch);
  if (parsed < 2) return false;
  isPrerelease = (ver.find('-') != std::string::npos);
  return true;
}

void writeManifestToJson(JsonObject obj, const OtaReleaseManifest& m) {
  obj["releaseId"] = m.releaseId;
  obj["version"] = m.version;
  obj["versionCode"] = m.versionCode;
  obj["crosspointBaseVersion"] = m.crosspointBaseVersion;
  obj["channel"] = m.channel;
  obj["device"] = m.device;
  obj["board"] = m.board;
  obj["chip"] = m.chip;
  obj["chipId"] = m.chipId;
  obj["size"] = m.size;
  obj["sha256"] = m.sha256;
  obj["signature"] = m.signature;
  obj["signatureAlg"] = m.signatureAlg;
  obj["keyId"] = m.keyId;
  obj["signedPayloadVersion"] = m.signedPayloadVersion;
  obj["releaseNotes"] = m.releaseNotes;
  obj["downloadUrl"] = m.downloadUrl;
  obj["downloadUrlExpiresAtMs"] = m.downloadUrlExpiresAtMs;
  obj["required"] = m.required;
  obj["minVersion"] = m.minVersion;
  obj["publishedAtMs"] = m.publishedAtMs;
}

bool readManifestFromJson(JsonObjectConst obj, OtaReleaseManifest& m) {
  m = {};
  if (obj.isNull()) return false;
  m.releaseId = obj["releaseId"] | "";
  m.version = obj["version"] | "";
  m.versionCode = obj["versionCode"] | 0;
  m.crosspointBaseVersion = obj["crosspointBaseVersion"] | "";
  m.channel = toLowerCopy(obj["channel"] | "");

  JsonObjectConst hw = obj["targetHardware"].as<JsonObjectConst>();
  if (!hw.isNull()) {
    m.device = toLowerCopy(hw["device"] | "");
    m.board = toLowerCopy(hw["board"] | "");
    m.chip = toLowerCopy(hw["chip"] | "");
    m.chipId = static_cast<uint16_t>(hw["chipId"] | 0);
  } else {
    m.device = toLowerCopy(obj["device"] | "");
    m.board = toLowerCopy(obj["board"] | "");
    m.chip = toLowerCopy(obj["chip"] | "");
    m.chipId = static_cast<uint16_t>(obj["chipId"] | 0);
  }

  m.size = obj["size"] | 0ULL;
  m.sha256 = toLowerCopy(obj["sha256"] | "");
  m.signature = obj["signature"] | "";
  m.signatureAlg = toLowerCopy(obj["signatureAlg"] | "");
  m.keyId = obj["keyId"] | "";
  m.signedPayloadVersion = obj["signedPayloadVersion"] | 1;
  m.releaseNotes = obj["releaseNotes"] | "";
  m.downloadUrl = obj["downloadUrl"] | "";
  m.downloadUrlExpiresAtMs = obj["downloadUrlExpiresAtMs"] | 0LL;
  m.required = obj["required"] | false;
  m.minVersion = obj["minVersion"] | "";
  m.publishedAtMs = obj["publishedAtMs"] | 0LL;
  return m.isValid();
}

std::string nvsReadString(nvs_handle_t h, const char* key) {
  size_t len = 0;
  if (nvs_get_str(h, key, nullptr, &len) != ESP_OK || len <= 1) return "";
  std::string out(len - 1, '\0');
  if (nvs_get_str(h, key, out.data(), &len) != ESP_OK) return "";
  return out;
}

}  // namespace

ReadBookYOta& ReadBookYOta::getInstance() {
  static ReadBookYOta inst;
  return inst;
}

const char* ReadBookYOta::activeChannelName() {
  return (SETTINGS.readbookyOtaChannel == 1) ? "beta" : "stable";
}

std::string ReadBookYOta::buildCanonicalPayload(const std::string& device, const std::string& board,
                                                const std::string& chip, const std::string& version,
                                                const int versionCode, const uint64_t size,
                                                const std::string& sha256LowerHex) {
  std::string out;
  out.reserve(220);
  out += "readbooky-fw-v1\n";
  out += "device=" + toLowerCopy(device) + "\n";
  out += "board=" + toLowerCopy(board) + "\n";
  out += "chip=" + toLowerCopy(chip) + "\n";
  out += "version=" + version + "\n";
  out += "versionCode=" + std::to_string(versionCode) + "\n";
  out += "size=" + std::to_string(size) + "\n";
  out += "sha256=" + toLowerCopy(sha256LowerHex) + "\n";
  return out;
}

bool ReadBookYOta::isReleaseNewer(const OtaReleaseManifest& manifest) {
  if (!manifest.isValid()) return false;

  constexpr int runningCode = static_cast<int>(READBOOKY_FIRMWARE_VERSION_CODE);
  if (runningCode > 0 && manifest.versionCode > 0) {
    return manifest.versionCode > runningCode;
  }

  // Dev build (READBOOKY_FIRMWARE_VERSION_CODE == 0): compare SemVer core, treating
  // prerelease `-dev` as strictly older than the matching clean release.
  int curMaj = 0, curMin = 0, curPatch = 0;
  int newMaj = 0, newMin = 0, newPatch = 0;
  bool curPre = false, newPre = false;
  if (!parseSemverCore(READBOOKY_FIRMWARE_VERSION, curMaj, curMin, curPatch, curPre) ||
      !parseSemverCore(manifest.version, newMaj, newMin, newPatch, newPre)) {
    return manifest.version != READBOOKY_FIRMWARE_VERSION;
  }
  if (newMaj != curMaj) return newMaj > curMaj;
  if (newMin != curMin) return newMin > curMin;
  if (newPatch != curPatch) return newPatch > curPatch;
  if (curPre && !newPre) return true;
  return false;
}

bool ReadBookYOta::verifySignature(const std::string& canonicalPayload, const std::string& signatureBase64,
                                   const std::string& keyId, std::string& errorOut, const uint8_t* overrideSpkiDer,
                                   const size_t overrideSpkiDerLen) {
  errorOut.clear();
  const uint8_t* spkiDer = overrideSpkiDer;
  size_t spkiDerLen = overrideSpkiDerLen;

  if (!spkiDer || spkiDerLen == 0) {
    if (!ota_keys::kHasProvisionedKeys || ota_keys::kTrustedKeyCount == 0) {
      errorOut = "Firmware signing key is not provisioned in this build";
      return false;
    }
    for (size_t i = 0; i < ota_keys::kTrustedKeyCount; ++i) {
      if (ota_keys::kTrustedKeys[i].keyId && keyId == ota_keys::kTrustedKeys[i].keyId) {
        spkiDer = ota_keys::kTrustedKeys[i].spkiDer;
        spkiDerLen = ota_keys::kTrustedKeys[i].spkiDerLen;
        break;
      }
    }
    if (!spkiDer || spkiDerLen == 0) {
      errorOut = "Unknown firmware signing keyId: " + keyId;
      return false;
    }
  }

  if (signatureBase64.empty() || signatureBase64.size() > 512) {
    errorOut = "Invalid firmware signature length";
    return false;
  }

  // Decode Base64 ASN.1 DER ECDSA signature
  size_t sigLen = 0;
  int rc = mbedtls_base64_decode(nullptr, 0, &sigLen,
                                 reinterpret_cast<const unsigned char*>(signatureBase64.data()),
                                 signatureBase64.size());
  if (rc != MBEDTLS_ERR_BASE64_BUFFER_TOO_SMALL || sigLen < 16 || sigLen > 256) {
    errorOut = "Malformed Base64 firmware signature";
    return false;
  }
  std::vector<unsigned char> sigBuf(sigLen);
  rc = mbedtls_base64_decode(sigBuf.data(), sigBuf.size(), &sigLen,
                             reinterpret_cast<const unsigned char*>(signatureBase64.data()),
                             signatureBase64.size());
  if (rc != 0) {
    errorOut = "Failed decoding Base64 firmware signature";
    return false;
  }

  // Hash canonical payload with SHA-256
  unsigned char digest[32] = {0};
  rc = mbedtls_sha256(reinterpret_cast<const unsigned char*>(canonicalPayload.data()), canonicalPayload.size(), digest,
                      0);
  if (rc != 0) {
    errorOut = "SHA-256 computation failed";
    return false;
  }

  mbedtls_pk_context pk;
  mbedtls_pk_init(&pk);
  rc = mbedtls_pk_parse_public_key(&pk, spkiDer, spkiDerLen);
  if (rc != 0) {
    mbedtls_pk_free(&pk);
    errorOut = "Failed parsing pinned ReadBooky public key";
    return false;
  }

  if (!mbedtls_pk_can_do(&pk, MBEDTLS_PK_ECDSA)) {
    mbedtls_pk_free(&pk);
    errorOut = "Pinned key is not an ECDSA key";
    return false;
  }

  rc = mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA256, digest, sizeof(digest), sigBuf.data(), sigLen);
  mbedtls_pk_free(&pk);
  if (rc != 0) {
    errorOut = "Firmware cryptographic signature verification failed";
    return false;
  }
  return true;
}

bool ReadBookYOta::loadStateLocked(OtaPersistedState& outState) const {
  outState = {};
  std::string raw;
  if (!ReadBookYStorage::readStringFile(OTA_STATE_PATH, 32U * 1024U, raw)) {
    return false;
  }
  JsonDocument doc(&PsramJsonAllocator::instance());
  if (deserializeJson(doc, raw)) return false;

  outState.lastCheckEpochSec = doc["lastCheckEpochSec"] | 0LL;
  outState.lastCheckedChannel = doc["lastCheckedChannel"] | "";
  outState.dismissedReleaseId = doc["dismissedReleaseId"] | "";
  outState.failedReleaseId = doc["failedReleaseId"] | "";
  outState.rolledBackNotice = doc["rolledBackNotice"] | "";
  if (!doc["available"].isNull()) {
    outState.hasAvailableRelease = readManifestFromJson(doc["available"].as<JsonObjectConst>(), outState.available);
  }
  return true;
}

bool ReadBookYOta::saveStateLocked(const OtaPersistedState& state) const {
  ReadBookYStorage::ensureDirectories();
  JsonDocument doc(&PsramJsonAllocator::instance());
  doc["lastCheckEpochSec"] = state.lastCheckEpochSec;
  doc["lastCheckedChannel"] = state.lastCheckedChannel;
  doc["dismissedReleaseId"] = state.dismissedReleaseId;
  doc["failedReleaseId"] = state.failedReleaseId;
  doc["rolledBackNotice"] = state.rolledBackNotice;
  if (state.hasAvailableRelease && state.available.isValid()) {
    writeManifestToJson(doc["available"].to<JsonObject>(), state.available);
  }

  std::string serialized;
  serializeJson(doc, serialized);
  return ReadBookYStorage::writeAtomicString(OTA_STATE_PATH, serialized);
}

bool ReadBookYOta::loadState(OtaPersistedState& outState) const {
  std::lock_guard<std::mutex> lock(mutex_);
  return loadStateLocked(outState);
}

void ReadBookYOta::recordPendingOtaNvs(const OtaReleaseManifest& manifest) const {
  nvs_handle_t h = 0;
  if (nvs_open(NVS_OTA_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_str(h, "pending_ver", manifest.version.c_str());
  nvs_set_str(h, "pending_rel", manifest.releaseId.c_str());
  nvs_set_str(h, "prev_ver", READBOOKY_FIRMWARE_VERSION);
  nvs_commit(h);
  nvs_close(h);
}

void ReadBookYOta::clearPendingOtaNvs() const {
  nvs_handle_t h = 0;
  if (nvs_open(NVS_OTA_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) return;
  nvs_erase_key(h, "pending_ver");
  nvs_erase_key(h, "pending_rel");
  nvs_erase_key(h, "prev_ver");
  nvs_commit(h);
  nvs_close(h);
}

bool ReadBookYOta::readPendingOtaNvs(std::string& pendingVerOut, std::string& pendingRelOut) const {
  pendingVerOut.clear();
  pendingRelOut.clear();
  nvs_handle_t h = 0;
  if (nvs_open(NVS_OTA_NAMESPACE, NVS_READONLY, &h) != ESP_OK) return false;
  pendingVerOut = nvsReadString(h, "pending_ver");
  pendingRelOut = nvsReadString(h, "pending_rel");
  nvs_close(h);
  return !pendingVerOut.empty() || !pendingRelOut.empty();
}

void ReadBookYOta::begin() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (initialized_) return;
  initialized_ = true;
  bootMarkMs_ = millis();

  // Keep flavor tag referenced so linker preserves READBOOKY-FIRMWARE-V1:x4pro; in .rodata
  LOG_INF("RBYOTA", "ReadBooky Firmware %s (code %d, base %s, tag %s)", READBOOKY_FIRMWARE_VERSION,
          static_cast<int>(READBOOKY_FIRMWARE_VERSION_CODE), CROSSPOINT_VERSION, firmwareFlavorTag());

  ReadBookYStorage::ensureDirectories();

  const esp_partition_t* running = esp_ota_get_running_partition();
  esp_ota_img_states_t otaState = ESP_OTA_IMG_UNDEFINED;
  if (running && esp_ota_get_state_partition(running, &otaState) == ESP_OK) {
    pendingVerify_ = (otaState == ESP_OTA_IMG_PENDING_VERIFY);
    LOG_INF("RBYOTA", "Running slot=%s state=%d pendingVerify=%d", running->label, static_cast<int>(otaState),
            pendingVerify_ ? 1 : 0);
  }

  // Detect whether ESP-IDF bootloader rolled us back from an unbootable update
  std::string pendingVer;
  std::string pendingRel;
  if (!pendingVerify_ && readPendingOtaNvs(pendingVer, pendingRel)) {
    const esp_partition_t* other = esp_ota_get_next_update_partition(running);
    esp_ota_img_states_t otherState = ESP_OTA_IMG_UNDEFINED;
    if (other) {
      esp_ota_get_state_partition(other, &otherState);
    }

    const bool sameVersion = (!pendingVer.empty() && pendingVer == READBOOKY_FIRMWARE_VERSION);
    if (!sameVersion && (otherState == ESP_OTA_IMG_ABORTED || otherState == ESP_OTA_IMG_INVALID ||
                         !pendingRel.empty())) {
      LOG_ERR("RBYOTA", "Detected automatic rollback from %s (%s); restored %s", pendingVer.c_str(),
              pendingRel.c_str(), READBOOKY_FIRMWARE_VERSION);
      OtaPersistedState st;
      loadStateLocked(st);
      if (!pendingRel.empty()) {
        st.failedReleaseId = pendingRel;
      }
      if (st.hasAvailableRelease && st.available.releaseId == pendingRel) {
        st.hasAvailableRelease = false;
        st.available = {};
      }
      st.rolledBackNotice = "Update to v" + (pendingVer.empty() ? std::string("?") : pendingVer) +
                            " did not start cleanly. Restored v" + std::string(READBOOKY_FIRMWARE_VERSION) + ".";
      saveStateLocked(st);
      clearPendingOtaNvs();
    } else if (sameVersion) {
      // Already confirmed earlier or flashed directly
      clearPendingOtaNvs();
    }
  }

  // Clean up any abandoned staging file left by an interrupted download/flash
  if (Storage.exists(OTA_STAGE_BIN_PATH)) {
    Storage.remove(OTA_STAGE_BIN_PATH);
  }
}

void ReadBookYOta::markUiFrameRendered() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!uiFrameRendered_) {
    uiFrameRendered_ = true;
    bootMarkMs_ = millis();
  }
}

void ReadBookYOta::tickHealthConfirmation() {
  if (!pendingVerify_ || confirmedThisBoot_) return;

  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!pendingVerify_ || confirmedThisBoot_ || !uiFrameRendered_) return;
    if (millis() - bootMarkMs_ < OTA_HEALTH_CONFIRM_DELAY_MS) return;
  }

  // Verify core runtime subsystems are healthy before cancelling bootloader rollback
  if (!Storage.exists(ROOT_DIR)) {
    LOG_ERR("RBYOTA", "Deferring OTA confirmation: /.readbooky inaccessible");
    return;
  }
  const auto heap = HalMemory::getInternalHeap();
  if (heap.freeBytes < 32U * 1024U) {
    LOG_ERR("RBYOTA", "Deferring OTA confirmation: critically low heap (%zu)", heap.freeBytes);
    return;
  }

  const esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
  if (err == ESP_OK) {
    std::lock_guard<std::mutex> lock(mutex_);
    confirmedThisBoot_ = true;
    pendingVerify_ = false;
    clearPendingOtaNvs();

    // Clear cached available update if we are now running that version (or newer)
    OtaPersistedState st;
    if (loadStateLocked(st) && st.hasAvailableRelease && !isReleaseNewer(st.available)) {
      st.hasAvailableRelease = false;
      st.available = {};
      saveStateLocked(st);
    }

    const esp_partition_t* running = esp_ota_get_running_partition();
    LOG_INF("RBYOTA", "Confirmed healthy boot of ReadBooky v%s on slot %s (rollback cancelled)",
            READBOOKY_FIRMWARE_VERSION, running ? running->label : "?");
  } else {
    LOG_ERR("RBYOTA", "esp_ota_mark_app_valid_cancel_rollback failed: %s", esp_err_to_name(err));
  }
}

OtaCheckStatus ReadBookYOta::checkForUpdate(const bool manual, OtaReleaseManifest& outManifest,
                                            std::string& errorOut) {
  outManifest = {};
  errorOut.clear();

  const std::string channel = activeChannelName();
  std::string idToken;
  if (channel == "beta") {
    if (!READBOOKY_AUTH.isSignedIn()) {
      errorOut = "Sign in to ReadBooky with an authorized account to check Beta updates.";
      return OtaCheckStatus::AuthRequiredForBeta;
    }
    if (!READBOOKY_AUTH.ensureIdToken(idToken, errorOut)) {
      if (errorOut.empty()) errorOut = "Unable to authenticate for Beta channel.";
      return OtaCheckStatus::AuthRequiredForBeta;
    }
  }

  // `stable` intentionally passes an empty bearer token so update checks work
  // completely without a ReadBooky/Firebase login.
  const std::string url =
      std::string(READBOOKY_API_BASE_URL) + "/firmware/latest?device=" + OTA_DEVICE_ID + "&channel=" + channel;

  HttpRequestOptions opts;
  opts.errorContext = ErrorCategory::Ota;
  HttpResponse res = ReadBookYClient::getJson(url, idToken, opts);
  ReadBookYAuth::secureScrub(idToken);

  if (res.statusCode == 401) {
    READBOOKY_DIAG.recordError("OTA_CHECK_401", res.diagError);
    errorOut = "Sign in required for Beta channel (" + res.diagError.codeStr + ", " + res.requestId + ").";
    return OtaCheckStatus::AuthRequiredForBeta;
  }
  if (res.statusCode == 403) {
    READBOOKY_DIAG.recordError("OTA_CHECK_403", res.diagError);
    errorOut = "Account not authorized for Beta firmware (" + res.diagError.codeStr + ", " + res.requestId + ").";
    return OtaCheckStatus::BetaAccessDenied;
  }
  if (!res.ok()) {
    ReadBookYError diagErr = res.diagError.hasError()
                                 ? res.diagError
                                 : makeError(ErrorCode::OtaApiFailed, NetStage::ReadResponse, url, res.requestId,
                                             res.statusCode, res.elapsedMs);
    READBOOKY_DIAG.recordError("OTA_CHECK_FAIL", diagErr);
    errorOut = formatCompactErrorSummary(diagErr);
    return OtaCheckStatus::NetworkError;
  }

  JsonDocument doc(&PsramJsonAllocator::instance());
  const bool parseErr = static_cast<bool>(deserializeJson(doc, res.body));
  std::string().swap(res.body);
  if (parseErr) {
    errorOut = "Invalid firmware manifest JSON";
    return OtaCheckStatus::InvalidManifest;
  }

  const int64_t nowSec = trustedtime::trustedNow();

  if (doc["release"].isNull()) {
    std::lock_guard<std::mutex> lock(mutex_);
    OtaPersistedState st;
    loadStateLocked(st);
    if (nowSec > 0) st.lastCheckEpochSec = nowSec;
    st.lastCheckedChannel = channel;
    st.hasAvailableRelease = false;
    st.available = {};
    saveStateLocked(st);
    return OtaCheckStatus::UpToDate;
  }

  OtaReleaseManifest manifest;
  if (!readManifestFromJson(doc["release"].as<JsonObjectConst>(), manifest)) {
    errorOut = "Firmware manifest missing required fields";
    return OtaCheckStatus::InvalidManifest;
  }

  // Validate hardware identity & basic manifest invariants immediately
  if (manifest.device != OTA_DEVICE_ID || manifest.board != OTA_BOARD_ID || manifest.chip != OTA_CHIP_ID ||
      manifest.chipId != OTA_EXPECTED_CHIP_ID) {
    errorOut = "Firmware manifest targets incompatible hardware";
    return OtaCheckStatus::InvalidManifest;
  }
  const esp_partition_t* dest = esp_ota_get_next_update_partition(nullptr);
  if (!dest || manifest.size < MIN_OTA_IMAGE_BYTES || manifest.size > dest->size) {
    errorOut = "Firmware image size does not fit X4 Pro OTA partition";
    return OtaCheckStatus::InvalidManifest;
  }
  if (!isHex64(manifest.sha256) || manifest.signatureAlg != "ecdsa-p256-sha256" ||
      manifest.signedPayloadVersion != 1 || !ReadBookYClient::isHttpsUrl(manifest.downloadUrl)) {
    errorOut = "Firmware manifest failed security policy validation";
    return OtaCheckStatus::InvalidManifest;
  }

  const bool newer = isReleaseNewer(manifest);
  {
    std::lock_guard<std::mutex> lock(mutex_);
    OtaPersistedState st;
    loadStateLocked(st);
    if (nowSec > 0) st.lastCheckEpochSec = nowSec;
    st.lastCheckedChannel = channel;

    if (!newer) {
      st.hasAvailableRelease = false;
      st.available = {};
      saveStateLocked(st);
      return OtaCheckStatus::UpToDate;
    }

    // On passive checks, do not re-advertise a release that previously triggered rollback
    if (!manual && !st.failedReleaseId.empty() && st.failedReleaseId == manifest.releaseId) {
      saveStateLocked(st);
      return OtaCheckStatus::UpToDate;
    }

    st.hasAvailableRelease = true;
    st.available = manifest;
    saveStateLocked(st);
  }

  outManifest = std::move(manifest);
  return OtaCheckStatus::UpdateAvailable;
}

void ReadBookYOta::maybePassiveCheckWhileOnline() {
  if (!SETTINGS.readbookyOtaAutoCheck) return;
  if (!ReadBookYClient::isWifiReady()) return;  // NEVER wake Wi-Fi for passive checks
  if (HalMemory::getInternalHeap().freeBytes < MIN_SYNC_FREE_HEAP) return;

  const int64_t nowSec = trustedtime::trustedNow();
  if (nowSec <= 0) return;

  const std::string channel = activeChannelName();
  if (channel == "beta" && !READBOOKY_AUTH.isSignedIn()) return;

  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (passiveCheckInFlight_) return;
    OtaPersistedState st;
    if (loadStateLocked(st)) {
      if (st.lastCheckedChannel == channel && st.lastCheckEpochSec > 0 &&
          (nowSec - st.lastCheckEpochSec) < OTA_AUTO_CHECK_INTERVAL_SEC) {
        return;  // Checked within last 24 hours
      }
    }
    passiveCheckInFlight_ = true;
  }

  OtaReleaseManifest manifest;
  std::string err;
  const OtaCheckStatus status = checkForUpdate(/*manual=*/false, manifest, err);
  if (status == OtaCheckStatus::UpdateAvailable) {
    LOG_INF("RBYOTA", "Passive check found update: v%s (%s)", manifest.version.c_str(), manifest.channel.c_str());
  }

  std::lock_guard<std::mutex> lock(mutex_);
  passiveCheckInFlight_ = false;
}

bool ReadBookYOta::verifyStagedBinary(const OtaReleaseManifest& manifest, const size_t partitionSize,
                                      std::string& errorOut) {
  errorOut.clear();

  // 1. Measure exact staged file size on SD
  HalFile f;
  if (!Storage.openFileForRead("RBYOTA", OTA_STAGE_BIN_PATH, f)) {
    errorOut = "Could not open staged firmware file";
    return false;
  }
  const uint64_t actualSize = static_cast<uint64_t>(f.size());
  f.close();

  if (actualSize < MIN_OTA_IMAGE_BYTES || actualSize > partitionSize) {
    errorOut = "Staged firmware size exceeds OTA partition limit";
    return false;
  }
  if (actualSize != manifest.size) {
    errorOut = "Staged firmware size mismatch";
    return false;
  }

  // 2. Recompute streaming SHA-256 directly from staged SD file
  std::string actualSha256;
  if (!ReadBookYClient::computeFileSha256(OTA_STAGE_BIN_PATH, actualSha256)) {
    errorOut = "Failed computing firmware SHA-256";
    return false;
  }
  if (toLowerCopy(actualSha256) != toLowerCopy(manifest.sha256)) {
    errorOut = "Firmware SHA-256 verification failed";
    return false;
  }

  // 3. Verify ECDSA P-256 signature over canonical payload built from compiled hardware IDs,
  //    manifest version/versionCode, MEASURED size, and COMPUTED SHA-256.
  const std::string canonical =
      buildCanonicalPayload(OTA_DEVICE_ID, OTA_BOARD_ID, OTA_CHIP_ID, manifest.version, manifest.versionCode,
                            actualSize, actualSha256);
  if (!verifySignature(canonical, manifest.signature, manifest.keyId, errorOut)) {
    return false;
  }

  // 4. ESP-IDF full image structural validation (magic 0xE9, segments, chip_id, XOR checksum, appended SHA-256)
  const auto imgRes = firmware_flash::validateImageFile(OTA_STAGE_BIN_PATH, partitionSize);
  if (imgRes != firmware_flash::Result::OK) {
    errorOut = std::string("ESP image check failed: ") + firmware_flash::resultName(imgRes);
    return false;
  }

  // 5. Strict dual-tag verification: MUST contain BOTH CROSSPOINT-BOARD-V1:x4pro; AND READBOOKY-FIRMWARE-V1:x4pro;
  if (!Storage.openFileForRead("RBYOTA", OTA_STAGE_BIN_PATH, f)) {
    errorOut = "Could not reopen staged firmware for tag scan";
    return false;
  }
  std::unique_ptr<uint8_t[]> buf(new (std::nothrow) uint8_t[FLASH_CHUNK_BYTES]);
  if (!buf) {
    f.close();
    errorOut = "Out of memory during firmware tag scan";
    return false;
  }
  StrictTagScanner scanner;
  while (true) {
    const int n = f.read(buf.get(), FLASH_CHUNK_BYTES);
    if (n <= 0) break;
    scanner.feed(buf.get(), static_cast<size_t>(n));
    if (scanner.hasMismatch()) break;
  }
  f.close();

  if (scanner.hasMismatch()) {
    errorOut = std::string("Firmware targets wrong device: ") + scanner.mismatchDetail();
    return false;
  }
  if (!scanner.boardTagMatched()) {
    errorOut = "Firmware missing mandatory X4 Pro board tag";
    return false;
  }
  if (!scanner.flavorTagMatched()) {
    errorOut = "Firmware is not an official ReadBooky X4 Pro build";
    return false;
  }

  return true;
}

bool ReadBookYOta::installRelease(const OtaReleaseManifest& initialManifest, const OtaProgressCallback& onProgress,
                                  std::string& errorOut) {
  errorOut.clear();
  auto emit = [&](const OtaInstallStage st, const uint64_t done, const uint64_t total, const char* msg) {
    if (onProgress) onProgress(st, done, total, msg);
  };

  emit(OtaInstallStage::Preparing, 0, initialManifest.size, "Checking battery and storage...");

  // 1. Battery guard before starting download/flash
  const uint16_t battPct = powerManager.getBatteryPercentage();
  if (battPct < OTA_MIN_BATTERY_PERCENT) {
    errorOut = "Battery is at " + std::to_string(battPct) + "%. Charge above " +
               std::to_string(OTA_MIN_BATTERY_PERCENT) + "% before updating.";
    emit(OtaInstallStage::Failed, 0, 0, errorOut.c_str());
    return false;
  }

  // 2. Target OTA partition & capacity check
  const esp_partition_t* dest = esp_ota_get_next_update_partition(nullptr);
  if (!dest) {
    errorOut = "No target OTA flash partition available";
    emit(OtaInstallStage::Failed, 0, 0, errorOut.c_str());
    return false;
  }

  OtaReleaseManifest manifest = initialManifest;

  // Refresh signed download URL if expired or expiring within 60 seconds
  const int64_t nowMs = trustedtime::trustedNow() * 1000LL;
  if (manifest.downloadUrl.empty() ||
      (nowMs > 0 && manifest.downloadUrlExpiresAtMs > 0 && (manifest.downloadUrlExpiresAtMs - nowMs) < 60000LL)) {
    OtaReleaseManifest refreshed;
    std::string refreshErr;
    if (checkForUpdate(/*manual=*/true, refreshed, refreshErr) == OtaCheckStatus::UpdateAvailable &&
        refreshed.releaseId == manifest.releaseId) {
      manifest = std::move(refreshed);
    }
  }

  if (!manifest.isValid() || manifest.size < MIN_OTA_IMAGE_BYTES || manifest.size > dest->size) {
    errorOut = "Firmware image does not fit target OTA partition";
    emit(OtaInstallStage::Failed, 0, 0, errorOut.c_str());
    return false;
  }

  // Keep CPU out of low-power downclock during download, crypto verification, and flashing
  HalPowerManager::Lock powerLock;
  ReadBookYStorage::ensureDirectories();

  // 3. Stage-to-SD over verified HTTPS with HTTP Range resume (NO Bearer header sent to GCS)
  emit(OtaInstallStage::Downloading, 0, manifest.size, "Downloading firmware...");
  const bool dlOk = ReadBookYClient::downloadFileResumable(
      manifest.downloadUrl, OTA_STAGE_BIN_PATH, manifest.sha256, manifest.size, errorOut,
      [&](const uint64_t done, const uint64_t total) {
        emit(OtaInstallStage::Downloading, done, total > 0 ? total : manifest.size, "Downloading firmware...");
      });
  if (!dlOk) {
    if (errorOut.empty()) errorOut = "Firmware download failed";
    emit(OtaInstallStage::Failed, 0, manifest.size, errorOut.c_str());
    return false;
  }

  // 4. Full pre-flash verification gate BEFORE erasing a single flash sector
  emit(OtaInstallStage::Verifying, 0, manifest.size, "Verifying signature & image...");
  if (!verifyStagedBinary(manifest, dest->size, errorOut)) {
    Storage.remove(OTA_STAGE_BIN_PATH);
    emit(OtaInstallStage::Failed, 0, manifest.size, errorOut.c_str());
    return false;
  }

  // 5. Tear down Wi-Fi cleanly BEFORE writing flash (maximum DRAM, zero radio ISR contention)
  emit(OtaInstallStage::Flashing, 0, manifest.size, "Installing update (do not power off)...");
  if (WiFi.getMode() != WIFI_MODE_NULL) {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    delay(60);
  }

  // 6. Stream verified SD binary into inactive OTA slot via ESP-IDF esp_ota_*
  HalFile f;
  if (!Storage.openFileForRead("RBYOTA", OTA_STAGE_BIN_PATH, f)) {
    errorOut = "Could not open verified firmware file for flashing";
    emit(OtaInstallStage::Failed, 0, manifest.size, errorOut.c_str());
    return false;
  }
  const size_t totalBytes = static_cast<size_t>(f.size());
  std::unique_ptr<uint8_t[]> buf(new (std::nothrow) uint8_t[FLASH_CHUNK_BYTES]);
  if (!buf) {
    f.close();
    errorOut = "Out of memory allocating flash buffer";
    emit(OtaInstallStage::Failed, 0, totalBytes, errorOut.c_str());
    return false;
  }

  esp_ota_handle_t otaHandle = 0;
  esp_err_t espErr = esp_ota_begin(dest, totalBytes, &otaHandle);
  if (espErr != ESP_OK) {
    f.close();
    errorOut = std::string("esp_ota_begin failed: ") + esp_err_to_name(espErr);
    emit(OtaInstallStage::Failed, 0, totalBytes, errorOut.c_str());
    return false;
  }

  size_t written = 0;
  while (written < totalBytes) {
    const size_t want = std::min<size_t>(FLASH_CHUNK_BYTES, totalBytes - written);
    const int n = f.read(buf.get(), want);
    if (n <= 0) {
      esp_ota_abort(otaHandle);
      f.close();
      errorOut = "Short read from SD during flash write";
      emit(OtaInstallStage::Failed, written, totalBytes, errorOut.c_str());
      return false;
    }
    espErr = esp_ota_write(otaHandle, buf.get(), static_cast<size_t>(n));
    if (espErr != ESP_OK) {
      esp_ota_abort(otaHandle);
      f.close();
      errorOut = std::string("esp_ota_write failed: ") + esp_err_to_name(espErr);
      emit(OtaInstallStage::Failed, written, totalBytes, errorOut.c_str());
      return false;
    }
    written += static_cast<size_t>(n);
    emit(OtaInstallStage::Flashing, written, totalBytes, "Installing update (do not power off)...");
  }
  f.close();

  espErr = esp_ota_end(otaHandle);
  if (espErr != ESP_OK) {
    errorOut = std::string("esp_ota_end failed: ") + esp_err_to_name(espErr);
    emit(OtaInstallStage::Failed, written, totalBytes, errorOut.c_str());
    return false;
  }

  espErr = esp_ota_set_boot_partition(dest);
  if (espErr != ESP_OK) {
    errorOut = std::string("esp_ota_set_boot_partition failed: ") + esp_err_to_name(espErr);
    emit(OtaInstallStage::Failed, written, totalBytes, errorOut.c_str());
    return false;
  }

  // Record pending update breadcrumb in NVS for rollback detection on next boot,
  // and remove temporary SD staging file.
  recordPendingOtaNvs(manifest);
  Storage.remove(OTA_STAGE_BIN_PATH);
  Storage.remove((std::string(OTA_STAGE_BIN_PATH) + ".part").c_str());
  Storage.remove((std::string(OTA_STAGE_BIN_PATH) + ".part.meta").c_str());

  LOG_INF("RBYOTA", "Installed ReadBooky v%s to slot %s; ready to restart", manifest.version.c_str(), dest->label);
  emit(OtaInstallStage::Done, totalBytes, totalBytes, "Update installed. Restarting...");
  return true;
}

bool ReadBookYOta::hasPendingPrompt(OtaReleaseManifest& outManifest) const {
  std::lock_guard<std::mutex> lock(mutex_);
  OtaPersistedState st;
  if (!loadStateLocked(st) || !st.hasAvailableRelease || !st.available.isValid()) return false;
  if (st.available.channel != activeChannelName()) return false;
  if (!isReleaseNewer(st.available)) return false;
  if (!st.failedReleaseId.empty() && st.failedReleaseId == st.available.releaseId) return false;
  if (!st.available.required && st.dismissedReleaseId == st.available.releaseId) return false;
  outManifest = st.available;
  return true;
}

void ReadBookYOta::dismissReleasePrompt(const std::string& releaseId) {
  std::lock_guard<std::mutex> lock(mutex_);
  OtaPersistedState st;
  loadStateLocked(st);
  st.dismissedReleaseId = releaseId;
  saveStateLocked(st);
}

void ReadBookYOta::clearCachedUpdate() {
  std::lock_guard<std::mutex> lock(mutex_);
  OtaPersistedState st;
  loadStateLocked(st);
  st.hasAvailableRelease = false;
  st.available = {};
  st.dismissedReleaseId.clear();
  st.lastCheckEpochSec = 0;
  saveStateLocked(st);
}

std::string ReadBookYOta::peekRollbackNotice() const {
  std::lock_guard<std::mutex> lock(mutex_);
  OtaPersistedState st;
  if (!loadStateLocked(st)) return "";
  return st.rolledBackNotice;
}

std::string ReadBookYOta::consumeRollbackNotice() {
  std::lock_guard<std::mutex> lock(mutex_);
  OtaPersistedState st;
  if (!loadStateLocked(st) || st.rolledBackNotice.empty()) return "";
  std::string msg = st.rolledBackNotice;
  st.rolledBackNotice.clear();
  saveStateLocked(st);
  return msg;
}

std::string ReadBookYOta::runningSlotLabel() const {
  const esp_partition_t* running = esp_ota_get_running_partition();
  return running ? std::string(running->label) : std::string("unknown");
}

std::string ReadBookYOta::otaHealthSummary() const {
  const std::string slot = runningSlotLabel();
  if (pendingVerify_) return slot + " (verifying)";
  return slot + " (verified)";
}

}  // namespace readbooky

#endif  // ENABLE_READBOOKY
