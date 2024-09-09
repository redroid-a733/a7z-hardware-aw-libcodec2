#include <aidl/vendor/hardware/drmheapallocator/BnDrmHeapAllocator.h>

namespace aidl {
namespace vendor {
namespace hardware {
namespace drmheapallocator {

class DrmHeapAllocator : public BnDrmHeapAllocator {
  public:
  ndk::ScopedAStatus getDrmHeapBuffer(int32_t in_alloc_size, ::aidl::android::hardware::common::NativeHandle* out_drmheap_fd, int32_t* _aidl_return);
  ndk::ScopedAStatus freeDrmHeapBuffer(int32_t* _aidl_return);
};

}  // namespace drmheapallocator
}  // namespace hardware
}  // namespace android
}  // namespace aidl
