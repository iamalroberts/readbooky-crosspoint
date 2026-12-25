#pragma once

#include <Epub/ReaderRenderSpec.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace readbooky {

enum class ProgressDisplayMode : uint8_t {
  Pages = 0,
  Percent = 1,
};

struct BookPagePosition {
  bool hasCurrent = false;
  bool hasTotal = false;
  int currentPage = 0;  // 1-based visual book page when hasCurrent is true
  int totalPages = 0;   // Total visual book pages when hasTotal is true
};

// Normalize persisted CrossPointSettings::readbookyProgressDisplay byte.
// Default for ReadBooky X4 Pro books is Page Numbers (0); invalid values fall back to Pages.
ProgressDisplayMode normalizeProgressDisplaySetting(uint8_t rawValue);

// Compute a deterministic layout signature over ALL fields of ReaderRenderSpec
// (including paragraphIndentSpaces), Section binary format version, and spine count.
// Any change to font, font size, margins/viewport, orientation, line spacing,
// alignment, hyphenation, CSS mode, image rendering, or focus reading produces a new signature.
uint32_t computeBookPageLayoutSignature(const ReaderRenderSpec& spec, uint8_t sectionFileVersion, int spineCount);

// Format status-bar or reader-toolbar progress text for ReadBooky books.
// - In Percent mode: uses canonicalBookPercent verbatim (never currentPage/totalPages).
// - In Pages mode:
//     hasCurrent && hasTotal -> "Page X of Y" (verbose) or "X / Y" (compact status bar)
//     hasCurrent only        -> "Page X" (never shows a fake total)
//     neither ready yet      -> graceful fallback to canonicalBookPercent ("42%")
std::string formatBookProgressText(const BookPagePosition& pos, float canonicalBookPercent, ProgressDisplayMode mode,
                                   bool verbose = false);

// Pure display-only per-spine visual page map for one open ReadBooky EPUB.
// Stores -1 for uncomputed spines and >= 0 for finalized spine page counts.
// Never stores, modifies, or synchronizes canonical reading position.
class BookPageMap {
 public:
  static constexpr uint8_t CACHE_FORMAT_VERSION = 1;

  void reset(uint32_t layoutSignature, int spineCount);
  void clear();

  uint32_t layoutSignature() const { return layoutSignature_; }
  int spineCount() const { return static_cast<int>(spineCounts_.size()); }
  bool valid() const { return layoutSignature_ != 0 && !spineCounts_.empty(); }

  bool setSpinePageCount(int spineIndex, int pageCount);
  int spinePageCount(int spineIndex) const;

  int knownSpineCount() const;
  bool isPrefixKnown(int currentSpine) const;
  bool isComplete() const;

  // Returns the next spine index whose page count is still unknown (-1 if complete).
  // Prioritizes spines 0..currentSpine-1 first so current book page resolves quickly,
  // then currentSpine..spineCount-1.
  int nextMissingSpine(int currentSpine) const;

  // Derive display-only book page position from known spine counts and the current chapter.
  // `currentPageZeroBased` is CrossPoint's 0-indexed Section::currentPage.
  BookPagePosition computePosition(int currentSpine, int currentPageZeroBased, int currentSectionPageCount,
                                   bool currentSectionFinalized) const;

  // Compact little-endian binary serialization for the local derived cache file
  // (`<epubCachePath>/rby_page_counts.bin`).
  std::vector<uint8_t> serialize() const;
  bool deserialize(const uint8_t* data, size_t size, uint32_t expectedLayoutSignature, int expectedSpineCount);

 private:
  uint32_t layoutSignature_ = 0;
  std::vector<int32_t> spineCounts_;
};

}  // namespace readbooky
