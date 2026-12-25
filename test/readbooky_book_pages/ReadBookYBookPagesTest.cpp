#ifdef READBOOKY_BOOK_PAGES_STANDALONE_TEST
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace standalone_test {
struct TestCase {
  const char* suite;
  const char* name;
  std::function<void()> fn;
};
inline std::vector<TestCase>& registry() {
  static std::vector<TestCase> cases;
  return cases;
}
struct Registrar {
  Registrar(const char* s, const char* n, std::function<void()> fn) {
    registry().push_back({s, n, std::move(fn)});
  }
};
inline int gFailures = 0;
inline void fail(const char* file, int line, const std::string& msg) {
  ++gFailures;
  std::cerr << "FAIL " << file << ":" << line << ": " << msg << "\n";
}
}  // namespace standalone_test

#define TEST(suite, name)                                                                       \
  static void suite##_##name##_impl();                                                          \
  static standalone_test::Registrar suite##_##name##_reg(#suite, #name, suite##_##name##_impl); \
  static void suite##_##name##_impl()

#define EXPECT_TRUE(cond)                                                                      \
  do {                                                                                         \
    if (!(cond)) standalone_test::fail(__FILE__, __LINE__, "EXPECT_TRUE failed: " #cond);      \
  } while (0)
#define EXPECT_FALSE(cond)                                                                     \
  do {                                                                                         \
    if (cond) standalone_test::fail(__FILE__, __LINE__, "EXPECT_FALSE failed: " #cond);        \
  } while (0)
#define ASSERT_TRUE(cond)                                                                      \
  do {                                                                                         \
    if (!(cond)) {                                                                             \
      standalone_test::fail(__FILE__, __LINE__, "ASSERT_TRUE failed: " #cond);                 \
      return;                                                                                  \
    }                                                                                          \
  } while (0)
#define ASSERT_FALSE(cond)                                                                     \
  do {                                                                                         \
    if (cond) {                                                                                \
      standalone_test::fail(__FILE__, __LINE__, "ASSERT_FALSE failed: " #cond);                \
      return;                                                                                  \
    }                                                                                          \
  } while (0)
#define EXPECT_EQ(a, b)                                                                        \
  do {                                                                                         \
    const auto _a = (a);                                                                       \
    const auto _b = (b);                                                                       \
    if (!(_a == _b)) {                                                                         \
      standalone_test::fail(__FILE__, __LINE__, "EXPECT_EQ failed: " #a " != " #b);            \
    }                                                                                          \
  } while (0)
#define EXPECT_NE(a, b)                                                                        \
  do {                                                                                         \
    const auto _a = (a);                                                                       \
    const auto _b = (b);                                                                       \
    if (_a == _b) {                                                                            \
      standalone_test::fail(__FILE__, __LINE__, "EXPECT_NE failed: " #a " == " #b);            \
    }                                                                                          \
  } while (0)
#else
#include <gtest/gtest.h>
#endif

#include "ReadBookYBookPages.h"

namespace readbooky {
namespace {

ReaderRenderSpec makeDefaultSpec() {
  ReaderRenderSpec spec;
  spec.fontId = 1001;
  spec.lineCompression = 1.2f;
  spec.extraParagraphSpacing = true;
  spec.paragraphIndentSpaces = 2;
  spec.characterSpacing = 0;
  spec.wordSpacingPercent = 100;
  spec.paragraphAlignment = 0;
  spec.viewportWidth = 460;
  spec.viewportHeight = 740;
  spec.hyphenationEnabled = false;
  spec.embeddedStyle = true;
  spec.imageRendering = 0;
  spec.focusReadingEnabled = false;
  return spec;
}

TEST(ReadBookYBookPagesTest, DefaultSettingIsPagesAndPercentIsExplicit) {
  EXPECT_EQ(normalizeProgressDisplaySetting(0), ProgressDisplayMode::Pages);
  EXPECT_EQ(normalizeProgressDisplaySetting(1), ProgressDisplayMode::Percent);
  // Invalid/unknown stored values safely fall back to Pages (ReadBooky X4 Pro default)
  EXPECT_EQ(normalizeProgressDisplaySetting(2), ProgressDisplayMode::Pages);
  EXPECT_EQ(normalizeProgressDisplaySetting(255), ProgressDisplayMode::Pages);
}

TEST(ReadBookYBookPagesTest, MultiSpineCurrentAndTotalPageCalculation) {
  const auto spec = makeDefaultSpec();
  const uint32_t sig = computeBookPageLayoutSignature(spec, 75, 4);

  BookPageMap map;
  map.reset(sig, 4);
  // 4 chapters: frontmatter (2), ch1 (10), ch2 (15), ch3 (8) => 35 total pages
  map.setSpinePageCount(0, 2);
  map.setSpinePageCount(1, 10);
  map.setSpinePageCount(2, 15);
  map.setSpinePageCount(3, 8);
  ASSERT_TRUE(map.isComplete());

  // First page of book: spine 0, page 0 => 1 / 35
  const auto first = map.computePosition(0, 0, 2, true);
  EXPECT_TRUE(first.hasCurrent);
  EXPECT_TRUE(first.hasTotal);
  EXPECT_EQ(first.currentPage, 1);
  EXPECT_EQ(first.totalPages, 35);
  EXPECT_EQ(formatBookProgressText(first, 3.0f, ProgressDisplayMode::Pages, false), "1 / 35");
  EXPECT_EQ(formatBookProgressText(first, 3.0f, ProgressDisplayMode::Pages, true), "Page 1 of 35");

  // Chapter boundary: last page of spine 0 (page 1 -> 2/35) -> first page of spine 1 (page 0 -> 3/35)
  const auto endCh0 = map.computePosition(0, 1, 2, true);
  EXPECT_EQ(endCh0.currentPage, 2);
  EXPECT_EQ(endCh0.totalPages, 35);

  const auto startCh1 = map.computePosition(1, 0, 10, true);
  EXPECT_EQ(startCh1.currentPage, 3);
  EXPECT_EQ(startCh1.totalPages, 35);

  // Middle of chapter 2: spine 2, page 7 => (2 + 10) + 7 + 1 = 20 / 35
  const auto mid = map.computePosition(2, 7, 15, true);
  EXPECT_EQ(mid.currentPage, 20);
  EXPECT_EQ(mid.totalPages, 35);

  // Last page of book: spine 3, page 7 => (2 + 10 + 15) + 7 + 1 = 35 / 35
  const auto last = map.computePosition(3, 7, 8, true);
  EXPECT_EQ(last.currentPage, 35);
  EXPECT_EQ(last.totalPages, 35);
}

TEST(ReadBookYBookPagesTest, PercentModeUsesCanonicalPercentageNotVisualPageRatio) {
  const auto spec = makeDefaultSpec();
  const uint32_t sig = computeBookPageLayoutSignature(spec, 75, 2);
  BookPageMap map;
  map.reset(sig, 2);
  map.setSpinePageCount(0, 10);
  map.setSpinePageCount(1, 90);  // visual ratio at page 10/100 would be 10%

  const auto pos = map.computePosition(0, 9, 10, true);
  EXPECT_EQ(pos.currentPage, 10);
  EXPECT_EQ(pos.totalPages, 100);
  // Canonical book progress is 42.4% (independent of visual pagination)
  EXPECT_EQ(formatBookProgressText(pos, 42.4f, ProgressDisplayMode::Percent, false), "42%");
  EXPECT_EQ(formatBookProgressText(pos, 42.4f, ProgressDisplayMode::Percent, true), "42%");
}

TEST(ReadBookYBookPagesTest, MissingMetadataShowsCurrentWithoutFakeTotalOrFallsBackToPercent) {
  const auto spec = makeDefaultSpec();
  const uint32_t sig = computeBookPageLayoutSignature(spec, 75, 4);
  BookPageMap map;
  map.reset(sig, 4);

  // Reading spine 2 while spines 0..1 are unknown -> no current, no total -> falls back to canonical percent
  map.setSpinePageCount(2, 12);
  EXPECT_FALSE(map.isPrefixKnown(2));
  const auto unknownPrefix = map.computePosition(2, 3, 12, true);
  EXPECT_FALSE(unknownPrefix.hasCurrent);
  EXPECT_FALSE(unknownPrefix.hasTotal);
  EXPECT_EQ(formatBookProgressText(unknownPrefix, 55.0f, ProgressDisplayMode::Pages, false), "55%");

  // nextMissingSpine prioritizes earlier spines 0..1 before spine 3
  EXPECT_EQ(map.nextMissingSpine(2), 0);
  map.setSpinePageCount(0, 5);
  EXPECT_EQ(map.nextMissingSpine(2), 1);
  map.setSpinePageCount(1, 10);

  // Now prefix 0..1 is known while spine 3 is still missing -> current page = 5+10+3+1 = 19, NO fake total!
  EXPECT_TRUE(map.isPrefixKnown(2));
  EXPECT_FALSE(map.isComplete());
  const auto partial = map.computePosition(2, 3, 12, true);
  EXPECT_TRUE(partial.hasCurrent);
  EXPECT_FALSE(partial.hasTotal);
  EXPECT_EQ(partial.currentPage, 19);
  EXPECT_EQ(partial.totalPages, 0);
  EXPECT_EQ(formatBookProgressText(partial, 55.0f, ProgressDisplayMode::Pages, false), "Page 19");

  // Finish spine 3 -> now complete with total = 5 + 10 + 12 + 8 = 35
  EXPECT_EQ(map.nextMissingSpine(2), 3);
  map.setSpinePageCount(3, 8);
  EXPECT_EQ(map.nextMissingSpine(2), -1);
  const auto ready = map.computePosition(2, 3, 12, true);
  EXPECT_TRUE(ready.hasCurrent);
  EXPECT_TRUE(ready.hasTotal);
  EXPECT_EQ(ready.currentPage, 19);
  EXPECT_EQ(ready.totalPages, 35);
  EXPECT_EQ(formatBookProgressText(ready, 55.0f, ProgressDisplayMode::Pages, false), "19 / 35");
}

TEST(ReadBookYBookPagesTest, EmptySpineAndSingleChapterEdgeCases) {
  const auto spec = makeDefaultSpec();

  // Single-chapter 1-page book
  BookPageMap tiny;
  tiny.reset(computeBookPageLayoutSignature(spec, 75, 1), 1);
  tiny.setSpinePageCount(0, 1);
  const auto p1 = tiny.computePosition(0, 0, 1, true);
  EXPECT_TRUE(p1.hasCurrent);
  EXPECT_TRUE(p1.hasTotal);
  EXPECT_EQ(p1.currentPage, 1);
  EXPECT_EQ(p1.totalPages, 1);

  // Empty spine (0 pages) followed by normal chapter (14 pages)
  BookPageMap withEmpty;
  withEmpty.reset(computeBookPageLayoutSignature(spec, 75, 2), 2);
  withEmpty.setSpinePageCount(0, 0);
  withEmpty.setSpinePageCount(1, 14);
  const auto p2 = withEmpty.computePosition(1, 4, 14, true);
  EXPECT_EQ(p2.currentPage, 5);
  EXPECT_EQ(p2.totalPages, 14);
}

TEST(ReadBookYBookPagesTest, LayoutChangesInvalidateSignatureAndRemapSameSourcePosition) {
  const auto baseSpec = makeDefaultSpec();
  const uint32_t sigBase = computeBookPageLayoutSignature(baseSpec, 75, 10);

  // Every pagination-affecting setting must change the signature
  auto fontLarger = baseSpec;
  fontLarger.fontId = 1002;
  EXPECT_NE(sigBase, computeBookPageLayoutSignature(fontLarger, 75, 10));

  auto widerLine = baseSpec;
  widerLine.lineCompression = 1.45f;
  EXPECT_NE(sigBase, computeBookPageLayoutSignature(widerLine, 75, 10));

  auto largerMargin = baseSpec;
  largerMargin.viewportWidth = 420;
  largerMargin.viewportHeight = 700;
  EXPECT_NE(sigBase, computeBookPageLayoutSignature(largerMargin, 75, 10));

  auto indentChanged = baseSpec;
  indentChanged.paragraphIndentSpaces = 4;
  EXPECT_NE(sigBase, computeBookPageLayoutSignature(indentChanged, 75, 10));

  auto landscape = baseSpec;
  landscape.viewportWidth = 740;
  landscape.viewportHeight = 460;
  EXPECT_NE(sigBase, computeBookPageLayoutSignature(landscape, 75, 10));

  EXPECT_NE(sigBase, computeBookPageLayoutSignature(baseSpec, 76, 10));

  // Serialize cache for baseSpec (e.g. 527 total pages, user at same source offset -> page 183)
  BookPageMap smallFontMap;
  smallFontMap.reset(sigBase, 3);
  smallFontMap.setSpinePageCount(0, 150);
  smallFontMap.setSpinePageCount(1, 200);
  smallFontMap.setSpinePageCount(2, 177);
  const auto beforePos = smallFontMap.computePosition(1, 32, 200, true);
  EXPECT_EQ(beforePos.currentPage, 183);
  EXPECT_EQ(beforePos.totalPages, 527);
  const auto serialized = smallFontMap.serialize();
  ASSERT_FALSE(serialized.empty());

  // Loading with the same layout signature succeeds
  BookPageMap reloaded;
  EXPECT_TRUE(reloaded.deserialize(serialized.data(), serialized.size(), sigBase, 3));
  EXPECT_EQ(reloaded.spinePageCount(0), 150);
  EXPECT_EQ(reloaded.spinePageCount(1), 200);
  EXPECT_EQ(reloaded.spinePageCount(2), 177);

  // Loading after font size increase MUST fail validation (cache invalidated!)
  const uint32_t sigLarge = computeBookPageLayoutSignature(fontLarger, 75, 3);
  BookPageMap afterFontChange;
  EXPECT_FALSE(afterFontChange.deserialize(serialized.data(), serialized.size(), sigLarge, 3));

  // After re-layout at the larger font, the same textual source position maps to a new visual page/total
  afterFontChange.reset(sigLarge, 3);
  afterFontChange.setSpinePageCount(0, 200);
  afterFontChange.setSpinePageCount(1, 265);
  afterFontChange.setSpinePageCount(2, 236);
  const auto afterPos = afterFontChange.computePosition(1, 40, 265, true);
  EXPECT_EQ(afterPos.currentPage, 241);
  EXPECT_EQ(afterPos.totalPages, 701);
}

TEST(ReadBookYBookPagesTest, CorruptCacheRejectedSafely) {
  const auto spec = makeDefaultSpec();
  const uint32_t sig = computeBookPageLayoutSignature(spec, 75, 2);
  BookPageMap map;
  map.reset(sig, 2);
  map.setSpinePageCount(0, 5);
  map.setSpinePageCount(1, 10);
  auto bytes = map.serialize();

  BookPageMap dst;
  // Truncated
  EXPECT_FALSE(dst.deserialize(bytes.data(), bytes.size() - 2, sig, 2));
  // Bad magic
  auto badMagic = bytes;
  badMagic[0] = 'X';
  EXPECT_FALSE(dst.deserialize(badMagic.data(), badMagic.size(), sig, 2));
  // Wrong spine count
  EXPECT_FALSE(dst.deserialize(bytes.data(), bytes.size(), sig, 3));
}

}  // namespace
}  // namespace readbooky

#ifdef READBOOKY_BOOK_PAGES_STANDALONE_TEST
int main() {
  for (const auto& tc : standalone_test::registry()) {
    const int before = standalone_test::gFailures;
    tc.fn();
    std::cout << (standalone_test::gFailures == before ? "[  OK  ] " : "[ FAIL ] ") << tc.suite << "." << tc.name
              << "\n";
  }
  if (standalone_test::gFailures > 0) {
    std::cerr << standalone_test::gFailures << " assertion failure(s)\n";
    return 1;
  }
  std::cout << "All " << standalone_test::registry().size() << " ReadBookYBookPages tests passed.\n";
  return 0;
}
#endif
