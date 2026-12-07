#pragma once

#include <ArduinoJson.h>
#include <esp_heap_caps.h>

#include <cstdlib>

namespace readbooky {

// Routes ArduinoJson DOM allocations to PSRAM on ESP32-S3 (falling back to default heap if absent)
// so transient JSON parsing/serialization does not fragment internal DRAM needed by mbedTLS.
class PsramJsonAllocator final : public ArduinoJson::Allocator {
 public:
  void* allocate(const size_t size) override {
    void* p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : malloc(size);
  }

  void deallocate(void* ptr) override { heap_caps_free(ptr); }

  void* reallocate(void* ptr, const size_t newSize) override {
    void* p = heap_caps_realloc(ptr, newSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : realloc(ptr, newSize);
  }

  static PsramJsonAllocator& instance() {
    static PsramJsonAllocator alloc;
    return alloc;
  }
};

}  // namespace readbooky
