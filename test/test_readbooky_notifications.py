"""Static architecture, privacy, ASCII, isolation, and version checks for ReadBookY Notifications."""

import re
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]


class ReadBookyNotificationsIntegrationTests(unittest.TestCase):
    def test_notification_files_exist_and_are_pure_ascii(self):
        files = [
            REPO_ROOT / "src" / "readbooky" / "ReadBookYNotifications.h",
            REPO_ROOT / "src" / "readbooky" / "ReadBookYNotifications.cpp",
            REPO_ROOT / "src" / "activities" / "readbooky" / "ReadBookYNotificationsActivity.h",
            REPO_ROOT / "src" / "activities" / "readbooky" / "ReadBookYNotificationsActivity.cpp",
        ]
        for path in files:
            self.assertTrue(path.is_file(), f"Missing {path.name}")
            raw = path.read_bytes()
            non_ascii = [b for b in raw if b >= 0x80]
            self.assertEqual(len(non_ascii), 0, f"Non-ASCII byte(s) in {path.relative_to(REPO_ROOT)}")

    def test_notification_error_codes_and_storage_paths_centralized(self):
        cfg = (REPO_ROOT / "src" / "readbooky" / "ReadBookYConfig.h").read_text(encoding="utf-8")
        self.assertIn('/.readbooky/notifications', cfg)
        self.assertIn('/.readbooky/notifications/items.json', cfg)
        self.assertIn('/.readbooky/notifications/state.json', cfg)

        err_cpp = (REPO_ROOT / "src" / "readbooky" / "ReadBookYErrors.cpp").read_text(encoding="utf-8")
        for code in ("RBY-NOTIF-701", "RBY-NOTIF-702", "RBY-NOTIF-703", "RBY-NOTIF-704"):
            self.assertIn(code, err_cpp)

    def test_no_notification_body_text_logged_on_device(self):
        notif_cpp = (REPO_ROOT / "src" / "readbooky" / "ReadBookYNotifications.cpp").read_text(encoding="utf-8")
        diag_cpp = (REPO_ROOT / "src" / "readbooky" / "ReadBookYDiagnostics.cpp").read_text(encoding="utf-8")
        for line in (notif_cpp + "\n" + diag_cpp).splitlines():
            if "READBOOKY_LOG." in line or "LOG_INF(" in line or "LOG_ERR(" in line:
                self.assertNotIn("preview", line)
                self.assertNotIn("lastCommentText", line)
                self.assertNotIn("item.title", line)

    def test_notification_sync_failure_cannot_fail_core_social_sync(self):
        sync_cpp = (REPO_ROOT / "src" / "readbooky" / "ReadBookYSync.cpp").read_text(encoding="utf-8")
        m = re.search(r"bool ReadBookYSync::syncAllNow\([\s\S]*?\n\}", sync_cpp)
        self.assertIsNotNone(m)
        body = m.group(0)
        self.assertIn("READBOOKY_NOTIFS.syncNotificationsNow", body)
        # Must NOT assign `allOk = false` on notification failure
        self.assertNotRegex(body, r"if\s*\(\s*!READBOOKY_NOTIFS\.syncNotificationsNow[\s\S]{0,120}allOk\s*=\s*false")

    def test_notification_passage_jump_uses_non_sequential_jump_reason(self):
        reader_cpp = (REPO_ROOT / "src" / "activities" / "reader" / "EpubReaderActivity.cpp").read_text(encoding="utf-8")
        m = re.search(r"void EpubReaderActivity::applyPendingReadBookYOpenJump\(\)[\s\S]*?\n\}", reader_cpp)
        self.assertIsNotNone(m)
        body = m.group(0)
        self.assertIn('readbookyNavReason_ = "jump";', body)
        self.assertNotIn('"sequential"', body)

    def test_unread_indicators_activity_and_diagnostics_wired(self):
        home_cpp = (REPO_ROOT / "src" / "activities" / "home" / "HomeActivity.cpp").read_text(encoding="utf-8")
        grid_cpp = (REPO_ROOT / "src" / "components" / "CoverGridHomeUi.cpp").read_text(encoding="utf-8")
        rby_home = (REPO_ROOT / "src" / "activities" / "readbooky" / "ReadBookYHomeActivity.cpp").read_text(encoding="utf-8")
        rby_lib = (REPO_ROOT / "src" / "activities" / "readbooky" / "ReadBookYLibraryActivity.cpp").read_text(encoding="utf-8")
        diag_act = (REPO_ROOT / "src" / "activities" / "readbooky" / "ReadBookYDiagnosticsActivity.cpp").read_text(encoding="utf-8")
        notif_act = (REPO_ROOT / "src" / "activities" / "readbooky" / "ReadBookYNotificationsActivity.cpp").read_text(encoding="utf-8")

        self.assertIn("READBOOKY_NOTIFS.totalUnreadCount()", home_cpp)
        self.assertIn("readbookyUnreadCount", grid_cpp)
        self.assertIn("ReadBookYNotificationsActivity", rby_home)
        self.assertIn("SYNC COMPLETE", rby_home)
        self.assertIn("unreadCountForJourney", rby_lib)
        self.assertIn("Notifs: ", diag_act)
        self.assertIn("ReadBookYDiscussionActivity", notif_act)
        self.assertIn("setPendingReadBookYJump", notif_act)
        # Activity screen must NEVER mark notifications read inside onEnter()
        on_enter = re.search(r"void ReadBookYNotificationsActivity::onEnter\(\)[\s\S]*?\n\}", notif_act)
        self.assertIsNotNone(on_enter)
        self.assertNotIn("markReadLocal", on_enter.group(0))
        self.assertNotIn("markAllReadLocal", on_enter.group(0))

    def test_release_version_is_1_2_0_and_dev_env_preserved(self):
        ini = (REPO_ROOT / "platformio.ini").read_text(encoding="utf-8")
        rel_match = re.search(r"\[env:x4pro-readbooky-release\](.*?)(?=\n\[env:|\Z)", ini, re.S)
        dev_match = re.search(r"\[env:x4pro\](.*?)(?=\n\[env:|\Z)", ini, re.S)
        self.assertIsNotNone(rel_match)
        self.assertIsNotNone(dev_match)
        self.assertIn('-DREADBOOKY_FIRMWARE_VERSION=\\"1.3.0\\"', rel_match.group(1))
        self.assertIn("-DREADBOOKY_FIRMWARE_VERSION_CODE=10300", rel_match.group(1))
        self.assertIn('-DREADBOOKY_FIRMWARE_VERSION=\\"1.0.0-dev\\"', dev_match.group(1))
        self.assertIn("-DREADBOOKY_FIRMWARE_VERSION_CODE=0", dev_match.group(1))


if __name__ == "__main__":
    unittest.main()
