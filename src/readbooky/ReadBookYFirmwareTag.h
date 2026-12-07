#pragma once

#include <cstddef>
#include <cstdint>

// ReadBooky firmware flavor identity tag embedded in `.rodata` + strict dual-tag
// streaming scanner used by ReadBooky OTA pre-flash validation.
//
// Unlike CrossPoint's `board_tag::Scanner` (which permits untagged images),
// ReadBooky OTA REQUIRES BOTH:
//   1. "CROSSPOINT-BOARD-V1:x4pro;"
//   2. "READBOOKY-FIRMWARE-V1:x4pro;"
// and rejects any image missing either tag or carrying a different board tag.
// This ensures stock upstream CrossPoint binaries or wrong-board binaries can
// never be installed through ReadBooky OTA.

namespace readbooky {

// Full flavor tag embedded in `.rodata`: "READBOOKY-FIRMWARE-V1:x4pro;"
extern const char FIRMWARE_FLAVOR_TAG[];

// Returns the embedded ReadBooky flavor tag string (also prevents linker GC).
const char* firmwareFlavorTag();

class StrictTagScanner {
 public:
  void feed(const uint8_t* data, size_t len);

  bool boardTagMatched() const { return boardMatched_ && !boardMismatch_; }
  bool flavorTagMatched() const { return flavorMatched_ && !flavorMismatch_; }
  bool hasMismatch() const { return boardMismatch_ || flavorMismatch_; }
  bool isFullyValid() const { return boardTagMatched() && flavorTagMatched(); }

  const char* mismatchDetail() const {
    if (boardMismatch_) return boardFound_;
    if (flavorMismatch_) return flavorFound_;
    return "";
  }

 private:
  struct TagMatcher {
    const char* prefix;
    size_t prefixLen;
    const char* expectedName;
    size_t expectedNameLen;
    size_t prefixMatched = 0;
    bool capturing = false;
    char captured[32] = {0};
    size_t capLen = 0;

    void feedChar(char c, bool& matchedOut, bool& mismatchOut, char* foundOut, size_t foundOutCap);
  };

  TagMatcher boardMatcher_{"CROSSPOINT-BOARD-V1:", sizeof("CROSSPOINT-BOARD-V1:") - 1, "x4pro", 5};
  TagMatcher flavorMatcher_{"READBOOKY-FIRMWARE-V1:", sizeof("READBOOKY-FIRMWARE-V1:") - 1, "x4pro", 5};
  bool boardMatched_ = false;
  bool boardMismatch_ = false;
  bool flavorMatched_ = false;
  bool flavorMismatch_ = false;
  char boardFound_[32] = {0};
  char flavorFound_[32] = {0};
};

}  // namespace readbooky
