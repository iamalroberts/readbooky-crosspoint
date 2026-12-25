#include "ReadBookYBookPages.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace readbooky {

namespace {
constexpr uint8_t kMagic[4] = {'R', 'B', 'Y', 'P'};
constexpr size_t kHeaderBytes = 16;  // 4 magic + 1 version + 3 reserved + 4 layoutSig + 4 spineCount
constexpr int kMaxSaneSpineCount = 4096;

void writeU32Le(std::vector<uint8_t>& out, const uint32_t v) {
  out.push_back(static_cast<uint8_t>(v & 0xFFU));
  out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFU));
  out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFU));
  out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFU));
}

uint32_t readU32Le(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}
}  // namespace

ProgressDisplayMode normalizeProgressDisplaySetting(const uint8_t rawValue) {
  return rawValue == static_cast<uint8_t>(ProgressDisplayMode::Percent) ? ProgressDisplayMode::Percent
                                                                        : ProgressDisplayMode::Pages;
}

uint32_t computeBookPageLayoutSignature(const ReaderRenderSpec& spec, const uint8_t sectionFileVersion,
                                        const int spineCount) {
  uint32_t hash = 2166136261U;
  const auto mix = [&hash](const uint32_t value) {
    hash ^= value;
    hash *= 16777619U;
  };

  constexpr uint32_t kSigSchemaVersion = 1;
  mix(kSigSchemaVersion);
  mix(sectionFileVersion);
  mix(static_cast<uint32_t>(spineCount < 0 ? 0 : spineCount));
  mix(static_cast<uint32_t>(spec.fontId));
  mix(static_cast<uint32_t>(std::lround(spec.lineCompression * 1000.0f)));
  mix(spec.extraParagraphSpacing ? 1U : 0U);
  mix(spec.paragraphIndentSpaces);
  mix(static_cast<uint8_t>(spec.characterSpacing));
  mix(spec.wordSpacingPercent);
  mix(spec.paragraphAlignment);
  mix(spec.viewportWidth);
  mix(spec.viewportHeight);
  mix(spec.hyphenationEnabled ? 1U : 0U);
  mix(spec.embeddedStyle ? 1U : 0U);
  mix(spec.imageRendering);
  mix(spec.focusReadingEnabled ? 1U : 0U);
  return hash == 0 ? 1U : hash;
}

std::string formatBookProgressText(const BookPagePosition& pos, const float canonicalBookPercent,
                                   const ProgressDisplayMode mode, const bool verbose) {
  char buf[32];
  if (mode == ProgressDisplayMode::Pages) {
    if (pos.hasCurrent && pos.hasTotal && pos.currentPage > 0 && pos.totalPages > 0) {
      if (verbose) {
        snprintf(buf, sizeof(buf), "Page %d of %d", pos.currentPage, pos.totalPages);
      } else {
        snprintf(buf, sizeof(buf), "%d / %d", pos.currentPage, pos.totalPages);
      }
      return buf;
    }
    if (pos.hasCurrent && pos.currentPage > 0) {
      snprintf(buf, sizeof(buf), "Page %d", pos.currentPage);
      return buf;
    }
  }

  const float clamped = std::clamp(std::isfinite(canonicalBookPercent) ? canonicalBookPercent : 0.0f, 0.0f, 100.0f);
  snprintf(buf, sizeof(buf), "%.0f%%", clamped);
  return buf;
}

void BookPageMap::reset(const uint32_t layoutSignature, const int spineCount) {
  layoutSignature_ = layoutSignature;
  const int safeCount = std::clamp(spineCount, 0, kMaxSaneSpineCount);
  spineCounts_.assign(static_cast<size_t>(safeCount), -1);
}

void BookPageMap::clear() {
  layoutSignature_ = 0;
  spineCounts_.clear();
}

bool BookPageMap::setSpinePageCount(const int spineIndex, const int pageCount) {
  if (spineIndex < 0 || spineIndex >= static_cast<int>(spineCounts_.size()) || pageCount < 0) {
    return false;
  }
  const int32_t clamped = std::min<int32_t>(pageCount, 65535);
  if (spineCounts_[static_cast<size_t>(spineIndex)] == clamped) {
    return false;
  }
  spineCounts_[static_cast<size_t>(spineIndex)] = clamped;
  return true;
}

int BookPageMap::spinePageCount(const int spineIndex) const {
  if (spineIndex < 0 || spineIndex >= static_cast<int>(spineCounts_.size())) {
    return -1;
  }
  return spineCounts_[static_cast<size_t>(spineIndex)];
}

int BookPageMap::knownSpineCount() const {
  int count = 0;
  for (const int32_t v : spineCounts_) {
    if (v >= 0) ++count;
  }
  return count;
}

bool BookPageMap::isPrefixKnown(const int currentSpine) const {
  if (spineCounts_.empty() || currentSpine < 0) return false;
  const int limit = std::min<int>(currentSpine, static_cast<int>(spineCounts_.size()));
  for (int i = 0; i < limit; ++i) {
    if (spineCounts_[static_cast<size_t>(i)] < 0) return false;
  }
  return true;
}

bool BookPageMap::isComplete() const {
  if (spineCounts_.empty()) return false;
  for (const int32_t v : spineCounts_) {
    if (v < 0) return false;
  }
  return true;
}

int BookPageMap::nextMissingSpine(const int currentSpine) const {
  const int total = static_cast<int>(spineCounts_.size());
  if (total <= 0) return -1;
  const int clampedCurrent = std::clamp(currentSpine, 0, total - 1);

  // Prioritize earlier spines 0..currentSpine-1 first so current book page becomes known quickly.
  for (int i = 0; i < clampedCurrent; ++i) {
    if (spineCounts_[static_cast<size_t>(i)] < 0) return i;
  }
  for (int i = clampedCurrent; i < total; ++i) {
    if (spineCounts_[static_cast<size_t>(i)] < 0) return i;
  }
  return -1;
}

BookPagePosition BookPageMap::computePosition(const int currentSpine, const int currentPageZeroBased,
                                              const int currentSectionPageCount,
                                              const bool currentSectionFinalized) const {
  BookPagePosition out;
  const int totalSpines = static_cast<int>(spineCounts_.size());
  if (totalSpines <= 0 || currentSpine < 0 || currentSpine >= totalSpines) {
    return out;
  }

  if (!isPrefixKnown(currentSpine)) {
    return out;
  }

  int prefixPages = 0;
  for (int i = 0; i < currentSpine; ++i) {
    prefixPages += spineCounts_[static_cast<size_t>(i)];
  }

  const int storedCurrentTotal = spineCounts_[static_cast<size_t>(currentSpine)];
  const int effectiveCurrentTotal =
      (currentSectionFinalized && currentSectionPageCount >= 0) ? currentSectionPageCount : storedCurrentTotal;

  int safePageInSpine = std::max(0, currentPageZeroBased);
  if (effectiveCurrentTotal > 0) {
    safePageInSpine = std::min(safePageInSpine, effectiveCurrentTotal - 1);
  } else if (currentSectionPageCount > 0) {
    safePageInSpine = std::min(safePageInSpine, currentSectionPageCount - 1);
  }

  const int currentBookPage = std::max(1, prefixPages + safePageInSpine + 1);
  out.hasCurrent = true;
  out.currentPage = currentBookPage;

  if (effectiveCurrentTotal < 0) {
    return out;
  }

  int totalBookPages = prefixPages + effectiveCurrentTotal;
  for (int i = currentSpine + 1; i < totalSpines; ++i) {
    if (spineCounts_[static_cast<size_t>(i)] < 0) {
      return out;  // Return current page without fabricating a total
    }
    totalBookPages += spineCounts_[static_cast<size_t>(i)];
  }

  if (totalBookPages <= 0) {
    // Edge case: degenerate book with 0 rendered pages across every spine
    out.hasCurrent = false;
    out.currentPage = 0;
    return out;
  }

  out.hasTotal = true;
  out.totalPages = totalBookPages;
  out.currentPage = std::clamp(out.currentPage, 1, out.totalPages);
  return out;
}

std::vector<uint8_t> BookPageMap::serialize() const {
  std::vector<uint8_t> out;
  if (!valid()) return out;

  out.reserve(kHeaderBytes + spineCounts_.size() * sizeof(int32_t));
  out.insert(out.end(), kMagic, kMagic + sizeof(kMagic));
  out.push_back(CACHE_FORMAT_VERSION);
  out.push_back(0);
  out.push_back(0);
  out.push_back(0);
  writeU32Le(out, layoutSignature_);
  writeU32Le(out, static_cast<uint32_t>(spineCounts_.size()));
  for (const int32_t count : spineCounts_) {
    writeU32Le(out, static_cast<uint32_t>(count));
  }
  return out;
}

bool BookPageMap::deserialize(const uint8_t* data, const size_t size, const uint32_t expectedLayoutSignature,
                              const int expectedSpineCount) {
  if (!data || size < kHeaderBytes || expectedLayoutSignature == 0 || expectedSpineCount <= 0 ||
      expectedSpineCount > kMaxSaneSpineCount) {
    return false;
  }
  if (std::memcmp(data, kMagic, sizeof(kMagic)) != 0) {
    return false;
  }
  if (data[4] != CACHE_FORMAT_VERSION) {
    return false;
  }

  const uint32_t fileSig = readU32Le(data + 8);
  const uint32_t fileSpineCount = readU32Le(data + 12);
  if (fileSig != expectedLayoutSignature || fileSpineCount != static_cast<uint32_t>(expectedSpineCount)) {
    return false;
  }

  const size_t expectedBytes = kHeaderBytes + static_cast<size_t>(fileSpineCount) * sizeof(int32_t);
  if (size != expectedBytes) {
    return false;
  }

  std::vector<int32_t> parsed(fileSpineCount, -1);
  for (uint32_t i = 0; i < fileSpineCount; ++i) {
    const int32_t v = static_cast<int32_t>(readU32Le(data + kHeaderBytes + static_cast<size_t>(i) * sizeof(int32_t)));
    if (v < -1 || v > 65535) {
      return false;
    }
    parsed[i] = v;
  }

  layoutSignature_ = fileSig;
  spineCounts_ = std::move(parsed);
  return true;
}

}  // namespace readbooky
