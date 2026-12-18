#include "GameStorage.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#if defined(ESP_PLATFORM)
#include <HalMemory.h>
#include <HalStorage.h>
#include <Logging.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#endif

namespace games {

namespace {

int hexNibble(const char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
  if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
  return -1;
}

bool findJsonValueStart(const std::string& json, const char* key, size_t& posOut) {
  if (!key || key[0] == '\0') return false;
  const std::string needle = std::string("\"") + key + "\"";
  size_t at = 0;
  while (true) {
    at = json.find(needle, at);
    if (at == std::string::npos) return false;
    size_t colon = at + needle.size();
    while (colon < json.size() && (json[colon] == ' ' || json[colon] == '\t' || json[colon] == '\n' ||
                                   json[colon] == '\r')) {
      ++colon;
    }
    if (colon < json.size() && json[colon] == ':') {
      size_t val = colon + 1;
      while (val < json.size() &&
             (json[val] == ' ' || json[val] == '\t' || json[val] == '\n' || json[val] == '\r')) {
        ++val;
      }
      if (val < json.size()) {
        posOut = val;
        return true;
      }
      return false;
    }
    at += needle.size();
  }
}

}  // namespace

bool isValidGameId(const std::string& gameId) {
  if (gameId.empty() || gameId.size() > 32) return false;
  for (const unsigned char c : gameId) {
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) {
      return false;
    }
  }
  return true;
}

std::string buildSavePath(const std::string& gameId, const std::string& rootDir) {
  if (!isValidGameId(gameId)) return "";
  return rootDir + "/" + gameId + ".json";
}

std::string buildAssetPath(const std::string& relativePath, const std::string& assetRoot) {
  if (relativePath.empty() || relativePath.find("..") != std::string::npos) return "";
  std::string rel = relativePath;
  while (!rel.empty() && (rel.front() == '/' || rel.front() == '\\')) rel.erase(rel.begin());
  if (rel.empty()) return "";
  return assetRoot + "/" + rel;
}

GameSaveStore::GameSaveStore(std::string rootDir, SaveFsOps ops)
    : rootDir_(std::move(rootDir)), ops_(std::move(ops)) {}

bool GameSaveStore::hasSave(const std::string& gameId) const {
  const std::string path = buildSavePath(gameId, rootDir_);
  if (path.empty() || !ops_.exists) return false;
  return ops_.exists(path);
}

bool GameSaveStore::saveAtomic(const std::string& gameId, const std::string& json) const {
  if (json.empty() || json.size() > kMaxGameSaveBytes) return false;
  const std::string path = buildSavePath(gameId, rootDir_);
  if (path.empty() || !ops_.ensureDir || !ops_.writeFile || !ops_.replaceFile) return false;
  if (!ops_.ensureDir(rootDir_)) return false;

  const std::string tmpPath = path + ".tmp";
  if (!ops_.writeFile(tmpPath, json)) {
    if (ops_.removeFile) ops_.removeFile(tmpPath);
    return false;
  }
  if (!ops_.replaceFile(tmpPath, path)) {
    if (ops_.removeFile) ops_.removeFile(tmpPath);
    return false;
  }
  return true;
}

bool GameSaveStore::loadRaw(const std::string& gameId, std::string& outJson) const {
  outJson.clear();
  const std::string path = buildSavePath(gameId, rootDir_);
  if (path.empty() || !ops_.exists || !ops_.readFile) return false;
  if (!ops_.exists(path)) return false;
  return ops_.readFile(path, kMaxGameSaveBytes, outJson) && !outJson.empty();
}

bool GameSaveStore::quarantineCorrupt(const std::string& gameId) const {
  const std::string path = buildSavePath(gameId, rootDir_);
  if (path.empty() || !ops_.exists || !ops_.exists(path)) return false;
  const std::string corruptPath = path + ".corrupt";
  if (ops_.replaceFile && ops_.replaceFile(path, corruptPath)) {
    return true;
  }
  if (ops_.removeFile) {
    return ops_.removeFile(path);
  }
  return false;
}

bool GameSaveStore::removeSave(const std::string& gameId) const {
  const std::string path = buildSavePath(gameId, rootDir_);
  if (path.empty() || !ops_.exists || !ops_.removeFile) return false;
  if (!ops_.exists(path)) return true;
  return ops_.removeFile(path);
}

std::string jsonEscape(const std::string& s) {
  std::string out;
  out.reserve(s.size() + 8);
  for (const unsigned char c : s) {
    if (c == '"' || c == '\\') {
      out.push_back('\\');
      out.push_back(static_cast<char>(c));
    } else if (c == '\n') {
      out += "\\n";
    } else if (c == '\r') {
      out += "\\r";
    } else if (c == '\t') {
      out += "\\t";
    } else if (c >= 0x20 && c <= 0x7E) {
      out.push_back(static_cast<char>(c));
    }
  }
  return out;
}

bool jsonGetInt64(const std::string& json, const char* key, int64_t& out) {
  size_t pos = 0;
  if (!findJsonValueStart(json, key, pos)) return false;
  const char* start = json.c_str() + pos;
  char* end = nullptr;
  const long long v = std::strtoll(start, &end, 10);
  if (end == start) return false;
  out = static_cast<int64_t>(v);
  return true;
}

bool jsonGetInt(const std::string& json, const char* key, int& out) {
  int64_t v = 0;
  if (!jsonGetInt64(json, key, v)) return false;
  out = static_cast<int>(v);
  return true;
}

bool jsonGetUint32(const std::string& json, const char* key, uint32_t& out) {
  size_t pos = 0;
  if (!findJsonValueStart(json, key, pos)) return false;
  const char* start = json.c_str() + pos;
  if (*start == '-') return false;
  char* end = nullptr;
  const unsigned long long v = std::strtoull(start, &end, 10);
  if (end == start) return false;
  out = static_cast<uint32_t>(v);
  return true;
}

bool jsonGetBool(const std::string& json, const char* key, bool& out) {
  size_t pos = 0;
  if (!findJsonValueStart(json, key, pos)) return false;
  if (json.compare(pos, 4, "true") == 0) {
    out = true;
    return true;
  }
  if (json.compare(pos, 5, "false") == 0) {
    out = false;
    return true;
  }
  int v = 0;
  if (jsonGetInt(json, key, v)) {
    out = (v != 0);
    return true;
  }
  return false;
}

bool jsonGetString(const std::string& json, const char* key, std::string& out) {
  out.clear();
  size_t pos = 0;
  if (!findJsonValueStart(json, key, pos)) return false;
  if (pos >= json.size() || json[pos] != '"') return false;
  ++pos;
  while (pos < json.size()) {
    const char c = json[pos++];
    if (c == '"') return true;
    if (c == '\\') {
      if (pos >= json.size()) return false;
      const char esc = json[pos++];
      if (esc == 'n') out.push_back('\n');
      else if (esc == 'r') out.push_back('\r');
      else if (esc == 't') out.push_back('\t');
      else out.push_back(esc);
    } else {
      out.push_back(c);
    }
  }
  return false;
}

std::string bytesToHex(const uint8_t* data, const size_t len) {
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(len * 2);
  for (size_t i = 0; i < len; ++i) {
    out.push_back(kHex[(data[i] >> 4) & 0x0F]);
    out.push_back(kHex[data[i] & 0x0F]);
  }
  return out;
}

bool hexToBytes(const std::string& hex, uint8_t* out, const size_t expectedLen) {
  if (!out || hex.size() != expectedLen * 2) return false;
  for (size_t i = 0; i < expectedLen; ++i) {
    const int hi = hexNibble(hex[i * 2]);
    const int lo = hexNibble(hex[i * 2 + 1]);
    if (hi < 0 || lo < 0) return false;
    out[i] = static_cast<uint8_t>((hi << 4) | lo);
  }
  return true;
}

uint32_t nextHardwareSeed() {
#if defined(ESP_PLATFORM)
  const uint32_t r = esp_random();
  return r != 0 ? r : 0x9E3779B9U;
#else
  static uint32_t s = 0x13579BDFU;
  s ^= s << 13;
  s ^= s >> 17;
  s ^= s << 5;
  return s != 0 ? s : 1U;
#endif
}

#if defined(ESP_PLATFORM)

namespace {

SaveFsOps makeEspStorageOps() {
  SaveFsOps ops;
  ops.ensureDir = [](const std::string& dir) {
    Storage.ensureDirectoryExists("/.crosspoint");
    return Storage.ensureDirectoryExists(dir.c_str());
  };
  ops.exists = [](const std::string& path) { return Storage.exists(path.c_str()); };
  ops.writeFile = [](const std::string& path, const std::string& content) {
    HalFile file;
    if (!Storage.openFileForWrite("GAMES", path, file)) {
      LOG_ERR("GAMES", "Failed opening save temp file: %s", path.c_str());
      return false;
    }
    size_t written = 0;
    const auto* bytes = reinterpret_cast<const uint8_t*>(content.data());
    while (written < content.size()) {
      const size_t chunk = std::min<size_t>(1024, content.size() - written);
      const size_t n = file.write(bytes + written, chunk);
      if (n == 0) {
        file.close();
        Storage.remove(path.c_str());
        LOG_ERR("GAMES", "Short write saving %s", path.c_str());
        return false;
      }
      written += n;
    }
    file.flush();
    file.close();
    return true;
  };
  ops.replaceFile = [](const std::string& from, const std::string& to) {
    return Storage.replaceFile(from.c_str(), to.c_str());
  };
  ops.removeFile = [](const std::string& path) { return Storage.remove(path.c_str()); };
  ops.readFile = [](const std::string& path, const size_t maxBytes, std::string& out) {
    return Storage.readFileToString("GAMES", path, maxBytes, out);
  };
  return ops;
}

GameSaveStore& espStore() {
  static GameSaveStore store(kGamesSaveDir, makeEspStorageOps());
  return store;
}

}  // namespace

GameHeapSnapshot captureGameHeap() {
  GameHeapSnapshot snap;
  const auto intHeap = HalMemory::getInternalHeap();
  snap.internalFree = static_cast<uint32_t>(intHeap.freeBytes);
  snap.largestInternalBlock = static_cast<uint32_t>(intHeap.largestBlockBytes);
  snap.psramFree = static_cast<uint32_t>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
  return snap;
}

void logGameHeap(const char* gameTag, const char* phase, const GameHeapSnapshot& snap) {
  LOG_INF("GAMES", "[%s] %s heap int=%uB blk=%uB psram=%uB", gameTag ? gameTag : "game",
          phase ? phase : "evt", static_cast<unsigned>(snap.internalFree),
          static_cast<unsigned>(snap.largestInternalBlock), static_cast<unsigned>(snap.psramFree));
}

bool hasGameSave(const std::string& gameId) { return espStore().hasSave(gameId); }

bool saveGameJson(const std::string& gameId, const std::string& json) {
  const bool ok = espStore().saveAtomic(gameId, json);
  if (!ok) {
    LOG_ERR("GAMES", "Atomic save failed for %s", gameId.c_str());
  }
  return ok;
}

bool loadGameJson(const std::string& gameId, std::string& outJson) {
  return espStore().loadRaw(gameId, outJson);
}

bool quarantineCorruptGameSave(const std::string& gameId) {
  LOG_ERR("GAMES", "Corrupt save detected for %s; quarantining to .corrupt and starting fresh", gameId.c_str());
  return espStore().quarantineCorrupt(gameId);
}

bool deleteGameSave(const std::string& gameId) { return espStore().removeSave(gameId); }

bool loadGameAssetText(const std::string& relativeAssetPath, std::string& out, const size_t maxBytes) {
  out.clear();
  const std::string path = buildAssetPath(relativeAssetPath, kGamesAssetDir);
  if (path.empty() || !Storage.exists(path.c_str())) return false;
  return Storage.readFileToString("GAMES", path, std::min(maxBytes, kMaxGameAssetBytes), out);
}

#endif  // ESP_PLATFORM

}  // namespace games
