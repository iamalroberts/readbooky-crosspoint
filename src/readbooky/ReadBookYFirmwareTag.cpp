#include "ReadBookYFirmwareTag.h"

#ifdef ENABLE_READBOOKY

#include <cstring>

#include "network/FirmwareBoardTag.h"

namespace readbooky {

// Marked used and actively returned by firmwareFlavorTag() so the linker keeps
// the exact marker intact inside every ReadBooky X4 Pro firmware binary.
__attribute__((used)) const char FIRMWARE_FLAVOR_TAG[] = "READBOOKY-FIRMWARE-V1:x4pro;";

const char* firmwareFlavorTag() { return FIRMWARE_FLAVOR_TAG; }

void StrictTagScanner::TagMatcher::feedChar(const char c, bool& matchedOut, bool& mismatchOut, char* foundOut,
                                            const size_t foundOutCap) {
  if (mismatchOut) return;

  if (capturing) {
    if (c == ';') {
      capturing = false;
      captured[capLen] = '\0';
      if (capLen == expectedNameLen && memcmp(captured, expectedName, expectedNameLen) == 0) {
        matchedOut = true;
      } else {
        mismatchOut = true;
        if (foundOut && foundOutCap > 0) {
          strncpy(foundOut, captured, foundOutCap - 1);
          foundOut[foundOutCap - 1] = '\0';
        }
      }
      return;
    }
    if (capLen < sizeof(captured) - 1 && c > 0x20 && c < 0x7F) {
      captured[capLen++] = c;
    } else {
      capturing = false;
    }
    return;
  }

  if (c == prefix[prefixMatched]) {
    if (++prefixMatched == prefixLen) {
      prefixMatched = 0;
      capturing = true;
      capLen = 0;
    }
  } else {
    prefixMatched = (c == prefix[0]) ? 1 : 0;
  }
}

void StrictTagScanner::feed(const uint8_t* data, const size_t len) {
  // Reference board_tag::TAG so both tags remain linked in every ReadBooky image.
  (void)board_tag::TAG[0];
  for (size_t i = 0; i < len; ++i) {
    const char c = static_cast<char>(data[i]);
    boardMatcher_.feedChar(c, boardMatched_, boardMismatch_, boardFound_, sizeof(boardFound_));
    flavorMatcher_.feedChar(c, flavorMatched_, flavorMismatch_, flavorFound_, sizeof(flavorFound_));
    if (boardMismatch_ || flavorMismatch_) return;
  }
}

}  // namespace readbooky

#endif  // ENABLE_READBOOKY
