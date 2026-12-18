#include "ReadBookYNotifications.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <unordered_set>

#if defined(ENABLE_READBOOKY) && defined(ESP_PLATFORM)
#include <HalMemory.h>
#include <HalStorage.h>
#include <Logging.h>
#include <TrustedTime.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "ReadBookYAuth.h"
#include "ReadBookYClient.h"
#include "ReadBookYDiagnostics.h"
#include "ReadBookYLog.h"
#include "ReadBookYStorage.h"
#endif

namespace readbooky {

namespace {

// ---------------------------------------------------------------------------
// Minimal, strict, freestanding JSON parser & serializer (zero ArduinoJson
// dependency so the exact same code is host-tested under C++17 and runs on
// ESP32-S3 with minimal DRAM allocation).
// ---------------------------------------------------------------------------

std::string jsonEscape(const std::string& raw) {
  std::string out;
  out.reserve(raw.size() + 8);
  for (unsigned char c : raw) {
    switch (c) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\b':
        out += "\\b";
        break;
      case '\f':
        out += "\\f";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (c < 0x20U) {
          char buf[8];
          snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
          out += buf;
        } else {
          out.push_back(static_cast<char>(c));
        }
        break;
    }
  }
  return out;
}

struct JsonCursor {
  const std::string& src;
  size_t pos = 0;

  void skipWs() {
    while (pos < src.size()) {
      const unsigned char c = static_cast<unsigned char>(src[pos]);
      if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
        ++pos;
      } else {
        break;
      }
    }
  }

  bool eof() {
    skipWs();
    return pos >= src.size();
  }

  char peek() {
    skipWs();
    return pos < src.size() ? src[pos] : '\0';
  }

  bool consume(const char expected) {
    skipWs();
    if (pos < src.size() && src[pos] == expected) {
      ++pos;
      return true;
    }
    return false;
  }

  bool parseString(std::string& out) {
    out.clear();
    if (!consume('"')) return false;
    while (pos < src.size()) {
      const char c = src[pos++];
      if (c == '"') return true;
      if (c == '\\') {
        if (pos >= src.size()) return false;
        const char esc = src[pos++];
        switch (esc) {
          case '"':
            out.push_back('"');
            break;
          case '\\':
            out.push_back('\\');
            break;
          case '/':
            out.push_back('/');
            break;
          case 'b':
            out.push_back('\b');
            break;
          case 'f':
            out.push_back('\f');
            break;
          case 'n':
            out.push_back('\n');
            break;
          case 'r':
            out.push_back('\r');
            break;
          case 't':
            out.push_back('\t');
            break;
          case 'u': {
            if (pos + 4 > src.size()) return false;
            unsigned code = 0;
            for (int i = 0; i < 4; ++i) {
              const char h = src[pos++];
              code <<= 4;
              if (h >= '0' && h <= '9') code |= static_cast<unsigned>(h - '0');
              else if (h >= 'a' && h <= 'f') code |= static_cast<unsigned>(10 + h - 'a');
              else if (h >= 'A' && h <= 'F') code |= static_cast<unsigned>(10 + h - 'A');
              else return false;
            }
            // Convert common punctuation / ASCII cleanly so e-ink built-in fonts never print replacement boxes.
            if (code >= 0x20U && code <= 0x7EU) {
              out.push_back(static_cast<char>(code));
            } else if (code == 0x2018U || code == 0x2019U) {
              out.push_back('\'');
            } else if (code == 0x201CU || code == 0x201DU) {
              out.push_back('"');
            } else if (code == 0x2013U || code == 0x2014U) {
              out.push_back('-');
            } else if (code == 0x2026U) {
              out += "...";
            } else if (code == 0x00A0U) {
              out.push_back(' ');
            } else if (code >= 0xD800U && code <= 0xDBFFU) {
              // Skip trailing low surrogate if present
              if (pos + 6 <= src.size() && src[pos] == '\\' && src[pos + 1] == 'u') {
                pos += 6;
              }
            }
            break;
          }
          default:
            out.push_back(esc);
            break;
        }
      } else {
        out.push_back(c);
      }
    }
    return false;
  }

  bool parseInt64(int64_t& out) {
    skipWs();
    if (pos >= src.size()) return false;
    const size_t start = pos;
    if (src[pos] == '-') ++pos;
    if (pos >= src.size() || !std::isdigit(static_cast<unsigned char>(src[pos]))) return false;
    while (pos < src.size() && std::isdigit(static_cast<unsigned char>(src[pos]))) ++pos;
    // Allow optional decimal/exponent in JSON numbers by ignoring fractional part cleanly
    if (pos < src.size() && src[pos] == '.') {
      ++pos;
      while (pos < src.size() && std::isdigit(static_cast<unsigned char>(src[pos]))) ++pos;
    }
    if (pos < src.size() && (src[pos] == 'e' || src[pos] == 'E')) {
      ++pos;
      if (pos < src.size() && (src[pos] == '+' || src[pos] == '-')) ++pos;
      while (pos < src.size() && std::isdigit(static_cast<unsigned char>(src[pos]))) ++pos;
    }
    char* endPtr = nullptr;
    const std::string slice = src.substr(start, pos - start);
    const double d = std::strtod(slice.c_str(), &endPtr);
    if (!endPtr || endPtr == slice.c_str()) return false;
    out = static_cast<int64_t>(d);
    return true;
  }

  bool parseBool(bool& out) {
    skipWs();
    if (src.compare(pos, 4, "true") == 0) {
      pos += 4;
      out = true;
      return true;
    }
    if (src.compare(pos, 5, "false") == 0) {
      pos += 5;
      out = false;
      return true;
    }
    return false;
  }

  bool parseNull() {
    skipWs();
    if (src.compare(pos, 4, "null") == 0) {
      pos += 4;
      return true;
    }
    return false;
  }

  bool skipValue(int depth = 0) {
    if (depth > 16) return false;
    const char c = peek();
    if (c == '\0') return false;
    if (c == '"') {
      std::string dummy;
      return parseString(dummy);
    }
    if (c == 't' || c == 'f') {
      bool b = false;
      return parseBool(b);
    }
    if (c == 'n') {
      return parseNull();
    }
    if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
      int64_t n = 0;
      return parseInt64(n);
    }
    if (c == '[') {
      ++pos;
      if (consume(']')) return true;
      while (true) {
        if (!skipValue(depth + 1)) return false;
        if (consume(']')) return true;
        if (!consume(',')) return false;
      }
    }
    if (c == '{') {
      ++pos;
      if (consume('}')) return true;
      while (true) {
        std::string key;
        if (!parseString(key) || !consume(':') || !skipValue(depth + 1)) return false;
        if (consume('}')) return true;
        if (!consume(',')) return false;
      }
    }
    return false;
  }
};

bool parseNullableString(JsonCursor& cur, std::string& out) {
  if (cur.peek() == 'n') {
    out.clear();
    return cur.parseNull();
  }
  return cur.parseString(out);
}

bool parseStringArray(JsonCursor& cur, std::vector<std::string>& out, const size_t maxCount = 256U) {
  out.clear();
  if (!cur.consume('[')) return false;
  if (cur.consume(']')) return true;
  while (true) {
    std::string val;
    if (!parseNullableString(cur, val)) return false;
    if (!val.empty() && out.size() < maxCount) {
      out.push_back(std::move(val));
    }
    if (cur.consume(']')) return true;
    if (!cur.consume(',')) return false;
  }
}

bool parseNotificationObject(JsonCursor& cur, NotificationItem& item) {
  item = {};
  if (!cur.consume('{')) return false;
  if (cur.consume('}')) return true;

  while (true) {
    std::string key;
    if (!cur.parseString(key) || !cur.consume(':')) return false;

    if (key == "id") {
      if (!parseNullableString(cur, item.id)) return false;
    } else if (key == "journeyId") {
      if (!parseNullableString(cur, item.journeyId)) return false;
    } else if (key == "bookId") {
      if (!parseNullableString(cur, item.bookId)) return false;
    } else if (key == "journeyTitle") {
      if (!parseNullableString(cur, item.journeyTitle)) return false;
    } else if (key == "type") {
      if (!parseNullableString(cur, item.type)) return false;
    } else if (key == "actorUid") {
      if (!parseNullableString(cur, item.actorUid)) return false;
    } else if (key == "actorName") {
      if (!parseNullableString(cur, item.actorName)) return false;
    } else if (key == "anchorId") {
      if (!parseNullableString(cur, item.anchorId)) return false;
    } else if (key == "highlightId") {
      if (!parseNullableString(cur, item.highlightId)) return false;
    } else if (key == "commentId") {
      if (!parseNullableString(cur, item.commentId)) return false;
    } else if (key == "replyId") {
      if (!parseNullableString(cur, item.replyId)) return false;
    } else if (key == "chapterLabel") {
      if (!parseNullableString(cur, item.chapterLabel)) return false;
    } else if (key == "title") {
      if (!parseNullableString(cur, item.title)) return false;
    } else if (key == "preview") {
      if (!parseNullableString(cur, item.preview)) return false;
    } else if (key == "spineIndex") {
      if (cur.peek() == 'n') {
        if (!cur.parseNull()) return false;
        item.spineIndex = -1;
      } else {
        int64_t v = -1;
        if (!cur.parseInt64(v)) return false;
        item.spineIndex = static_cast<int>(v);
      }
    } else if (key == "count") {
      if (cur.peek() == 'n') {
        if (!cur.parseNull()) return false;
        item.count = 0;
      } else {
        int64_t v = 0;
        if (!cur.parseInt64(v)) return false;
        item.count = static_cast<int>(std::max<int64_t>(0, v));
      }
    } else if (key == "read") {
      if (!cur.parseBool(item.read)) return false;
    } else if (key == "createdAtMs") {
      if (cur.peek() == 'n') {
        if (!cur.parseNull()) return false;
        item.createdAtMs = 0;
      } else if (!cur.parseInt64(item.createdAtMs)) {
        return false;
      }
    } else if (key == "updatedAtMs") {
      if (cur.peek() == 'n') {
        if (!cur.parseNull()) return false;
        item.updatedAtMs = 0;
      } else if (!cur.parseInt64(item.updatedAtMs)) {
        return false;
      }
    } else {
      if (!cur.skipValue()) return false;
    }

    if (cur.consume('}')) break;
    if (!cur.consume(',')) return false;
  }

  if (item.id.empty() && !item.journeyId.empty()) item.id = item.journeyId;
  if (item.journeyId.empty() && !item.id.empty()) item.journeyId = item.id;
  if (item.type.empty()) item.type = "comment";
  if (item.updatedAtMs == 0) item.updatedAtMs = item.createdAtMs;
  if (item.createdAtMs == 0) item.createdAtMs = item.updatedAtMs;
  if (!item.read && item.count <= 0) item.count = 1;
  if (item.read) item.count = 0;
  return !item.id.empty();
}

void appendNotificationObjectJson(std::string& out, const NotificationItem& n) {
  out += "{\"id\":\"" + jsonEscape(n.id) + "\"";
  out += ",\"journeyId\":\"" + jsonEscape(n.journeyId) + "\"";
  if (!n.bookId.empty()) out += ",\"bookId\":\"" + jsonEscape(n.bookId) + "\"";
  if (!n.journeyTitle.empty()) out += ",\"journeyTitle\":\"" + jsonEscape(n.journeyTitle) + "\"";
  out += ",\"type\":\"" + jsonEscape(n.type.empty() ? "comment" : n.type) + "\"";
  if (!n.actorUid.empty()) out += ",\"actorUid\":\"" + jsonEscape(n.actorUid) + "\"";
  if (!n.actorName.empty()) out += ",\"actorName\":\"" + jsonEscape(n.actorName) + "\"";
  if (!n.anchorId.empty()) out += ",\"anchorId\":\"" + jsonEscape(n.anchorId) + "\"";
  if (!n.highlightId.empty()) out += ",\"highlightId\":\"" + jsonEscape(n.highlightId) + "\"";
  if (!n.commentId.empty()) out += ",\"commentId\":\"" + jsonEscape(n.commentId) + "\"";
  if (!n.replyId.empty()) out += ",\"replyId\":\"" + jsonEscape(n.replyId) + "\"";
  if (n.spineIndex >= 0) out += ",\"spineIndex\":" + std::to_string(n.spineIndex);
  if (!n.chapterLabel.empty()) out += ",\"chapterLabel\":\"" + jsonEscape(n.chapterLabel) + "\"";
  out += ",\"count\":" + std::to_string(n.read ? 0 : std::max(1, n.count));
  out += ",\"read\":";
  out += n.read ? "true" : "false";
  out += ",\"createdAtMs\":" + std::to_string(n.createdAtMs);
  out += ",\"updatedAtMs\":" + std::to_string(n.updatedAtMs);
  if (!n.title.empty()) out += ",\"title\":\"" + jsonEscape(n.title) + "\"";
  if (!n.preview.empty()) out += ",\"preview\":\"" + jsonEscape(n.preview) + "\"";
  out += "}";
}

bool parsePendingOpObject(JsonCursor& cur, PendingNotifReadOp& op) {
  op = {};
  if (!cur.consume('{')) return false;
  if (cur.consume('}')) return true;
  while (true) {
    std::string key;
    if (!cur.parseString(key) || !cur.consume(':')) return false;
    if (key == "id") {
      if (!parseNullableString(cur, op.id)) return false;
    } else if (key == "seenUpdatedAtMs") {
      if (!cur.parseInt64(op.seenUpdatedAtMs)) return false;
    } else if (key == "queuedAtMs") {
      if (!cur.parseInt64(op.queuedAtMs)) return false;
    } else if (key == "markAll") {
      if (!cur.parseBool(op.markAll)) return false;
    } else {
      if (!cur.skipValue()) return false;
    }
    if (cur.consume('}')) break;
    if (!cur.consume(',')) return false;
  }
  return op.markAll || !op.id.empty();
}

bool compareNewestFirst(const NotificationItem& a, const NotificationItem& b) {
  if (a.updatedAtMs != b.updatedAtMs) return a.updatedAtMs > b.updatedAtMs;
  return a.id > b.id;
}

std::string urlEncodeParam(const std::string& raw) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(raw.size() + 8);
  for (unsigned char c : raw) {
    if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      out.push_back(static_cast<char>(c));
    } else {
      out.push_back('%');
      out.push_back(kHex[(c >> 4) & 0x0F]);
      out.push_back(kHex[c & 0x0F]);
    }
  }
  return out;
}

std::string cleanAsciiText(const std::string& raw, const size_t maxChars) {
  std::string out;
  out.reserve(std::min(raw.size(), maxChars > 0 ? maxChars + 4 : raw.size()));
  bool prevSpace = false;
  for (size_t i = 0; i < raw.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(raw[i]);
    if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
      if (!out.empty() && !prevSpace) {
        out.push_back(' ');
        prevSpace = true;
      }
      continue;
    }
    // Map common UTF-8 punctuation cleanly to ASCII for CrossPoint built-in fonts
    if (c == 0xE2U && i + 2 < raw.size()) {
      const unsigned char c1 = static_cast<unsigned char>(raw[i + 1]);
      const unsigned char c2 = static_cast<unsigned char>(raw[i + 2]);
      if (c1 == 0x80U && (c2 == 0x98U || c2 == 0x99U)) {
        out.push_back('\'');
        prevSpace = false;
        i += 2;
        continue;
      }
      if (c1 == 0x80U && (c2 == 0x9CU || c2 == 0x9DU)) {
        out.push_back('"');
        prevSpace = false;
        i += 2;
        continue;
      }
      if (c1 == 0x80U && (c2 == 0x93U || c2 == 0x94U)) {
        out.push_back('-');
        prevSpace = false;
        i += 2;
        continue;
      }
      if (c1 == 0x80U && c2 == 0xA6U) {
        out += "...";
        prevSpace = false;
        i += 2;
        continue;
      }
    }
    if (c >= 0x20U && c <= 0x7EU) {
      out.push_back(static_cast<char>(c));
      prevSpace = false;
    }
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  if (maxChars > 3 && out.size() > maxChars) {
    out.resize(maxChars - 3);
    while (!out.empty() && out.back() == ' ') out.pop_back();
    out += "...";
  }
  return out;
}

void tallyNewByType(const std::string& type, const int delta, NotificationSyncSummary& summary) {
  if (delta <= 0) return;
  summary.newNotifications += delta;
  if (type == "reply") {
    summary.newReplies += delta;
  } else if (type == "comment") {
    summary.newComments += delta;
  } else if (type == "reaction") {
    summary.newReactions += delta;
  } else if (type == "highlight") {
    summary.newHighlights += delta;
  } else {
    summary.newOther += delta;
  }
}

}  // namespace

// ---------------------------------------------------------------------------
// JSON codecs
// ---------------------------------------------------------------------------

bool parseServerNotificationBatchJson(const std::string& json, ServerNotificationBatch& out) {
  out = {};
  JsonCursor cur{json, 0};
  if (!cur.consume('{')) return false;
  bool sawNotificationsField = false;
  if (!cur.consume('}')) {
    while (true) {
      std::string key;
      if (!cur.parseString(key) || !cur.consume(':')) return false;
      if (key == "notifications") {
        sawNotificationsField = true;
        if (!cur.consume('[')) return false;
        if (!cur.consume(']')) {
          while (true) {
            NotificationItem item;
            if (!parseNotificationObject(cur, item)) return false;
            if (out.notifications.size() < MAX_NOTIF_CACHE_ITEMS) {
              out.notifications.push_back(std::move(item));
            }
            if (cur.consume(']')) break;
            if (!cur.consume(',')) return false;
          }
        }
      } else if (key == "activeUnreadIds") {
        if (!parseStringArray(cur, out.activeUnreadIds, MAX_NOTIF_CACHE_ITEMS)) return false;
        out.hasActiveUnreadIds = true;
      } else if (key == "nextCursor") {
        if (!parseNullableString(cur, out.nextCursor)) return false;
      } else if (key == "hasMore") {
        if (!cur.parseBool(out.hasMore)) return false;
      } else if (key == "unreadCount") {
        int64_t v = 0;
        if (!cur.parseInt64(v)) return false;
        out.serverUnreadCount = static_cast<int>(std::max<int64_t>(0, v));
      } else if (key == "unreadItemCount") {
        int64_t v = 0;
        if (!cur.parseInt64(v)) return false;
        out.serverUnreadItemCount = static_cast<int>(std::max<int64_t>(0, v));
      } else if (key == "serverTimeMs") {
        if (!cur.parseInt64(out.serverTimeMs)) return false;
      } else {
        if (!cur.skipValue()) return false;
      }
      if (cur.consume('}')) break;
      if (!cur.consume(',')) return false;
    }
  }
  return sawNotificationsField && cur.eof();
}

bool parseServerNotifReadResponseJson(const std::string& json, ServerNotifReadResponse& out) {
  out = {};
  JsonCursor cur{json, 0};
  if (!cur.consume('{')) return false;
  if (!cur.consume('}')) {
    while (true) {
      std::string key;
      if (!cur.parseString(key) || !cur.consume(':')) return false;
      if (key == "ok") {
        if (!cur.parseBool(out.ok)) return false;
      } else if (key == "markedIds") {
        if (!parseStringArray(cur, out.markedIds, MAX_NOTIF_CACHE_ITEMS)) return false;
      } else if (key == "alreadyReadIds") {
        if (!parseStringArray(cur, out.alreadyReadIds, MAX_NOTIF_CACHE_ITEMS)) return false;
      } else if (key == "skippedNewerIds") {
        if (!parseStringArray(cur, out.skippedNewerIds, MAX_NOTIF_CACHE_ITEMS)) return false;
      } else if (key == "activeUnreadIds") {
        if (!parseStringArray(cur, out.activeUnreadIds, MAX_NOTIF_CACHE_ITEMS)) return false;
        out.hasActiveUnreadIds = true;
      } else if (key == "unreadCount") {
        int64_t v = 0;
        if (!cur.parseInt64(v)) return false;
        out.serverUnreadCount = static_cast<int>(std::max<int64_t>(0, v));
      } else {
        if (!cur.skipValue()) return false;
      }
      if (cur.consume('}')) break;
      if (!cur.consume(',')) return false;
    }
  }
  return cur.eof();
}

std::string buildNotifReadRequestJson(const std::vector<PendingNotifReadOp>& ops, const std::string& deviceId) {
  bool markAll = false;
  std::vector<PendingNotifReadOp> perItem;
  for (const auto& op : ops) {
    if (op.markAll) {
      markAll = true;
    } else if (!op.id.empty()) {
      perItem.push_back(op);
    }
  }

  std::string out = "{";
  if (!deviceId.empty()) {
    out += "\"deviceId\":\"" + jsonEscape(deviceId) + "\",";
  }
  out += "\"markAll\":";
  out += markAll ? "true" : "false";

  if (!perItem.empty()) {
    out += ",\"notificationIds\":[";
    for (size_t i = 0; i < perItem.size(); ++i) {
      if (i > 0) out.push_back(',');
      out += "\"" + jsonEscape(perItem[i].id) + "\"";
    }
    out += "],\"seenUpdatedAtById\":{";
    bool firstSeen = true;
    for (const auto& op : perItem) {
      if (op.seenUpdatedAtMs <= 0) continue;
      if (!firstSeen) out.push_back(',');
      firstSeen = false;
      out += "\"" + jsonEscape(op.id) + "\":" + std::to_string(op.seenUpdatedAtMs);
    }
    out += "}";
  }
  out += "}";
  return out;
}

std::string serializeNotificationItemsJson(const std::vector<NotificationItem>& items) {
  std::string out = "{\"v\":1,\"items\":[";
  for (size_t i = 0; i < items.size(); ++i) {
    if (i > 0) out.push_back(',');
    appendNotificationObjectJson(out, items[i]);
  }
  out += "]}";
  return out;
}

bool parseNotificationItemsJson(const std::string& json, std::vector<NotificationItem>& out) {
  out.clear();
  JsonCursor cur{json, 0};
  if (!cur.consume('{')) return false;
  bool sawItems = false;
  if (!cur.consume('}')) {
    while (true) {
      std::string key;
      if (!cur.parseString(key) || !cur.consume(':')) return false;
      if (key == "items") {
        sawItems = true;
        if (!cur.consume('[')) return false;
        if (!cur.consume(']')) {
          while (true) {
            NotificationItem item;
            if (!parseNotificationObject(cur, item)) return false;
            if (out.size() < MAX_NOTIF_CACHE_ITEMS) {
              out.push_back(std::move(item));
            }
            if (cur.consume(']')) break;
            if (!cur.consume(',')) return false;
          }
        }
      } else {
        if (!cur.skipValue()) return false;
      }
      if (cur.consume('}')) break;
      if (!cur.consume(',')) return false;
    }
  }
  return sawItems && cur.eof();
}

std::string serializeNotificationStateJson(const NotificationStoreState& state) {
  std::string out = "{\"v\":1,\"cursor\":\"" + jsonEscape(state.cursor) + "\",\"pendingReadOps\":[";
  for (size_t i = 0; i < state.pendingReadOps.size(); ++i) {
    if (i > 0) out.push_back(',');
    const auto& op = state.pendingReadOps[i];
    out += "{\"id\":\"" + jsonEscape(op.id) + "\",\"seenUpdatedAtMs\":" + std::to_string(op.seenUpdatedAtMs) +
           ",\"queuedAtMs\":" + std::to_string(op.queuedAtMs) + ",\"markAll\":" + (op.markAll ? "true" : "false") +
           "}";
  }
  out += "]}";
  return out;
}

bool parseNotificationStateJson(const std::string& json, NotificationStoreState& out) {
  out = {};
  JsonCursor cur{json, 0};
  if (!cur.consume('{')) return false;
  bool sawValidField = false;
  if (!cur.consume('}')) {
    while (true) {
      std::string key;
      if (!cur.parseString(key) || !cur.consume(':')) return false;
      if (key == "v") {
        int64_t v = 0;
        if (!cur.parseInt64(v)) return false;
        sawValidField = true;
      } else if (key == "cursor") {
        if (!parseNullableString(cur, out.cursor)) return false;
        sawValidField = true;
      } else if (key == "pendingReadOps") {
        sawValidField = true;
        if (!cur.consume('[')) return false;
        if (!cur.consume(']')) {
          while (true) {
            PendingNotifReadOp op;
            if (!parsePendingOpObject(cur, op)) return false;
            if (out.pendingReadOps.size() < MAX_NOTIF_PENDING_READ_OPS) {
              out.pendingReadOps.push_back(std::move(op));
            }
            if (cur.consume(']')) break;
            if (!cur.consume(',')) return false;
          }
        }
      } else {
        if (!cur.skipValue()) return false;
      }
      if (cur.consume('}')) break;
      if (!cur.consume(',')) return false;
    }
  }
  return sawValidField && cur.eof();
}

// ---------------------------------------------------------------------------
// Navigation resolver & pure e-ink UI formatters
// ---------------------------------------------------------------------------

NotificationNavIntent resolveNotificationNavigation(const NotificationItem& item,
                                                    const std::vector<ReadBookYBookMeta>& library,
                                                    const ReadBookYBookCache* bookCache,
                                                    const std::function<bool(const std::string&)>& fileExists) {
  NotificationNavIntent intent;
  intent.sidecar.journeyId = item.journeyId;
  intent.sidecar.bookId = item.bookId;
  intent.sidecar.title = item.journeyTitle;
  intent.anchorId = item.anchorId;
  intent.highlightId = item.highlightId;
  intent.spineIndex = item.spineIndex;

  for (const auto& b : library) {
    if (!item.journeyId.empty() && b.journeyId == item.journeyId) {
      intent.sidecar.journeyId = b.journeyId;
      intent.sidecar.bookId = b.bookId;
      intent.sidecar.editionId = b.editionId;
      intent.sidecar.workId = b.workId;
      intent.sidecar.title = b.title.empty() ? item.journeyTitle : b.title;
      intent.sidecar.author = b.author;
      const bool existsOnDisk =
          b.downloaded && !b.localPath.empty() && (!fileExists || fileExists(b.localPath));
      if (existsOnDisk) {
        intent.localBookPath = b.localPath;
        intent.canOpenBook = true;
      }
      break;
    }
  }

  // Enrich from local book cache so we resolve the exact passage offset and matching highlightId/anchorId.
  if (bookCache && !item.journeyId.empty() && bookCache->journeyId == item.journeyId) {
    if (intent.sidecar.bookId.empty()) intent.sidecar.bookId = bookCache->bookId;
    if (intent.sidecar.editionId.empty()) intent.sidecar.editionId = bookCache->editionId;

    if (!intent.anchorId.empty()) {
      for (const auto& a : bookCache->anchors) {
        if (a.id == intent.anchorId) {
          if (a.spineIndex >= 0) intent.spineIndex = a.spineIndex;
          if (a.sourceStartOffset != UINT32_MAX) {
            intent.hasSourceOffset = true;
            intent.sourceOffset = a.sourceStartOffset;
          }
          break;
        }
      }
    }

    for (const auto& h : bookCache->highlights) {
      const bool matchHl = !intent.highlightId.empty() && h.id == intent.highlightId;
      const bool matchAnc = !intent.anchorId.empty() && h.anchorId == intent.anchorId;
      if (matchHl || matchAnc) {
        if (intent.highlightId.empty()) intent.highlightId = h.id;
        if (intent.anchorId.empty()) intent.anchorId = h.anchorId;
        if (h.spineIndex >= 0 && (intent.spineIndex < 0 || !intent.hasSourceOffset)) {
          intent.spineIndex = h.spineIndex;
        }
        if (h.sourceStartOffset != UINT32_MAX && !intent.hasSourceOffset) {
          intent.hasSourceOffset = true;
          intent.sourceOffset = h.sourceStartOffset;
        }
        break;
      }
    }
  }

  intent.canViewDiscussion =
      !intent.sidecar.journeyId.empty() && (!intent.anchorId.empty() || !intent.highlightId.empty());
  intent.canGoToPassage = intent.canOpenBook && intent.spineIndex >= 0;
  return intent;
}

std::string formatNotificationRowLabel(const NotificationItem& item) {
  std::string headline = cleanAsciiText(item.title, 48);
  if (headline.empty()) {
    const std::string actor = cleanAsciiText(item.actorName, 20);
    headline = (actor.empty() ? "Reader" : actor) + " added activity";
  }
  if (!item.read) {
    return "[NEW] " + headline;
  }
  return headline;
}

std::string formatNotificationRowSubtitle(const NotificationItem& item) {
  std::string sub;
  const std::string book = cleanAsciiText(item.journeyTitle, 28);
  const std::string chap = cleanAsciiText(item.chapterLabel, 20);
  const std::string prev = cleanAsciiText(item.preview, 54);

  if (!book.empty()) sub += book;
  if (!chap.empty()) {
    if (!sub.empty()) sub += " - ";
    sub += chap;
  }
  if (!prev.empty()) {
    if (!sub.empty()) sub += ": ";
    sub += "\"" + prev + "\"";
  }
  return sub;
}

std::string formatNotificationRowValue(const NotificationItem& item, const int64_t nowSec) {
  if (!item.read) {
    if (item.count > 1) {
      return std::to_string(item.count) + " NEW";
    }
    return "NEW";
  }
  if (nowSec > 0 && item.updatedAtMs > 0) {
    const int64_t pastSec = item.updatedAtMs / 1000LL;
    if (pastSec > 0 && pastSec <= nowSec + 300) {
      const int64_t diff = std::max<int64_t>(0, nowSec - pastSec);
      if (diff < 60) return "Now";
      const int64_t mins = diff / 60;
      if (mins < 60) return std::to_string(mins) + "m";
      const int64_t hrs = mins / 60;
      if (hrs < 48) return std::to_string(hrs) + "h";
      return std::to_string(hrs / 24) + "d";
    }
  }
  return "Read";
}

std::string formatNotificationDetailBody(const NotificationItem& item) {
  std::string body;
  const std::string title = cleanAsciiText(item.title, 80);
  const std::string book = cleanAsciiText(item.journeyTitle, 60);
  const std::string chap = cleanAsciiText(item.chapterLabel, 40);
  const std::string prev = cleanAsciiText(item.preview, 120);

  if (!title.empty()) body += title + "\n";
  if (!book.empty()) {
    body += book;
    if (!chap.empty()) body += " - " + chap;
    body += "\n";
  } else if (!chap.empty()) {
    body += chap + "\n";
  }
  if (item.count > 1 && !item.read) {
    body += std::to_string(item.count) + " unread items in this book\n";
  }
  if (!prev.empty()) {
    body += "\n\"" + prev + "\"";
  }
  return body;
}

std::string formatSyncCompleteBody(const NotificationSyncSummary& notifSummary, const bool coreSyncOk,
                                   const size_t pendingOutboxRemaining) {
  std::string body;
  if (!coreSyncOk) {
    body = "Sync did not finish cleanly.";
    return body;
  }

  if (notifSummary.notificationsUnavailable) {
    body = "Books and notes synced.\nNotifications unavailable";
    if (!notifSummary.errorCode.empty()) {
      body += " (" + notifSummary.errorCode + ")";
    }
    body += ".";
    if (pendingOutboxRemaining > 0) {
      body += "\n" + std::to_string(pendingOutboxRemaining) + " queued item(s) waiting.";
    }
    return body;
  }

  if (notifSummary.newNotifications > 0) {
    body = std::to_string(notifSummary.newNotifications) + " new notification" +
           (notifSummary.newNotifications == 1 ? "" : "s");
    if (notifSummary.newComments > 0) {
      body += "\n" + std::to_string(notifSummary.newComments) + " comment" +
              (notifSummary.newComments == 1 ? "" : "s");
    }
    if (notifSummary.newReplies > 0) {
      body += "\n" + std::to_string(notifSummary.newReplies) + " repl" +
              (notifSummary.newReplies == 1 ? "y" : "ies");
    }
    if (notifSummary.newReactions > 0) {
      body += "\n" + std::to_string(notifSummary.newReactions) + " reaction" +
              (notifSummary.newReactions == 1 ? "" : "s");
    }
    if (notifSummary.newHighlights > 0) {
      body += "\n" + std::to_string(notifSummary.newHighlights) + " highlight" +
              (notifSummary.newHighlights == 1 ? "" : "s");
    }
    if (notifSummary.newOther > 0) {
      body += "\n" + std::to_string(notifSummary.newOther) + " update" +
              (notifSummary.newOther == 1 ? "" : "s");
    }
    return body;
  }

  body = "No new activity.";
  if (notifSummary.totalUnread > 0) {
    body += "\n" + std::to_string(notifSummary.totalUnread) + " unread in Activity.";
  }
  return body;
}

// ---------------------------------------------------------------------------
// NotificationStore (freestanding, deterministic, host-testable)
// ---------------------------------------------------------------------------

NotificationStore::NotificationStore(std::string itemsPath, std::string statePath, NotificationFsOps ops,
                                     const size_t maxReadHistory, const size_t maxTotalItems)
    : itemsPath_(std::move(itemsPath)),
      statePath_(std::move(statePath)),
      ops_(std::move(ops)),
      maxReadHistory_(maxReadHistory),
      maxTotalItems_(maxTotalItems) {}

void NotificationStore::quarantineFile(const std::string& path) const {
  if (!ops_.exists || !ops_.exists(path)) return;
  const std::string corruptPath = path + ".corrupt";
  if (ops_.removeFile && ops_.exists(corruptPath)) {
    ops_.removeFile(corruptPath);
  }
  if (ops_.renameFile) {
    ops_.renameFile(path, corruptPath);
  } else if (ops_.removeFile) {
    ops_.removeFile(path);
  }
}

bool NotificationStore::load(bool* corruptRecoveredOut) {
  if (corruptRecoveredOut) *corruptRecoveredOut = false;
  items_.clear();
  state_ = {};

  bool recovered = false;

  if (ops_.exists && ops_.exists(itemsPath_)) {
    std::string raw;
    if (!ops_.readFile || !ops_.readFile(itemsPath_, MAX_NOTIF_FILE_BYTES, raw) ||
        !parseNotificationItemsJson(raw, items_)) {
      quarantineFile(itemsPath_);
      items_.clear();
      recovered = true;
    }
  }

  if (ops_.exists && ops_.exists(statePath_)) {
    std::string raw;
    if (!ops_.readFile || !ops_.readFile(statePath_, MAX_NOTIF_FILE_BYTES, raw) ||
        !parseNotificationStateJson(raw, state_)) {
      quarantineFile(statePath_);
      state_ = {};
      recovered = true;
    }
  }

  sortAndTrimLocked();
  if (corruptRecoveredOut) *corruptRecoveredOut = recovered;
  return true;
}

bool NotificationStore::save() const {
  if (ops_.ensureDir && !ops_.ensureDir()) return false;
  if (!ops_.writeAtomic) return false;
  const bool okItems = ops_.writeAtomic(itemsPath_, serializeNotificationItemsJson(items_));
  const bool okState = ops_.writeAtomic(statePath_, serializeNotificationStateJson(state_));
  return okItems && okState;
}

size_t NotificationStore::totalUnreadCount() const {
  size_t total = 0;
  for (const auto& item : items_) {
    if (!item.read) {
      total += static_cast<size_t>(std::max(1, item.count));
    }
  }
  return total;
}

size_t NotificationStore::unreadItemCount() const {
  size_t count = 0;
  for (const auto& item : items_) {
    if (!item.read) ++count;
  }
  return count;
}

size_t NotificationStore::unreadCountForJourney(const std::string& journeyId) const {
  if (journeyId.empty()) return 0;
  size_t total = 0;
  for (const auto& item : items_) {
    if (!item.read && item.journeyId == journeyId) {
      total += static_cast<size_t>(std::max(1, item.count));
    }
  }
  return total;
}

bool NotificationStore::isCoveredByPendingReadLocked(const NotificationItem& item) const {
  for (const auto& op : state_.pendingReadOps) {
    if (op.markAll) {
      if (op.queuedAtMs > 0 && item.updatedAtMs > 0 && item.updatedAtMs <= op.queuedAtMs) {
        return true;
      }
      if (op.queuedAtMs == 0) return true;
    } else if (op.id == item.id) {
      if (op.seenUpdatedAtMs <= 0 || item.updatedAtMs <= op.seenUpdatedAtMs) {
        return true;
      }
    }
  }
  return false;
}

void NotificationStore::sortAndTrimLocked() {
  std::sort(items_.begin(), items_.end(), compareNewestFirst);

  // Retain ALL unread notifications + up to maxReadHistory_ most recent read notifications
  // (overall bounded by maxTotalItems_).
  std::vector<NotificationItem> kept;
  kept.reserve(std::min(items_.size(), maxTotalItems_));
  size_t readKept = 0;
  for (auto& item : items_) {
    if (kept.size() >= maxTotalItems_) break;
    if (!item.read) {
      kept.push_back(std::move(item));
    } else if (readKept < maxReadHistory_) {
      kept.push_back(std::move(item));
      ++readKept;
    }
  }
  items_ = std::move(kept);
}

bool NotificationStore::markReadLocal(const std::string& notifId, const int64_t nowMs) {
  if (notifId.empty()) return false;
  int64_t seenUpdatedAt = 0;
  bool found = false;
  bool changed = false;

  for (auto& item : items_) {
    if (item.id == notifId) {
      found = true;
      seenUpdatedAt = item.updatedAtMs;
      if (!item.read) {
        item.read = true;
        item.count = 0;
        changed = true;
      }
      break;
    }
  }

  // Upsert into durable pending read queue so offline opens replay idempotently on next sync
  if (changed || !found) {
    bool updatedPending = false;
    for (auto& op : state_.pendingReadOps) {
      if (!op.markAll && op.id == notifId) {
        op.seenUpdatedAtMs = std::max(op.seenUpdatedAtMs, seenUpdatedAt);
        op.queuedAtMs = nowMs;
        updatedPending = true;
        break;
      }
    }
    if (!updatedPending && state_.pendingReadOps.size() < MAX_NOTIF_PENDING_READ_OPS) {
      PendingNotifReadOp op;
      op.id = notifId;
      op.seenUpdatedAtMs = seenUpdatedAt;
      op.queuedAtMs = nowMs;
      op.markAll = false;
      state_.pendingReadOps.push_back(std::move(op));
    }
    sortAndTrimLocked();
    save();
  }
  return changed;
}

bool NotificationStore::markAllReadLocal(const int64_t nowMs) {
  bool anyChanged = false;
  for (auto& item : items_) {
    if (!item.read) {
      const int64_t seenMs = item.updatedAtMs;
      item.read = true;
      item.count = 0;
      anyChanged = true;

      bool merged = false;
      for (auto& op : state_.pendingReadOps) {
        if (!op.markAll && op.id == item.id) {
          op.seenUpdatedAtMs = std::max(op.seenUpdatedAtMs, seenMs);
          op.queuedAtMs = nowMs;
          merged = true;
          break;
        }
      }
      if (!merged && state_.pendingReadOps.size() < MAX_NOTIF_PENDING_READ_OPS) {
        PendingNotifReadOp op;
        op.id = item.id;
        op.seenUpdatedAtMs = seenMs;
        op.queuedAtMs = nowMs;
        op.markAll = false;
        state_.pendingReadOps.push_back(std::move(op));
      }
    }
  }

  // Also ensure a markAll marker is queued so unread items not yet fetched locally also clear cleanly
  bool hasMarkAll = false;
  for (auto& op : state_.pendingReadOps) {
    if (op.markAll) {
      op.queuedAtMs = std::max(op.queuedAtMs, nowMs);
      hasMarkAll = true;
      break;
    }
  }
  if (!hasMarkAll && state_.pendingReadOps.size() < MAX_NOTIF_PENDING_READ_OPS) {
    PendingNotifReadOp op;
    op.markAll = true;
    op.queuedAtMs = nowMs;
    state_.pendingReadOps.push_back(std::move(op));
  }

  sortAndTrimLocked();
  save();
  return anyChanged;
}

void NotificationStore::reconcileServerFetch(const ServerNotificationBatch& batch, const int64_t nowMs,
                                             NotificationSyncSummary& summaryOut) {
  (void)nowMs;
  summaryOut.returnedCount = batch.notifications.size();

  std::unordered_map<std::string, size_t> indexById;
  indexById.reserve(items_.size() + batch.notifications.size());
  for (size_t i = 0; i < items_.size(); ++i) {
    indexById[items_[i].id] = i;
  }

  // 1. Merge explicit notification records from server (NEVER auto-marks unread items read)
  for (const auto& incomingRaw : batch.notifications) {
    if (incomingRaw.id.empty()) continue;
    NotificationItem incoming = incomingRaw;

    // Preserve local offline read if it covers this exact server version;
    // if server has a strictly newer update, remove stale pending op and surface the new activity!
    if (!incoming.read && isCoveredByPendingReadLocked(incoming)) {
      incoming.read = true;
      incoming.count = 0;
    } else if (!incoming.read) {
      state_.pendingReadOps.erase(
          std::remove_if(state_.pendingReadOps.begin(), state_.pendingReadOps.end(),
                         [&](const PendingNotifReadOp& op) {
                           return !op.markAll && op.id == incoming.id && op.seenUpdatedAtMs > 0 &&
                                  incoming.updatedAtMs > op.seenUpdatedAtMs;
                         }),
          state_.pendingReadOps.end());
    }

    auto it = indexById.find(incoming.id);
    if (it == indexById.end()) {
      if (!incoming.read) {
        tallyNewByType(incoming.type, std::max(1, incoming.count), summaryOut);
      }
      indexById[incoming.id] = items_.size();
      items_.push_back(std::move(incoming));
    } else {
      const NotificationItem prev = items_[it->second];
      if (!incoming.read) {
        if (prev.read) {
          tallyNewByType(incoming.type, std::max(1, incoming.count), summaryOut);
        } else if (incoming.count > prev.count) {
          tallyNewByType(incoming.type, incoming.count - prev.count, summaryOut);
        } else if (incoming.updatedAtMs > prev.updatedAtMs) {
          tallyNewByType(incoming.type, 1, summaryOut);
        }
      }
      items_[it->second] = std::move(incoming);
    }
  }

  // 2. Reconcile web-side reads: because the web app deletes notification docs when read,
  //    any local unread item NOT in authoritative `activeUnreadIds` was already read on web!
  if (batch.hasActiveUnreadIds) {
    std::unordered_set<std::string> serverUnread(batch.activeUnreadIds.begin(), batch.activeUnreadIds.end());
    for (auto& item : items_) {
      if (!item.read && serverUnread.find(item.id) == serverUnread.end()) {
        item.read = true;
        item.count = 0;
      }
    }
  }

  if (!batch.nextCursor.empty()) {
    state_.cursor = batch.nextCursor;
  }

  sortAndTrimLocked();
  summaryOut.totalUnread = static_cast<int>(totalUnreadCount());
  save();
}

void NotificationStore::acknowledgeReadSync(const ServerNotifReadResponse& resp, const bool sentMarkAll) {
  if (!resp.ok) return;

  std::unordered_set<std::string> doneIds;
  for (const auto& id : resp.markedIds) doneIds.insert(id);
  for (const auto& id : resp.alreadyReadIds) doneIds.insert(id);
  for (const auto& id : resp.skippedNewerIds) doneIds.insert(id);

  state_.pendingReadOps.erase(
      std::remove_if(state_.pendingReadOps.begin(), state_.pendingReadOps.end(),
                     [&](const PendingNotifReadOp& op) {
                       if (op.markAll) return sentMarkAll;
                       return doneIds.find(op.id) != doneIds.end();
                     }),
      state_.pendingReadOps.end());

  // Reconcile server activeUnreadIds if included
  if (resp.hasActiveUnreadIds) {
    std::unordered_set<std::string> serverUnread(resp.activeUnreadIds.begin(), resp.activeUnreadIds.end());
    for (auto& item : items_) {
      if (!item.read && serverUnread.find(item.id) == serverUnread.end()) {
        item.read = true;
        item.count = 0;
      }
    }
  }

  sortAndTrimLocked();
  save();
}

void NotificationStore::clearAll() {
  items_.clear();
  state_ = {};
  if (ops_.removeFile) {
    ops_.removeFile(itemsPath_);
    ops_.removeFile(statePath_);
  }
}

// ---------------------------------------------------------------------------
// ESP32 Hardware Singleton (`READBOOKY_NOTIFS`)
// ---------------------------------------------------------------------------
#if defined(ENABLE_READBOOKY) && defined(ESP_PLATFORM)

namespace {

NotificationFsOps makeEsp32NotifFsOps() {
  NotificationFsOps ops;
  ops.ensureDir = []() { return ReadBookYStorage::ensureDirectories(); };
  ops.exists = [](const std::string& path) { return Storage.exists(path.c_str()); };
  ops.readFile = [](const std::string& path, const size_t maxBytes, std::string& out) {
    return ReadBookYStorage::readStringFile(path, maxBytes, out);
  };
  ops.writeAtomic = [](const std::string& path, const std::string& content) {
    return ReadBookYStorage::writeAtomicString(path, content);
  };
  ops.renameFile = [](const std::string& from, const std::string& to) {
    return Storage.rename(from.c_str(), to.c_str());
  };
  ops.removeFile = [](const std::string& path) { return Storage.remove(path.c_str()); };
  return ops;
}

}  // namespace

ReadBookYNotifications& ReadBookYNotifications::getInstance() {
  static ReadBookYNotifications inst;
  return inst;
}

ReadBookYNotifications::ReadBookYNotifications()
    : store_(NOTIFICATIONS_ITEMS_PATH, NOTIFICATIONS_STATE_PATH, makeEsp32NotifFsOps(), MAX_NOTIF_READ_HISTORY,
             MAX_NOTIF_CACHE_ITEMS) {}

int64_t ReadBookYNotifications::currentEpochMs() {
  const int64_t sec = trustedtime::trustedNow();
  return sec > 0 ? sec * 1000LL : 0LL;
}

void ReadBookYNotifications::ensureLoadedLocked() const {
  if (loaded_) return;
  bool corrupt = false;
  store_.load(&corrupt);
  loaded_ = true;
  if (corrupt) {
    const ReadBookYError err =
        makeError(ErrorCode::NotifCacheCorrupt, NetStage::StorageWrite, NOTIFICATIONS_DIR);
    READBOOKY_LOG.logError("NOTIF_CACHE_RESET", err);
  }
}

void ReadBookYNotifications::begin() {
  std::lock_guard<std::mutex> lock(mutex_);
  ReadBookYStorage::ensureDirectories();
  ensureLoadedLocked();
}

std::vector<NotificationItem> ReadBookYNotifications::items() const {
  std::lock_guard<std::mutex> lock(mutex_);
  ensureLoadedLocked();
  return store_.items();
}

size_t ReadBookYNotifications::totalUnreadCount() const {
  std::lock_guard<std::mutex> lock(mutex_);
  ensureLoadedLocked();
  return store_.totalUnreadCount();
}

size_t ReadBookYNotifications::unreadItemCount() const {
  std::lock_guard<std::mutex> lock(mutex_);
  ensureLoadedLocked();
  return store_.unreadItemCount();
}

size_t ReadBookYNotifications::unreadCountForJourney(const std::string& journeyId) const {
  std::lock_guard<std::mutex> lock(mutex_);
  ensureLoadedLocked();
  return store_.unreadCountForJourney(journeyId);
}

size_t ReadBookYNotifications::pendingReadOpCount() const {
  std::lock_guard<std::mutex> lock(mutex_);
  ensureLoadedLocked();
  return store_.pendingReadOpCount();
}

bool ReadBookYNotifications::markReadLocal(const std::string& notifId) {
  std::lock_guard<std::mutex> lock(mutex_);
  ensureLoadedLocked();
  return store_.markReadLocal(notifId, currentEpochMs());
}

bool ReadBookYNotifications::markAllReadLocal() {
  std::lock_guard<std::mutex> lock(mutex_);
  ensureLoadedLocked();
  return store_.markAllReadLocal(currentEpochMs());
}

bool ReadBookYNotifications::flushPendingReadsNow(std::string& errorOut, ReadBookYError* diagErrOut) {
  errorOut.clear();
  std::vector<PendingNotifReadOp> ops;
  bool sentMarkAll = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    ensureLoadedLocked();
    ops = store_.state().pendingReadOps;
  }
  if (ops.empty()) return true;
  for (const auto& op : ops) {
    if (op.markAll) sentMarkAll = true;
  }

  if (!READBOOKY_AUTH.isSignedIn()) {
    const ReadBookYError err = makeError(ErrorCode::AuthNotSignedIn, NetStage::AuthRefresh, "/device/v1/notifications/read");
    if (diagErrOut) *diagErrOut = err;
    errorOut = formatCompactErrorSummary(err);
    return false;
  }

  std::string idToken;
  if (!READBOOKY_AUTH.ensureIdToken(idToken, errorOut)) {
    if (diagErrOut) *diagErrOut = READBOOKY_AUTH.lastError();
    return false;
  }

  const std::string reqId = generateRequestId('R');
  const std::string body = buildNotifReadRequestJson(ops, READBOOKY_AUTH.deviceId());
  const std::string url = std::string(READBOOKY_API_BASE_URL) + "/notifications/read";

  HttpRequestOptions reqOpts;
  reqOpts.requestId = reqId;
  reqOpts.connectTimeoutMs = HTTP_CONNECT_TLS_TIMEOUT_MS;
  reqOpts.responseTimeoutMs = HTTP_API_REQUEST_TIMEOUT_MS;
  reqOpts.errorContext = ErrorCategory::Notifications;

  HttpResponse res = ReadBookYClient::postJson(url, body, idToken, reqOpts);
  ReadBookYAuth::secureScrub(idToken);

  if (!res.ok()) {
    ReadBookYError err = res.diagError.hasError()
                             ? res.diagError
                             : makeError(ErrorCode::NotifReadSyncFailed, NetStage::ReadResponse, url, reqId,
                                         res.statusCode, res.elapsedMs);
    if (err.code == ErrorCode::Http5xx || err.code == ErrorCode::TransportError) {
      err = makeError(ErrorCode::NotifReadSyncFailed, err.stage, url, reqId, res.statusCode, res.elapsedMs,
                      err.detail, err.espErr, err.sockErrno, err.tlsErr, err.tlsCertFlags);
    }
    READBOOKY_LOG.logError("NOTIF_READ_FAIL", err);
    if (diagErrOut) *diagErrOut = err;
    errorOut = formatCompactErrorSummary(err);
    return false;
  }

  ServerNotifReadResponse parsed;
  if (!parseServerNotifReadResponseJson(res.body, parsed) || !parsed.ok) {
    const ReadBookYError err =
        makeError(ErrorCode::NotifParseFailed, NetStage::ParseResponse, url, reqId, res.statusCode, res.elapsedMs);
    READBOOKY_LOG.logError("NOTIF_READ_PARSE_FAIL", err);
    if (diagErrOut) *diagErrOut = err;
    errorOut = formatCompactErrorSummary(err);
    return false;
  }

  {
    std::lock_guard<std::mutex> lock(mutex_);
    ensureLoadedLocked();
    store_.acknowledgeReadSync(parsed, sentMarkAll);
  }
  READBOOKY_LOG.log(LogSeverity::Info, "NOTIF", "NOTIF_READ_OK", reqId, "/device/v1/notifications/read",
                    "marked=" + std::to_string(parsed.markedIds.size()) +
                        ",unread=" + std::to_string(parsed.serverUnreadCount),
                    res.elapsedMs, res.statusCode);
  return true;
}

bool ReadBookYNotifications::syncNotificationsNow(NotificationSyncSummary& summaryOut, std::string& errorOut) {
  summaryOut = {};
  summaryOut.attempted = true;
  errorOut.clear();

  if (!READBOOKY_AUTH.isSignedIn()) {
    summaryOut.ok = false;
    summaryOut.notificationsUnavailable = true;
    summaryOut.error = makeError(ErrorCode::AuthNotSignedIn, NetStage::AuthRefresh, "/device/v1/notifications");
    summaryOut.errorCode = summaryOut.error.codeStr;
    errorOut = formatCompactErrorSummary(summaryOut.error);
    return false;
  }

  // Step 1: Best-effort flush of locally queued read-state ops first so web & server stay in sync.
  // If read flush fails temporarily, keep pending ops durably queued and still attempt fetch.
  std::string flushErr;
  ReadBookYError flushDiagErr;
  flushPendingReadsNow(flushErr, &flushDiagErr);

  std::string idToken;
  if (!READBOOKY_AUTH.ensureIdToken(idToken, errorOut)) {
    const ReadBookYError authErr = READBOOKY_AUTH.lastError();
    summaryOut.ok = false;
    summaryOut.notificationsUnavailable = true;
    summaryOut.error = authErr.hasError()
                           ? authErr
                           : makeError(ErrorCode::AuthRefreshFailed, NetStage::AuthRefresh, "/device/v1/notifications");
    summaryOut.errorCode = summaryOut.error.codeStr;
    summaryOut.requestId = summaryOut.error.requestId;
    READBOOKY_DIAG.recordNotificationSyncResult(false, summaryOut.requestId, summaryOut.error.httpStatus, 0, 0,
                                                totalUnreadCount(), summaryOut.error);
    return false;
  }

  std::string afterCursor;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    ensureLoadedLocked();
    afterCursor = store_.cursor();
  }

  const std::string reqId = generateRequestId('R');
  summaryOut.requestId = reqId;
  std::string url = std::string(READBOOKY_API_BASE_URL) + "/notifications?limit=50";
  if (!afterCursor.empty()) {
    url += "&after=" + urlEncodeParam(afterCursor);
  }

  HttpRequestOptions reqOpts;
  reqOpts.requestId = reqId;
  reqOpts.connectTimeoutMs = HTTP_CONNECT_TLS_TIMEOUT_MS;
  reqOpts.responseTimeoutMs = HTTP_API_REQUEST_TIMEOUT_MS;
  reqOpts.errorContext = ErrorCategory::Notifications;

  HttpResponse res = ReadBookYClient::getJson(url, idToken, reqOpts);
  ReadBookYAuth::secureScrub(idToken);
  summaryOut.httpStatus = res.statusCode;

  if (!res.ok()) {
    ReadBookYError err = res.diagError.hasError()
                             ? res.diagError
                             : makeError(ErrorCode::NotifFetchFailed, NetStage::ReadResponse,
                                         "/device/v1/notifications", reqId, res.statusCode, res.elapsedMs);
    if (err.code == ErrorCode::Http404 || err.code == ErrorCode::Http5xx || err.code == ErrorCode::TransportError) {
      err = makeError(ErrorCode::NotifFetchFailed, err.stage, "/device/v1/notifications", reqId, res.statusCode,
                      res.elapsedMs, err.detail, err.espErr, err.sockErrno, err.tlsErr, err.tlsCertFlags);
    }
    summaryOut.ok = false;
    summaryOut.notificationsUnavailable = true;
    summaryOut.error = err;
    summaryOut.errorCode = err.codeStr;
    summaryOut.totalUnread = static_cast<int>(totalUnreadCount());
    errorOut = formatCompactErrorSummary(err);
    READBOOKY_DIAG.recordNotificationSyncResult(false, reqId, res.statusCode, res.elapsedMs, 0,
                                                static_cast<size_t>(summaryOut.totalUnread), err);
    return false;
  }

  ServerNotificationBatch batch;
  if (!parseServerNotificationBatchJson(res.body, batch)) {
    const ReadBookYError err = makeError(ErrorCode::NotifParseFailed, NetStage::ParseResponse,
                                         "/device/v1/notifications", reqId, res.statusCode, res.elapsedMs);
    summaryOut.ok = false;
    summaryOut.notificationsUnavailable = true;
    summaryOut.error = err;
    summaryOut.errorCode = err.codeStr;
    summaryOut.totalUnread = static_cast<int>(totalUnreadCount());
    errorOut = formatCompactErrorSummary(err);
    READBOOKY_DIAG.recordNotificationSyncResult(false, reqId, res.statusCode, res.elapsedMs, 0,
                                                static_cast<size_t>(summaryOut.totalUnread), err);
    return false;
  }

  {
    std::lock_guard<std::mutex> lock(mutex_);
    ensureLoadedLocked();
    store_.reconcileServerFetch(batch, currentEpochMs(), summaryOut);
  }

  summaryOut.ok = true;
  summaryOut.notificationsUnavailable = false;
  READBOOKY_DIAG.recordNotificationSyncResult(true, reqId, res.statusCode, res.elapsedMs, summaryOut.returnedCount,
                                              static_cast<size_t>(summaryOut.totalUnread), {});
  return true;
}

void ReadBookYNotifications::backgroundReadFlushTask(void* /*param*/) {
  auto& self = ReadBookYNotifications::getInstance();
  const auto intHeap = HalMemory::getInternalHeap();
  if (ReadBookYClient::isWifiReady() && READBOOKY_AUTH.isSignedIn() && intHeap.freeBytes >= MIN_SYNC_FREE_HEAP &&
      intHeap.largestBlockBytes >= 24U * 1024U) {
    std::string err;
    self.flushPendingReadsNow(err);
  }
  self.flushTaskRunning_.store(false, std::memory_order_release);
  vTaskDelete(nullptr);
}

void ReadBookYNotifications::triggerBackgroundReadFlushIfOnline() {
  if (!READBOOKY_AUTH.isSignedIn() || !ReadBookYClient::isWifiReady()) return;
  if (pendingReadOpCount() == 0) return;
  const auto intHeap = HalMemory::getInternalHeap();
  if (intHeap.freeBytes < MIN_SYNC_FREE_HEAP || intHeap.largestBlockBytes < 24U * 1024U) return;

  bool expected = false;
  if (!flushTaskRunning_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) return;

  BaseType_t rc = xTaskCreatePinnedToCore(backgroundReadFlushTask, "RbyNotifRead", 10240, nullptr, 1, nullptr, 0);
  if (rc != pdPASS) {
    flushTaskRunning_.store(false, std::memory_order_release);
  }
}

void ReadBookYNotifications::clearCache() {
  std::lock_guard<std::mutex> lock(mutex_);
  ensureLoadedLocked();
  store_.clearAll();
}

#endif  // ENABLE_READBOOKY && ESP_PLATFORM

}  // namespace readbooky
