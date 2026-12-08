#!/usr/bin/env python3
"""Static and integration verification tests for the X4 Pro ReadBooky Notebook."""

from pathlib import Path
import re
import unittest

REPO_ROOT = Path(__file__).resolve().parent.parent


class ReadBookyNotebookIntegrationTests(unittest.TestCase):
    def test_reader_menu_exposes_notebook_for_readbooky_books_only(self):
        menu_h = (REPO_ROOT / "src/activities/reader/EpubReaderMenuActivity.h").read_text(encoding="utf-8")
        menu_cpp = (REPO_ROOT / "src/activities/reader/EpubReaderMenuActivity.cpp").read_text(encoding="utf-8")
        english_yaml = (REPO_ROOT / "lib/I18n/translations/english.yaml").read_text(encoding="utf-8")

        self.assertIn("READBOOKY_NOTEBOOK", menu_h)
        self.assertIn('STR_READBOOKY_NOTEBOOK: "Notebook"', english_yaml)

        # Ensure MAX_MENU_ITEMS covers the added ReadBooky menu item.
        match = re.search(r"#ifdef ENABLE_READBOOKY\s+static constexpr size_t MAX_MENU_ITEMS = (\d+);", menu_h)
        self.assertIsNotNone(match, "Expected MAX_MENU_ITEMS under ENABLE_READBOOKY")
        self.assertGreaterEqual(int(match.group(1)), 23)

        # Ensure READBOOKY_NOTEBOOK is added strictly inside `if (isReadBookYBook)`.
        block = re.search(r"#ifdef ENABLE_READBOOKY\s+if \(isReadBookYBook\)\s*\{([^}]+)\}", menu_cpp, re.DOTALL)
        self.assertIsNotNone(block, "Expected ReadBooky-only menu item block")
        self.assertIn("MenuAction::READBOOKY_NOTEBOOK", block.group(1))
        self.assertIn("StrId::STR_READBOOKY_NOTEBOOK", block.group(1))

    def test_epub_reader_wires_notebook_jump_and_preserves_highlight_actions(self):
        reader_cpp = (REPO_ROOT / "src/activities/reader/EpubReaderActivity.cpp").read_text(encoding="utf-8")

        self.assertIn('#include "activities/readbooky/ReadBookYNotebookActivity.h"', reader_cpp)
        self.assertIn("case EpubReaderMenuActivity::MenuAction::READBOOKY_NOTEBOOK:", reader_cpp)
        self.assertIn("openReadBookYNotebook();", reader_cpp)

        # Verify Go to Passage routes through applyProgressChange with spine bounds check.
        fn_match = re.search(r"void EpubReaderActivity::openReadBookYNotebook\(\)\s*\{(.*?)\n\}", reader_cpp, re.DOTALL)
        self.assertIsNotNone(fn_match, "Expected openReadBookYNotebook implementation")
        fn_body = fn_match.group(1)
        self.assertIn("ProgressChangeResult", fn_body)
        self.assertIn("epub->getSpineItemsCount()", fn_body)
        self.assertIn("applyProgressChange(*progress)", fn_body)

        # Verify applyProgressChange tags navigation reason as "jump" so trusted progress never advances.
        apply_match = re.search(r"void EpubReaderActivity::applyProgressChange\([^)]*\)\s*\{(.*?)\n\}", reader_cpp, re.DOTALL)
        self.assertIsNotNone(apply_match)
        self.assertIn('readbookyNavReason_ = "jump";', apply_match.group(1))

        # Verify existing passage-specific highlight actions are preserved intact.
        hl_match = re.search(r"void EpubReaderActivity::openReadBookYHighlightActions\([^)]*\)\s*\{(.*?)\n\}", reader_cpp, re.DOTALL)
        self.assertIsNotNone(hl_match)
        for label in ('"View Discussion"', '"Ask Page"', '"Make Public"', '"Make Private"', '"Delete Highlight"'):
            self.assertIn(label, hl_match.group(1))

    def test_notebook_is_strictly_offline_and_ascii_safe(self):
        for rel in (
            "src/readbooky/ReadBookYNotebook.h",
            "src/readbooky/ReadBookYNotebook.cpp",
            "src/activities/readbooky/ReadBookYNotebookActivity.h",
            "src/activities/readbooky/ReadBookYNotebookActivity.cpp",
        ):
            src = (REPO_ROOT / rel).read_text(encoding="utf-8")
            # Zero Wi-Fi or direct HTTP dependencies in Notebook.
            for forbidden in ("WiFi", "ReadBookYClient", "HTTPClient", "syncJourneyNow"):
                self.assertNotIn(forbidden, src, f"Notebook file {rel} must stay offline-first (found {forbidden})")
            # Every byte in Notebook source files must be pure ASCII (prevents unsupported e-ink glyphs).
            for idx, ch in enumerate(src):
                self.assertLess(ord(ch), 128, f"Non-ASCII character U+{ord(ch):04X} found in {rel} at offset {idx}")

    def test_notebook_activity_reuses_discussion_and_page_activities(self):
        act_cpp = (REPO_ROOT / "src/activities/readbooky/ReadBookYNotebookActivity.cpp").read_text(encoding="utf-8")
        self.assertIn("ReadBookYDiscussionActivity", act_cpp)
        self.assertIn("ReadBookYPageActivity", act_cpp)
        self.assertIn('"Go to Passage"', act_cpp)
        self.assertIn('"View Discussion"', act_cpp)
        self.assertIn('"Ask Page"', act_cpp)
        self.assertIn('"Unpositioned"', act_cpp)
        self.assertIn("reloadNotebook(/*resetNav=*/false)", act_cpp)

    def test_sync_captures_participants_for_notebook_owner_names(self):
        models_h = (REPO_ROOT / "src/readbooky/ReadBookYModels.h").read_text(encoding="utf-8")
        storage_cpp = (REPO_ROOT / "src/readbooky/ReadBookYStorage.cpp").read_text(encoding="utf-8")
        sync_cpp = (REPO_ROOT / "src/readbooky/ReadBookYSync.cpp").read_text(encoding="utf-8")

        self.assertIn("participants;", models_h)
        self.assertIn('doc["participants"]', storage_cpp)
        self.assertIn('snapObj["participants"]', sync_cpp)

    def test_mine_filter_formats_only_signed_in_user_annotations(self):
        nb_h = (REPO_ROOT / "src/readbooky/ReadBookYNotebook.h").read_text(encoding="utf-8")
        nb_cpp = (REPO_ROOT / "src/readbooky/ReadBookYNotebook.cpp").read_text(encoding="utf-8")
        self.assertIn("myPreviewComment", nb_h)
        self.assertIn("myPreviewIsReply", nb_h)
        self.assertIn("myCommentCount()", nb_h)
        self.assertIn("if (filter == NotebookFilter::Mine)", nb_cpp)
        self.assertIn("entry.myPreviewComment", nb_cpp)

    def test_release_version_is_1_0_7_and_dev_env_preserved(self):
        ini = (REPO_ROOT / "platformio.ini").read_text(encoding="utf-8")
        rel_match = re.search(r"\[env:x4pro-readbooky-release\](.*?)(?:\n\[env:|\Z)", ini, re.DOTALL)
        self.assertIsNotNone(rel_match)
        self.assertIn('-DREADBOOKY_FIRMWARE_VERSION=\\"1.0.7\\"', rel_match.group(1))
        self.assertIn("-DREADBOOKY_FIRMWARE_VERSION_CODE=10007", rel_match.group(1))

        dev_match = re.search(r"\[env:x4pro\](.*?)(?:\n\[env:|\Z)", ini, re.DOTALL)
        self.assertIsNotNone(dev_match)
        self.assertNotIn("READBOOKY_FIRMWARE_VERSION_CODE=10007", dev_match.group(1))


if __name__ == "__main__":
    unittest.main()
