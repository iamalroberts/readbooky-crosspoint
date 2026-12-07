#include "ReadBookYNotebook.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace readbooky {

namespace {

uint8_t privacyTierFor(const std::string& scope, const bool isPrivate) {
  if (isPrivate || scope == "private") return 1;
  if (scope == "restricted") return 2;
  return 0;
}

bool containsString(const std::vector<std::string>& list, const std::string& value) {
  if (value.empty()) return false;
  return std::find(list.begin(), list.end(), value) != list.end();
}

std::string lookupParticipantName(const ReadBookYBookCache& cache, const std::string& uid) {
  if (uid.empty()) return "";
  for (const auto& kv : cache.participants) {
    if (kv.first == uid && !kv.second.empty()) {
      return kv.second;
    }
  }
  return "";
}

std::string resolveAuthorDisplay(const ReadBookYBookCache& cache, const std::string& uid,
                                 const std::string& explicitName, const std::string& myUid,
                                 const std::string& myDisplayName) {
  std::string raw;
  if (!explicitName.empty() && explicitName != "Reader") {
    raw = explicitName;
  } else if (!uid.empty()) {
    raw = lookupParticipantName(cache, uid);
    if (raw.empty() && !myUid.empty() && uid == myUid) {
      raw = myDisplayName.empty() ? "You" : myDisplayName;
    }
  }
  std::string clean = ReadBookYNotebook::sanitizeAscii(raw, 28);
  if (!clean.empty()) return clean;
  if (!uid.empty() && !myUid.empty() && uid == myUid) return "You";
  return "Reader";
}

struct NotebookBucket {
  std::string key;
  uint8_t privacyTier = 0;

  std::string anchorId;
  std::string primaryHighlightId;
  bool primaryHighlightOwnedByMe = false;
  int64_t primaryHighlightCreatedAtMs = 0;

  std::string passageRaw;
  std::string ownerUid;
  std::string scope = "public";
  bool isPrivate = false;
  bool hasHighlight = false;
  bool ownedByMe = false;
  bool commentedByMe = false;

  int spineIndex = -1;
  std::string chapterHref;
  uint32_t sourceStartOffset = UINT32_MAX;
  uint32_t sourceEndOffset = UINT32_MAX;
  uint32_t ordinal = 0;
  float progressPercent = 0.0f;
  bool hasExactSourceOffset = false;
  bool hasChapterPosition = false;
  bool explicitlyUnresolved = false;

  int64_t createdAtMs = 0;
  int64_t updatedAtMs = 0;

  std::vector<std::string> highlightIds;
  std::vector<const ReadBookYComment*> comments;
};

NotebookBucket& findOrCreateBucket(std::vector<NotebookBucket>& buckets, const std::string& key,
                                   const uint8_t privacyTier) {
  for (auto& b : buckets) {
    if (b.key == key && b.privacyTier == privacyTier) {
      return b;
    }
  }
  NotebookBucket created;
  created.key = key;
  created.privacyTier = privacyTier;
  buckets.push_back(std::move(created));
  return buckets.back();
}

void mergePositionMetadata(NotebookBucket& bucket, const int spineIndex, const std::string& chapterHref,
                           const uint32_t startOffset, const uint32_t endOffset, const uint32_t ordinal,
                           const float progressPercent, const bool recordUnresolved) {
  if (recordUnresolved && startOffset == UINT32_MAX) {
    bucket.explicitlyUnresolved = true;
  }

  const bool hasExact = (startOffset != UINT32_MAX && spineIndex >= 0);
  if (hasExact) {
    const bool replace = !bucket.hasExactSourceOffset || spineIndex < bucket.spineIndex ||
                         (spineIndex == bucket.spineIndex && startOffset < bucket.sourceStartOffset);
    if (replace) {
      bucket.spineIndex = spineIndex;
      bucket.sourceStartOffset = startOffset;
      bucket.sourceEndOffset = (endOffset != UINT32_MAX && endOffset >= startOffset) ? endOffset : startOffset;
      bucket.hasExactSourceOffset = true;
      bucket.hasChapterPosition = true;
      bucket.explicitlyUnresolved = false;
    }
  } else if (!bucket.hasExactSourceOffset && !recordUnresolved) {
    const bool hasChapter = (spineIndex > 0) || (spineIndex == 0 && !chapterHref.empty());
    if (hasChapter && !bucket.hasChapterPosition) {
      bucket.spineIndex = spineIndex;
      bucket.hasChapterPosition = true;
    }
  }

  if (bucket.chapterHref.empty() && !chapterHref.empty()) {
    bucket.chapterHref = chapterHref;
  }
  if (ordinal > 0 && (bucket.ordinal == 0 || ordinal < bucket.ordinal)) {
    bucket.ordinal = ordinal;
  }
  if (std::isfinite(progressPercent) && progressPercent > 0.0f &&
      (bucket.progressPercent <= 0.0f || progressPercent < bucket.progressPercent)) {
    bucket.progressPercent = progressPercent;
  }
}

void applyAnchorToBucket(NotebookBucket& bucket, const ReadBookYAnchor& anchor) {
  if (bucket.anchorId.empty()) bucket.anchorId = anchor.id;
  if (bucket.passageRaw.empty() && !anchor.anchorText.empty()) bucket.passageRaw = anchor.anchorText;
  if (bucket.ownerUid.empty() && !anchor.ownerUid.empty()) bucket.ownerUid = anchor.ownerUid;

  bucket.scope = anchor.scope.empty() ? (anchor.isPrivate ? "private" : "public") : anchor.scope;
  bucket.isPrivate = anchor.isPrivate || bucket.scope == "private";

  mergePositionMetadata(bucket, anchor.spineIndex, anchor.chapterHref, anchor.sourceStartOffset,
                        anchor.sourceEndOffset, anchor.ordinal, anchor.progressPercent, /*recordUnresolved=*/false);

  if (anchor.updatedAtMs > bucket.updatedAtMs) bucket.updatedAtMs = anchor.updatedAtMs;
  if (anchor.lastCommentAtMs > bucket.updatedAtMs) bucket.updatedAtMs = anchor.lastCommentAtMs;
}

int32_t progressMilliKey(const float progressPercent) {
  if (!std::isfinite(progressPercent) || progressPercent <= 0.0f) {
    return std::numeric_limits<int32_t>::max();
  }
  const float clamped = std::min(100.0f, progressPercent);
  return static_cast<int32_t>(clamped * 1000.0f + 0.5f);
}

std::string formatCountNoun(const uint32_t count, const char* singular, const char* plural) {
  return std::to_string(count) + " " + (count == 1 ? singular : plural);
}

}  // namespace

bool ReadBookYNotebook::isVisibleToUser(const std::string& scope, const bool isPrivate, const std::string& ownerUid,
                                        const std::vector<std::string>& visibleTo, const std::string& myUid) {
  if (isPrivate || scope == "private") {
    return !myUid.empty() && !ownerUid.empty() && ownerUid == myUid;
  }
  if (scope == "restricted") {
    if (myUid.empty()) return false;
    if (!ownerUid.empty() && ownerUid == myUid) return true;
    return containsString(visibleTo, myUid);
  }
  if (scope.empty() || scope == "public") {
    return true;
  }
  // Fail closed on unknown or rejected scopes.
  return false;
}

std::string ReadBookYNotebook::sanitizeAscii(const std::string& raw, const size_t maxChars) {
  std::string out;
  out.reserve(maxChars > 0 ? std::min(raw.size(), maxChars + 4) : raw.size());

  bool prevSpace = true;
  const auto appendAscii = [&](const char ch) {
    if (ch == ' ') {
      if (!prevSpace) {
        out.push_back(' ');
        prevSpace = true;
      }
      return;
    }
    out.push_back(ch);
    prevSpace = false;
  };
  const auto appendStr = [&](const char* s) {
    for (size_t k = 0; s[k] != '\0'; ++k) {
      appendAscii(s[k]);
    }
  };

  for (size_t i = 0; i < raw.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(raw[i]);
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f') {
      appendAscii(' ');
      continue;
    }
    if (c >= 0x20 && c <= 0x7E) {
      appendAscii(static_cast<char>(c));
      continue;
    }
    // UTF-8 NBSP (C2 A0) -> space
    if (c == 0xC2 && i + 1 < raw.size() && static_cast<unsigned char>(raw[i + 1]) == 0xA0) {
      appendAscii(' ');
      i += 1;
      continue;
    }
    // UTF-8 general punctuation (E2 80 xx)
    if (c == 0xE2 && i + 2 < raw.size() && static_cast<unsigned char>(raw[i + 1]) == 0x80) {
      const unsigned char b2 = static_cast<unsigned char>(raw[i + 2]);
      if (b2 == 0x98 || b2 == 0x99) {
        appendAscii('\'');
        i += 2;
        continue;
      }
      if (b2 == 0x9C || b2 == 0x9D) {
        appendAscii('"');
        i += 2;
        continue;
      }
      if (b2 == 0x93) {
        appendAscii('-');
        i += 2;
        continue;
      }
      if (b2 == 0x94) {
        appendStr("--");
        i += 2;
        continue;
      }
      if (b2 == 0xA6) {
        appendStr("...");
        i += 2;
        continue;
      }
      if (b2 == 0xA2) {
        appendAscii('-');
        i += 2;
        continue;
      }
    }
    // UTF-8 arrows (E2 86 90 / 92)
    if (c == 0xE2 && i + 2 < raw.size() && static_cast<unsigned char>(raw[i + 1]) == 0x86) {
      const unsigned char b2 = static_cast<unsigned char>(raw[i + 2]);
      if (b2 == 0x90) {
        appendStr("<-");
        i += 2;
        continue;
      }
      if (b2 == 0x92) {
        appendStr("->");
        i += 2;
        continue;
      }
    }
    // Skip remaining bytes of any unsupported UTF-8 multi-byte sequence cleanly.
    if ((c & 0xE0) == 0xC0 && i + 1 < raw.size()) {
      i += 1;
    } else if ((c & 0xF0) == 0xE0 && i + 2 < raw.size()) {
      i += 2;
    } else if ((c & 0xF8) == 0xF0 && i + 3 < raw.size()) {
      i += 3;
    }
  }

  while (!out.empty() && out.back() == ' ') {
    out.pop_back();
  }

  if (maxChars > 0 && out.size() > maxChars) {
    if (maxChars <= 3) {
      out.resize(maxChars);
    } else {
      size_t cut = maxChars - 3;
      const size_t minWordCut = cut > 16 ? cut - 16 : 0;
      const size_t spacePos = out.rfind(' ', cut);
      if (spacePos != std::string::npos && spacePos >= minWordCut && spacePos > 0) {
        cut = spacePos;
      }
      out.resize(cut);
      while (!out.empty() && out.back() == ' ') {
        out.pop_back();
      }
      out += "...";
    }
  }
  return out;
}

bool ReadBookYNotebook::compareReadingOrder(const NotebookEntry& a, const NotebookEntry& b) {
  if (a.isUnresolved != b.isUnresolved) return !a.isUnresolved;

  if (!a.isUnresolved) {
    const bool aHasSpine = a.hasExactSourceOffset || a.hasChapterPosition;
    const bool bHasSpine = b.hasExactSourceOffset || b.hasChapterPosition;
    if (aHasSpine != bHasSpine) return aHasSpine;

    if (aHasSpine && a.spineIndex != b.spineIndex) {
      return a.spineIndex < b.spineIndex;
    }

    if (a.hasExactSourceOffset != b.hasExactSourceOffset) {
      return a.hasExactSourceOffset;
    }
    if (a.hasExactSourceOffset) {
      if (a.sourceStartOffset != b.sourceStartOffset) {
        return a.sourceStartOffset < b.sourceStartOffset;
      }
      if (a.sourceEndOffset != b.sourceEndOffset) {
        return a.sourceEndOffset < b.sourceEndOffset;
      }
    }

    const uint32_t aOrd = a.ordinal > 0 ? a.ordinal : UINT32_MAX;
    const uint32_t bOrd = b.ordinal > 0 ? b.ordinal : UINT32_MAX;
    if (aOrd != bOrd) return aOrd < bOrd;

    const int32_t aPct = progressMilliKey(a.progressPercent);
    const int32_t bPct = progressMilliKey(b.progressPercent);
    if (aPct != bPct) return aPct < bPct;
  }

  if (a.createdAtMs != b.createdAtMs) return a.createdAtMs < b.createdAtMs;
  if (a.anchorId != b.anchorId) return a.anchorId < b.anchorId;
  if (a.primaryHighlightId != b.primaryHighlightId) return a.primaryHighlightId < b.primaryHighlightId;
  return a.firstCommentId < b.firstCommentId;
}

void ReadBookYNotebook::buildEntries(const ReadBookYBookCache& cache, const std::string& myUid,
                                     const std::string& myDisplayName, std::vector<NotebookEntry>& outEntries,
                                     const size_t maxEntries) {
  outEntries.clear();
  if (maxEntries == 0) return;

  // 1. Partition anchors into visible vs blocked (fail closed on unauthorized anchors).
  std::vector<const ReadBookYAnchor*> visibleAnchors;
  std::vector<std::string> blockedAnchorIds;
  visibleAnchors.reserve(cache.anchors.size());

  for (const auto& a : cache.anchors) {
    if (a.id.empty()) continue;
    if (isVisibleToUser(a.scope, a.isPrivate, a.ownerUid, a.visibleTo, myUid)) {
      visibleAnchors.push_back(&a);
    } else {
      blockedAnchorIds.push_back(a.id);
    }
  }

  const auto findVisibleAnchor = [&](const std::string& anchorId) -> const ReadBookYAnchor* {
    if (anchorId.empty()) return nullptr;
    for (const auto* a : visibleAnchors) {
      if (a->id == anchorId) return a;
    }
    return nullptr;
  };

  std::vector<NotebookBucket> buckets;
  buckets.reserve(std::min(maxEntries, cache.highlights.size() + cache.anchors.size() + 8));

  // 2. Fold all visible highlights into buckets keyed by (anchorKey, privacyTier).
  std::vector<std::string> blockedHighlightIds;
  std::vector<std::string> seenHighlightIds;
  seenHighlightIds.reserve(cache.highlights.size());

  for (const auto& h : cache.highlights) {
    if (h.id.empty()) continue;
    if (containsString(seenHighlightIds, h.id)) continue;
    seenHighlightIds.push_back(h.id);
    if ((!h.anchorId.empty() && containsString(blockedAnchorIds, h.anchorId)) ||
        !isVisibleToUser(h.scope, h.isPrivate, h.uid, h.visibleTo, myUid)) {
      blockedHighlightIds.push_back(h.id);
      continue;
    }

    const uint8_t tier = privacyTierFor(h.scope, h.isPrivate);
    const std::string key = !h.anchorId.empty() ? ("a:" + h.anchorId) : ("h:" + h.id);
    NotebookBucket& b = findOrCreateBucket(buckets, key, tier);

    if (const ReadBookYAnchor* anc = findVisibleAnchor(h.anchorId)) {
      if (privacyTierFor(anc->scope, anc->isPrivate) == tier) {
        applyAnchorToBucket(b, *anc);
      }
    }

    if (b.anchorId.empty() && !h.anchorId.empty()) b.anchorId = h.anchorId;
    b.hasHighlight = true;
    b.highlightIds.push_back(h.id);

    const bool hlMine = !myUid.empty() && h.uid == myUid;
    if (hlMine) b.ownedByMe = true;

    const bool replacePrimary = b.primaryHighlightId.empty() ||
                                (hlMine && !b.primaryHighlightOwnedByMe) ||
                                (hlMine == b.primaryHighlightOwnedByMe &&
                                 (h.createdAtMs < b.primaryHighlightCreatedAtMs ||
                                  (h.createdAtMs == b.primaryHighlightCreatedAtMs && h.id < b.primaryHighlightId)));
    if (replacePrimary) {
      b.primaryHighlightId = h.id;
      b.primaryHighlightOwnedByMe = hlMine;
      b.primaryHighlightCreatedAtMs = h.createdAtMs;
      if (!h.uid.empty()) b.ownerUid = h.uid;
    } else if (b.ownerUid.empty() && !h.uid.empty()) {
      b.ownerUid = h.uid;
    }

    if (b.passageRaw.empty() && !h.selectedText.empty()) {
      b.passageRaw = h.selectedText;
    }
    b.scope = h.scope.empty() ? (h.isPrivate ? "private" : "public") : h.scope;
    b.isPrivate = h.isPrivate || b.scope == "private";

    const bool unresolvedFlag = (h.anchorResolution == "unresolved");
    mergePositionMetadata(b, h.spineIndex, h.chapterHref, h.sourceStartOffset, h.sourceEndOffset, h.ordinal, 0.0f,
                          unresolvedFlag);

    if (h.createdAtMs > 0 && (b.createdAtMs == 0 || h.createdAtMs < b.createdAtMs)) {
      b.createdAtMs = h.createdAtMs;
    }
    if (h.updatedAtMs > b.updatedAtMs) b.updatedAtMs = h.updatedAtMs;
  }

  // 3. Filter comments & replies with defense-in-depth privacy checks.
  std::vector<const ReadBookYComment*> visibleComments;
  std::vector<std::string> blockedCommentIds;
  std::vector<std::string> seenCommentIds;
  visibleComments.reserve(cache.comments.size());
  seenCommentIds.reserve(cache.comments.size());

  for (const auto& c : cache.comments) {
    if (c.id.empty()) continue;
    if (containsString(seenCommentIds, c.id)) continue;
    seenCommentIds.push_back(c.id);
    if ((!c.anchorId.empty() && containsString(blockedAnchorIds, c.anchorId)) ||
        (!c.highlightId.empty() && containsString(blockedHighlightIds, c.highlightId)) ||
        !isVisibleToUser(c.scope, c.isPrivate, c.uid, c.visibleTo, myUid)) {
      blockedCommentIds.push_back(c.id);
      continue;
    }
    visibleComments.push_back(&c);
  }

  const auto findVisibleComment = [&](const std::string& id) -> const ReadBookYComment* {
    if (id.empty()) return nullptr;
    for (const auto* c : visibleComments) {
      if (c->id == id) return c;
    }
    return nullptr;
  };

  // 4. Attach visible comments/replies to their matching bucket without merging private & shared scopes.
  for (const auto* c : visibleComments) {
    if (!c->parentCommentId.empty() && containsString(blockedCommentIds, c->parentCommentId)) continue;
    if (!c->rootCommentId.empty() && containsString(blockedCommentIds, c->rootCommentId)) continue;

    const uint8_t tier = privacyTierFor(c->scope, c->isPrivate);
    std::string resolvedAnchorId = c->anchorId;
    std::string resolvedHighlightId = c->highlightId;

    if (resolvedAnchorId.empty() && resolvedHighlightId.empty()) {
      const ReadBookYComment* ref =
          findVisibleComment(!c->rootCommentId.empty() ? c->rootCommentId : c->parentCommentId);
      if (ref && privacyTierFor(ref->scope, ref->isPrivate) == tier) {
        resolvedAnchorId = ref->anchorId;
        resolvedHighlightId = ref->highlightId;
      }
    }

    NotebookBucket* target = nullptr;
    if (!resolvedAnchorId.empty()) {
      target = &findOrCreateBucket(buckets, "a:" + resolvedAnchorId, tier);
      if (const ReadBookYAnchor* anc = findVisibleAnchor(resolvedAnchorId)) {
        if (privacyTierFor(anc->scope, anc->isPrivate) == tier) {
          applyAnchorToBucket(*target, *anc);
        }
      }
      if (target->anchorId.empty()) target->anchorId = resolvedAnchorId;
    } else if (!resolvedHighlightId.empty()) {
      for (auto& b : buckets) {
        if (b.privacyTier == tier && containsString(b.highlightIds, resolvedHighlightId)) {
          target = &b;
          break;
        }
      }
      if (!target) {
        target = &findOrCreateBucket(buckets, "h:" + resolvedHighlightId, tier);
        if (target->primaryHighlightId.empty()) target->primaryHighlightId = resolvedHighlightId;
      }
    } else {
      const std::string orphanRoot =
          !c->rootCommentId.empty() ? c->rootCommentId : (!c->parentCommentId.empty() ? c->parentCommentId : c->id);
      target = &findOrCreateBucket(buckets, "c:" + orphanRoot, tier);
    }

    target->scope = c->scope.empty() ? (c->isPrivate ? "private" : "public") : c->scope;
    target->isPrivate = c->isPrivate || target->scope == "private";
    if (!myUid.empty() && c->uid == myUid) target->commentedByMe = true;
    if (target->ownerUid.empty() && !c->uid.empty()) target->ownerUid = c->uid;
    if (c->createdAtMs > 0 && (target->createdAtMs == 0 || c->createdAtMs < target->createdAtMs)) {
      target->createdAtMs = c->createdAtMs;
    }
    if (c->updatedAtMs > target->updatedAtMs) target->updatedAtMs = c->updatedAtMs;
    if (c->createdAtMs > target->updatedAtMs) target->updatedAtMs = c->createdAtMs;

    target->comments.push_back(c);
  }

  // 5. Materialize compact NotebookEntry records with deterministic intra-anchor discussion ordering.
  outEntries.reserve(buckets.size());
  for (auto& b : buckets) {
    if (!b.hasHighlight && b.comments.empty()) continue;

    NotebookEntry entry;
    entry.anchorId = std::move(b.anchorId);
    entry.primaryHighlightId = std::move(b.primaryHighlightId);
    entry.passageExcerpt = sanitizeAscii(b.passageRaw, MAX_EXCERPT_CHARS);
    entry.passageTextForPage = sanitizeAscii(b.passageRaw, MAX_PAGE_CONTEXT_CHARS);
    entry.ownerUid = std::move(b.ownerUid);
    entry.scope = std::move(b.scope);
    entry.isPrivate = b.isPrivate;
    entry.hasHighlight = b.hasHighlight;
    entry.ownedByMe = b.ownedByMe;
    entry.commentedByMe = b.commentedByMe;

    entry.spineIndex = b.spineIndex;
    entry.chapterHref = std::move(b.chapterHref);
    entry.sourceStartOffset = b.sourceStartOffset;
    entry.sourceEndOffset = b.sourceEndOffset;
    entry.ordinal = b.ordinal;
    entry.progressPercent = b.progressPercent;
    entry.hasExactSourceOffset = b.hasExactSourceOffset;
    entry.hasChapterPosition = b.hasChapterPosition;

    const bool hasPositionSignal = entry.hasExactSourceOffset || entry.hasChapterPosition || entry.ordinal > 0 ||
                                   (std::isfinite(entry.progressPercent) && entry.progressPercent > 0.0f);
    entry.isUnresolved = (!entry.hasExactSourceOffset && b.explicitlyUnresolved) || !hasPositionSignal;
    if (entry.isUnresolved) {
      entry.hasChapterPosition = false;
    }

    entry.createdAtMs = b.createdAtMs;
    entry.updatedAtMs = b.updatedAtMs;

    // Sort root comments and replies deterministically by (createdAtMs asc, id asc).
    std::vector<const ReadBookYComment*> roots;
    std::vector<const ReadBookYComment*> replies;
    roots.reserve(b.comments.size());
    for (const auto* c : b.comments) {
      if (c->parentCommentId.empty()) {
        roots.push_back(c);
      } else {
        replies.push_back(c);
      }
    }

    auto byChronoId = [](const ReadBookYComment* lhs, const ReadBookYComment* rhs) {
      if (lhs->createdAtMs != rhs->createdAtMs) return lhs->createdAtMs < rhs->createdAtMs;
      return lhs->id < rhs->id;
    };
    std::sort(roots.begin(), roots.end(), byChronoId);
    std::sort(replies.begin(), replies.end(), byChronoId);

    entry.rootCommentCount = static_cast<uint16_t>(std::min<size_t>(roots.size(), UINT16_MAX));
    entry.replyCount = static_cast<uint16_t>(std::min<size_t>(replies.size(), UINT16_MAX));

    const ReadBookYComment* preview =
        !roots.empty() ? roots.front() : (!replies.empty() ? replies.front() : nullptr);
    if (preview) {
      entry.firstCommentId = preview->id;
      entry.previewAuthor = resolveAuthorDisplay(cache, preview->uid, preview->authorName, myUid, myDisplayName);
      entry.previewComment = sanitizeAscii(preview->content, MAX_COMMENT_PREVIEW_CHARS);
    }

    // Extract strictly the signed-in user's own comments/replies for the `Mine` filter
    // so another participant's comment is never shown as the user's own annotation.
    if (!myUid.empty()) {
      const ReadBookYComment* myFirstRoot = nullptr;
      const ReadBookYComment* myFirstReply = nullptr;
      size_t myRoots = 0;
      size_t myReplies = 0;
      for (const auto* c : roots) {
        if (c->uid == myUid) {
          if (!myFirstRoot) myFirstRoot = c;
          ++myRoots;
        }
      }
      for (const auto* c : replies) {
        if (c->uid == myUid) {
          if (!myFirstReply) myFirstReply = c;
          ++myReplies;
        }
      }
      entry.myRootCommentCount = static_cast<uint16_t>(std::min<size_t>(myRoots, UINT16_MAX));
      entry.myReplyCount = static_cast<uint16_t>(std::min<size_t>(myReplies, UINT16_MAX));
      entry.commentedByMe = (entry.myCommentCount() > 0);

      const ReadBookYComment* myPreview = myFirstRoot ? myFirstRoot : myFirstReply;
      if (myPreview) {
        entry.myPreviewIsReply = (myFirstRoot == nullptr);
        entry.myAuthorName = resolveAuthorDisplay(cache, myPreview->uid, myPreview->authorName, myUid, myDisplayName);
        entry.myPreviewComment = sanitizeAscii(myPreview->content, MAX_COMMENT_PREVIEW_CHARS);
      } else if (entry.ownedByMe) {
        entry.myAuthorName = resolveAuthorDisplay(cache, myUid, "", myUid, myDisplayName);
      }
    }

    // Resolve highlight/anchor owner display name, falling back to any matching comment authorName.
    std::string explicitOwnerName;
    if (!entry.ownerUid.empty()) {
      for (const auto* c : b.comments) {
        if (c->uid == entry.ownerUid && !c->authorName.empty() && c->authorName != "Reader") {
          explicitOwnerName = c->authorName;
          break;
        }
      }
    }
    entry.ownerName = resolveAuthorDisplay(cache, entry.ownerUid, explicitOwnerName, myUid, myDisplayName);

    outEntries.push_back(std::move(entry));
  }

  std::sort(outEntries.begin(), outEntries.end(), compareReadingOrder);
  if (outEntries.size() > maxEntries) {
    outEntries.resize(maxEntries);
  }
}

bool ReadBookYNotebook::matchesFilter(const NotebookEntry& entry, const NotebookFilter filter) {
  switch (filter) {
    case NotebookFilter::Everyone:
      return true;
    case NotebookFilter::Mine:
      return entry.ownedByMe || entry.myCommentCount() > 0;
    case NotebookFilter::Highlights:
      return entry.hasHighlight;
    case NotebookFilter::Comments:
      return entry.totalCommentCount() > 0;
    default:
      return true;
  }
}

void ReadBookYNotebook::filterEntryIndices(const std::vector<NotebookEntry>& entries, const NotebookFilter filter,
                                           std::vector<size_t>& outIndices) {
  outIndices.clear();
  outIndices.reserve(entries.size());
  for (size_t i = 0; i < entries.size(); ++i) {
    if (matchesFilter(entries[i], filter)) {
      outIndices.push_back(i);
    }
  }
}

const char* ReadBookYNotebook::filterLabel(const NotebookFilter filter) {
  switch (filter) {
    case NotebookFilter::Everyone:
      return "Everyone";
    case NotebookFilter::Mine:
      return "Mine";
    case NotebookFilter::Highlights:
      return "Highlights";
    case NotebookFilter::Comments:
      return "Comments";
    default:
      return "Everyone";
  }
}

const char* ReadBookYNotebook::emptyStateTitle(const NotebookFilter filter, const bool hasAnyEntries) {
  if (!hasAnyEntries) {
    return "No annotations yet.";
  }
  switch (filter) {
    case NotebookFilter::Mine:
      return "No annotations from you yet.";
    case NotebookFilter::Highlights:
      return "No highlights yet.";
    case NotebookFilter::Comments:
      return "No comments yet.";
    case NotebookFilter::Everyone:
    default:
      return "No annotations yet.";
  }
}

const char* ReadBookYNotebook::emptyStateHint(const NotebookFilter filter, const bool hasAnyEntries) {
  if (!hasAnyEntries) {
    return "Highlight a passage or add a comment while reading.";
  }
  switch (filter) {
    case NotebookFilter::Mine:
      return "Switch to Everyone to see shared notes.";
    case NotebookFilter::Highlights:
      return "Select text while reading to add a highlight.";
    case NotebookFilter::Comments:
      return "Open a highlight to start a discussion.";
    case NotebookFilter::Everyone:
    default:
      return "Highlight a passage or add a comment while reading.";
  }
}

std::string ReadBookYNotebook::formatRowLabel(const NotebookEntry& entry) {
  if (entry.passageExcerpt.empty()) {
    return "(Passage unavailable)";
  }
  return "\"" + entry.passageExcerpt + "\"";
}

std::string ReadBookYNotebook::formatRowSubtitle(const NotebookEntry& entry, const NotebookFilter filter) {
  if (filter == NotebookFilter::Mine) {
    const uint32_t myTotal = entry.myCommentCount();
    const std::string author = !entry.myAuthorName.empty() ? entry.myAuthorName : "You";
    if (myTotal > 0) {
      std::string out = author;
      if (entry.myPreviewIsReply) {
        out += " (reply)";
      }
      out += ": ";
      if (!entry.myPreviewComment.empty()) {
        out += entry.myPreviewComment;
      } else {
        out += formatCountNoun(myTotal, entry.myPreviewIsReply ? "reply" : "comment",
                               entry.myPreviewIsReply ? "replies" : "comments");
      }
      if (entry.myRootCommentCount == 0 && entry.myReplyCount > 1) {
        out += " (" + formatCountNoun(entry.myReplyCount, "reply", "replies") + ")";
      } else if (entry.myRootCommentCount == 1 && entry.myReplyCount > 0) {
        out += " (" + formatCountNoun(entry.myReplyCount, "reply", "replies") + ")";
      } else if (myTotal > 1) {
        out += " (" + formatCountNoun(myTotal, "comment", "comments") + ")";
      }
      return out;
    }
    return author + " - Highlight";
  }

  const uint32_t totalComments = entry.totalCommentCount();

  if (filter == NotebookFilter::Highlights) {
    std::string out = entry.ownerName.empty() ? "Reader" : entry.ownerName;
    if (totalComments > 0) {
      out += " - " + formatCountNoun(totalComments, "comment", "comments");
    } else {
      out += " - Highlight";
    }
    return out;
  }

  if (totalComments > 0) {
    std::string out;
    if (!entry.previewAuthor.empty()) {
      out = entry.previewAuthor + ": ";
    }
    if (!entry.previewComment.empty()) {
      out += entry.previewComment;
    } else {
      out += formatCountNoun(totalComments, "comment", "comments");
    }

    if (entry.replyCount > 0 && entry.rootCommentCount <= 1) {
      out += " (" + formatCountNoun(entry.replyCount, "reply", "replies") + ")";
    } else if (totalComments > 1) {
      out += " (" + formatCountNoun(totalComments, "comment", "comments") + ")";
    }
    return out;
  }

  // Highlight with no comments yet.
  std::string out = entry.ownerName.empty() ? "Reader" : entry.ownerName;
  out += " - Highlight";
  return out;
}

std::string ReadBookYNotebook::formatRowValue(const NotebookEntry& entry) {
  std::string out;
  if (entry.isPrivate || entry.scope == "private") {
    out = "Private";
  } else if (entry.scope == "restricted") {
    out = "Shared";
  }

  std::string loc;
  if (!entry.isUnresolved) {
    if (std::isfinite(entry.progressPercent) && entry.progressPercent > 0.0f) {
      const int pct = std::max(1, std::min(100, static_cast<int>(entry.progressPercent + 0.5f)));
      loc = std::to_string(pct) + "%";
    } else if (entry.hasChapterPosition && entry.spineIndex >= 0) {
      loc = "Sec " + std::to_string(entry.spineIndex + 1);
    }
  }

  if (!out.empty() && !loc.empty()) {
    return (entry.isPrivate || entry.scope == "private" ? "[Priv] " : "[Shr] ") + loc;
  }
  return !out.empty() ? out : loc;
}

NotebookPageInfo ReadBookYNotebook::computePageInfo(const int topIndex, const int pageRows, const int totalItems) {
  if (totalItems <= 0) return {0, 0};
  const int effectiveRows = std::max(1, pageRows);
  const int totalPages = (totalItems + effectiveRows - 1) / effectiveRows;
  if (totalPages <= 1 || topIndex <= 0) {
    return {1, totalPages};
  }
  if (topIndex + effectiveRows >= totalItems) {
    return {totalPages, totalPages};
  }
  const int current = std::min(totalPages, (topIndex / effectiveRows) + 1);
  return {current, totalPages};
}

bool ReadBookYNotebook::buildJumpTarget(const NotebookEntry& entry, NotebookJumpTarget& outTarget) {
  outTarget = {};
  if (entry.isUnresolved || entry.spineIndex < 0) return false;
  if (entry.hasExactSourceOffset && entry.sourceStartOffset != UINT32_MAX) {
    outTarget.spineIndex = entry.spineIndex;
    outTarget.hasVisibleTextOffset = true;
    outTarget.visibleTextOffset = entry.sourceStartOffset;
    return true;
  }
  if (entry.hasChapterPosition) {
    outTarget.spineIndex = entry.spineIndex;
    outTarget.hasVisibleTextOffset = false;
    outTarget.visibleTextOffset = 0;
    return true;
  }
  return false;
}

ReadBookYAnchorRef ReadBookYNotebook::buildAnchorRef(const NotebookEntry& entry) {
  ReadBookYAnchorRef ref;
  if (!entry.isUnresolved && entry.spineIndex >= 0 && (entry.hasExactSourceOffset || entry.hasChapterPosition)) {
    ref.spineIndex = entry.spineIndex;
    ref.chapterHref = entry.chapterHref;
    ref.sourceOffset = entry.hasExactSourceOffset && entry.sourceStartOffset != UINT32_MAX ? entry.sourceStartOffset : 0U;
    ref.percentage = std::isfinite(entry.progressPercent) && entry.progressPercent > 0.0f ? entry.progressPercent : 0.0f;
    ref.valid = true;
  }
  return ref;
}

bool ReadBookYNotebook::isNonSequentialNavReason(const std::string& reason) {
  return reason == "jump" || reason == "toc" || reason == "search" || reason == "bookmark" || reason == "footnote" ||
         reason == "external";
}

}  // namespace readbooky
