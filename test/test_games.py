"""Static architecture, network isolation, licensing, and version checks for offline Games."""

import re
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
GAMES_DIRS = [
    REPO_ROOT / "src" / "games",
    REPO_ROOT / "src" / "activities" / "games",
]


def iter_game_sources():
    for d in GAMES_DIRS:
        for path in sorted(d.rglob("*")):
            if path.is_file() and path.suffix in {".h", ".hpp", ".c", ".cpp"}:
                yield path


def strip_cpp_comments(source: str) -> str:
    # Strip /* ... */ and // ... comments while keeping string literals intact.
    source = re.sub(r"/\*.*?\*/", "", source, flags=re.DOTALL)
    return re.sub(r"//[^\n]*", "", source)


class GamesIsolationAndComplianceTest(unittest.TestCase):
    def test_all_ten_game_engines_and_activities_exist(self):
        expected_activities = [
            "GamesActivity.cpp",
            "GameUiHelpers.cpp",
            "Game2048Activity.cpp",
            "MinesweeperActivity.cpp",
            "SudokuActivity.cpp",
            "WordleActivity.cpp",
            "PicrossActivity.cpp",
            "ConnectFourActivity.cpp",
            "OthelloActivity.cpp",
            "CheckersActivity.cpp",
            "SolitaireActivity.cpp",
            "ChessActivity.cpp",
        ]
        act_dir = REPO_ROOT / "src" / "activities" / "games"
        for name in expected_activities:
            self.assertTrue((act_dir / name).is_file(), f"Missing activity {name}")

    def test_zero_network_wifi_ble_firebase_or_readbooky_dependencies(self):
        forbidden_patterns = [
            (r"#include\s*[<\"].*WiFi", "WiFi include"),
            (r"#include\s*[<\"].*esp_wifi", "esp_wifi include"),
            (r"#include\s*[<\"].*esp_http_client", "esp_http_client include"),
            (r"#include\s*[<\"].*esp_tls", "esp_tls include"),
            (r"#include\s*[<\"].*NimBLE", "NimBLE include"),
            (r"#include\s*[<\"].*BlePageTurner", "BlePageTurner include"),
            (r"#include\s*[<\"].*BleKeyboardHost", "BleKeyboardHost include"),
            (r"#include\s*[<\"].*ReadBookY", "ReadBookY include"),
            (r"\bWiFi\.", "WiFi API call"),
            (r"\besp_wifi_", "esp_wifi call"),
            (r"\besp_http_client_", "esp_http_client call"),
            (r"\bReadBookYClient\b", "ReadBookYClient reference"),
            (r"\bReadBookYSync\b", "ReadBookYSync reference"),
            (r"\bReadBookYAuth\b", "ReadBookYAuth reference"),
            (r"\bReadBookYOutbox\b", "ReadBookYOutbox reference"),
            (r"\bReadBookYPage\b", "ReadBookYPage reference"),
            (r"\bReadBookYOta\b", "ReadBookYOta reference"),
            (r"/\.readbooky", "/.readbooky path access"),
            (r"firebase", "Firebase reference"),
        ]
        for path in iter_game_sources():
            text = strip_cpp_comments(path.read_text(encoding="utf-8"))
            for pattern, label in forbidden_patterns:
                m = re.search(pattern, text, re.IGNORECASE)
                self.assertIsNone(
                    m,
                    f"Forbidden {label} found in {path.relative_to(REPO_ROOT)}: {m.group(0) if m else ''}",
                )

    def test_game_storage_uses_crosspoint_games_paths_and_atomic_replace(self):
        hdr = strip_cpp_comments((REPO_ROOT / "src" / "games" / "GameStorage.h").read_text(encoding="utf-8"))
        cpp = strip_cpp_comments((REPO_ROOT / "src" / "games" / "GameStorage.cpp").read_text(encoding="utf-8"))
        self.assertIn('/.crosspoint/games', hdr)
        self.assertIn('/.crosspoint/games/assets', hdr)
        self.assertNotIn('/.readbooky', hdr)
        self.assertNotIn('/.readbooky', cpp)
        self.assertIn("replaceFile", cpp)
        self.assertIn(".corrupt", cpp)

    def test_all_game_sources_are_pure_ascii(self):
        for path in iter_game_sources():
            raw = path.read_bytes()
            non_ascii = [b for b in raw if b >= 0x80]
            self.assertEqual(
                len(non_ascii),
                0,
                f"Non-ASCII byte(s) found in {path.relative_to(REPO_ROOT)} (unsafe for built-in e-ink fonts)",
            )

    def test_large_game_states_are_heap_allocated_and_freed_on_exit(self):
        chess_cpp = (REPO_ROOT / "src" / "activities" / "games" / "ChessActivity.cpp").read_text(encoding="utf-8")
        self.assertIn("makeUniqueNoThrow<chess::MoveList>", chess_cpp)
        self.assertIn("makeUniqueNoThrow<chess::SearchBuffers>", chess_cpp)
        self.assertIn("legalMoves_.reset()", chess_cpp)
        self.assertIn("searchBuffers_.reset()", chess_cpp)

        sudoku_cpp = (REPO_ROOT / "src" / "activities" / "games" / "SudokuActivity.cpp").read_text(encoding="utf-8")
        self.assertIn("makeUniqueNoThrow<sudoku::Game>", sudoku_cpp)
        self.assertIn("makeUniqueNoThrow<sudoku::Workspace>", sudoku_cpp)
        self.assertIn("game_.reset()", sudoku_cpp)

        sol_cpp = (REPO_ROOT / "src" / "activities" / "games" / "SolitaireActivity.cpp").read_text(encoding="utf-8")
        self.assertIn("makeUniqueNoThrow<solitaire::Game>", sol_cpp)
        self.assertIn("game_.reset()", sol_cpp)

    def test_games_hub_and_home_wiring(self):
        home_h = (REPO_ROOT / "src" / "activities" / "home" / "HomeActivity.h").read_text(encoding="utf-8")
        home_cpp = (REPO_ROOT / "src" / "activities" / "home" / "HomeActivity.cpp").read_text(encoding="utf-8")
        act_mgr = (REPO_ROOT / "src" / "activities" / "ActivityManager.cpp").read_text(encoding="utf-8")
        hub_cpp = (REPO_ROOT / "src" / "activities" / "games" / "GamesActivity.cpp").read_text(encoding="utf-8")
        self.assertIn("GAMES", home_h)
        self.assertIn("goToGames", home_cpp)
        self.assertIn("GamesActivity", act_mgr)
        for cls in [
            "Game2048Activity",
            "MinesweeperActivity",
            "SudokuActivity",
            "WordleActivity",
            "PicrossActivity",
            "ConnectFourActivity",
            "OthelloActivity",
            "CheckersActivity",
            "SolitaireActivity",
            "ChessActivity",
        ]:
            self.assertIn(cls, hub_cpp, f"{cls} not wired into GamesActivity")

    def test_third_party_attributions_present_and_non_redistributable_picross_excluded(self):
        borrowed = (REPO_ROOT / "licenses" / "borrowed-code.txt").read_text(encoding="utf-8")
        fonts = (REPO_ROOT / "licenses" / "fonts.txt").read_text(encoding="utf-8")
        self.assertIn("ca367cb886ab1faad432d973d81d8580a68ac5be", borrowed)
        self.assertIn("395b54d1194f9f5583f974a632e5b89174c9aaf0", borrowed)
        self.assertIn("Gabriele Cirulli", borrowed)
        self.assertIn("Maurizio Monge", borrowed)
        self.assertIn("Kevin Atkinson", borrowed)
        self.assertIn("Noto Sans Symbols 2", fonts)
        self.assertFalse((REPO_ROOT / "src" / "games" / "PicrossPuzzles.h").exists())

    def test_release_version_is_1_2_0_and_dev_env_preserved(self):
        ini = (REPO_ROOT / "platformio.ini").read_text(encoding="utf-8")
        rel_match = re.search(r"\[env:x4pro-readbooky-release\](.*?)(?=\n\[env:|\Z)", ini, re.S)
        dev_match = re.search(r"\[env:x4pro\](.*?)(?=\n\[env:|\Z)", ini, re.S)
        self.assertIsNotNone(rel_match)
        self.assertIsNotNone(dev_match)
        self.assertIn('-DREADBOOKY_FIRMWARE_VERSION=\\"1.2.0\\"', rel_match.group(1))
        self.assertIn("-DREADBOOKY_FIRMWARE_VERSION_CODE=10200", rel_match.group(1))
        self.assertIn('-DREADBOOKY_FIRMWARE_VERSION=\\"1.0.0-dev\\"', dev_match.group(1))
        self.assertIn("-DREADBOOKY_FIRMWARE_VERSION_CODE=0", dev_match.group(1))


if __name__ == "__main__":
    unittest.main()
