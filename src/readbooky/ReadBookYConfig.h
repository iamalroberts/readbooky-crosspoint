#pragma once

#include <cstddef>
#include <cstdint>

// Compile-time ReadBookY configuration for XTEINK X4 Pro.
// All endpoints use verified HTTPS (platform CA bundle via esp_crt_bundle_attach).
// Zero server secrets, admin credentials, or Gemini API keys exist in firmware.

#ifndef READBOOKY_API_BASE_URL
#define READBOOKY_API_BASE_URL "https://readbooky.social/device/v1"
#endif

// Independent ReadBooky firmware version (separate from upstream CROSSPOINT_VERSION).
// Set explicitly in release builds (`[env:x4pro-readbooky-release]`).
#ifndef READBOOKY_FIRMWARE_VERSION
#define READBOOKY_FIRMWARE_VERSION "1.0.0-dev"
#endif
#ifndef READBOOKY_FIRMWARE_VERSION_CODE
#define READBOOKY_FIRMWARE_VERSION_CODE 0
#endif

// Public Firebase Web API key (identical to readbooky/public/firebase-config.js).
// This identifies the Firebase project for email/password authentication; it is NOT a secret.
#ifndef READBOOKY_FIREBASE_WEB_API_KEY
#define READBOOKY_FIREBASE_WEB_API_KEY "AIzaSyBR4CRlnd4e0ypTgsh0nYV53B-CJrqgABk"
#endif

#define READBOOKY_AUTH_SIGNIN_URL \
  "https://identitytoolkit.googleapis.com/v1/accounts:signInWithPassword?key=" READBOOKY_FIREBASE_WEB_API_KEY
#define READBOOKY_AUTH_REFRESH_URL \
  "https://securetoken.googleapis.com/v1/token?key=" READBOOKY_FIREBASE_WEB_API_KEY

namespace readbooky {

inline constexpr const char* DEVICE_MODEL = "xteink-x4-pro";
inline constexpr const char* NVS_AUTH_NAMESPACE = "rby_auth";
inline constexpr const char* NVS_OTA_NAMESPACE = "rby_ota";

// ReadBooky OTA hardware identity & safety policy
inline constexpr const char* OTA_DEVICE_ID = "x4pro";
inline constexpr const char* OTA_BOARD_ID = "x4pro";
inline constexpr const char* OTA_CHIP_ID = "esp32s3";
inline constexpr uint16_t OTA_EXPECTED_CHIP_ID = 9;
inline constexpr int64_t OTA_AUTO_CHECK_INTERVAL_SEC = 86400LL;  // Max once per 24h while Wi-Fi active
inline constexpr uint16_t OTA_MIN_BATTERY_PERCENT = 20;
inline constexpr uint32_t OTA_HEALTH_CONFIRM_DELAY_MS = 5000U;

// SD card storage layout (all accessed strictly through HalStorage / Storage)
inline constexpr const char* ROOT_DIR = "/.readbooky";
inline constexpr const char* OUTBOX_DIR = "/.readbooky/outbox";
inline constexpr const char* OUTBOX_WAL_PATH = "/.readbooky/outbox/queue.jsonl";
inline constexpr const char* OUTBOX_REJECTED_PATH = "/.readbooky/outbox/rejected.jsonl";
inline constexpr const char* LIBRARY_CACHE_PATH = "/.readbooky/library.json";
inline constexpr const char* BOOKS_CACHE_DIR = "/.readbooky/books";
inline constexpr const char* PAGE_CACHE_DIR = "/.readbooky/page";
inline constexpr const char* OTA_DIR = "/.readbooky/ota";
inline constexpr const char* OTA_STATE_PATH = "/.readbooky/ota/state.json";
inline constexpr const char* OTA_STAGE_BIN_PATH = "/.readbooky/ota/firmware.bin";
inline constexpr const char* LOGS_DIR = "/.readbooky/logs";
inline constexpr const char* NOTIFICATIONS_DIR = "/.readbooky/notifications";
inline constexpr const char* NOTIFICATIONS_ITEMS_PATH = "/.readbooky/notifications/items.json";
inline constexpr const char* NOTIFICATIONS_STATE_PATH = "/.readbooky/notifications/state.json";
inline constexpr const char* DIAG_STATUS_PATH = "/.readbooky/diagnostics.json";
inline constexpr const char* EPUB_DOWNLOAD_DIR = "/Books/ReadBookY";
inline constexpr const char* DICTIONARY_DIR = "/dictionaries";
inline constexpr const char* DICTIONARY_STAGE_DIR = "/.readbooky/dict_stage";
inline constexpr const char* DICTIONARY_INSTALLED_PATH = "/.readbooky/dictionary_installed.json";
inline constexpr const char* SIDECAR_SUFFIX = ".readbooky.json";

// Reaction keys matching ReadBookY web app (`public/js/app.js`) exactly
inline constexpr size_t REACTION_COUNT = 6;
inline constexpr const char* REACTION_KEYS[REACTION_COUNT] = {
    "whiteHeart", "thumbsUp", "laughCry", "angry", "crying", "devilSmile",
};
// Monochrome-friendly e-ink labels for the 6 ReadBookY reactions
inline constexpr const char* REACTION_LABELS[REACTION_COUNT] = {
    "Heart", "Like", "Haha", "Angry", "Sad", "Devil",
};
inline constexpr const char* REACTION_SHORT[REACTION_COUNT] = {
    "<3", "+1", "HA", "!!", ":(", ">:)",
};

// Diagnostic correlation headers (sent ONLY to readbooky.social, never third-party hosts or GCS)
inline constexpr const char* HEADER_REQUEST_ID = "X-ReadBooky-Request-Id";
inline constexpr const char* HEADER_DEVICE_ID = "X-ReadBooky-Device-Id";
inline constexpr const char* HEADER_FIRMWARE_VERSION = "X-ReadBooky-Firmware-Version";
inline constexpr const char* HEADER_HARDWARE = "X-ReadBooky-Hardware";

// Fixed-size rotating diagnostic log limits: 3 x 48 KB = 144 KB max forever.
inline constexpr size_t DIAG_LOG_MAX_FILE_BYTES = 48U * 1024U;
inline constexpr size_t DIAG_LOG_FILE_COUNT = 3U;
inline constexpr size_t DIAG_RECENT_ERRORS_LIMIT = 20U;

// Network, heap, timeout, and storage safety budgets (explicit & centralized)
inline constexpr size_t MIN_SYNC_FREE_HEAP = 64U * 1024U;
inline constexpr size_t MAX_JSON_RESPONSE_BYTES = 256U * 1024U;
inline constexpr size_t DOWNLOAD_CHUNK_BYTES = 4096U;
inline constexpr uint32_t DNS_LOOKUP_TIMEOUT_MS = 8000U;
inline constexpr uint32_t CLOCK_SYNC_TIMEOUT_MS = 8000U;
inline constexpr uint32_t HTTP_CONNECT_TLS_TIMEOUT_MS = 15000U;
inline constexpr uint32_t HTTP_API_REQUEST_TIMEOUT_MS = 25000U;
inline constexpr uint32_t HTTP_SYNC_RESPONSE_TIMEOUT_MS = 30000U;
inline constexpr uint32_t HTTP_DOWNLOAD_INACTIVITY_TIMEOUT_MS = 45000U;
inline constexpr uint32_t HTTP_TIMEOUT_MS = HTTP_API_REQUEST_TIMEOUT_MS;
inline constexpr uint32_t ID_TOKEN_REFRESH_MARGIN_SEC = 120U;
inline constexpr size_t MAX_OUTBOX_BATCH_OPS = 25U;
inline constexpr size_t MAX_OUTBOX_LINES = 500U;
inline constexpr size_t MAX_PAGE_HISTORY_ITEMS = 40U;
inline constexpr size_t MAX_NOTIF_READ_HISTORY = 100U;
inline constexpr size_t MAX_NOTIF_CACHE_ITEMS = 150U;
inline constexpr size_t MAX_NOTIF_PENDING_READ_OPS = 100U;
inline constexpr size_t MAX_NOTIF_FILE_BYTES = 96U * 1024U;

}  // namespace readbooky
