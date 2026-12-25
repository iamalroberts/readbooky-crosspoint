import pathlib
import re
import unittest

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent


class ReadBookYBookPagesIntegrationTest(unittest.TestCase):
    def test_settings_default_and_persistence(self):
        hdr = (REPO_ROOT / "src/CrossPointSettings.h").read_text(encoding="utf-8")
        cpp = (REPO_ROOT / "src/CrossPointSettings.cpp").read_text(encoding="utf-8")

        self.assertIn("READBOOKY_PROGRESS_PAGES = 0", hdr)
        self.assertIn("READBOOKY_PROGRESS_PERCENT = 1", hdr)
        self.assertIn("uint8_t readbookyProgressDisplay = READBOOKY_PROGRESS_PAGES;", hdr)
        self.assertIn('doc["readbookyProgressDisplay"] = readbookyProgressDisplay;', cpp)
        self.assertIn('if (doc["readbookyProgressDisplay"].is<uint8_t>())', cpp)

    def test_readbooky_settings_activity_exposes_progress_display(self):
        src = (REPO_ROOT / "src/activities/readbooky/ReadBookYSettingsActivity.cpp").read_text(encoding="utf-8")
        self.assertIn("ROW_PROGRESS_DISPLAY", src)
        self.assertIn('"Progress Display"', src)
        self.assertIn('"Page Numbers"', src)
        self.assertIn('"Percent"', src)
        self.assertIn("SETTINGS.readbookyProgressDisplay", src)

    def test_section_validates_render_spec_for_cached_page_count(self):
        hdr = (REPO_ROOT / "lib/Epub/Epub/Section.h").read_text(encoding="utf-8")
        cpp = (REPO_ROOT / "lib/Epub/Epub/Section.cpp").read_text(encoding="utf-8")
        self.assertIn("getCachedPageCount(const ReaderRenderSpec& spec) const;", hdr)
        self.assertIn("static uint8_t sectionFileVersion();", hdr)
        self.assertIn("spec.paragraphIndentSpaces != fileParagraphIndentSpaces", cpp)
        self.assertIn("spec.viewportWidth != fileViewportWidth", cpp)

    def test_reader_integration_and_non_readbooky_isolation(self):
        reader_h = (REPO_ROOT / "src/activities/reader/EpubReaderActivity.h").read_text(encoding="utf-8")
        reader_cpp = (REPO_ROOT / "src/activities/reader/EpubReaderActivity.cpp").read_text(encoding="utf-8")
        theme_cpp = (REPO_ROOT / "src/components/themes/BaseTheme.cpp").read_text(encoding="utf-8")

        self.assertIn("readbooky::BookPageMap readbookyBookPages_;", reader_h)
        self.assertIn("syncReadBookYBookPageMap(renderSpec);", reader_cpp)
        self.assertIn("idleReadBookYBookPaginationTick();", reader_cpp)
        self.assertIn("abandonReadBookYBgPagination();", reader_cpp)
        self.assertIn("rby_page_counts.bin", reader_cpp)
        self.assertIn("const char* progressTextOverride", theme_cpp)

        # Non-ReadBooky books keep upstream drawStatusBar path (override empty -> nullptr)
        self.assertIn("if (isReadBookYBook_ && (sb.showBookProgressPercent || sb.showChapterPageCount))", reader_cpp)

    def test_visual_page_numbers_never_enter_readbooky_sync_or_progress_api(self):
        sync_h = (REPO_ROOT / "src/readbooky/ReadBookYSync.h").read_text(encoding="utf-8")
        sync_cpp = (REPO_ROOT / "src/readbooky/ReadBookYSync.cpp").read_text(encoding="utf-8")
        client_cpp = (REPO_ROOT / "src/readbooky/ReadBookYClient.cpp").read_text(encoding="utf-8")
        outbox_cpp = (REPO_ROOT / "src/readbooky/ReadBookYOutbox.cpp").read_text(encoding="utf-8")

        for name, content in [
            ("ReadBookYSync.h", sync_h),
            ("ReadBookYSync.cpp", sync_cpp),
            ("ReadBookYClient.cpp", client_cpp),
            ("ReadBookYOutbox.cpp", outbox_cpp),
        ]:
            self.assertNotIn("BookPageMap", content, f"{name} must not depend on display-only visual pages")
            self.assertNotIn("readbookyBookPages", content, f"{name} must not depend on display-only visual pages")
            self.assertNotIn("readbookyProgressDisplay", content, f"{name} must not sync display-only setting")
            self.assertNotIn("rby_page_counts", content, f"{name} must not sync derived page cache")

    def test_firmware_version_bumped_for_release_only(self):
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
