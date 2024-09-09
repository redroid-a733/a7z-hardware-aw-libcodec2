#define LOG_TAG "DRM_HEAP_ALLOCATOR"

#include <DrmHeapAllocator.h>
#include <aidlcommonsupport/NativeHandle.h>
#include <mutex>
#include "memoryAdapter.h"
#include <sc_interface.h>
#include <cutils/native_handle.h>
#include <utils/Log.h>
#include <list>

namespace aidl {
namespace vendor {

namespace hardware {
namespace drmheapallocator {

struct ScMemOpsS *memops;
std::list <void *> mInputAddr;
std::mutex mInputAddr_mutex;

ndk::ScopedAStatus DrmHeapAllocator::getDrmHeapBuffer(
    int32_t in_alloc_size,
    ::aidl::android::hardware::common::NativeHandle* out_drmheap_fd,
    int32_t* _aidl_return) {
  int fd = -1;
  (void)in_alloc_size;
  void *addr_phy = NULL;

  memops = SecureMemAdapterGetOpsS();
  if (memops == nullptr) {
    ALOGE("Failed to get memops");
    *_aidl_return = -1;
    return ndk::ScopedAStatus::ok();
  }

  CdcMemOpen(memops);
  addr_phy = CdcMemPalloc(memops,in_alloc_size,NULL,NULL);
  mInputAddr.push_back(addr_phy);

  if(addr_phy == NULL) {
    ALOGE("Failed to alloc buffer");
    *_aidl_return = -1;
    return ndk::ScopedAStatus::ok();
  }
  fd = CdcGetBufferFd(memops,addr_phy);

  native_handle_t* nativeHandle;
  if (fd < 0) {
    nativeHandle = native_handle_create(/*numFd*/ 0, 0);
  } else {
    // Create a native handle to pass the av fd via the callback event.
    nativeHandle = native_handle_create(/*numFd*/ 1, 0);
  }
  if (nativeHandle == NULL) {
    ALOGE("Failed to create native_handle %d", errno);
    return ::ndk::ScopedAStatus::fromServiceSpecificError(-1);
  }
  if (nativeHandle->numFds > 0) {
    nativeHandle->data[0] = dup(fd);
  }

  *out_drmheap_fd = ::android::dupToAidl(nativeHandle);
  native_handle_close(nativeHandle);
  *_aidl_return = 0;
  return ndk::ScopedAStatus::ok();
}



ndk::ScopedAStatus DrmHeapAllocator::freeDrmHeapBuffer(int32_t* _aidl_return) {
  if (memops == nullptr) {
    memops = SecureMemAdapterGetOpsS();
    if(memops == nullptr) {
      *_aidl_return = -1;
      return ndk::ScopedAStatus::ok();
    }
  }

  if(!mInputAddr.empty()) {
    mInputAddr_mutex.lock();
    int size = mInputAddr.size();
    for(int i = 0; i< size; i++) {
      void *viraddr = mInputAddr.front();
      ALOGD("free viraddr =%p",viraddr);
      CdcMemPfree(memops,(void*)viraddr,NULL,NULL);
      mInputAddr.pop_front();
      if(memops != nullptr){
        CdcMemClose(memops);
      }
    }
    mInputAddr_mutex.unlock();
  }

  *_aidl_return = 0;
  return ndk::ScopedAStatus::ok();
}

}  // namespace drmheapallocator
}  // namespace hardware
}  // namespace android
}  // namespace aidl
