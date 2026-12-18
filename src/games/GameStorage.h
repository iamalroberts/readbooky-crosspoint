#pragma once

// Offline local save & SD asset layer for CrossPoint Games.
// Strictly isolated from ReadBookY networking, Wi-Fi, BLE, and /.readbooky/.
// All saves live in /.crosspoint/games/<game>.json with atomic temp->flush->close->replace.
// Optional SD assets live in /.crosspoint/games/assets/<game>/.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace games {

constexpr const char* kGamesSaveDir = "/.crosspoint/games";
constexpr const char* kGamesAssetDir = "/.crosspoint/games/assets";
constexpr size_t kMaxGameSaveBytes = 32U * 1024U;
constexpr size_t kMaxGameAssetBytes = 96U * 1024U;

// Injectable filesystem hooks so atomic writes, corrupt-save quarantine, and cross-game
// isolation can be unit-tested deterministically on the host without ESP32 hardware.
struct SaveFsOps {
  std::function<bool(const std::string& dir)> ensureDir;
  std::function<bool(const std::string& path)> exists;
  std::function<bool(const std::string& path, const std::string& content)> writeFile;
  std::function<bool(const std::string& from, const std::string& to)> replaceFile;
  std::function<bool(const std::string& path)> removeFile;
  std::function<bool(const std::string& path, size_t maxBytes, std::string& out)> readFile;
};

// Validates a game identifier (lowercase letters/digits/underscore/hyphen only, no path traversal).
bool isValidGameId(const std::string& gameId);

// Builds /.crosspoint/games/<gameId>.json (or custom root for host tests).
std::string buildSavePath(const std::string& gameId, const std::string& rootDir = kGamesSaveDir);
std::string buildAssetPath(const std::string& relativePath, const std::string& assetRoot = kGamesAssetDir);

// Pure host-testable save manager operating through SaveFsOps.
class GameSaveStore {
 public:
  GameSaveStore(std::string rootDir, SaveFsOps ops);

  bool hasSave(const std::string& gameId) const;
  bool saveAtomic(const std::string& gameId, const std::string& json) const;
  bool loadRaw(const std::string& gameId, std::string& outJson) const;
  // Quarantine a corrupt save by renaming <id>.json -> <id>.json.corrupt (preserving evidence
  // without crashing or touching any other game's save).
  bool quarantineCorrupt(const std::string& gameId) const;
  bool removeSave(const std::string& gameId) const;

 private:
  std::string rootDir_;
  SaveFsOps ops_;
};

// Lightweight JSON key/value extraction helpers (pure C++17, zero heap bloat, no ArduinoJson
// dependency required in freestanding game core headers).
std::string jsonEscape(const std::string& s);
bool jsonGetInt64(const std::string& json, const char* key, int64_t& out);
bool jsonGetInt(const std::string& json, const char* key, int& out);
bool jsonGetUint32(const std::string& json, const char* key, uint32_t& out);
bool jsonGetBool(const std::string& json, const char* key, bool& out);
bool jsonGetString(const std::string& json, const char* key, std::string& out);
std::string bytesToHex(const uint8_t* data, size_t len);
bool hexToBytes(const std::string& hex, uint8_t* out, size_t expectedLen);

// Hardware-backed (ESP32) convenience wrappers using CrossPoint's HalStorage & HalMemory.
// On host builds these provide deterministic stubs or operate on a configured host root.
uint32_t nextHardwareSeed();

#if defined(ESP_PLATFORM)
struct GameHeapSnapshot {
  uint32_t internalFree = 0;
  uint32_t largestInternalBlock = 0;
  uint32_t psramFree = 0;
};

GameHeapSnapshot captureGameHeap();
void logGameHeap(const char* gameTag, const char* phase, const GameHeapSnapshot& snap);

bool hasGameSave(const std::string& gameId);
bool saveGameJson(const std::string& gameId, const std::string& json);
bool loadGameJson(const std::string& gameId, std::string& outJson);
bool quarantineCorruptGameSave(const std::string& gameId);
bool deleteGameSave(const std::string& gameId);
bool loadGameAssetText(const std::string& relativeAssetPath, std::string& out,
                       size_t maxBytes = kMaxGameAssetBytes);
#endif

}  // namespace games
