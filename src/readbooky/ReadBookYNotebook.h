#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "ReadBookYModels.h"

namespace readbooky {

enum class NotebookFilter : uint8_t {
  Everyone = 0,
  Mine = 1,
  Highlights = 2,
  Comments = 3,
  Count = 4,
};

struct NotebookPageInfo {
  int currentPage = 0;
  int totalPages = 0;
};

struct NotebookJumpTarget {
  int spineIndex = 0;
  bool hasVisibleTextOffset = false;
  uint32_t visibleTextOffset = 0;
};

// Bounded summary for one consolidated passage/anchor in the ReadBooky Notebook.
// Built from a transient `ReadBookYBookCache` so the full cache can be freed
// immediately, keeping heap usage predictable on large books.
struct NotebookEntry {
  std::string anchorId;
  std::string primaryHighlightId;
  std::string firstCommentId;

  // Bounded ASCII-safe strings for monochrome e-ink rendering and Ask Page context.
  std::string passageExcerpt;
  std::string passageTextForPage;

  std::string ownerUid;
  std::string ownerName;

  std::string previewAuthor;
  std::string previewComment;

  // Signed-in user's own annotation preview/counts so the `Mine` filter
  // represents only the current user's highlight/comment/reply rather than
  // another participant's note in the same shared thread.
  std::string myAuthorName;
  std::string myPreviewComment;
  bool myPreviewIsReply = false;

  std::string scope = "public";
  bool isPrivate = false;
  bool hasHighlight = false;
  bool ownedByMe = false;
  bool commentedByMe = false;

  uint16_t rootCommentCount = 0;
  uint16_t replyCount = 0;
  uint16_t myRootCommentCount = 0;
  uint16_t myReplyCount = 0;

  // Source-position metadata for deterministic reading-order sorting and Go to Passage.
  int spineIndex = -1;
  std::string chapterHref;
  uint32_t sourceStartOffset = UINT32_MAX;
  uint32_t sourceEndOffset = UINT32_MAX;
  uint32_t ordinal = 0;
  float progressPercent = 0.0f;
  bool hasExactSourceOffset = false;
  bool hasChapterPosition = false;
  bool isUnresolved = false;

  int64_t createdAtMs = 0;
  int64_t updatedAtMs = 0;

  uint32_t totalCommentCount() const {
    return static_cast<uint32_t>(rootCommentCount) + static_cast<uint32_t>(replyCount);
  }

  uint32_t myCommentCount() const {
    return static_cast<uint32_t>(myRootCommentCount) + static_cast<uint32_t>(myReplyCount);
  }
};

class ReadBookYNotebook {
 public:
  static constexpr size_t DEFAULT_MAX_ENTRIES = 250;
  static constexpr size_t MAX_EXCERPT_CHARS = 88;
  static constexpr size_t MAX_COMMENT_PREVIEW_CHARS = 92;
  static constexpr size_t MAX_PAGE_CONTEXT_CHARS = 512;

  // Defense-in-depth visibility rule mirroring ReadBooky server privacy policy.
  // Fails closed for private, restricted, or unknown scopes.
  static bool isVisibleToUser(const std::string& scope, bool isPrivate, const std::string& ownerUid,
                              const std::vector<std::string>& visibleTo, const std::string& myUid);

  // Maps common typography UTF-8 sequences (smart quotes, dashes, ellipsis, nbsp, arrows)
  // to plain ASCII, collapses whitespace/newlines, strips unsupported bytes, and
  // truncates cleanly at a word boundary when maxChars > 0.
  static std::string sanitizeAscii(const std::string& raw, size_t maxChars = 0);

  // Builds a bounded, privacy-filtered, reading-order sorted Notebook index from
  // a locally cached `ReadBookYBookCache`.
  static void buildEntries(const ReadBookYBookCache& cache, const std::string& myUid,
                           const std::string& myDisplayName, std::vector<NotebookEntry>& outEntries,
                           size_t maxEntries = DEFAULT_MAX_ENTRIES);

  // Strict-weak-ordering comparator: resolved entries in book reading order first,
  // unresolved entries grouped deterministically at the end.
  static bool compareReadingOrder(const NotebookEntry& a, const NotebookEntry& b);

  // Filter predicate and index projection over one bounded entries vector.
  static bool matchesFilter(const NotebookEntry& entry, NotebookFilter filter);
  static void filterEntryIndices(const std::vector<NotebookEntry>& entries, NotebookFilter filter,
                                 std::vector<size_t>& outIndices);

  // Concise ASCII UI labels for tabs, empty states, and rows.
  static const char* filterLabel(NotebookFilter filter);
  static const char* emptyStateTitle(NotebookFilter filter, bool hasAnyEntries);
  static const char* emptyStateHint(NotebookFilter filter, bool hasAnyEntries);
  static std::string formatRowLabel(const NotebookEntry& entry);
  static std::string formatRowSubtitle(const NotebookEntry& entry, NotebookFilter filter);
  static std::string formatRowValue(const NotebookEntry& entry);

  // 1-based pagination helper aware of clamped last-page viewports.
  static NotebookPageInfo computePageInfo(int topIndex, int pageRows, int totalItems);

  // Builds a CrossPoint navigation target for `Go to Passage`.
  // Returns false for unresolved entries so a position is never invented.
  static bool buildJumpTarget(const NotebookEntry& entry, NotebookJumpTarget& outTarget);

  // Builds a ReadBookYAnchorRef for launching Ask Page safely.
  static ReadBookYAnchorRef buildAnchorRef(const NotebookEntry& entry);

  // Navigation reasons that must not advance trusted sequential progress.
  static bool isNonSequentialNavReason(const std::string& reason);
};

}  // namespace readbooky
