#include <algorithm>
#include <cstdint>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include "ReadBookYNotebook.h"

#ifdef READBOOKY_NOTEBOOK_STANDALONE_TEST
namespace {
struct TestCase {
  const char* name;
  void (*fn)();
};
std::vector<TestCase>& testRegistry() {
  static std::vector<TestCase> reg;
  return reg;
}
int g_failures = 0;

struct TestRegistrar {
  TestRegistrar(const char* name, void (*fn)()) { testRegistry().push_back({name, fn}); }
};
}  // namespace

#define TEST(suite, name)                                                     \
  static void test_##suite##_##name();                                        \
  static TestRegistrar reg_##suite##_##name(#suite "." #name,                 \
                                            &test_##suite##_##name);          \
  static void test_##suite##_##name()

#define EXPECT_TRUE(cond)                                                     \
  do {                                                                        \
    if (!(cond)) {                                                            \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__                   \
                << " EXPECT_TRUE(" #cond ")\n";                               \
      ++g_failures;                                                           \
    }                                                                         \
  } while (0)

#define EXPECT_FALSE(cond) EXPECT_TRUE(!(cond))

#define EXPECT_EQ(a, b)                                                       \
  do {                                                                        \
    const auto _a = (a);                                                      \
    const auto _b = (b);                                                      \
    if (!(_a == _b)) {                                                        \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__                   \
                << " EXPECT_EQ(" #a ", " #b ") got [" << _a << "] vs [" << _b \
                << "]\n";                                                     \
      ++g_failures;                                                           \
    }                                                                         \
  } while (0)

#define ASSERT_EQ(a, b)                                                       \
  do {                                                                        \
    const auto _a = (a);                                                      \
    const auto _b = (b);                                                      \
    if (!(_a == _b)) {                                                        \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__                   \
                << " ASSERT_EQ(" #a ", " #b ") got [" << _a << "] vs [" << _b \
                << "]\n";                                                     \
      ++g_failures;                                                           \
      return;                                                                 \
    }                                                                         \
  } while (0)

#define EXPECT_NE(a, b)                                                       \
  do {                                                                        \
    if ((a) == (b)) {                                                         \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__                   \
                << " EXPECT_NE(" #a ", " #b ")\n";                            \
      ++g_failures;                                                           \
    }                                                                         \
  } while (0)

#else
#include <gtest/gtest.h>
#endif

namespace {

using namespace readbooky;

ReadBookYAnchor makeAnchor(const std::string& id, const int spine, const uint32_t startOff, const uint32_t endOff,
                           const std::string& text, const std::string& ownerUid = "u_al",
                           const std::string& scope = "public", const bool isPrivate = false,
                           const uint32_t ordinal = 0, const float pct = 0.0f) {
  ReadBookYAnchor a;
  a.id = id;
  a.journeyId = "j_1";
  a.bookId = "b_1";
  a.ownerUid = ownerUid;
  a.scope = scope;
  a.isPrivate = isPrivate;
  a.spineIndex = spine;
  a.chapterHref = spine >= 0 ? ("ch" + std::to_string(spine) + ".xhtml") : "";
  a.sourceStartOffset = startOff;
  a.sourceEndOffset = endOff;
  a.ordinal = ordinal;
  a.anchorText = text;
  a.progressPercent = pct;
  return a;
}

ReadBookYHighlight makeHighlight(const std::string& id, const std::string& anchorId, const std::string& uid,
                                 const int spine, const uint32_t startOff, const uint32_t endOff,
                                 const std::string& text, const std::string& scope = "public",
                                 const bool isPrivate = false, const int64_t createdAt = 1000,
                                 const std::string& resolution = "exact", const uint32_t ordinal = 0) {
  ReadBookYHighlight h;
  h.id = id;
  h.anchorId = anchorId;
  h.journeyId = "j_1";
  h.bookId = "b_1";
  h.uid = uid;
  h.spineIndex = spine;
  h.chapterHref = spine >= 0 ? ("ch" + std::to_string(spine) + ".xhtml") : "";
  h.sourceStartOffset = startOff;
  h.sourceEndOffset = endOff;
  h.ordinal = ordinal;
  h.selectedText = text;
  h.scope = scope;
  h.isPrivate = isPrivate;
  h.anchorResolution = resolution;
  h.createdAtMs = createdAt;
  h.updatedAtMs = createdAt;
  return h;
}

ReadBookYComment makeComment(const std::string& id, const std::string& anchorId, const std::string& highlightId,
                             const std::string& uid, const std::string& author, const std::string& content,
                             const int64_t createdAt, const std::string& parentId = "", const std::string& rootId = "",
                             const std::string& scope = "public", const bool isPrivate = false) {
  ReadBookYComment c;
  c.id = id;
  c.anchorId = anchorId;
  c.highlightId = highlightId;
  c.journeyId = "j_1";
  c.bookId = "b_1";
  c.uid = uid;
  c.authorName = author;
  c.content = content;
  c.parentCommentId = parentId;
  c.rootCommentId = rootId;
  c.scope = scope;
  c.isPrivate = isPrivate;
  c.createdAtMs = createdAt;
  c.updatedAtMs = createdAt;
  return c;
}

// 1. Annotation aggregation & participant display-name resolution
TEST(ReadBookYNotebook, AnnotationAggregationAndParticipantResolution) {
  ReadBookYBookCache cache;
  cache.journeyId = "j_1";
  cache.participants = {{"u_al", "Al"}, {"u_sam", "Sam"}};
  cache.anchors.push_back(makeAnchor("anc_1", 2, 100, 140, "The darkness had always felt close.", "u_al", "public",
                                     false, 10, 18.4f));
  cache.highlights.push_back(
      makeHighlight("hl_1", "anc_1", "u_al", 2, 100, 140, "The darkness had always felt close.", "public", false, 200));
  cache.highlights.push_back(
      makeHighlight("hl_2", "anc_1", "u_sam", 2, 100, 140, "The darkness had always felt close.", "public", false, 300));
  cache.comments.push_back(makeComment("cm_1", "anc_1", "hl_1", "u_sam", "Sam", "This feels like foreshadowing.", 400));
  cache.comments.push_back(
      makeComment("cm_2", "anc_1", "hl_1", "u_al", "Al", "Agreed, watch chapter 4.", 500, "cm_1", "cm_1"));

  // Buddy highlight without comments resolves owner name from cache.participants.
  cache.anchors.push_back(makeAnchor("anc_2", 3, 50, 90, "He had never known silence like this.", "u_sam", "public",
                                     false, 20, 27.0f));
  cache.highlights.push_back(makeHighlight("hl_3", "anc_2", "u_sam", 3, 50, 90,
                                           "He had never known silence like this.", "public", false, 600));

  std::vector<NotebookEntry> entries;
  ReadBookYNotebook::buildEntries(cache, "u_al", "Al", entries);

  ASSERT_EQ(entries.size(), 2U);
  EXPECT_EQ(entries[0].anchorId, "anc_1");
  EXPECT_EQ(entries[0].primaryHighlightId, "hl_1");  // prefers signed-in user's highlight on shared anchor
  EXPECT_TRUE(entries[0].hasHighlight);
  EXPECT_TRUE(entries[0].ownedByMe);
  EXPECT_TRUE(entries[0].commentedByMe);
  EXPECT_EQ(entries[0].rootCommentCount, 1U);
  EXPECT_EQ(entries[0].replyCount, 1U);
  EXPECT_EQ(entries[0].previewAuthor, "Sam");
  EXPECT_EQ(entries[0].previewComment, "This feels like foreshadowing.");
  EXPECT_EQ(ReadBookYNotebook::formatRowValue(entries[0]), "18%");

  EXPECT_EQ(entries[1].anchorId, "anc_2");
  EXPECT_EQ(entries[1].ownerName, "Sam");
  EXPECT_FALSE(entries[1].ownedByMe);
  EXPECT_EQ(entries[1].totalCommentCount(), 0U);
  EXPECT_EQ(ReadBookYNotebook::formatRowSubtitle(entries[1], NotebookFilter::Everyone), "Sam - Highlight");
}

// 2. Reading-order sorting across spine index, start/end offset, ordinal, and progress
TEST(ReadBookYNotebook, ReadingOrderSorting) {
  ReadBookYBookCache cache;
  // Intentionally insert out of book reading order (and reverse creation timestamps).
  cache.highlights.push_back(makeHighlight("hl_ch5", "anc_ch5", "u_al", 5, 10, 40, "Chapter 5 line", "public", false, 100));
  cache.highlights.push_back(
      makeHighlight("hl_ch2_late", "anc_ch2_late", "u_al", 2, 900, 950, "Chapter 2 late", "public", false, 200));
  cache.highlights.push_back(
      makeHighlight("hl_ch2_early", "anc_ch2_early", "u_al", 2, 120, 180, "Chapter 2 early", "public", false, 900));
  cache.highlights.push_back(
      makeHighlight("hl_ch2_same_start_shorter", "anc_ch2_short", "u_al", 2, 120, 150, "Chapter 2 early short", "public", false, 950));
  cache.highlights.push_back(
      makeHighlight("hl_ch1", "anc_ch1", "u_al", 1, 50, 80, "Chapter 1 opening", "public", false, 800));

  // Chapter-level entries (no exact source offsets) ordered by ordinal after exact-offset items in same spine.
  cache.anchors.push_back(makeAnchor("anc_ch2_ord2", 2, UINT32_MAX, UINT32_MAX, "Chapter 2 ordinal 20", "u_al", "public",
                                     false, 20, 22.0f));
  cache.comments.push_back(makeComment("cm_ord2", "anc_ch2_ord2", "", "u_al", "Al", "Later ordinal", 300));

  cache.anchors.push_back(makeAnchor("anc_ch2_ord1", 2, UINT32_MAX, UINT32_MAX, "Chapter 2 ordinal 10", "u_al", "public",
                                     false, 10, 21.0f));
  cache.comments.push_back(makeComment("cm_ord1", "anc_ch2_ord1", "", "u_al", "Al", "Earlier ordinal", 400));

  std::vector<NotebookEntry> entries;
  ReadBookYNotebook::buildEntries(cache, "u_al", "Al", entries);

  ASSERT_EQ(entries.size(), 7U);
  EXPECT_EQ(entries[0].anchorId, "anc_ch1");
  EXPECT_EQ(entries[1].anchorId, "anc_ch2_short");
  EXPECT_EQ(entries[2].anchorId, "anc_ch2_early");
  EXPECT_EQ(entries[3].anchorId, "anc_ch2_late");
  EXPECT_EQ(entries[4].anchorId, "anc_ch2_ord1");
  EXPECT_EQ(entries[5].anchorId, "anc_ch2_ord2");
  EXPECT_EQ(entries[6].anchorId, "anc_ch5");
}

// 3, 4, 5, 6. Everyone, Mine, Highlights, and Comments filtering over one bounded index
TEST(ReadBookYNotebook, FiltersEveryoneMineHighlightsComments) {
  ReadBookYBookCache cache;
  cache.participants = {{"u_al", "Al"}, {"u_sam", "Sam"}};

  // 1) Own highlight, no comments (private)
  cache.highlights.push_back(
      makeHighlight("hl_my_priv", "anc_1", "u_al", 1, 10, 40, "My private highlight", "private", true, 100));
  // 2) Sam's public highlight + Al commented on it
  cache.highlights.push_back(
      makeHighlight("hl_sam_pub", "anc_2", "u_sam", 2, 10, 40, "Sam highlight discussed by Al", "public", false, 200));
  cache.comments.push_back(makeComment("cm_al_on_sam", "anc_2", "hl_sam_pub", "u_al", "Al", "Great catch!", 250));
  // 3) Sam's public highlight with 2 comments (Sam only, no Al involvement)
  cache.highlights.push_back(
      makeHighlight("hl_sam_only", "anc_3", "u_sam", 3, 10, 40, "Sam solo note", "public", false, 300));
  cache.comments.push_back(makeComment("cm_sam_1", "anc_3", "hl_sam_only", "u_sam", "Sam", "Note one", 310));
  cache.comments.push_back(
      makeComment("cm_sam_2", "anc_3", "hl_sam_only", "u_sam", "Sam", "Reply one", 320, "cm_sam_1", "cm_sam_1"));
  // 4) Comment-only anchor without a highlight (Sam)
  cache.anchors.push_back(makeAnchor("anc_4", 4, 10, 40, "Anchor with comment only", "u_sam", "public", false));
  cache.comments.push_back(makeComment("cm_only", "anc_4", "", "u_sam", "Sam", "Comment without highlight", 400));

  std::vector<NotebookEntry> entries;
  ReadBookYNotebook::buildEntries(cache, "u_al", "Al", entries);
  ASSERT_EQ(entries.size(), 4U);

  std::vector<size_t> idx;

  // Everyone: all 4 authorized entries
  ReadBookYNotebook::filterEntryIndices(entries, NotebookFilter::Everyone, idx);
  ASSERT_EQ(idx.size(), 4U);

  // Mine: anc_1 (owned by Al) and anc_2 (commented by Al); excludes anc_3 and anc_4
  ReadBookYNotebook::filterEntryIndices(entries, NotebookFilter::Mine, idx);
  ASSERT_EQ(idx.size(), 2U);
  EXPECT_EQ(entries[idx[0]].anchorId, "anc_1");
  EXPECT_EQ(entries[idx[1]].anchorId, "anc_2");

  // Highlights: anc_1, anc_2, anc_3 (includes highlight without comments; excludes comment-only anc_4)
  ReadBookYNotebook::filterEntryIndices(entries, NotebookFilter::Highlights, idx);
  ASSERT_EQ(idx.size(), 3U);
  EXPECT_EQ(entries[idx[0]].anchorId, "anc_1");
  EXPECT_EQ(entries[idx[1]].anchorId, "anc_2");
  EXPECT_EQ(entries[idx[2]].anchorId, "anc_3");
  EXPECT_EQ(ReadBookYNotebook::formatRowSubtitle(entries[idx[0]], NotebookFilter::Highlights), "Al - Highlight");
  EXPECT_EQ(ReadBookYNotebook::formatRowSubtitle(entries[idx[2]], NotebookFilter::Highlights), "Sam - 2 comments");

  // Comments: anc_2, anc_3, anc_4 (excludes commentless highlight anc_1)
  ReadBookYNotebook::filterEntryIndices(entries, NotebookFilter::Comments, idx);
  ASSERT_EQ(idx.size(), 3U);
  EXPECT_EQ(entries[idx[0]].anchorId, "anc_2");
  EXPECT_EQ(entries[idx[1]].anchorId, "anc_3");
  EXPECT_EQ(entries[idx[2]].anchorId, "anc_4");
}

// 6b. Mine filter must represent ONLY the signed-in user's own highlight/comment/reply,
// never presenting another participant's comment/reply merely because of shared discussion.
TEST(ReadBookYNotebook, MineRepresentsOnlyCurrentUsersAnnotationsNotOtherParticipants) {
  ReadBookYBookCache cache;
  cache.participants = {{"u_al", "Al"}, {"u_sam", "Sam"}, {"u_jamie", "Jamie"}, {"u_dana", "Dana"}};

  // Scenario A (exact shared-thread example):
  // Sam owns the highlight, Sam wrote the first comment, Al wrote one reply, Jamie wrote another reply.
  cache.anchors.push_back(
      makeAnchor("anc_shared", 2, 100, 160, "The darkness had always felt close.", "u_sam", "public", false, 10, 24.0f));
  cache.highlights.push_back(
      makeHighlight("hl_sam", "anc_shared", "u_sam", 2, 100, 160, "The darkness had always felt close.", "public", false, 100));
  cache.comments.push_back(
      makeComment("cm_sam_root", "anc_shared", "hl_sam", "u_sam", "Sam", "Sam thinks this is foreshadowing.", 200));
  cache.comments.push_back(
      makeComment("cm_al_reply", "anc_shared", "hl_sam", "u_al", "Al", "Al caught this detail too.", 300,
                  "cm_sam_root", "cm_sam_root"));
  cache.comments.push_back(
      makeComment("cm_jamie_reply", "anc_shared", "hl_sam", "u_jamie", "Jamie", "Jamie disagrees with Sam.", 400,
                  "cm_sam_root", "cm_sam_root"));

  // Scenario B: Al owns the highlight, Sam commented on it, Al wrote NO comment.
  cache.anchors.push_back(
      makeAnchor("anc_al_hl_sam_cm", 3, 50, 90, "She turned toward the door.", "u_al", "public", false, 20, 31.0f));
  cache.highlights.push_back(
      makeHighlight("hl_al_only", "anc_al_hl_sam_cm", "u_al", 3, 50, 90, "She turned toward the door.", "public", false, 500));
  cache.comments.push_back(
      makeComment("cm_sam_on_al_hl", "anc_al_hl_sam_cm", "hl_al_only", "u_sam", "Sam", "Sam comments on Al's highlight.", 600));

  // Scenario C: Anchor originally created by Al, Al deleted his highlight (no highlight by Al, no comment by Al),
  // only Sam commented. Must NOT appear in Al's Mine.
  cache.anchors.push_back(
      makeAnchor("anc_deleted_hl", 4, 20, 60, "He walked away quietly.", "u_al", "public", false, 30, 42.0f));
  cache.comments.push_back(
      makeComment("cm_sam_orphan_owner", "anc_deleted_hl", "", "u_sam", "Sam", "Sam note after Al deleted highlight.", 700));

  // Scenario D: Al's own private highlight + private comment.
  cache.anchors.push_back(
      makeAnchor("anc_al_priv", 5, 10, 40, "A quiet private thought.", "u_al", "private", true, 40, 55.0f));
  cache.highlights.push_back(
      makeHighlight("hl_al_priv", "anc_al_priv", "u_al", 5, 10, 40, "A quiet private thought.", "private", true, 800));
  cache.comments.push_back(
      makeComment("cm_al_priv", "anc_al_priv", "hl_al_priv", "u_al", "Al", "My private note.", 850, "", "", "private", true));

  // --- Perspective 1: Signed in as Al ---
  std::vector<NotebookEntry> alEntries;
  ReadBookYNotebook::buildEntries(cache, "u_al", "Al", alEntries);
  ASSERT_EQ(alEntries.size(), 4U);

  // Under Everyone, anc_shared still displays Sam's root comment + total 2 replies normally.
  EXPECT_EQ(alEntries[0].anchorId, "anc_shared");
  EXPECT_EQ(ReadBookYNotebook::formatRowSubtitle(alEntries[0], NotebookFilter::Everyone),
            "Sam: Sam thinks this is foreshadowing. (2 replies)");

  // Under Mine for Al: anc_shared (Al's reply), anc_al_hl_sam_cm (Al's highlight), anc_al_priv (Al's private note).
  // Excludes anc_deleted_hl (only Sam commented).
  std::vector<size_t> alMineIdx;
  ReadBookYNotebook::filterEntryIndices(alEntries, NotebookFilter::Mine, alMineIdx);
  ASSERT_EQ(alMineIdx.size(), 3U);

  // 1) anc_shared -> represents Al's reply + passage context; NEVER Sam's comment or Jamie's reply!
  const auto& alShared = alEntries[alMineIdx[0]];
  EXPECT_EQ(alShared.anchorId, "anc_shared");
  EXPECT_EQ(ReadBookYNotebook::formatRowLabel(alShared), "\"The darkness had always felt close.\"");
  const std::string alSharedMineSub = ReadBookYNotebook::formatRowSubtitle(alShared, NotebookFilter::Mine);
  EXPECT_EQ(alSharedMineSub, "Al (reply): Al caught this detail too.");
  EXPECT_EQ(alSharedMineSub.find("Sam"), std::string::npos);
  EXPECT_EQ(alSharedMineSub.find("Jamie"), std::string::npos);
  EXPECT_EQ(alSharedMineSub.find("2 replies"), std::string::npos);

  // 2) anc_al_hl_sam_cm -> Al owns the highlight and wrote no comment, so Mine shows Al's highlight, NOT Sam's comment!
  const auto& alHighlightOnly = alEntries[alMineIdx[1]];
  EXPECT_EQ(alHighlightOnly.anchorId, "anc_al_hl_sam_cm");
  const std::string alHlMineSub = ReadBookYNotebook::formatRowSubtitle(alHighlightOnly, NotebookFilter::Mine);
  EXPECT_EQ(alHlMineSub, "Al - Highlight");
  EXPECT_EQ(alHlMineSub.find("Sam"), std::string::npos);

  // 3) anc_al_priv -> Al's private note
  const auto& alPriv = alEntries[alMineIdx[2]];
  EXPECT_EQ(alPriv.anchorId, "anc_al_priv");
  EXPECT_EQ(ReadBookYNotebook::formatRowSubtitle(alPriv, NotebookFilter::Mine), "Al: My private note.");
  EXPECT_EQ(ReadBookYNotebook::formatRowValue(alPriv), "[Priv] 55%");

  // --- Perspective 2: Signed in as Jamie ---
  std::vector<NotebookEntry> jamieEntries;
  ReadBookYNotebook::buildEntries(cache, "u_jamie", "Jamie", jamieEntries);
  std::vector<size_t> jamieMineIdx;
  ReadBookYNotebook::filterEntryIndices(jamieEntries, NotebookFilter::Mine, jamieMineIdx);
  ASSERT_EQ(jamieMineIdx.size(), 1U);
  EXPECT_EQ(jamieEntries[jamieMineIdx[0]].anchorId, "anc_shared");
  EXPECT_EQ(ReadBookYNotebook::formatRowSubtitle(jamieEntries[jamieMineIdx[0]], NotebookFilter::Mine),
            "Jamie (reply): Jamie disagrees with Sam.");

  // --- Perspective 3: Signed in as Sam ---
  std::vector<NotebookEntry> samEntries;
  ReadBookYNotebook::buildEntries(cache, "u_sam", "Sam", samEntries);
  std::vector<size_t> samMineIdx;
  ReadBookYNotebook::filterEntryIndices(samEntries, NotebookFilter::Mine, samMineIdx);
  ASSERT_EQ(samMineIdx.size(), 3U);
  // Sam's Mine row on anc_shared shows Sam's own root comment without attributing Al/Jamie's replies to Sam.
  EXPECT_EQ(ReadBookYNotebook::formatRowSubtitle(samEntries[samMineIdx[0]], NotebookFilter::Mine),
            "Sam: Sam thinks this is foreshadowing.");

  // --- Perspective 4: Signed in as Dana (non-authoring participant) ---
  std::vector<NotebookEntry> danaEntries;
  ReadBookYNotebook::buildEntries(cache, "u_dana", "Dana", danaEntries);
  std::vector<size_t> danaMineIdx;
  ReadBookYNotebook::filterEntryIndices(danaEntries, NotebookFilter::Mine, danaMineIdx);
  EXPECT_EQ(danaMineIdx.size(), 0U);
}

// 7. Private & restricted annotation exclusion + no merging of private and shared scopes
TEST(ReadBookYNotebook, PrivateAnnotationExclusionAndScopeIsolation) {
  ReadBookYBookCache cache;
  // Another user's private anchor, highlight, comment, and reply (must NEVER appear).
  cache.anchors.push_back(makeAnchor("anc_sam_priv", 1, 10, 50, "Secret Sam passage", "u_sam", "private", true));
  cache.highlights.push_back(
      makeHighlight("hl_sam_priv", "anc_sam_priv", "u_sam", 1, 10, 50, "Secret Sam passage", "private", true, 100));
  cache.comments.push_back(
      makeComment("cm_sam_priv", "anc_sam_priv", "hl_sam_priv", "u_sam", "Sam", "Secret note", 110, "", "", "private", true));
  // Even a stray public-labeled comment referencing Sam's blocked anchor or highlight must be blocked.
  cache.comments.push_back(
      makeComment("cm_leak_attempt", "anc_sam_priv", "hl_sam_priv", "u_sam", "Sam", "Should not leak", 120, "", "", "public", false));

  // Restricted anchor where u_al is NOT in visibleTo (must NOT appear).
  auto restrictedHidden = makeAnchor("anc_rest_no", 2, 10, 50, "Restricted to Sam & Jo", "u_sam", "restricted", false);
  restrictedHidden.visibleTo = {"u_sam", "u_jo"};
  cache.anchors.push_back(restrictedHidden);
  auto hlRestHidden = makeHighlight("hl_rest_no", "anc_rest_no", "u_sam", 2, 10, 50, "Restricted", "restricted", false, 130);
  hlRestHidden.visibleTo = {"u_sam", "u_jo"};
  cache.highlights.push_back(hlRestHidden);

  // Restricted anchor where u_al IS in visibleTo (MUST appear).
  auto restrictedAllowed = makeAnchor("anc_rest_ok", 3, 10, 50, "Shared with Al", "u_sam", "restricted", false);
  restrictedAllowed.visibleTo = {"u_sam", "u_al"};
  cache.anchors.push_back(restrictedAllowed);
  auto hlRestOk = makeHighlight("hl_rest_ok", "anc_rest_ok", "u_sam", 3, 10, 50, "Shared with Al", "restricted", false, 140);
  hlRestOk.visibleTo = {"u_sam", "u_al"};
  cache.highlights.push_back(hlRestOk);

  // Unknown / rejected scope must fail closed.
  cache.highlights.push_back(
      makeHighlight("hl_rejected", "anc_rej", "u_sam", 4, 10, 50, "Rejected item", "hidden_rejected", false, 150));

  // Own private highlight and public highlight sharing an anchorId due to corrupt data must NOT merge.
  cache.highlights.push_back(
      makeHighlight("hl_shared_same_id", "anc_clash", "u_sam", 5, 10, 50, "Shared passage", "public", false, 160));
  cache.highlights.push_back(
      makeHighlight("hl_priv_same_id", "anc_clash", "u_al", 5, 10, 50, "Private passage", "private", true, 170));

  std::vector<NotebookEntry> entries;
  ReadBookYNotebook::buildEntries(cache, "u_al", "Al", entries);

  ASSERT_EQ(entries.size(), 3U);
  for (const auto& e : entries) {
    EXPECT_NE(e.anchorId, "anc_sam_priv");
    EXPECT_NE(e.anchorId, "anc_rest_no");
    EXPECT_NE(e.anchorId, "anc_rej");
  }
  EXPECT_EQ(entries[0].anchorId, "anc_rest_ok");
  EXPECT_EQ(entries[0].scope, "restricted");

  // Verify the clashing public & private items stayed in separate entries.
  bool sawClashPublic = false;
  bool sawClashPrivate = false;
  for (const auto& e : entries) {
    if (e.anchorId == "anc_clash" && !e.isPrivate) sawClashPublic = true;
    if (e.anchorId == "anc_clash" && e.isPrivate) sawClashPrivate = true;
  }
  EXPECT_TRUE(sawClashPublic);
  EXPECT_TRUE(sawClashPrivate);

  // Signed-out empty uid must fail closed on ALL private and restricted records.
  std::vector<NotebookEntry> signedOutEntries;
  ReadBookYNotebook::buildEntries(cache, "", "", signedOutEntries);
  ASSERT_EQ(signedOutEntries.size(), 1U);
  EXPECT_EQ(signedOutEntries[0].anchorId, "anc_clash");
  EXPECT_FALSE(signedOutEntries[0].isPrivate);
}

// 8. Comments and replies associated with the correct anchor & deterministic intra-anchor order
TEST(ReadBookYNotebook, CommentsAndRepliesAssociationAndOrdering) {
  ReadBookYBookCache cache;
  cache.highlights.push_back(makeHighlight("hl_a", "anc_a", "u_al", 1, 100, 150, "Passage A", "public", false, 100));
  cache.highlights.push_back(makeHighlight("hl_b", "anc_b", "u_sam", 2, 100, 150, "Passage B", "public", false, 100));

  // Insert root comments out of order + reply referencing only rootCommentId (empty anchorId/highlightId).
  cache.comments.push_back(makeComment("cm_a_root2", "anc_a", "hl_a", "u_sam", "Sam", "Second root", 300));
  cache.comments.push_back(makeComment("cm_a_root1", "anc_a", "hl_a", "u_al", "Al", "First root", 200));
  cache.comments.push_back(makeComment("cm_a_rep1", "", "", "u_sam", "Sam", "Reply via root id", 250, "cm_a_root1", "cm_a_root1"));
  // Comment attached via highlightId only (empty anchorId) must still join anc_b.
  cache.comments.push_back(makeComment("cm_b_hlonly", "", "hl_b", "u_al", "Al", "Comment via highlightId", 400));

  std::vector<NotebookEntry> entries;
  ReadBookYNotebook::buildEntries(cache, "u_al", "Al", entries);

  ASSERT_EQ(entries.size(), 2U);
  EXPECT_EQ(entries[0].anchorId, "anc_a");
  EXPECT_EQ(entries[0].rootCommentCount, 2U);
  EXPECT_EQ(entries[0].replyCount, 1U);
  EXPECT_EQ(entries[0].firstCommentId, "cm_a_root1");
  EXPECT_EQ(entries[0].previewComment, "First root");

  EXPECT_EQ(entries[1].anchorId, "anc_b");
  EXPECT_EQ(entries[1].rootCommentCount, 1U);
  EXPECT_EQ(entries[1].replyCount, 0U);
  EXPECT_EQ(entries[1].previewComment, "Comment via highlightId");
}

// 9. Unresolved annotation handling (separate end grouping, never invents a position)
TEST(ReadBookYNotebook, UnresolvedAnnotationsEndGrouping) {
  ReadBookYBookCache cache;
  cache.highlights.push_back(
      makeHighlight("hl_unres", "anc_unres", "u_al", 0, UINT32_MAX, UINT32_MAX, "Unresolved web highlight", "public",
                    false, 50, "unresolved"));
  cache.highlights.push_back(
      makeHighlight("hl_resolved_late", "anc_late", "u_al", 9, 400, 450, "Chapter 9 resolved", "public", false, 900));
  // Orphan comment whose anchor does not exist in cache.anchors at all.
  cache.comments.push_back(makeComment("cm_orphan", "anc_missing", "", "u_sam", "Sam", "Orphan comment", 75));

  std::vector<NotebookEntry> entries;
  ReadBookYNotebook::buildEntries(cache, "u_al", "Al", entries);

  ASSERT_EQ(entries.size(), 3U);
  EXPECT_EQ(entries[0].anchorId, "anc_late");
  EXPECT_FALSE(entries[0].isUnresolved);

  EXPECT_EQ(entries[1].anchorId, "anc_unres");
  EXPECT_TRUE(entries[1].isUnresolved);

  EXPECT_EQ(entries[2].anchorId, "anc_missing");
  EXPECT_TRUE(entries[2].isUnresolved);

  NotebookJumpTarget target;
  EXPECT_TRUE(ReadBookYNotebook::buildJumpTarget(entries[0], target));
  EXPECT_FALSE(ReadBookYNotebook::buildJumpTarget(entries[1], target));
  EXPECT_FALSE(ReadBookYNotebook::buildJumpTarget(entries[2], target));
}

// 10. Deterministic ordering regardless of input array order
TEST(ReadBookYNotebook, DeterministicOrderAcrossInputPermutations) {
  ReadBookYBookCache cacheA;
  cacheA.highlights = {
      makeHighlight("h3", "a3", "u_al", 3, 200, 240, "Three", "public", false, 300),
      makeHighlight("h1", "a1", "u_al", 1, 50, 90, "One", "public", false, 500),
      makeHighlight("h2b", "a2b", "u_al", 2, 100, 140, "Two B", "public", false, 200),
      makeHighlight("h2a", "a2a", "u_al", 2, 100, 140, "Two A", "public", false, 200),
      makeHighlight("hu2", "au2", "u_al", 0, UINT32_MAX, UINT32_MAX, "Unres 2", "public", false, 100, "unresolved"),
      makeHighlight("hu1", "au1", "u_al", 0, UINT32_MAX, UINT32_MAX, "Unres 1", "public", false, 100, "unresolved"),
  };

  ReadBookYBookCache cacheB = cacheA;
  std::reverse(cacheB.highlights.begin(), cacheB.highlights.end());

  std::vector<NotebookEntry> outA;
  std::vector<NotebookEntry> outB;
  ReadBookYNotebook::buildEntries(cacheA, "u_al", "Al", outA);
  ReadBookYNotebook::buildEntries(cacheB, "u_al", "Al", outB);

  ASSERT_EQ(outA.size(), outB.size());
  ASSERT_EQ(outA.size(), 6U);
  for (size_t i = 0; i < outA.size(); ++i) {
    EXPECT_EQ(outA[i].anchorId, outB[i].anchorId);
    EXPECT_EQ(outA[i].primaryHighlightId, outB[i].primaryHighlightId);
  }
  EXPECT_EQ(outA[0].anchorId, "a1");
  EXPECT_EQ(outA[1].anchorId, "a2a");
  EXPECT_EQ(outA[2].anchorId, "a2b");
  EXPECT_EQ(outA[3].anchorId, "a3");
  EXPECT_EQ(outA[4].anchorId, "au1");
  EXPECT_EQ(outA[5].anchorId, "au2");
}

// 11. Pagination boundaries including empty, single-page, exact-multiple, and clamped last page
TEST(ReadBookYNotebook, PaginationBoundaries) {
  auto p0 = ReadBookYNotebook::computePageInfo(0, 4, 0);
  EXPECT_EQ(p0.currentPage, 0);
  EXPECT_EQ(p0.totalPages, 0);

  auto pSingle = ReadBookYNotebook::computePageInfo(0, 4, 3);
  EXPECT_EQ(pSingle.currentPage, 1);
  EXPECT_EQ(pSingle.totalPages, 1);

  auto pExact1 = ReadBookYNotebook::computePageInfo(0, 4, 8);
  EXPECT_EQ(pExact1.currentPage, 1);
  EXPECT_EQ(pExact1.totalPages, 2);

  auto pExact2 = ReadBookYNotebook::computePageInfo(4, 4, 8);
  EXPECT_EQ(pExact2.currentPage, 2);
  EXPECT_EQ(pExact2.totalPages, 2);

  // 10 items, 4 rows/page -> 3 pages. Clamped last viewport starts at top=6 (6+4 >= 10).
  auto pMid = ReadBookYNotebook::computePageInfo(4, 4, 10);
  EXPECT_EQ(pMid.currentPage, 2);
  EXPECT_EQ(pMid.totalPages, 3);

  auto pClampedLast = ReadBookYNotebook::computePageInfo(6, 4, 10);
  EXPECT_EQ(pClampedLast.currentPage, 3);
  EXPECT_EQ(pClampedLast.totalPages, 3);

  // Guard zero/negative pageRows cleanly.
  auto pZeroRows = ReadBookYNotebook::computePageInfo(2, 0, 5);
  EXPECT_EQ(pZeroRows.currentPage, 3);
  EXPECT_EQ(pZeroRows.totalPages, 5);
}

// 12. Missing / corrupt anchor cache handled gracefully (no crash, duplicate dedup, empty ids ignored)
TEST(ReadBookYNotebook, MissingAndCorruptAnchorCache) {
  // Empty cache (simulating missing or failed JSON load)
  ReadBookYBookCache emptyCache;
  std::vector<NotebookEntry> emptyOut;
  ReadBookYNotebook::buildEntries(emptyCache, "u_al", "Al", emptyOut);
  EXPECT_EQ(emptyOut.size(), 0U);

  // Corrupt records: empty IDs, negative spine, NaN progress, duplicate comments, missing anchor entries
  ReadBookYBookCache corrupt;
  ReadBookYAnchor badAnchor;
  badAnchor.id = "";  // empty ID ignored
  corrupt.anchors.push_back(badAnchor);

  ReadBookYHighlight badHl = makeHighlight("", "anc_bad", "u_al", -2, UINT32_MAX, UINT32_MAX, "No ID");
  corrupt.highlights.push_back(badHl);

  ReadBookYHighlight validHl = makeHighlight("hl_ok", "anc_missing_record", "u_al", 2, 15, 45, "Valid without anchor row");
  corrupt.highlights.push_back(validHl);
  corrupt.highlights.push_back(validHl);  // duplicate highlight ID

  ReadBookYAnchor nanAnchor = makeAnchor("anc_nan", -1, UINT32_MAX, UINT32_MAX, "Corrupt NaN progress", "u_al",
                                         "public", false, 0, std::numeric_limits<float>::quiet_NaN());
  corrupt.anchors.push_back(nanAnchor);
  corrupt.comments.push_back(makeComment("cm_nan", "anc_nan", "", "u_al", "Al", "Attached to NaN anchor", 600));

  ReadBookYComment dupCm = makeComment("cm_dup", "anc_missing_record", "hl_ok", "u_al", "Al", "One comment", 500);
  corrupt.comments.push_back(dupCm);
  corrupt.comments.push_back(dupCm);  // duplicate comment ID must not double-count

  std::vector<NotebookEntry> out;
  ReadBookYNotebook::buildEntries(corrupt, "u_al", "Al", out);
  ASSERT_EQ(out.size(), 2U);
  EXPECT_EQ(out[0].anchorId, "anc_missing_record");
  EXPECT_EQ(out[0].rootCommentCount, 1U);
  EXPECT_FALSE(out[0].isUnresolved);  // highlight itself carried valid spine + offset
  EXPECT_EQ(out[1].anchorId, "anc_nan");
  EXPECT_TRUE(out[1].isUnresolved);   // NaN progress + negative spine treated safely as unresolved
}

// 13. Offline Notebook loading from pure in-memory local cache snapshot (zero network required)
TEST(ReadBookYNotebook, OfflineCacheSnapshotAndEmptyStates) {
  ReadBookYBookCache localCache;
  localCache.journeyId = "j_offline";
  localCache.highlights.push_back(
      makeHighlight("local_hl_1", "local_anc_1", "u_al", 1, 220, 265, "Offline highlight created on airplane"));
  localCache.comments.push_back(
      makeComment("cm_offline_1", "local_anc_1", "local_hl_1", "u_al", "Al", "Queued in outbox while offline", 1000));

  std::vector<NotebookEntry> entries;
  ReadBookYNotebook::buildEntries(localCache, "u_al", "Al", entries);
  ASSERT_EQ(entries.size(), 1U);
  EXPECT_EQ(entries[0].anchorId, "local_anc_1");
  EXPECT_EQ(entries[0].previewComment, "Queued in outbox while offline");

  // Concise empty state strings
  EXPECT_EQ(std::string(ReadBookYNotebook::emptyStateTitle(NotebookFilter::Everyone, false)), "No annotations yet.");
  EXPECT_EQ(std::string(ReadBookYNotebook::emptyStateHint(NotebookFilter::Everyone, false)),
            "Highlight a passage or add a comment while reading.");
  EXPECT_EQ(std::string(ReadBookYNotebook::emptyStateTitle(NotebookFilter::Mine, true)),
            "No annotations from you yet.");
  EXPECT_EQ(std::string(ReadBookYNotebook::emptyStateTitle(NotebookFilter::Highlights, true)), "No highlights yet.");
  EXPECT_EQ(std::string(ReadBookYNotebook::emptyStateTitle(NotebookFilter::Comments, true)), "No comments yet.");
}

// 14. Navigation target generation (exact offset, chapter-level fallback, unresolved refusal, Ask Page AnchorRef)
TEST(ReadBookYNotebook, NavigationTargetGeneration) {
  ReadBookYBookCache cache;
  cache.highlights.push_back(makeHighlight("hl_exact", "anc_exact", "u_al", 4, 1234, 1280, "Exact offset passage"));
  cache.anchors.push_back(makeAnchor("anc_chap", 6, UINT32_MAX, UINT32_MAX, "Chapter-only anchor", "u_al", "public",
                                     false, 80, 42.0f));
  cache.comments.push_back(makeComment("cm_chap", "anc_chap", "", "u_al", "Al", "Chapter note", 100));
  cache.highlights.push_back(makeHighlight("hl_unres", "anc_unres", "u_al", 0, UINT32_MAX, UINT32_MAX, "No position",
                                           "public", false, 200, "unresolved"));

  std::vector<NotebookEntry> entries;
  ReadBookYNotebook::buildEntries(cache, "u_al", "Al", entries);
  ASSERT_EQ(entries.size(), 3U);

  NotebookJumpTarget tExact;
  EXPECT_TRUE(ReadBookYNotebook::buildJumpTarget(entries[0], tExact));
  EXPECT_EQ(tExact.spineIndex, 4);
  EXPECT_TRUE(tExact.hasVisibleTextOffset);
  EXPECT_EQ(tExact.visibleTextOffset, 1234U);

  NotebookJumpTarget tChap;
  EXPECT_TRUE(ReadBookYNotebook::buildJumpTarget(entries[1], tChap));
  EXPECT_EQ(tChap.spineIndex, 6);
  EXPECT_FALSE(tChap.hasVisibleTextOffset);
  EXPECT_EQ(tChap.visibleTextOffset, 0U);

  NotebookJumpTarget tUnres;
  EXPECT_FALSE(ReadBookYNotebook::buildJumpTarget(entries[2], tUnres));

  const ReadBookYAnchorRef pageRefExact = ReadBookYNotebook::buildAnchorRef(entries[0]);
  EXPECT_TRUE(pageRefExact.valid);
  EXPECT_EQ(pageRefExact.spineIndex, 4);
  EXPECT_EQ(pageRefExact.sourceOffset, 1234U);

  const ReadBookYAnchorRef pageRefUnres = ReadBookYNotebook::buildAnchorRef(entries[2]);
  EXPECT_FALSE(pageRefUnres.valid);
}

// 15. Notebook jump navigation reason must NOT advance trusted sequential reading progress
TEST(ReadBookYNotebook, NotebookJumpDoesNotAdvanceTrustedProgress) {
  EXPECT_TRUE(ReadBookYNotebook::isNonSequentialNavReason("jump"));
  EXPECT_TRUE(ReadBookYNotebook::isNonSequentialNavReason("toc"));
  EXPECT_TRUE(ReadBookYNotebook::isNonSequentialNavReason("bookmark"));
  EXPECT_TRUE(ReadBookYNotebook::isNonSequentialNavReason("external"));
  EXPECT_FALSE(ReadBookYNotebook::isNonSequentialNavReason("sequential"));
}

// 16. ASCII sanitization and bounded cap safety for X4 Pro monochrome e-ink fonts
TEST(ReadBookYNotebook, AsciiSanitizationAndBoundedCap) {
  const std::string fancy = "  \xE2\x80\x9C" "Hello\xE2\x80\x94world\xE2\x80\xA6\xE2\x80\x9D\n\tIt\xE2\x80\x99s \xE2\x80\xA2 fine \xE2\x86\x92 ok  ";
  const std::string clean = ReadBookYNotebook::sanitizeAscii(fancy);
  EXPECT_EQ(clean, "\"Hello--world...\" It's - fine -> ok");
  for (const unsigned char ch : clean) {
    EXPECT_TRUE(ch >= 0x20 && ch <= 0x7E);
  }

  // Word-boundary truncation
  const std::string trunc = ReadBookYNotebook::sanitizeAscii("The darkness had always felt closer than she expected.", 28);
  EXPECT_TRUE(trunc.size() <= 28U);
  EXPECT_EQ(trunc.substr(trunc.size() - 3), "...");

  // Bounded entry cap
  ReadBookYBookCache big;
  for (int i = 0; i < 30; ++i) {
    big.highlights.push_back(makeHighlight("h" + std::to_string(i), "a" + std::to_string(i), "u_al", i + 1, 10, 20,
                                           "Passage " + std::to_string(i)));
  }
  std::vector<NotebookEntry> capped;
  ReadBookYNotebook::buildEntries(big, "u_al", "Al", capped, 10);
  ASSERT_EQ(capped.size(), 10U);
  EXPECT_EQ(capped[0].spineIndex, 1);
  EXPECT_EQ(capped[9].spineIndex, 10);
}

}  // namespace

#ifdef READBOOKY_NOTEBOOK_STANDALONE_TEST
int main() {
  int passed = 0;
  for (const auto& tc : testRegistry()) {
    const int before = g_failures;
    tc.fn();
    if (g_failures == before) {
      std::cout << "[PASS] " << tc.name << "\n";
      ++passed;
    } else {
      std::cout << "[FAIL] " << tc.name << "\n";
    }
  }
  std::cout << "Summary: " << passed << "/" << testRegistry().size() << " tests passed, " << g_failures
            << " assertion failure(s).\n";
  return g_failures == 0 ? 0 : 1;
}
#endif
