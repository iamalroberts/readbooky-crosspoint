#include "ReadBookYSync.h"

#ifdef ENABLE_READBOOKY

#include <ArduinoJson.h>
#include <HalMemory.h>
#include <HalStorage.h>
#include <Logging.h>
#include <TrustedTime.h>
#include <WiFi.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <unordered_set>

#include "CrossPointSettings.h"
#include "RecentBooksStore.h"
#include "ReadBookYAnchors.h"
#include "ReadBookYAuth.h"
#include "ReadBookYClient.h"
#include "ReadBookYConfig.h"
#include "ReadBookYDiagnostics.h"
#include "ReadBookYJsonAlloc.h"
#include "ReadBookYLog.h"
#include "ReadBookYOta.h"
#include "ReadBookYOutbox.h"
#include "ReadBookYPage.h"
#include "ReadBookYStorage.h"
#include "util/Dictionary.h"
#include "util/DictionaryRegistry.h"

namespace readbooky {

namespace {

int64_t nowEpochMs() {
  const int64_t s = trustedtime::trustedNow();
  return s > 0 ? s * 1000LL : 0LL;
}

bool isNonSequentialReason(const std::string& reason) {
  return reason == "jump" || reason == "toc" || reason == "search" || reason == "bookmark" || reason == "footnote" ||
         reason == "external";
}

ReadBookYAnchor parseAnchorJson(JsonObjectConst o, const std::string& fallbackJourney,
                                const std::string& fallbackBook) {
  ReadBookYAnchor a;
  a.id = o["id"] | "";
  a.journeyId = o["journeyId"] | fallbackJourney;
  a.bookId = o["bookId"] | fallbackBook;
  a.scope = o["scope"] | "public";
  a.ownerUid = o["ownerUid"] | "";
  a.isPrivate = o["isPrivate"] | false;
  for (JsonVariantConst v : o["visibleTo"].as<JsonArrayConst>()) {
    if (v.is<const char*>()) a.visibleTo.emplace_back(v.as<const char*>());
  }
  a.spineIndex = o["spineIndex"] | 0;
  a.chapterHref = o["chapterHref"] | "";
  a.cfiRange = o["cfiRange"] | "";
  a.sourceStartOffset = o["sourceStartOffset"].isNull() ? UINT32_MAX : (o["sourceStartOffset"] | UINT32_MAX);
  a.sourceEndOffset = o["sourceEndOffset"].isNull() ? UINT32_MAX : (o["sourceEndOffset"] | UINT32_MAX);
  a.ordinal = o["ordinal"] | 0U;
  a.anchorText = o["anchorText"] | "";
  a.progressPercent = o["progressPercent"] | 0.0f;
  a.updatedAtMs = o["updatedAtMs"] | 0LL;
  a.lastCommentAtMs = o["lastCommentAtMs"] | 0LL;
  return a;
}

ReadBookYHighlight parseHighlightJson(JsonObjectConst o, const std::string& fallbackJourney,
                                      const std::string& fallbackBook) {
  ReadBookYHighlight h;
  h.id = o["id"] | "";
  h.anchorId = o["anchorId"] | "";
  h.journeyId = o["journeyId"] | fallbackJourney;
  h.bookId = o["bookId"] | fallbackBook;
  h.uid = o["uid"] | "";
  h.spineIndex = o["spineIndex"] | 0;
  h.chapterHref = o["chapterHref"] | "";
  h.cfiRange = o["cfiRange"] | "";
  h.sourceStartOffset = o["sourceStartOffset"].isNull() ? UINT32_MAX : (o["sourceStartOffset"] | UINT32_MAX);
  h.sourceEndOffset = o["sourceEndOffset"].isNull() ? UINT32_MAX : (o["sourceEndOffset"] | UINT32_MAX);
  h.ordinal = o["ordinal"] | 0U;
  h.selectedText = o["selectedText"] | "";
  h.contextBefore = o["contextBefore"] | "";
  h.contextAfter = o["contextAfter"] | "";
  h.color = o["color"] | "#999999";
  h.scope = o["scope"] | "public";
  h.isPrivate = o["isPrivate"] | false;
  for (JsonVariantConst v : o["visibleTo"].as<JsonArrayConst>()) {
    if (v.is<const char*>()) h.visibleTo.emplace_back(v.as<const char*>());
  }
  h.anchorResolution = o["anchorResolution"] | "exact";
  h.createdAtMs = o["createdAtMs"] | 0LL;
  h.updatedAtMs = o["updatedAtMs"] | 0LL;
  return h;
}

ReadBookYComment parseCommentJson(JsonObjectConst o, const std::string& fallbackJourney,
                                  const std::string& fallbackBook) {
  ReadBookYComment c;
  c.id = o["id"] | "";
  c.anchorId = o["anchorId"] | "";
  c.highlightId = o["highlightId"] | "";
  c.journeyId = o["journeyId"] | fallbackJourney;
  c.bookId = o["bookId"] | fallbackBook;
  c.uid = o["uid"] | "";
  c.authorName = o["authorName"] | "Reader";
  c.content = o["content"] | "";
  c.parentCommentId = o["parentCommentId"] | "";
  c.rootCommentId = o["rootCommentId"] | "";
  c.scope = o["scope"] | "public";
  c.isPrivate = o["isPrivate"] | false;
  for (JsonVariantConst v : o["visibleTo"].as<JsonArrayConst>()) {
    if (v.is<const char*>()) c.visibleTo.emplace_back(v.as<const char*>());
  }
  JsonObjectConst rx = o["reactions"].as<JsonObjectConst>();
  if (!rx.isNull()) {
    for (size_t k = 0; k < REACTION_COUNT; ++k) {
      for (JsonVariantConst v : rx[REACTION_KEYS[k]].as<JsonArrayConst>()) {
        if (v.is<const char*>()) c.reactions[k].emplace_back(v.as<const char*>());
      }
    }
  }
  c.createdAtMs = o["createdAtMs"] | 0LL;
  c.updatedAtMs = o["updatedAtMs"] | 0LL;
  return c;
}

template <typename T>
void upsertById(std::vector<T>& list, T&& item) {
  for (auto& existing : list) {
    if (existing.id == item.id) {
      existing = std::move(item);
      return;
    }
  }
  list.push_back(std::move(item));
}

template <typename T>
void removeById(std::vector<T>& list, const std::string& id) {
  list.erase(std::remove_if(list.begin(), list.end(), [&](const T& item) { return item.id == id; }), list.end());
}

struct BgSyncArg {
  std::string priorityJourneyId;
};

void parsePositionFromJson(JsonObjectConst posObj, ReadBookYPosition& pos) {
  if (posObj.isNull()) return;
  const uint32_t srvTrustedOrd = posObj["trustedOrdinal"] | 0U;
  if (srvTrustedOrd > 0) {
    pos.trustedOrdinal = srvTrustedOrd;
    pos.trustedPercent = posObj["trustedPercent"] | pos.trustedPercent;
    const std::string ch = posObj["trustedChapterTitle"] | "";
    if (!ch.empty()) pos.trustedChapterTitle = ch;
    const std::string src = posObj["trustedPositionSource"] | "";
    if (!src.empty()) pos.trustedPositionSource = src;
  }
  const int64_t srvUpd = posObj["updatedAtMs"] | 0LL;
  if (srvUpd > pos.updatedAtMs) {
    pos.spineIndex = posObj["spineIndex"] | pos.spineIndex;
    const std::string href = posObj["chapterHref"] | "";
    if (!href.empty()) pos.chapterHref = href;
    pos.sourceOffset = posObj["sourceOffset"] | pos.sourceOffset;
    pos.progressPercent = posObj["progressPercent"] | pos.progressPercent;
    const std::string cfi = posObj["currentCfi"] | "";
    if (!cfi.empty()) pos.currentCfi = cfi;
    pos.updatedAtMs = srvUpd;
  }
}

void upsertParticipantName(std::vector<std::pair<std::string, std::string>>& participants, const std::string& uid,
                           const std::string& name) {
  if (uid.empty() || name.empty() || name == "Reader") return;
  for (auto& kv : participants) {
    if (kv.first == uid) {
      kv.second = name;
      return;
    }
  }
  if (participants.size() < 64) {
    participants.emplace_back(uid, name);
  }
}

void applySnapshotToCache(JsonObjectConst snapObj, ReadBookYBookCache& cache) {
  cache.anchors.clear();
  cache.highlights.clear();
  cache.comments.clear();

  JsonObjectConst partObj = snapObj["participants"].as<JsonObjectConst>();
  if (!partObj.isNull()) {
    cache.participants.clear();
    for (JsonPairConst kv : partObj) {
      if (cache.participants.size() >= 64) break;
      const char* uid = kv.key().c_str();
      const char* name = kv.value().as<const char*>();
      if (uid && uid[0] != '\0' && name && name[0] != '\0') {
        cache.participants.emplace_back(uid, name);
      }
    }
  }

  for (JsonObjectConst o : snapObj["anchors"].as<JsonArrayConst>()) {
    auto a = parseAnchorJson(o, cache.journeyId, cache.bookId);
    if (!a.id.empty()) cache.anchors.push_back(std::move(a));
  }
  for (JsonObjectConst o : snapObj["highlights"].as<JsonArrayConst>()) {
    auto h = parseHighlightJson(o, cache.journeyId, cache.bookId);
    if (!h.id.empty()) cache.highlights.push_back(std::move(h));
  }
  for (JsonObjectConst o : snapObj["comments"].as<JsonArrayConst>()) {
    auto c = parseCommentJson(o, cache.journeyId, cache.bookId);
    if (!c.id.empty()) {
      upsertParticipantName(cache.participants, c.uid, c.authorName);
      cache.comments.push_back(std::move(c));
    }
  }
  parsePositionFromJson(snapObj["position"].as<JsonObjectConst>(), cache.position);
}

void applyDeltaChangesToCache(JsonArrayConst changesArr, ReadBookYBookCache& cache) {
  if (changesArr.isNull()) return;
  for (JsonObjectConst ch : changesArr) {
    const std::string entityType = ch["entityType"] | "";
    const std::string entityId = ch["entityId"] | "";
    const std::string op = ch["op"] | "";
    if (entityId.empty()) continue;

    if (op == "delete") {
      if (entityType == "highlight") {
        removeById(cache.highlights, entityId);
      } else if (entityType == "comment") {
        removeById(cache.comments, entityId);
      } else if (entityType == "anchor") {
        removeById(cache.anchors, entityId);
      }
      continue;
    }

    JsonObjectConst data = ch["data"].as<JsonObjectConst>();
    if (data.isNull()) continue;

    if (entityType == "highlight") {
      auto h = parseHighlightJson(data, cache.journeyId, cache.bookId);
      if (!h.id.empty()) upsertById(cache.highlights, std::move(h));
    } else if (entityType == "comment") {
      auto c = parseCommentJson(data, cache.journeyId, cache.bookId);
      if (!c.id.empty()) {
        upsertParticipantName(cache.participants, c.uid, c.authorName);
        upsertById(cache.comments, std::move(c));
      }
    } else if (entityType == "anchor") {
      auto a = parseAnchorJson(data, cache.journeyId, cache.bookId);
      if (!a.id.empty()) upsertById(cache.anchors, std::move(a));
    }
  }
}

}  // namespace

ReadBookYSync& ReadBookYSync::getInstance() {
  static ReadBookYSync inst;
  return inst;
}

void ReadBookYSync::begin() {
  ReadBookYClient::configureTlsMemory();
  ReadBookYStorage::ensureDirectories();
  READBOOKY_AUTH.begin();
  READBOOKY_OUTBOX.begin();
  READBOOKY_PAGE.begin();
  READBOOKY_NOTIFS.begin();
  READBOOKY_LOG.begin();
  READBOOKY_DIAG.begin();
  READBOOKY_DIAG.recordBoot();
}

bool ReadBookYSync::isAnchorFurtherForward(const ReadBookYAnchorRef& candidate, const ReadBookYAnchorRef& existing) {
  if (!candidate.valid) return false;
  if (!existing.valid) return true;
  if (candidate.spineIndex != existing.spineIndex) return candidate.spineIndex > existing.spineIndex;
  if (candidate.sourceOffset != existing.sourceOffset) return candidate.sourceOffset > existing.sourceOffset;
  return candidate.percentage > existing.percentage;
}

bool ReadBookYSync::fetchLibrary(std::vector<ReadBookYBookMeta>& outBooks, std::string& errorOut) {
  errorOut.clear();
  std::string idToken;
  if (!READBOOKY_AUTH.ensureIdToken(idToken, errorOut)) {
    {
      std::lock_guard<std::mutex> sl(statusMutex_);
      lastDiagError_ = READBOOKY_AUTH.lastError();
      lastError_ = errorOut;
    }
    ReadBookYStorage::loadLibraryCache(outBooks);
    return false;
  }

  // Defer reading the cached library / building localPath maps until AFTER all HTTPS calls
  // finish so internal DRAM stays maximally contiguous for mbedTLS on readbooky.social.
  std::vector<ReadBookYBookMeta> fetched;
  std::string cursor;
  for (int page = 0; page < 10; ++page) {
    std::string url = std::string(READBOOKY_API_BASE_URL) + "/library?limit=30";
    if (!cursor.empty()) url += "&cursor=" + cursor;

    bool hasNext = false;
    {
      HttpRequestOptions opts;
      opts.errorContext = ErrorCategory::Network;
      HttpResponse res = ReadBookYClient::getJson(url, idToken, opts);
      if (!res.ok()) {
        ReadBookYAuth::secureScrub(idToken);
        ReadBookYError diagErr = res.diagError.hasError()
                                     ? res.diagError
                                     : makeError(classifyHttpStatus(res.statusCode), NetStage::ReadResponse, url,
                                                 res.requestId, res.statusCode, res.elapsedMs);
        READBOOKY_DIAG.recordError("LIBRARY_FETCH_FAIL", diagErr);
        {
          std::lock_guard<std::mutex> sl(statusMutex_);
          lastDiagError_ = diagErr;
          lastError_ = formatCompactErrorSummary(diagErr);
        }
        errorOut = formatCompactErrorSummary(diagErr);
        ReadBookYStorage::loadLibraryCache(outBooks);
        return false;
      }

      JsonDocument doc(&PsramJsonAllocator::instance());
      const bool parseFailed = static_cast<bool>(deserializeJson(doc, res.body));
      std::string().swap(res.body);
      if (parseFailed) {
        ReadBookYAuth::secureScrub(idToken);
        ReadBookYError diagErr = makeError(ErrorCode::InvalidServerResponse, NetStage::ParseResponse, url,
                                           res.requestId, res.statusCode, res.elapsedMs, "Invalid library JSON");
        READBOOKY_DIAG.recordError("LIBRARY_PARSE_FAIL", diagErr);
        {
          std::lock_guard<std::mutex> sl(statusMutex_);
          lastDiagError_ = diagErr;
          lastError_ = formatCompactErrorSummary(diagErr);
        }
        errorOut = formatCompactErrorSummary(diagErr);
        ReadBookYStorage::loadLibraryCache(outBooks);
        return false;
      }

      for (JsonObjectConst o : doc["books"].as<JsonArrayConst>()) {
        ReadBookYBookMeta b;
        b.journeyId = o["journeyId"] | "";
        b.journeyName = o["journeyName"] | "";
        b.bookId = o["bookId"] | "";
        b.editionId = o["editionId"] | "";
        b.workId = o["workId"] | "";
        b.title = o["title"] | "Untitled";
        b.author = o["author"] | "";
        b.language = o["language"] | "en";
        b.coverUrl = o["coverUrl"] | "";
        b.fileSize = o["fileSize"] | 0ULL;
        b.epubSha256 = o["epubSha256"] | "";
        b.pageReady = o["pageReady"] | false;
        b.participantCount = o["participantCount"] | 1;
        b.updatedAtMs = o["updatedAtMs"] | 0LL;
        parsePositionFromJson(o["progress"].as<JsonObjectConst>(), b.progress);
        if (!b.journeyId.empty()) fetched.push_back(std::move(b));
      }

      const char* next = doc["nextCursor"].as<const char*>();
      if (next && next[0] != '\0') {
        cursor = next;
        hasNext = true;
      }
    }
    if (!hasNext) break;
  }

  ReadBookYAuth::secureScrub(idToken);

  // Now reconcile previously known local EPUB paths after all TLS sessions are closed
  {
    std::unordered_map<std::string, std::string> localPathByJourney;
    {
      std::vector<ReadBookYBookMeta> prevBooks;
      ReadBookYStorage::loadLibraryCache(prevBooks);
      for (const auto& pb : prevBooks) {
        if (!pb.localPath.empty() && Storage.exists(pb.localPath.c_str())) {
          localPathByJourney[pb.journeyId] = pb.localPath;
        }
      }
    }

    for (auto& b : fetched) {
      auto it = localPathByJourney.find(b.journeyId);
      if (it != localPathByJourney.end()) {
        b.localPath = it->second;
      } else {
        const std::string candidate =
            ReadBookYStorage::buildSafeEpubPath(b.title, b.editionId.empty() ? b.bookId : b.editionId);
        if (Storage.exists(candidate.c_str())) {
          b.localPath = candidate;
        }
      }
      b.downloaded = !b.localPath.empty() && Storage.exists(b.localPath.c_str());
    }
  }

  ReadBookYStorage::saveLibraryCache(fetched);
  outBooks = std::move(fetched);
  return true;
}

bool ReadBookYSync::downloadBook(ReadBookYBookMeta& bookInOut, std::string& errorOut,
                                 const DownloadProgressCallback& onProgress) {
  errorOut.clear();
  ReadBookYStorage::ensureDirectories();
  esp_rom_printf("[RBY-DL] stage=downloadBook_enter\n");

  std::string signedUrl;
  std::string sha256;
  uint64_t fileSize = bookInOut.fileSize;
  std::string editionId;
  std::string workId;

  // Keep metadata fetch response & JSON DOM in an explicit scope so they are freed before GCS TLS opens.
  {
    std::string idToken;
    if (!READBOOKY_AUTH.ensureIdToken(idToken, errorOut)) {
      esp_rom_printf("[RBY-DL] stage=ensureIdToken_failed\n");
      return false;
    }

    const std::string targetId = !bookInOut.editionId.empty() ? bookInOut.editionId : bookInOut.bookId;
    const std::string url = std::string(READBOOKY_API_BASE_URL) + "/books/" + targetId + "/download";
    esp_rom_printf("[RBY-DL] stage=fetch_download_meta urlLength=%u\n", static_cast<unsigned>(url.size()));
    HttpRequestOptions opts;
    opts.errorContext = ErrorCategory::Download;
    HttpResponse res = ReadBookYClient::getJson(url, idToken, opts);
    ReadBookYAuth::secureScrub(idToken);

    if (!res.ok()) {
      esp_rom_printf("[RBY-DL] stage=fetch_download_meta_failed status=%d req=%s\n", res.statusCode,
                     res.requestId.c_str());
      ReadBookYError diagErr = res.diagError.hasError()
                                   ? res.diagError
                                   : makeError(classifyHttpStatus(res.statusCode, ErrorCategory::Download),
                                               NetStage::ReadResponse, url, res.requestId, res.statusCode,
                                               res.elapsedMs);
      READBOOKY_DIAG.recordError("BOOK_DL_META_FAIL", diagErr);
      {
        std::lock_guard<std::mutex> sl(statusMutex_);
        lastDiagError_ = diagErr;
        lastError_ = formatCompactErrorSummary(diagErr);
      }
      errorOut = formatCompactErrorSummary(diagErr);
      return false;
    }

    JsonDocument doc(&PsramJsonAllocator::instance());
    const bool parseFailed = static_cast<bool>(deserializeJson(doc, res.body));
    std::string().swap(res.body);
    if (parseFailed) {
      esp_rom_printf("[RBY-DL] stage=parse_download_meta_failed\n");
      ReadBookYError diagErr = makeError(ErrorCode::InvalidServerResponse, NetStage::ParseResponse, url, res.requestId,
                                         res.statusCode, res.elapsedMs, "Invalid download metadata JSON");
      READBOOKY_DIAG.recordError("BOOK_DL_PARSE_FAIL", diagErr);
      {
        std::lock_guard<std::mutex> sl(statusMutex_);
        lastDiagError_ = diagErr;
        lastError_ = formatCompactErrorSummary(diagErr);
      }
      errorOut = formatCompactErrorSummary(diagErr);
      return false;
    }

    signedUrl = doc["downloadUrl"] | "";
    sha256 = doc["epubSha256"] | bookInOut.epubSha256;
    fileSize = doc["fileSize"] | bookInOut.fileSize;
    editionId = doc["editionId"] | bookInOut.editionId;
    workId = doc["workId"] | bookInOut.workId;
  }

  if (signedUrl.empty()) {
    esp_rom_printf("[RBY-DL] stage=missing_signed_url\n");
    errorOut = "Missing download URL";
    return false;
  }

  const std::string destPath = ReadBookYStorage::buildSafeEpubPath(
      bookInOut.title, !editionId.empty() ? editionId : bookInOut.bookId);

  esp_rom_printf("[RBY-DL] stage=enter_downloadFileResumable signedUrlLength=%u\n",
                 static_cast<unsigned>(signedUrl.size()));
  ReadBookYError dlDiagErr;
  if (!ReadBookYClient::downloadFileResumable(signedUrl, destPath, sha256, fileSize, errorOut, onProgress,
                                              &dlDiagErr)) {
    std::lock_guard<std::mutex> sl(statusMutex_);
    lastDiagError_ = dlDiagErr;
    lastError_ = errorOut;
    return false;
  }

  ReadBookYSidecar sidecar;
  sidecar.journeyId = bookInOut.journeyId;
  sidecar.bookId = bookInOut.bookId;
  sidecar.editionId = editionId;
  sidecar.workId = workId;
  sidecar.title = bookInOut.title;
  sidecar.author = bookInOut.author;
  sidecar.epubSha256 = sha256;
  sidecar.fileSize = fileSize;
  sidecar.downloadedAtMs = nowEpochMs();
  ReadBookYStorage::saveSidecar(destPath, sidecar);

  bookInOut.localPath = destPath;
  bookInOut.editionId = editionId;
  bookInOut.workId = workId;
  bookInOut.epubSha256 = sha256;
  bookInOut.fileSize = fileSize;
  bookInOut.downloaded = true;

  // Update cached library entry + CrossPoint RecentBooksStore
  std::vector<ReadBookYBookMeta> lib;
  if (ReadBookYStorage::loadLibraryCache(lib)) {
    for (auto& b : lib) {
      if (b.journeyId == bookInOut.journeyId) {
        b = bookInOut;
        break;
      }
    }
    ReadBookYStorage::saveLibraryCache(lib);
  }
  RECENT_BOOKS.addBook(destPath, bookInOut.title, bookInOut.author, "");

  // Pull initial social & position snapshot for this book right after download
  std::string syncErr;
  syncJourneyNow(bookInOut.journeyId, bookInOut.bookId, bookInOut.editionId, /*mirrorClippings=*/false, syncErr);
  return true;
}

bool isSafeDictFileName(const std::string& name) {
  if (name.empty() || name.size() > 120 || name[0] == '.') return false;
  if (name.find("..") != std::string::npos) return false;
  for (const char c : name) {
    if (c == '/' || c == '\\' || c == '\0') return false;
  }
  return true;
}

bool endsWithLower(const std::string& s, const char* suffix) {
  const size_t slen = strlen(suffix);
  if (s.size() < slen) return false;
  for (size_t i = 0; i < slen; ++i) {
    const char a = static_cast<char>(std::tolower(static_cast<unsigned char>(s[s.size() - slen + i])));
    if (a != suffix[i]) return false;
  }
  return true;
}

bool isValidSha256Hex(const std::string& s) {
  if (s.size() != 64) return false;
  for (const char c : s) {
    if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
  }
  return true;
}

std::string toLowerAscii(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

bool parseDictPackJson(JsonObjectConst o, ReadBookYDictionaryPack& pack) {
  if (o.isNull()) return false;
  pack = {};
  pack.id = o["id"] | "";
  pack.folderName = o["folderName"] | pack.id;
  pack.stem = o["stem"] | "";
  pack.name = o["name"] | pack.id;
  pack.shortName = o["shortName"] | pack.name;
  pack.language = o["language"] | "en";
  pack.version = o["version"] | "";
  pack.source = o["source"] | "";
  pack.sourceUrl = o["sourceUrl"] | "";
  pack.license = o["license"] | "";
  pack.attribution = o["attribution"] | "";
  pack.totalBytes = o["totalBytes"] | 0ULL;

  uint64_t summedBytes = 0;
  for (JsonObjectConst fObj : o["files"].as<JsonArrayConst>()) {
    ReadBookYDictionaryFile f;
    f.name = fObj["name"] | "";
    f.size = fObj["size"] | 0ULL;
    f.sha256 = toLowerAscii(fObj["sha256"] | "");
    f.downloadUrl = fObj["downloadUrl"] | "";
    if (!isSafeDictFileName(f.name) || f.size == 0 || !isValidSha256Hex(f.sha256) ||
        !ReadBookYClient::isHttpsUrl(f.downloadUrl)) {
      return false;
    }
    summedBytes += f.size;
    pack.files.push_back(std::move(f));
  }
  if (pack.totalBytes == 0) pack.totalBytes = summedBytes;
  return !pack.id.empty() && !pack.version.empty() && !pack.license.empty() && !pack.files.empty();
}

void saveInstalledDictionaryMeta(const ReadBookYInstalledDictionary& info) {
  ReadBookYStorage::ensureDirectories();
  JsonDocument doc(&PsramJsonAllocator::instance());
  doc["id"] = info.id;
  doc["folderName"] = info.folderName;
  doc["stem"] = info.stem;
  doc["name"] = info.name;
  doc["shortName"] = info.shortName;
  doc["version"] = info.version;
  doc["license"] = info.license;
  doc["attribution"] = info.attribution;
  doc["totalBytes"] = info.totalBytes;
  doc["installedAtMs"] = info.installedAtMs;
  std::string raw;
  serializeJson(doc, raw);
  ReadBookYStorage::writeAtomicString(DICTIONARY_INSTALLED_PATH, raw);
}

bool ReadBookYSync::loadInstalledDictionary(ReadBookYInstalledDictionary& outInfo) const {
  outInfo = {};
  std::string raw;
  if (!ReadBookYStorage::readStringFile(DICTIONARY_INSTALLED_PATH, 16U * 1024U, raw)) return false;
  JsonDocument doc(&PsramJsonAllocator::instance());
  if (deserializeJson(doc, raw)) return false;
  outInfo.id = doc["id"] | "";
  outInfo.folderName = doc["folderName"] | "";
  outInfo.stem = doc["stem"] | "";
  outInfo.name = doc["name"] | "";
  outInfo.shortName = doc["shortName"] | "";
  outInfo.version = doc["version"] | "";
  outInfo.license = doc["license"] | "";
  outInfo.attribution = doc["attribution"] | "";
  outInfo.totalBytes = doc["totalBytes"] | 0ULL;
  outInfo.installedAtMs = doc["installedAtMs"] | 0LL;
  if (outInfo.folderName.empty()) return false;

  // Verify the live dictionary folder still exists and resolves in CrossPoint's registry
  std::string resolved;
  return DictionaryRegistry::resolveBasePath(outInfo.folderName.c_str(), resolved);
}

bool ReadBookYSync::isDictionaryPackCurrent(const ReadBookYDictionaryPack& pack) const {
  ReadBookYInstalledDictionary installed;
  if (!loadInstalledDictionary(installed)) return false;
  return installed.id == pack.id && installed.version == pack.version;
}

bool ReadBookYSync::fetchDictionaries(std::vector<ReadBookYDictionaryPack>& outPacks, std::string& errorOut) {
  outPacks.clear();
  errorOut.clear();
  std::string idToken;
  if (!READBOOKY_AUTH.ensureIdToken(idToken, errorOut)) return false;

  const std::string url = std::string(READBOOKY_API_BASE_URL) + "/dictionaries";
  HttpRequestOptions opts;
  opts.errorContext = ErrorCategory::Download;
  const HttpResponse res = ReadBookYClient::getJson(url, idToken, opts);
  ReadBookYAuth::secureScrub(idToken);

  if (!res.ok()) {
    ReadBookYError diagErr = res.diagError.hasError()
                                 ? res.diagError
                                 : makeError(classifyHttpStatus(res.statusCode, ErrorCategory::Download),
                                             NetStage::ReadResponse, url, res.requestId, res.statusCode, res.elapsedMs);
    READBOOKY_DIAG.recordError("DICT_FETCH_FAIL", diagErr);
    errorOut = formatCompactErrorSummary(diagErr);
    return false;
  }

  JsonDocument doc(&PsramJsonAllocator::instance());
  if (deserializeJson(doc, res.body)) {
    errorOut = "Invalid dictionary manifest";
    return false;
  }

  if (!(doc["available"] | false)) {
    errorOut = doc["message"] | "No dictionary pack configured on server";
    return true;
  }

  for (JsonObjectConst o : doc["dictionaries"].as<JsonArrayConst>()) {
    ReadBookYDictionaryPack pack;
    if (parseDictPackJson(o, pack)) {
      outPacks.push_back(std::move(pack));
    }
  }
  if (outPacks.empty() && !doc["dictionary"].isNull()) {
    ReadBookYDictionaryPack single;
    if (parseDictPackJson(doc["dictionary"].as<JsonObjectConst>(), single)) {
      outPacks.push_back(std::move(single));
    }
  }
  return true;
}

bool ReadBookYSync::installDictionaryPack(const ReadBookYDictionaryPack& pack, std::string& errorOut,
                                          const DownloadProgressCallback& onProgress) {
  errorOut.clear();
  if (pack.id.empty() || pack.files.empty()) {
    errorOut = "Empty dictionary pack";
    return false;
  }

  // Cap folder name at 31 chars to match CrossPointSettings::dictionaryName[32]
  const std::string rawFolder = pack.folderName.empty() ? pack.id : pack.folderName;
  const std::string folderName = ReadBookYStorage::sanitizeFileSegment(rawFolder, 31);
  if (folderName.empty() || folderName[0] == '.') {
    errorOut = "Invalid dictionary folder name";
    return false;
  }

  // Validate required StarDict file set before starting any download
  std::string idxStem;
  bool hasIfo = false;
  bool hasDictData = false;
  bool hasAttributionFile = false;
  for (const auto& f : pack.files) {
    if (!isSafeDictFileName(f.name) || f.size == 0 || !isValidSha256Hex(f.sha256) ||
        !ReadBookYClient::isHttpsUrl(f.downloadUrl)) {
      errorOut = "Invalid file entry in dictionary manifest";
      return false;
    }
    if (endsWithLower(f.name, ".idx.gz")) {
      errorOut = "Compressed .idx.gz is not supported";
      return false;
    }
    if (endsWithLower(f.name, ".idx")) {
      const std::string stem = f.name.substr(0, f.name.size() - 4);
      if (!idxStem.empty() && idxStem != stem) {
        errorOut = "Dictionary pack contains multiple .idx files";
        return false;
      }
      idxStem = stem;
    }
    if (endsWithLower(f.name, "attribution.txt")) {
      hasAttributionFile = true;
    }
  }
  if (idxStem.empty()) {
    errorOut = "Dictionary pack is missing an uncompressed .idx file";
    return false;
  }
  for (const auto& f : pack.files) {
    if (f.name == idxStem + ".ifo") hasIfo = true;
    if (f.name == idxStem + ".dict" || f.name == idxStem + ".dict.dz") hasDictData = true;
  }
  if (!hasIfo || !hasDictData) {
    errorOut = "Dictionary pack is missing required .ifo or .dict/.dict.dz files";
    return false;
  }

  // Stage all downloads OUTSIDE `/dictionaries/` so CrossPoint never sees a
  // partially-installed dictionary and any existing working dictionary stays untouched.
  ReadBookYStorage::ensureDirectories();
  Storage.ensureDirectoryExists(DICTIONARY_STAGE_DIR);
  const std::string stageDir = std::string(DICTIONARY_STAGE_DIR) + "/" + folderName;
  Storage.ensureDirectoryExists(stageDir.c_str());

  // Clean stale files in stageDir that do not belong to this pack (preserving matching .part/.part.meta for resume)
  {
    std::unordered_set<std::string> allowedStageNames;
    for (const auto& f : pack.files) {
      allowedStageNames.insert(f.name);
      allowedStageNames.insert(f.name + ".part");
      allowedStageNames.insert(f.name + ".part.meta");
    }
    if (auto dir = Storage.open(stageDir.c_str()); dir && dir.isDirectory()) {
      dir.rewindDirectory();
      std::vector<std::string> stale;
      char entryName[140];
      for (auto ent = dir.openNextFile(); ent; ent = dir.openNextFile()) {
        ent.getName(entryName, sizeof(entryName));
        if (allowedStageNames.find(entryName) == allowedStageNames.end()) {
          stale.emplace_back(stageDir + "/" + entryName);
        }
      }
      dir.close();
      for (const auto& s : stale) {
        Storage.remove(s.c_str());
      }
    }
  }

  // Stream every file to SD via verified HTTPS with Range resume + SHA-256 validation
  uint64_t cumulativeDone = 0;
  const uint64_t totalPackBytes = pack.totalBytes > 0 ? pack.totalBytes : 1ULL;
  for (const auto& f : pack.files) {
    const std::string stagedFile = stageDir + "/" + f.name;
    // Skip re-download if an already-verified file with exact size + SHA-256 is staged
    bool alreadyVerified = false;
    if (Storage.exists(stagedFile.c_str())) {
      HalFile existing;
      if (Storage.openFileForRead("RBYDICT", stagedFile, existing)) {
        const uint64_t existingSz = existing.fileSize64();
        existing.close();
        std::string existingSha;
        if (existingSz == f.size && ReadBookYClient::computeFileSha256(stagedFile, existingSha) &&
            existingSha == f.sha256) {
          alreadyVerified = true;
        }
      }
      if (!alreadyVerified) {
        Storage.remove(stagedFile.c_str());
      }
    }

    if (!alreadyVerified) {
      auto cb = [&](uint64_t done, uint64_t /*fileTotal*/) {
        if (onProgress) onProgress(cumulativeDone + done, totalPackBytes);
      };
      if (!ReadBookYClient::downloadFileResumable(f.downloadUrl, stagedFile, f.sha256, f.size, errorOut, cb)) {
        // Leave valid .part files in stageDir for resume; live /dictionaries/ is untouched.
        return false;
      }
    }
    cumulativeDone += f.size;
    if (onProgress) onProgress(cumulativeDone, totalPackBytes);
  }

  // Final pre-activation verification: confirm ALL files exist in stageDir with exact size & SHA-256
  for (const auto& f : pack.files) {
    const std::string stagedFile = stageDir + "/" + f.name;
    HalFile checkFile;
    if (!Storage.openFileForRead("RBYDICT", stagedFile, checkFile)) {
      errorOut = "Staged file missing: " + f.name;
      return false;
    }
    const uint64_t actualSize = checkFile.fileSize64();
    checkFile.close();
    if (actualSize != f.size) {
      Storage.remove(stagedFile.c_str());
      errorOut = "Staged size mismatch for " + f.name;
      return false;
    }
    std::string actualSha;
    if (!ReadBookYClient::computeFileSha256(stagedFile, actualSha) || actualSha != f.sha256) {
      Storage.remove(stagedFile.c_str());
      errorOut = "Staged SHA-256 mismatch for " + f.name;
      return false;
    }
  }

  // Ensure license/attribution notice is preserved alongside the StarDict pack
  if (!hasAttributionFile && (!pack.license.empty() || !pack.attribution.empty())) {
    const std::string licContent = "Dictionary: " + pack.name + " (" + pack.version + ")\nLicense: " + pack.license +
                                   "\nSource: " + pack.source + "\nAttribution: " + pack.attribution + "\n";
    ReadBookYStorage::writeAtomicString(stageDir + "/ATTRIBUTION.txt", licContent);
  }

  // Atomically swap staged directory into live `/dictionaries/<folderName>`,
  // backing up any existing live dictionary first so failure preserves it intact.
  Storage.ensureDirectoryExists(DICTIONARY_DIR);
  const std::string liveDir = std::string(DICTIONARY_DIR) + "/" + folderName;
  const std::string backupDir = std::string(DICTIONARY_DIR) + "/.bak_" + folderName;

  if (Storage.exists(backupDir.c_str())) {
    Storage.removeDir(backupDir.c_str());
  }

  bool hadExistingLive = false;
  if (Storage.exists(liveDir.c_str())) {
    if (!Storage.rename(liveDir.c_str(), backupDir.c_str())) {
      errorOut = "Failed backing up existing dictionary before update";
      return false;
    }
    hadExistingLive = true;
  }

  if (!Storage.rename(stageDir.c_str(), liveDir.c_str())) {
    if (hadExistingLive) {
      Storage.rename(backupDir.c_str(), liveDir.c_str());
    }
    errorOut = "Failed activating verified dictionary directory";
    return false;
  }

  // Verify live CrossPoint DictionaryRegistry + Dictionary parser open it cleanly at runtime!
  std::string resolvedBase;
  Dictionary verifyDict;
  if (!DictionaryRegistry::resolveBasePath(folderName.c_str(), resolvedBase) || !verifyDict.open(folderName.c_str())) {
    LOG_ERR("RBYDICT", "CrossPoint parser rejected newly installed dictionary '%s'; rolling back", folderName.c_str());
    Storage.removeDir(liveDir.c_str());
    if (hadExistingLive) {
      Storage.rename(backupDir.c_str(), liveDir.c_str());
    }
    errorOut = "Installed dictionary failed CrossPoint compatibility check";
    return false;
  }

  if (hadExistingLive && Storage.exists(backupDir.c_str())) {
    Storage.removeDir(backupDir.c_str());
  }

  // Record installed dictionary metadata for ReadBooky Settings status & update checks
  ReadBookYInstalledDictionary installed;
  installed.id = pack.id;
  installed.folderName = folderName;
  installed.stem = idxStem;
  installed.name = pack.name;
  installed.shortName = pack.shortName.empty() ? folderName : pack.shortName;
  installed.version = pack.version;
  installed.license = pack.license;
  installed.attribution = pack.attribution;
  installed.totalBytes = pack.totalBytes;
  installed.installedAtMs = nowEpochMs();
  saveInstalledDictionaryMeta(installed);

  // Activate in CrossPoint reader settings (no restart required: DictionaryRegistry
  // rescans `/dictionaries/` dynamically and Dictionary opens on each Look Up).
  if (SETTINGS.dictionaryName[0] == '\0' || strcmp(SETTINGS.dictionaryName, folderName.c_str()) == 0) {
    snprintf(SETTINGS.dictionaryName, sizeof(SETTINGS.dictionaryName), "%s", folderName.c_str());
    SETTINGS.saveToFile();
  }
  LOG_INF("RBYDICT", "Activated verified StarDict '%s' v%s at %s", installed.shortName.c_str(),
          installed.version.c_str(), liveDir.c_str());
  return true;
}

bool ReadBookYSync::recordReadingProgress(const ReadBookYSidecar& sidecar, const int spineIndex,
                                          const std::string& chapterHref, const uint32_t sourceOffset,
                                          const float percentage, const std::string& chapterTitle,
                                          const std::string& navigationReason, const bool manualOverride) {
  if (sidecar.journeyId.empty()) return false;

  ReadBookYBookCache cache;
  ReadBookYStorage::loadBookCache(sidecar.journeyId, cache);
  cache.journeyId = sidecar.journeyId;
  cache.bookId = sidecar.bookId;
  cache.editionId = sidecar.editionId;

  const int64_t ts = nowEpochMs();
  cache.position.spineIndex = spineIndex;
  cache.position.chapterHref = chapterHref;
  cache.position.sourceOffset = sourceOffset;
  cache.position.progressPercent = percentage;
  cache.position.updatedAtMs = ts;

  ReadBookYAnchorRef currentAnchor;
  currentAnchor.spineIndex = spineIndex;
  currentAnchor.chapterHref = chapterHref;
  currentAnchor.sourceOffset = sourceOffset;
  currentAnchor.percentage = percentage;
  currentAnchor.chapterTitle = chapterTitle;
  currentAnchor.valid = true;

  // Enforce PAGE_SPEC.md trusted-position rules locally so offline sequential reading
  // accumulates accurately while jumps/TOC/search/bookmarks/footnotes never raise the spoiler bound!
  if (manualOverride || navigationReason == "manual_override") {
    cache.position.localTrustedAnchor = currentAnchor;
    cache.position.trustedPercent = percentage;
    if (!chapterTitle.empty()) cache.position.trustedChapterTitle = chapterTitle;
    cache.position.trustedPositionSource = "manual_override";
  } else if (!isNonSequentialReason(navigationReason)) {
    if (isAnchorFurtherForward(currentAnchor, cache.position.localTrustedAnchor)) {
      cache.position.localTrustedAnchor = currentAnchor;
      cache.position.trustedPercent = percentage;
      if (!chapterTitle.empty()) cache.position.trustedChapterTitle = chapterTitle;
      cache.position.trustedPositionSource = "sequential";
    }
  }

  ReadBookYStorage::saveBookCache(cache);

  // Enqueue durable coalescing progress op containing BOTH currentAnchor and authoritative localTrustedAnchor
  JsonDocument pDoc;
  pDoc["navigationReason"] = manualOverride ? "manual_override" : navigationReason;
  pDoc["manualOverride"] = manualOverride;
  pDoc["trustedPositionSource"] = cache.position.trustedPositionSource;

  JsonObject cur = pDoc["currentAnchor"].to<JsonObject>();
  cur["spineIndex"] = currentAnchor.spineIndex;
  cur["chapterHref"] = currentAnchor.chapterHref;
  cur["sourceOffset"] = currentAnchor.sourceOffset;
  cur["percentage"] = currentAnchor.percentage;

  if (cache.position.localTrustedAnchor.valid) {
    JsonObject trObj = pDoc["trustedAnchor"].to<JsonObject>();
    trObj["spineIndex"] = cache.position.localTrustedAnchor.spineIndex;
    trObj["chapterHref"] = cache.position.localTrustedAnchor.chapterHref;
    trObj["sourceOffset"] = cache.position.localTrustedAnchor.sourceOffset;
    trObj["percentage"] = cache.position.localTrustedAnchor.percentage;
  }

  std::string payloadJson;
  serializeJson(pDoc, payloadJson);

  ReadBookYOutboxOp op;
  op.operationId = "op_" + ReadBookYAnchors::generateUuidV4();
  op.journeyId = sidecar.journeyId;
  op.bookId = sidecar.bookId;
  op.editionId = sidecar.editionId;
  op.type = "update_progress";
  op.entityId = sidecar.journeyId;
  op.payloadJson = std::move(payloadJson);
  op.createdAtMs = ts;
  return READBOOKY_OUTBOX.enqueue(op);
}

bool ReadBookYSync::createHighlightLocal(const ReadBookYSidecar& sidecar, const int spineIndex,
                                         const std::string& chapterHref, const uint32_t startOffset,
                                         const uint32_t endOffset, const std::string& selectedText,
                                         const std::string& contextBefore, const std::string& contextAfter,
                                         const std::string& scope, const bool isPrivate,
                                         ReadBookYHighlight& outHighlight) {
  if (sidecar.journeyId.empty() || selectedText.empty()) return false;

  const ReadBookYSession sess = READBOOKY_AUTH.session();
  const int64_t ts = nowEpochMs();
  const std::string hlId = "hl_" + ReadBookYAnchors::generateUuidV4();
  const std::string tempAnchorId = "anc_loc_" + ReadBookYAnchors::generateUuidV4();

  ReadBookYHighlight hl;
  hl.id = hlId;
  hl.anchorId = tempAnchorId;
  hl.journeyId = sidecar.journeyId;
  hl.bookId = sidecar.bookId;
  hl.uid = sess.uid;
  hl.spineIndex = spineIndex;
  hl.chapterHref = chapterHref;
  hl.sourceStartOffset = startOffset;
  hl.sourceEndOffset = endOffset;
  hl.selectedText = selectedText;
  hl.contextBefore = contextBefore;
  hl.contextAfter = contextAfter;
  hl.color = isPrivate ? "#666666" : sess.color;
  hl.scope = isPrivate ? "private" : (scope.empty() ? "public" : scope);
  hl.isPrivate = isPrivate || hl.scope == "private";
  hl.anchorResolution = (startOffset != UINT32_MAX && endOffset > startOffset) ? "exact" : "text_fallback";
  hl.createdAtMs = ts;
  hl.updatedAtMs = ts;

  ReadBookYAnchor anc;
  anc.id = tempAnchorId;
  anc.journeyId = sidecar.journeyId;
  anc.bookId = sidecar.bookId;
  anc.scope = hl.scope;
  anc.ownerUid = hl.isPrivate ? sess.uid : "";
  anc.isPrivate = hl.isPrivate;
  anc.spineIndex = spineIndex;
  anc.chapterHref = chapterHref;
  anc.sourceStartOffset = startOffset;
  anc.sourceEndOffset = endOffset;
  anc.anchorText = selectedText;
  anc.updatedAtMs = ts;

  ReadBookYBookCache cache;
  ReadBookYStorage::loadBookCache(sidecar.journeyId, cache);
  cache.journeyId = sidecar.journeyId;
  cache.bookId = sidecar.bookId;
  cache.editionId = sidecar.editionId;
  upsertById(cache.anchors, std::move(anc));
  upsertById(cache.highlights, ReadBookYHighlight(hl));
  ReadBookYStorage::saveBookCache(cache);
  ReadBookYAnchors::mirrorToCrossPointClippings(cache);

  JsonDocument pDoc;
  pDoc["highlightId"] = hl.id;
  pDoc["anchorId"] = hl.anchorId;
  pDoc["spineIndex"] = hl.spineIndex;
  pDoc["chapterHref"] = hl.chapterHref;
  if (hl.sourceStartOffset != UINT32_MAX) pDoc["sourceStartOffset"] = hl.sourceStartOffset;
  if (hl.sourceEndOffset != UINT32_MAX) pDoc["sourceEndOffset"] = hl.sourceEndOffset;
  pDoc["selectedText"] = hl.selectedText;
  pDoc["anchorText"] = hl.selectedText;
  if (!hl.contextBefore.empty()) pDoc["contextBefore"] = hl.contextBefore;
  if (!hl.contextAfter.empty()) pDoc["contextAfter"] = hl.contextAfter;
  pDoc["scope"] = hl.scope;
  pDoc["isPrivate"] = hl.isPrivate;
  pDoc["color"] = hl.color;

  ReadBookYOutboxOp op;
  op.operationId = "op_" + ReadBookYAnchors::generateUuidV4();
  op.journeyId = sidecar.journeyId;
  op.bookId = sidecar.bookId;
  op.editionId = sidecar.editionId;
  op.type = "create_highlight";
  op.entityId = hl.id;
  serializeJson(pDoc, op.payloadJson);
  op.createdAtMs = ts;

  outHighlight = std::move(hl);
  const bool ok = READBOOKY_OUTBOX.enqueue(op);
  if (ok) triggerBackgroundSync(sidecar.journeyId);
  return ok;
}

bool ReadBookYSync::deleteHighlightLocal(const ReadBookYSidecar& sidecar, const std::string& highlightId) {
  if (sidecar.journeyId.empty() || highlightId.empty()) return false;

  ReadBookYBookCache cache;
  ReadBookYStorage::loadBookCache(sidecar.journeyId, cache);
  std::string anchorId;
  for (const auto& h : cache.highlights) {
    if (h.id == highlightId) {
      anchorId = h.anchorId;
      break;
    }
  }
  removeById(cache.highlights, highlightId);
  ReadBookYStorage::saveBookCache(cache);
  ReadBookYAnchors::mirrorToCrossPointClippings(cache);

  JsonDocument pDoc;
  pDoc["highlightId"] = highlightId;
  if (!anchorId.empty()) pDoc["anchorId"] = anchorId;

  ReadBookYOutboxOp op;
  op.operationId = "op_" + ReadBookYAnchors::generateUuidV4();
  op.journeyId = sidecar.journeyId;
  op.bookId = sidecar.bookId;
  op.editionId = sidecar.editionId;
  op.type = "delete_highlight";
  op.entityId = highlightId;
  serializeJson(pDoc, op.payloadJson);
  op.createdAtMs = nowEpochMs();

  const bool ok = READBOOKY_OUTBOX.enqueue(op);
  if (ok) triggerBackgroundSync(sidecar.journeyId);
  return ok;
}

bool ReadBookYSync::updateVisibilityLocal(const ReadBookYSidecar& sidecar, const std::string& anchorId,
                                          const std::string& highlightId, const std::string& scope,
                                          const bool isPrivate) {
  if (sidecar.journeyId.empty() || (anchorId.empty() && highlightId.empty())) return false;

  const std::string resolvedScope = isPrivate ? "private" : (scope.empty() ? "public" : scope);
  const bool resolvedPrivate = (resolvedScope == "private");

  ReadBookYBookCache cache;
  ReadBookYStorage::loadBookCache(sidecar.journeyId, cache);
  for (auto& a : cache.anchors) {
    if (a.id == anchorId) {
      a.scope = resolvedScope;
      a.isPrivate = resolvedPrivate;
    }
  }
  for (auto& h : cache.highlights) {
    if (h.anchorId == anchorId || (!highlightId.empty() && h.id == highlightId)) {
      h.scope = resolvedScope;
      h.isPrivate = resolvedPrivate;
    }
  }
  for (auto& c : cache.comments) {
    if (c.anchorId == anchorId) {
      c.scope = resolvedScope;
      c.isPrivate = resolvedPrivate;
    }
  }
  ReadBookYStorage::saveBookCache(cache);

  JsonDocument pDoc;
  if (!anchorId.empty()) pDoc["anchorId"] = anchorId;
  if (!highlightId.empty()) pDoc["highlightId"] = highlightId;
  pDoc["scope"] = resolvedScope;
  pDoc["isPrivate"] = resolvedPrivate;

  ReadBookYOutboxOp op;
  op.operationId = "op_" + ReadBookYAnchors::generateUuidV4();
  op.journeyId = sidecar.journeyId;
  op.bookId = sidecar.bookId;
  op.editionId = sidecar.editionId;
  op.type = "update_highlight_visibility";
  op.entityId = !anchorId.empty() ? anchorId : highlightId;
  serializeJson(pDoc, op.payloadJson);
  op.createdAtMs = nowEpochMs();

  const bool ok = READBOOKY_OUTBOX.enqueue(op);
  if (ok) triggerBackgroundSync(sidecar.journeyId);
  return ok;
}

bool ReadBookYSync::createCommentLocal(const ReadBookYSidecar& sidecar, const std::string& anchorId,
                                       const std::string& highlightId, const std::string& content,
                                       const std::string& parentCommentId, const std::string& rootCommentId,
                                       ReadBookYComment& outComment) {
  if (sidecar.journeyId.empty() || anchorId.empty() || content.empty()) return false;

  const ReadBookYSession sess = READBOOKY_AUTH.session();
  const int64_t ts = nowEpochMs();
  const std::string cmId = "cm_" + ReadBookYAnchors::generateUuidV4();

  ReadBookYBookCache cache;
  ReadBookYStorage::loadBookCache(sidecar.journeyId, cache);

  std::string scope = "public";
  bool isPrivate = false;
  for (const auto& a : cache.anchors) {
    if (a.id == anchorId) {
      scope = a.scope;
      isPrivate = a.isPrivate;
      break;
    }
  }

  ReadBookYComment c;
  c.id = cmId;
  c.anchorId = anchorId;
  c.highlightId = highlightId;
  c.journeyId = sidecar.journeyId;
  c.bookId = sidecar.bookId;
  c.uid = sess.uid;
  c.authorName = sess.displayName.empty() ? "You" : sess.displayName;
  c.content = content;
  c.parentCommentId = parentCommentId;
  c.rootCommentId = parentCommentId.empty() ? "" : (rootCommentId.empty() ? parentCommentId : rootCommentId);
  c.scope = scope;
  c.isPrivate = isPrivate;
  c.createdAtMs = ts;
  c.updatedAtMs = ts;

  cache.comments.push_back(c);
  ReadBookYStorage::saveBookCache(cache);

  JsonDocument pDoc;
  pDoc["commentId"] = c.id;
  pDoc["anchorId"] = c.anchorId;
  if (!c.highlightId.empty()) pDoc["highlightId"] = c.highlightId;
  pDoc["content"] = c.content;
  if (!c.parentCommentId.empty()) pDoc["parentCommentId"] = c.parentCommentId;
  if (!c.rootCommentId.empty()) pDoc["rootCommentId"] = c.rootCommentId;
  pDoc["scope"] = c.scope;
  pDoc["isPrivate"] = c.isPrivate;

  ReadBookYOutboxOp op;
  op.operationId = "op_" + ReadBookYAnchors::generateUuidV4();
  op.journeyId = sidecar.journeyId;
  op.bookId = sidecar.bookId;
  op.editionId = sidecar.editionId;
  op.type = parentCommentId.empty() ? "create_comment" : "create_reply";
  op.entityId = c.id;
  serializeJson(pDoc, op.payloadJson);
  op.createdAtMs = ts;

  outComment = std::move(c);
  const bool ok = READBOOKY_OUTBOX.enqueue(op);
  if (ok) triggerBackgroundSync(sidecar.journeyId);
  return ok;
}

bool ReadBookYSync::editCommentLocal(const ReadBookYSidecar& sidecar, const std::string& commentId,
                                     const std::string& newContent, const bool isReply) {
  if (sidecar.journeyId.empty() || commentId.empty() || newContent.empty()) return false;

  const int64_t ts = nowEpochMs();
  ReadBookYBookCache cache;
  ReadBookYStorage::loadBookCache(sidecar.journeyId, cache);
  for (auto& c : cache.comments) {
    if (c.id == commentId) {
      c.content = newContent;
      c.updatedAtMs = ts;
      break;
    }
  }
  ReadBookYStorage::saveBookCache(cache);

  JsonDocument pDoc;
  pDoc["commentId"] = commentId;
  pDoc["content"] = newContent;

  ReadBookYOutboxOp op;
  op.operationId = "op_" + ReadBookYAnchors::generateUuidV4();
  op.journeyId = sidecar.journeyId;
  op.bookId = sidecar.bookId;
  op.editionId = sidecar.editionId;
  op.type = isReply ? "edit_reply" : "edit_comment";
  op.entityId = commentId;
  serializeJson(pDoc, op.payloadJson);
  op.createdAtMs = ts;

  const bool ok = READBOOKY_OUTBOX.enqueue(op);
  if (ok) triggerBackgroundSync(sidecar.journeyId);
  return ok;
}

bool ReadBookYSync::deleteCommentLocal(const ReadBookYSidecar& sidecar, const std::string& commentId,
                                       const bool isReply) {
  if (sidecar.journeyId.empty() || commentId.empty()) return false;

  ReadBookYBookCache cache;
  ReadBookYStorage::loadBookCache(sidecar.journeyId, cache);
  cache.comments.erase(std::remove_if(cache.comments.begin(), cache.comments.end(),
                                      [&](const ReadBookYComment& c) {
                                        return c.id == commentId || c.parentCommentId == commentId;
                                      }),
                       cache.comments.end());
  ReadBookYStorage::saveBookCache(cache);

  JsonDocument pDoc;
  pDoc["commentId"] = commentId;

  ReadBookYOutboxOp op;
  op.operationId = "op_" + ReadBookYAnchors::generateUuidV4();
  op.journeyId = sidecar.journeyId;
  op.bookId = sidecar.bookId;
  op.editionId = sidecar.editionId;
  op.type = isReply ? "delete_reply" : "delete_comment";
  op.entityId = commentId;
  serializeJson(pDoc, op.payloadJson);
  op.createdAtMs = nowEpochMs();

  const bool ok = READBOOKY_OUTBOX.enqueue(op);
  if (ok) triggerBackgroundSync(sidecar.journeyId);
  return ok;
}

bool ReadBookYSync::toggleReactionLocal(const ReadBookYSidecar& sidecar, const std::string& commentId,
                                        const size_t reactionIndex) {
  if (sidecar.journeyId.empty() || commentId.empty() || reactionIndex >= REACTION_COUNT) return false;

  const std::string myUid = READBOOKY_AUTH.session().uid;
  if (myUid.empty()) return false;

  bool adding = true;
  ReadBookYBookCache cache;
  ReadBookYStorage::loadBookCache(sidecar.journeyId, cache);
  for (auto& c : cache.comments) {
    if (c.id == commentId) {
      auto& list = c.reactions[reactionIndex];
      auto it = std::find(list.begin(), list.end(), myUid);
      if (it != list.end()) {
        list.erase(it);
        adding = false;
      } else {
        list.push_back(myUid);
        adding = true;
      }
      break;
    }
  }
  ReadBookYStorage::saveBookCache(cache);

  JsonDocument pDoc;
  pDoc["commentId"] = commentId;
  pDoc["reactionKey"] = REACTION_KEYS[reactionIndex];

  ReadBookYOutboxOp op;
  op.operationId = "op_" + ReadBookYAnchors::generateUuidV4();
  op.journeyId = sidecar.journeyId;
  op.bookId = sidecar.bookId;
  op.editionId = sidecar.editionId;
  op.type = adding ? "add_reaction" : "remove_reaction";
  op.entityId = commentId;
  serializeJson(pDoc, op.payloadJson);
  op.createdAtMs = nowEpochMs();

  const bool ok = READBOOKY_OUTBOX.enqueue(op);
  if (ok) triggerBackgroundSync(sidecar.journeyId);
  return ok;
}

bool ReadBookYSync::syncJourneyNow(const std::string& journeyId, const std::string& bookId,
                                   const std::string& editionId, const bool mirrorClippings, std::string& errorOut,
                                   SyncTestReport* metricsOut) {
  errorOut.clear();
  if (journeyId.empty()) return false;

  std::lock_guard<std::mutex> lock(syncMutex_);
  const uint64_t syncStartMs = static_cast<uint64_t>(esp_timer_get_time() / 1000LL);
  const std::string syncReqId =
      (metricsOut && isValidRequestId(metricsOut->requestId)) ? metricsOut->requestId : generateRequestId('R');

  std::string idToken;
  if (!READBOOKY_AUTH.ensureIdToken(idToken, errorOut)) {
    ReadBookYError authErr = READBOOKY_AUTH.lastError();
    if (!authErr.hasError()) {
      authErr = makeError(ErrorCode::AuthRefreshFailed, NetStage::AuthRefresh, "/device/v1/sync", syncReqId, 0, 0,
                          errorOut);
    }
    const uint32_t elapsed = static_cast<uint32_t>((static_cast<uint64_t>(esp_timer_get_time() / 1000LL) - syncStartMs));
    READBOOKY_DIAG.recordSyncResult(false, authErr.requestId.empty() ? syncReqId : authErr.requestId, elapsed, 0, 0, 0,
                                    0, false, authErr);
    if (metricsOut) {
      metricsOut->ok = false;
      metricsOut->requestId = authErr.requestId.empty() ? syncReqId : authErr.requestId;
      metricsOut->elapsedMs = elapsed;
      metricsOut->error = authErr;
    }
    std::lock_guard<std::mutex> sl(statusMutex_);
    lastDiagError_ = authErr;
    lastError_ = formatCompactErrorSummary(authErr);
    errorOut = lastError_;
    return false;
  }

  // Extract only book metadata + composite cursor and immediately release the full book cache
  // so internal DRAM stays maximally free and unfragmented across the HTTPS/TLS request.
  std::string resolvedBookId = bookId;
  std::string resolvedEditionId = editionId;
  ReadBookYSyncCursor syncCursor;
  {
    ReadBookYBookCache tmpCache;
    ReadBookYStorage::loadBookCache(journeyId, tmpCache);
    if (resolvedBookId.empty()) resolvedBookId = tmpCache.bookId;
    if (resolvedEditionId.empty()) resolvedEditionId = tmpCache.editionId;
    syncCursor = tmpCache.cursor;
  }

  // Gather pending WAL operations for this journey and immediately release unrelated outbox items.
  std::vector<ReadBookYOutboxOp> journeyOps;
  {
    std::vector<ReadBookYOutboxOp> allPending;
    READBOOKY_OUTBOX.loadPending(allPending);
    for (auto& op : allPending) {
      if (op.journeyId == journeyId && journeyOps.size() < MAX_OUTBOX_BATCH_OPS) {
        journeyOps.push_back(std::move(op));
      }
    }
  }

  READBOOKY_LOG.log(LogSeverity::Info, "SYNC", "SYNC_START", syncReqId, "/device/v1/sync",
                    "pending=" + std::to_string(journeyOps.size()));

  bool sentOps = false;
  bool hasMore = true;
  int pageLoops = 0;
  uint32_t totalUploaded = 0;
  uint32_t totalAccepted = 0;
  uint32_t totalRejected = 0;
  uint32_t totalChanges = 0;
  bool anyResetRequired = false;
  int lastHttpStatus = 0;
  std::string lastReqId = syncReqId;

  while (hasMore && pageLoops < 10) {
    ++pageLoops;
    const std::string pageReqId = (pageLoops == 1) ? syncReqId : generateRequestId('R');
    lastReqId = pageReqId;
    std::string reqBody;
    {
      JsonDocument reqDoc(&PsramJsonAllocator::instance());
      reqDoc["journeyId"] = journeyId;
      if (!resolvedBookId.empty()) reqDoc["bookId"] = resolvedBookId;
      if (!resolvedEditionId.empty()) reqDoc["editionId"] = resolvedEditionId;
      reqDoc["deviceId"] = READBOOKY_AUTH.deviceId();
      reqDoc["limit"] = 100;

      if (syncCursor.initialized) {
        JsonObject cObj = reqDoc["cursor"].to<JsonObject>();
        cObj["changedAtMs"] = syncCursor.changedAtMs;
        cObj["changeId"] = syncCursor.changeId;
      } else {
        reqDoc["cursor"] = nullptr;
      }

      if (!sentOps && !journeyOps.empty()) {
        JsonArray opsArr = reqDoc["operations"].to<JsonArray>();
        for (const auto& op : journeyOps) {
          JsonObject o = opsArr.add<JsonObject>();
          o["operationId"] = op.operationId;
          o["type"] = op.type;
          o["entityId"] = op.entityId;
          JsonDocument pParsed(&PsramJsonAllocator::instance());
          if (!deserializeJson(pParsed, op.payloadJson)) {
            o["payload"] = pParsed.as<JsonVariantConst>();
          }
        }
        totalUploaded += static_cast<uint32_t>(journeyOps.size());
        sentOps = true;
      }

      serializeJson(reqDoc, reqBody);
    }

    const std::string url = std::string(READBOOKY_API_BASE_URL) + "/sync";
    ReadBookYClient::recordNetworkTelemetry("SYNC_PRE", pageReqId, url, NetStage::TcpConnect,
                                            "page=" + std::to_string(pageLoops));
    HttpRequestOptions reqOpts;
    reqOpts.requestId = pageReqId;
    reqOpts.connectTimeoutMs = HTTP_CONNECT_TLS_TIMEOUT_MS;
    reqOpts.responseTimeoutMs = HTTP_SYNC_RESPONSE_TIMEOUT_MS;
    reqOpts.errorContext = ErrorCategory::Sync;
    HttpResponse res = ReadBookYClient::postJson(url, reqBody, idToken, reqOpts);
    std::string().swap(reqBody);
    lastHttpStatus = res.statusCode;

    if (!res.ok()) {
      ReadBookYAuth::secureScrub(idToken);
      ReadBookYError diagErr = res.diagError.hasError()
                                   ? res.diagError
                                   : makeError(classifyHttpStatus(res.statusCode, ErrorCategory::Sync),
                                               NetStage::ReadResponse, url, pageReqId, res.statusCode, res.elapsedMs);
      const uint32_t elapsed =
          static_cast<uint32_t>((static_cast<uint64_t>(esp_timer_get_time() / 1000LL) - syncStartMs));
      ReadBookYClient::recordNetworkTelemetry("SYNC_POST_FAIL", pageReqId, url, diagErr.stage, "fail", &diagErr);
      READBOOKY_DIAG.recordSyncResult(false, pageReqId, elapsed, totalUploaded, totalAccepted, totalRejected,
                                      totalChanges, anyResetRequired, diagErr);
      if (metricsOut) {
        metricsOut->ok = false;
        metricsOut->requestId = pageReqId;
        metricsOut->httpStatus = res.statusCode;
        metricsOut->elapsedMs = elapsed;
        metricsOut->uploaded = totalUploaded;
        metricsOut->accepted = totalAccepted;
        metricsOut->rejected = totalRejected;
        metricsOut->changesReturned = totalChanges;
        metricsOut->resetRequired = anyResetRequired;
        metricsOut->error = diagErr;
      }
      errorOut = formatCompactErrorSummary(diagErr);
      std::lock_guard<std::mutex> sl(statusMutex_);
      lastDiagError_ = diagErr;
      lastError_ = errorOut;
      return false;
    }

    JsonDocument respDoc(&PsramJsonAllocator::instance());
    const bool parseFailed = static_cast<bool>(deserializeJson(respDoc, res.body));
    std::string().swap(res.body);
    if (parseFailed) {
      ReadBookYAuth::secureScrub(idToken);
      const uint32_t elapsed =
          static_cast<uint32_t>((static_cast<uint64_t>(esp_timer_get_time() / 1000LL) - syncStartMs));
      ReadBookYError diagErr = makeError(ErrorCode::InvalidServerResponse, NetStage::ParseResponse, url, pageReqId,
                                         res.statusCode, res.elapsedMs, "Invalid sync JSON response");
      READBOOKY_DIAG.recordSyncResult(false, pageReqId, elapsed, totalUploaded, totalAccepted, totalRejected,
                                      totalChanges, anyResetRequired, diagErr);
      if (metricsOut) {
        metricsOut->ok = false;
        metricsOut->requestId = pageReqId;
        metricsOut->httpStatus = res.statusCode;
        metricsOut->elapsedMs = elapsed;
        metricsOut->error = diagErr;
      }
      errorOut = formatCompactErrorSummary(diagErr);
      std::lock_guard<std::mutex> sl(statusMutex_);
      lastDiagError_ = diagErr;
      lastError_ = errorOut;
      return false;
    }

    // Apply acknowledged operations, snapshot/delta, and cursor in a tight scope AFTER TLS is closed.
    {
      ReadBookYBookCache cache;
      ReadBookYStorage::loadBookCache(journeyId, cache);
      cache.journeyId = journeyId;
      if (!resolvedBookId.empty()) cache.bookId = resolvedBookId;
      if (!resolvedEditionId.empty()) cache.editionId = resolvedEditionId;

      // 1. Acknowledge & atomically compact WAL operations (ONLY for explicitly accepted/rejected ops)
      if (!journeyOps.empty()) {
        std::unordered_set<std::string> ackedIds;
        std::vector<ReadBookYOutboxOp> rejectedList;
        for (JsonObjectConst opRes : respDoc["operationResults"].as<JsonArrayConst>()) {
          const std::string opId = opRes["operationId"] | "";
          const std::string st = opRes["status"] | "";
          if (opId.empty()) continue;
          if (st == "ok") {
            ackedIds.insert(opId);
            ++totalAccepted;
            const std::string entId = opRes["entityId"] | "";
            const std::string srvAnchorId = opRes["anchorId"] | "";
            const std::string srvCfi = opRes["cfiRange"] | "";
            const uint32_t srvOrd = opRes["ordinal"] | 0U;
            if (!entId.empty() && !srvAnchorId.empty()) {
              for (auto& h : cache.highlights) {
                if (h.id == entId) {
                  const std::string oldAnchorId = h.anchorId;
                  h.anchorId = srvAnchorId;
                  if (!srvCfi.empty()) h.cfiRange = srvCfi;
                  if (srvOrd > 0) h.ordinal = srvOrd;
                  if (oldAnchorId != srvAnchorId) {
                    for (auto& a : cache.anchors) {
                      if (a.id == oldAnchorId) a.id = srvAnchorId;
                    }
                    for (auto& c : cache.comments) {
                      if (c.anchorId == oldAnchorId) c.anchorId = srvAnchorId;
                    }
                  }
                  break;
                }
              }
            }
          } else if (st == "rejected") {
            ++totalRejected;
            for (auto& srcOp : journeyOps) {
              if (srcOp.operationId == opId) {
                srcOp.lastError = opRes["message"] | (opRes["code"] | "rejected");
                rejectedList.push_back(srcOp);
                break;
              }
            }
          }
        }
        if (!ackedIds.empty() || !rejectedList.empty()) {
          READBOOKY_OUTBOX.acknowledgeAndCompact(ackedIds, rejectedList);
        }
        journeyOps.clear();
      }

      // 2. Apply snapshot (`resetRequired` or initial sync) OR incremental delta changes
      const bool snapshotIncluded = respDoc["snapshotIncluded"] | false;
      if (respDoc["resetRequired"] | false) anyResetRequired = true;
      if (snapshotIncluded && !respDoc["snapshot"].isNull()) {
        JsonObjectConst snap = respDoc["snapshot"].as<JsonObjectConst>();
        totalChanges += static_cast<uint32_t>(snap["highlights"].as<JsonArrayConst>().size() +
                                              snap["comments"].as<JsonArrayConst>().size() +
                                              snap["anchors"].as<JsonArrayConst>().size());
        applySnapshotToCache(snap, cache);
      } else {
        JsonArrayConst chArr = respDoc["changes"].as<JsonArrayConst>();
        totalChanges += static_cast<uint32_t>(chArr.size());
        applyDeltaChangesToCache(chArr, cache);
        parsePositionFromJson(respDoc["position"].as<JsonObjectConst>(), cache.position);
      }

      // 3. Advance deterministic composite cursor `(changedAtMs, changeId)`
      if (!respDoc["cursor"].isNull()) {
        cache.cursor.changedAtMs = respDoc["cursor"]["changedAtMs"] | cache.cursor.changedAtMs;
        cache.cursor.changeId = respDoc["cursor"]["changeId"] | "";
        cache.cursor.initialized = true;
      }
      syncCursor = cache.cursor;
      ReadBookYStorage::saveBookCache(cache);
      if (mirrorClippings && !(respDoc["hasMore"] | false)) {
        ReadBookYAnchors::mirrorToCrossPointClippings(cache);
      }
    }

    hasMore = respDoc["hasMore"] | false;
    ReadBookYClient::recordNetworkTelemetry("SYNC_POST_OK", pageReqId, url, NetStage::SyncApply,
                                            "ok_page=" + std::to_string(pageLoops));
  }

  ReadBookYAuth::secureScrub(idToken);

  // Also flush & poll Page questions for this journey while online
  std::string pageErr;
  READBOOKY_PAGE.flushAndPollJourney(journeyId, pageErr);

  const uint32_t totalElapsed =
      static_cast<uint32_t>((static_cast<uint64_t>(esp_timer_get_time() / 1000LL) - syncStartMs));
  ReadBookYError partialErr;
  if (totalRejected > 0) {
    partialErr = makeError(ErrorCode::SyncPartialReject, NetStage::SyncApply, "/device/v1/sync", lastReqId,
                           lastHttpStatus, totalElapsed,
                           std::to_string(totalRejected) + " queued item(s) rejected by server");
  }
  READBOOKY_DIAG.recordSyncResult(true, lastReqId, totalElapsed, totalUploaded, totalAccepted, totalRejected,
                                  totalChanges, anyResetRequired, partialErr);

  if (metricsOut) {
    metricsOut->ok = true;
    metricsOut->requestId = lastReqId;
    metricsOut->httpStatus = lastHttpStatus;
    metricsOut->elapsedMs = totalElapsed;
    metricsOut->uploaded += totalUploaded;
    metricsOut->accepted += totalAccepted;
    metricsOut->rejected += totalRejected;
    metricsOut->changesReturned += totalChanges;
    metricsOut->resetRequired = metricsOut->resetRequired || anyResetRequired;
    if (partialErr.hasError()) metricsOut->error = partialErr;
  }

  lastSyncMs_.store(nowEpochMs(), std::memory_order_release);
  {
    std::lock_guard<std::mutex> sl(statusMutex_);
    lastError_.clear();
    lastDiagError_ = partialErr;
  }
  return true;
}

bool ReadBookYSync::syncAllNow(std::string& errorOut, NotificationSyncSummary* notifSummaryOut) {
  errorOut.clear();
  if (notifSummaryOut) *notifSummaryOut = {};
  if (!READBOOKY_AUTH.isSignedIn()) {
    ReadBookYError e = makeError(ErrorCode::AuthNotSignedIn, NetStage::AuthRefresh);
    {
      std::lock_guard<std::mutex> sl(statusMutex_);
      lastDiagError_ = e;
      lastError_ = formatCompactErrorSummary(e);
    }
    errorOut = formatCompactErrorSummary(e);
    return false;
  }

  // Collect unique journeyIds in tight scopes and release pending/library vectors BEFORE HTTPS sync!
  std::unordered_map<std::string, std::pair<std::string, std::string>> journeys;
  {
    std::vector<ReadBookYOutboxOp> pending;
    READBOOKY_OUTBOX.loadPending(pending);
    for (const auto& op : pending) {
      if (!op.journeyId.empty()) {
        journeys[op.journeyId] = {op.bookId, op.editionId};
      }
    }
  }
  {
    std::vector<ReadBookYBookMeta> lib;
    if (ReadBookYStorage::loadLibraryCache(lib)) {
      for (const auto& b : lib) {
        if (b.downloaded && !b.journeyId.empty()) {
          journeys[b.journeyId] = {b.bookId, b.editionId};
        }
      }
    }
  }

  bool allOk = true;
  for (const auto& kv : journeys) {
    std::string err;
    if (!syncJourneyNow(kv.first, kv.second.first, kv.second.second, /*mirrorClippings=*/false, err)) {
      allOk = false;
      if (errorOut.empty()) errorOut = err;
    }
  }

  // Refresh library metadata when online
  std::vector<ReadBookYBookMeta> refreshed;
  std::string libErr;
  if (!fetchLibrary(refreshed, libErr)) {
    if (journeys.empty()) {
      allOk = false;
      if (errorOut.empty()) errorOut = libErr;
    }
  }

  // Fetch & reconcile explicit notifications AFTER core social/library sync.
  // Notification failure is strictly isolated: it MUST NEVER cause core social sync to fail
  // or drop any local outbox changes!
  NotificationSyncSummary notifSummary;
  std::string notifErr;
  READBOOKY_NOTIFS.syncNotificationsNow(notifSummary, notifErr);
  if (notifSummaryOut) {
    *notifSummaryOut = notifSummary;
  }

  // Piggyback passive 24-hour OTA check ONLY while Wi-Fi is already connected.
  // Never wakes Wi-Fi and never installs silently.
  READBOOKY_OTA.maybePassiveCheckWhileOnline();
  return allOk;
}

bool ReadBookYSync::runSyncTest(SyncTestReport& outReport,
                                const std::function<void(const char* stageText)>& onStage) {
  outReport = {};
  outReport.testId = generateRequestId('T');
  outReport.requestId = generateRequestId('R');
  outReport.pendingBefore = READBOOKY_OUTBOX.pendingCount();

  const uint64_t t0 = static_cast<uint64_t>(esp_timer_get_time() / 1000LL);
  READBOOKY_LOG.log(LogSeverity::Info, "DIAG", "SYNC_TEST_START", outReport.requestId, "/device/v1/sync",
                    "pending=" + std::to_string(outReport.pendingBefore));

  if (onStage) onStage("Checking account & Wi-Fi...");
  if (!READBOOKY_AUTH.isSignedIn()) {
    outReport.error = makeError(ErrorCode::AuthNotSignedIn, NetStage::AuthRefresh, "/device/v1/sync",
                                outReport.requestId);
    outReport.stageSummary = "Not signed in";
    outReport.pendingAfter = READBOOKY_OUTBOX.pendingCount();
    READBOOKY_DIAG.recordError("SYNC_TEST_FAIL", outReport.error);
    return false;
  }

  std::unordered_map<std::string, std::pair<std::string, std::string>> journeys;
  {
    std::vector<ReadBookYOutboxOp> pending;
    READBOOKY_OUTBOX.loadPending(pending);
    for (const auto& op : pending) {
      if (!op.journeyId.empty()) journeys[op.journeyId] = {op.bookId, op.editionId};
    }
  }
  {
    std::vector<ReadBookYBookMeta> lib;
    if (ReadBookYStorage::loadLibraryCache(lib)) {
      for (const auto& b : lib) {
        if (b.downloaded && !b.journeyId.empty()) journeys[b.journeyId] = {b.bookId, b.editionId};
      }
    }
  }

  if (journeys.empty()) {
    // No downloaded books or queued ops yet -> test authenticated library refresh cleanly.
    if (onStage) onStage("Syncing ReadBooky library...");
    std::string libErr;
    std::vector<ReadBookYBookMeta> fetched;
    const bool ok = fetchLibrary(fetched, libErr);
    outReport.elapsedMs = static_cast<uint32_t>(static_cast<uint64_t>(esp_timer_get_time() / 1000LL) - t0);
    outReport.pendingAfter = READBOOKY_OUTBOX.pendingCount();
    outReport.ok = ok;
    if (ok) {
      outReport.httpStatus = 200;
      outReport.stageSummary = "Library synced (" + std::to_string(fetched.size()) + " books)";
      READBOOKY_DIAG.recordSyncResult(true, outReport.requestId, outReport.elapsedMs, 0, 0, 0,
                                      static_cast<uint32_t>(fetched.size()), false, {});
    } else {
      outReport.error = lastDiagError();
      outReport.httpStatus = outReport.error.httpStatus;
      outReport.requestId = outReport.error.requestId.empty() ? outReport.requestId : outReport.error.requestId;
      outReport.stageSummary = "Library sync failed";
    }
    return ok;
  }

  bool allOk = true;
  for (const auto& kv : journeys) {
    if (onStage) onStage("Uploading queue & pulling changes...");
    std::string err;
    if (!syncJourneyNow(kv.first, kv.second.first, kv.second.second, /*mirrorClippings=*/false, err, &outReport)) {
      allOk = false;
      break;
    }
  }

  outReport.elapsedMs = static_cast<uint32_t>(static_cast<uint64_t>(esp_timer_get_time() / 1000LL) - t0);
  outReport.pendingAfter = READBOOKY_OUTBOX.pendingCount();
  outReport.ok = allOk;
  outReport.stageSummary = allOk
                               ? (outReport.rejected > 0 ? "Completed with rejected items" : "Sync completed")
                               : ("Failed at " + std::string(stageName(outReport.error.stage)));
  return allOk;
}

void ReadBookYSync::backgroundSyncTask(void* param) {
  std::unique_ptr<BgSyncArg> arg(static_cast<BgSyncArg*>(param));
  auto& self = ReadBookYSync::getInstance();

  const auto intHeap = HalMemory::getInternalHeap();
  if (ReadBookYClient::isWifiReady() && READBOOKY_AUTH.isSignedIn() && intHeap.freeBytes >= MIN_SYNC_FREE_HEAP &&
      intHeap.largestBlockBytes >= 24U * 1024U) {
    std::string err;
    if (arg && !arg->priorityJourneyId.empty()) {
      std::string bId;
      std::string edId;
      {
        ReadBookYBookCache c;
        ReadBookYStorage::loadBookCache(arg->priorityJourneyId, c);
        bId = c.bookId;
        edId = c.editionId;
      }
      self.syncJourneyNow(arg->priorityJourneyId, bId, edId, /*mirrorClippings=*/false, err);
      NotificationSyncSummary notifSummary;
      std::string notifErr;
      READBOOKY_NOTIFS.syncNotificationsNow(notifSummary, notifErr);
    } else {
      self.syncAllNow(err);
    }
  }

  self.syncRunning_.store(false, std::memory_order_release);
  vTaskDelete(nullptr);
}

void ReadBookYSync::triggerBackgroundSync(const std::string& priorityJourneyId) {
  if (!READBOOKY_AUTH.isSignedIn() || !ReadBookYClient::isWifiReady()) return;
  const auto intHeap = HalMemory::getInternalHeap();
  if (intHeap.freeBytes < MIN_SYNC_FREE_HEAP || intHeap.largestBlockBytes < 24U * 1024U) {
    LOG_DBG("RBYSYNC", "Skipping background sync: low/fragmented internal heap (%zu free, %zu max block)",
            intHeap.freeBytes, intHeap.largestBlockBytes);
    return;
  }
  bool expected = false;
  if (!syncRunning_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
    return;  // Already running
  }

  auto* arg = new (std::nothrow) BgSyncArg{priorityJourneyId};
  if (!arg) {
    syncRunning_.store(false, std::memory_order_release);
    return;
  }

  BaseType_t rc = xTaskCreatePinnedToCore(backgroundSyncTask, "RbySync", 12288, arg, 1, nullptr, 0);
  if (rc != pdPASS) {
    delete arg;
    syncRunning_.store(false, std::memory_order_release);
  }
}

void ReadBookYSync::prepareForSleep() {
  if (!SETTINGS.readbookySyncOnSleep) return;
  if (!READBOOKY_AUTH.isSignedIn() || !ReadBookYClient::isWifiReady()) return;
  if (READBOOKY_OUTBOX.pendingCount() == 0 && READBOOKY_PAGE.totalQueuedOfflineCount() == 0 &&
      READBOOKY_NOTIFS.pendingReadOpCount() == 0) {
    return;
  }
  if (HalMemory::getInternalHeap().freeBytes < MIN_SYNC_FREE_HEAP) return;

  LOG_INF("RBYSYNC", "Running bounded pre-sleep ReadBookY flush");
  std::string err;
  syncAllNow(err);
}

std::string ReadBookYSync::lastError() const {
  std::lock_guard<std::mutex> lock(statusMutex_);
  return lastError_;
}

ReadBookYError ReadBookYSync::lastDiagError() const {
  std::lock_guard<std::mutex> lock(statusMutex_);
  return lastDiagError_;
}

std::string ReadBookYSync::statusSummary() const {
  if (!READBOOKY_AUTH.isSignedIn()) return "Not signed in";
  const size_t pending = READBOOKY_OUTBOX.pendingCount();
  const size_t rejected = READBOOKY_OUTBOX.rejectedCount();
  if (isSyncing()) return "Syncing...";
  if (!ReadBookYClient::isWifiReady()) {
    if (pending > 0) return "Offline (" + std::to_string(pending) + " queued)";
    return "Offline";
  }
  if (pending > 0) return std::to_string(pending) + " queued to sync";
  if (rejected > 0) return "Synced (" + std::to_string(rejected) + " failed)";
  const std::string err = lastError();
  if (!err.empty()) return "Sync error: " + err;
  return "Synced";
}

}  // namespace readbooky

#endif  // ENABLE_READBOOKY
