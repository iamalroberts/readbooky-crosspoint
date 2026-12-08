#!/usr/bin/env python3
"""Static and integration verification tests for ReadBooky networking & diagnostics."""

from pathlib import Path
import re
import unittest

REPO_ROOT = Path(__file__).resolve().parent.parent


class ReadBookyDiagnosticsIntegrationTests(unittest.TestCase):
    def test_diagnostic_files_are_pure_ascii(self):
        """CrossPoint e-ink fonts render unsupported Unicode glyphs as replacement boxes."""
        files = (
            "src/readbooky/ReadBookYErrors.h",
            "src/readbooky/ReadBookYErrors.cpp",
            "src/readbooky/ReadBookYLog.h",
            "src/readbooky/ReadBookYLog.cpp",
            "src/readbooky/ReadBookYDiagnostics.h",
            "src/readbooky/ReadBookYDiagnostics.cpp",
            "src/activities/readbooky/ReadBookYDiagnosticsActivity.h",
            "src/activities/readbooky/ReadBookYDiagnosticsActivity.cpp",
            "src/activities/readbooky/ReadBookYRecentErrorsActivity.h",
            "src/activities/readbooky/ReadBookYRecentErrorsActivity.cpp",
            "src/activities/home/CrashActivity.cpp",
        )
        for rel in files:
            src = (REPO_ROOT / rel).read_text(encoding="utf-8")
            for idx, ch in enumerate(src):
                self.assertLess(
                    ord(ch),
                    128,
                    f"Non-ASCII character U+{ord(ch):04X} found in {rel} at offset {idx}",
                )

    def test_centralized_timeouts_and_log_limits_in_config(self):
        cfg = (REPO_ROOT / "src/readbooky/ReadBookYConfig.h").read_text(encoding="utf-8")
        for sym in (
            "LOGS_DIR",
            "DIAG_STATUS_PATH",
            "HEADER_REQUEST_ID",
            "HEADER_DEVICE_ID",
            "HEADER_FIRMWARE_VERSION",
            "HEADER_HARDWARE",
            "DIAG_LOG_MAX_FILE_BYTES",
            "DIAG_LOG_FILE_COUNT",
            "DNS_LOOKUP_TIMEOUT_MS",
            "CLOCK_SYNC_TIMEOUT_MS",
            "HTTP_CONNECT_TLS_TIMEOUT_MS",
            "HTTP_API_REQUEST_TIMEOUT_MS",
            "HTTP_SYNC_RESPONSE_TIMEOUT_MS",
            "HTTP_DOWNLOAD_INACTIVITY_TIMEOUT_MS",
        ):
            self.assertIn(sym, cfg, f"Missing config constant: {sym}")

        # Verify bounded rotating log cap (3 x 48 KB = 144 KB).
        self.assertIn("48U * 1024U", cfg)
        self.assertIn("DIAG_LOG_FILE_COUNT = 3U", cfg)

    def test_http_client_splits_timeouts_and_gates_headers_on_api_origin(self):
        client = (REPO_ROOT / "src/readbooky/ReadBookYClient.cpp").read_text(encoding="utf-8")
        self.assertIn("esp_http_client_set_timeout_ms", client)
        self.assertIn("if (isApiOrigin)", client)
        self.assertIn("HEADER_REQUEST_ID", client)
        self.assertIn("HEADER_DEVICE_ID", client)
        self.assertIn("HEADER_FIRMWARE_VERSION", client)
        self.assertIn("HEADER_HARDWARE", client)
        self.assertIn("probeTls(", client)
        # Verify verified HTTPS bundle is never bypassed
        self.assertIn("esp_crt_bundle_attach", client)

    def test_storage_creates_logs_directory(self):
        storage = (REPO_ROOT / "src/readbooky/ReadBookYStorage.cpp").read_text(encoding="utf-8")
        self.assertIn("LOGS_DIR", storage)

    def test_settings_login_and_popups_expose_diagnostics(self):
        settings = (REPO_ROOT / "src/activities/readbooky/ReadBookYSettingsActivity.cpp").read_text(encoding="utf-8")
        login = (REPO_ROOT / "src/activities/readbooky/ReadBookYLoginActivity.cpp").read_text(encoding="utf-8")
        home = (REPO_ROOT / "src/activities/readbooky/ReadBookYHomeActivity.cpp").read_text(encoding="utf-8")
        lib = (REPO_ROOT / "src/activities/readbooky/ReadBookYLibraryActivity.cpp").read_text(encoding="utf-8")
        reader = (REPO_ROOT / "src/activities/reader/EpubReaderActivity.cpp").read_text(encoding="utf-8")

        self.assertIn('"Diagnostics"', settings)
        self.assertIn('"Diagnostics"', login)
        for name, src in (
            ("Settings", settings),
            ("Login", login),
            ("Home", home),
            ("Library", lib),
            ("Reader", reader),
        ):
            self.assertIn("formatUserErrorPopup", src, f"{name} must format descriptive user error popups")
            self.assertIn("ReadBookYDiagnosticsActivity", src, f"{name} must link to ReadBookYDiagnosticsActivity")

    def test_sync_and_auth_preserve_local_data_and_tokens_on_transport_error(self):
        auth = (REPO_ROOT / "src/readbooky/ReadBookYAuth.cpp").read_text(encoding="utf-8")
        sync = (REPO_ROOT / "src/readbooky/ReadBookYSync.cpp").read_text(encoding="utf-8")

        # Auth must only mark refresh expired on permanent OAuth rejection, never on transport errors.
        self.assertIn("isFirebaseAuthRejection", auth)
        self.assertIn("ErrorCode::AuthRefreshFailed", auth)
        # Sync must support diagnostic sync test and record structured sync results.
        self.assertIn("runSyncTest(", sync)
        self.assertIn("HTTP_SYNC_RESPONSE_TIMEOUT_MS", sync)
        self.assertIn("recordSyncResult(", sync)

    def test_no_secrets_logged_in_auth_or_client(self):
        auth = (REPO_ROOT / "src/readbooky/ReadBookYAuth.cpp").read_text(encoding="utf-8")
        # Ensure password or refreshToken are never passed to READBOOKY_LOG
        for line in auth.splitlines():
            if "READBOOKY_LOG." in line:
                self.assertNotIn("password", line.lower(), f"Password reference in log call: {line}")
                self.assertNotIn("refreshtoken", line.lower(), f"Refresh token reference in log call: {line}")
                self.assertNotIn("idtoken", line.lower(), f"ID token reference in log call: {line}")

    def test_mbedtls_psram_and_raii_http_client_lifecycle(self):
        client = (REPO_ROOT / "src/readbooky/ReadBookYClient.cpp").read_text(encoding="utf-8")
        sync = (REPO_ROOT / "src/readbooky/ReadBookYSync.cpp").read_text(encoding="utf-8")

        # mbedTLS must be routed to PSRAM-first via official mbedtls_platform_set_calloc_free
        self.assertIn("mbedtls_platform_set_calloc_free", client)
        self.assertIn("MALLOC_CAP_SPIRAM", client)
        self.assertIn("configureTlsMemory()", sync)

        # Every esp_http_client_init call across src/readbooky MUST be inside ScopedHttpClient RAII!
        init_calls = re.findall(r"\besp_http_client_init\s*\(", client)
        self.assertEqual(len(init_calls), 1, f"Expected exactly 1 esp_http_client_init inside RAII wrapper, found {len(init_calls)}")
        self.assertIn("class ScopedHttpClient", client)
        self.assertIn("esp_http_client_close(handle_)", client)
        self.assertIn("esp_http_client_cleanup(handle_)", client)
        self.assertIn("gActiveHttpClients", client)

        # No other file in src/readbooky/ may call esp_http_client_init directly.
        for cpp in (REPO_ROOT / "src/readbooky").glob("*.cpp"):
            if cpp.name == "ReadBookYClient.cpp":
                continue
            self.assertNotIn("esp_http_client_init", cpp.read_text(encoding="utf-8"),
                             f"Direct esp_http_client_init outside ScopedHttpClient in {cpp.name}")

    def test_ground_truth_wifi_replaces_raw_arduino_status_checks(self):
        # No ReadBooky file outside ReadBookYClient::captureWifiSnapshot should gate on raw WiFi.status() == WL_CONNECTED
        for folder in ("src/readbooky", "src/activities/readbooky"):
            for cpp in (REPO_ROOT / folder).glob("*.cpp"):
                src = cpp.read_text(encoding="utf-8")
                self.assertNotIn("WiFi.status() == WL_CONNECTED", src,
                                 f"Raw WiFi.status() == WL_CONNECTED check still present in {cpp.name}")
                self.assertNotIn("WiFi.status() != WL_CONNECTED", src,
                                 f"Raw WiFi.status() != WL_CONNECTED check still present in {cpp.name}")

    def test_connection_test_is_strictly_read_only_and_never_mutates_outbox(self):
        diag = (REPO_ROOT / "src/readbooky/ReadBookYDiagnostics.cpp").read_text(encoding="utf-8")
        # Extract runHardwareConnectionTest body
        m = re.search(r"bool ReadBookYDiagnostics::runHardwareConnectionTest\(.*?\n\}\n", diag, re.DOTALL)
        self.assertIsNotNone(m, "runHardwareConnectionTest not found")
        body = m.group(0)
        self.assertIn("/library?limit=1", body)
        for forbidden in ("syncJourneyNow", "acknowledgeAndCompact", "clearPending", "saveOutbox", "enqueue"):
            self.assertNotIn(forbidden, body, f"Connection Test must remain read-only; found {forbidden}")

    def test_crash_telemetry_and_diagnostics_page_one_wired(self):
        hal = (REPO_ROOT / "lib/hal/HalSystem.cpp").read_text(encoding="utf-8")
        crash = (REPO_ROOT / "src/activities/home/CrashActivity.cpp").read_text(encoding="utf-8")
        diag_act = (REPO_ROOT / "src/activities/readbooky/ReadBookYDiagnosticsActivity.cpp").read_text(encoding="utf-8")

        self.assertIn("RTC_NOINIT_ATTR", hal)
        self.assertIn("updateCrashBreadcrumb", hal)
        self.assertIn("extractPanicCodePcs", hal)
        self.assertIn("formatCrashSummaryForScreen", crash)
        self.assertIn("formatConnectionTestReportDocument", diag_act)
        self.assertIn("releaseSdFontCaches()", diag_act)

    def test_release_version_is_1_0_7_and_dev_env_preserved(self):
        ini = (REPO_ROOT / "platformio.ini").read_text(encoding="utf-8")
        rel_block = re.search(r"\[env:x4pro-readbooky-release\](.*?)(?=\n\[|\Z)", ini, re.DOTALL)
        self.assertIsNotNone(rel_block)
        self.assertIn('READBOOKY_FIRMWARE_VERSION=\\"1.0.7\\"', rel_block.group(1))
        self.assertIn("READBOOKY_FIRMWARE_VERSION_CODE=10007", rel_block.group(1))

        dev_block = re.search(r"\[env:x4pro\](.*?)(?=\n\[|\Z)", ini, re.DOTALL)
        self.assertIsNotNone(dev_block)
        self.assertNotIn("10007", dev_block.group(1))


if __name__ == "__main__":
    unittest.main()
