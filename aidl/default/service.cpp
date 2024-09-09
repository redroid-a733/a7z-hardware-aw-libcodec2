#define LOG_TAG "DRM_HEAP_BUFFER_SERVICE"

#include <android-base/logging.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <binder/ProcessState.h>
#include <binder/IServiceManager.h>
#include "DrmHeapAllocator.h"

using aidl::vendor::hardware::drmheapallocator::DrmHeapAllocator;
using std::string_literals::operator""s;

int main() {
    // Enable vndbinder to allow vendor-to-venfor binder call
    android::ProcessState::initWithDriver("/dev/vndbinder"); //使用vnbinder的配置

    ABinderProcess_setThreadPoolMaxThreadCount(0); // vnbinder的线程池独立，需要单独配置
    ABinderProcess_startThreadPool();

    std::shared_ptr<DrmHeapAllocator> drmheapallocator = ndk::SharedRefBase::make<DrmHeapAllocator>();
    const std::string desc = DrmHeapAllocator::descriptor + "/default"s;

    if (drmheapallocator != nullptr) {
        if(AServiceManager_addService(drmheapallocator->asBinder().get(), desc.c_str()) != STATUS_OK) {
            ALOGE("Failed to register DrmHeapAllocator service");
            return -1;
        }
    } else {
        ALOGE("Failed to get DrmHeapAllocator instance");
        return -1;
    }

    ALOGD("DrmHeapAllocator service starts to join service pool");
    ABinderProcess_joinThreadPool();

    return EXIT_FAILURE;  // should not reached
}
