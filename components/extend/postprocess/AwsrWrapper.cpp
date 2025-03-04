//#define LOG_NDEBUG 0
#define LOG_TAG "C2WithAISR"
#include <sys/stat.h>
#include <unistd.h>
#include <log/log.h>
#include "AwsrWrapper.h"

namespace sunxi {

#define ALIGN(x, a) (((x) + (a)-1L) & ~((a)-1L))

AwsrWrapper::AwsrWrapper(const AwsrModeInfo &info, int cacheSize) {
    mInfo = &info;
    memset(mParams, 0, sizeof(mParams));
    int num = calc_roi_num(info.srcWidth, info.srcHeight, info.crop_width, info.crop_height, info.pw, info.ph);
    mContext = awsr_init(info.model, num);
    ALOGD("Create aisr x%d %dx%d %dx%d %dx%d %d\n", info.scale, info.srcWidth, info.srcHeight, info.crop_width, info.crop_height, info.pw, info.ph, num);
    mCacheSize = cacheSize;
}

AwsrWrapper::~AwsrWrapper() {
    ALOGV("AwsrWrapper::~AwsrWrapper\n");
    if (mContext) {
        std::unique_lock<std::mutex> lock(mMutex);
        clearCache();
        ALOGD("awsr_destroy\n");
        awsr_destroy(mContext);
        mContext = nullptr;
        lock.unlock();
    }
}

void AwsrWrapper::update(int l, int t, int r, int b, int sW, int sH, int dW, int dH) {
    if (mContext) {
        std::unique_lock<std::mutex> lock(mMutex);
        l &= ~3L;
        t &= ~3L;
        r = ALIGN(r, 4);
        b = ALIGN(b, 4);
        dW = ALIGN(dW, 32);
        dH = ALIGN(dH, 2);
        int params[] = {l, t, r, b, sW, sH, dW, dH};
        if (memcmp(mParams, params, sizeof(params)) != 0) {
            memcpy(mParams, params, sizeof(params));
            Roi_params_t roi_buffer = NULL;
            int num = calc_roi_params(&roi_buffer, l, t, r, b, mInfo->scale, mInfo->crop_width, mInfo->crop_height, mInfo->pw, mInfo->ph);
            awsr_update_params(mContext, num, roi_buffer, sW, sH, dW, dH);
            free(roi_buffer);
            ALOGD("AwsrWrapper::update aisr [%d %d %d %d] (%dx%d)->(%dx%d) %d\n", l, t, r, b, sW, sH, dW, dH, num);
        }
        lock.unlock();
    }
}

void AwsrWrapper::clearCache() {
    while (mCacheList.size() > 0) {
        ALOGV("Awsr buffer cache: remove {%d %d %p}\n", mCacheList.back().key, mCacheList.back().fd, mCacheList.back().buffer);
        awsr_destroy_buffer(mCacheList.back().buffer);
        mCacheMap.erase(mCacheList.back().key);
        mCacheList.pop_back();
    }
    mCacheMap.clear();
}

static inline int getFdIno(int fd) {
    int key = -1;
    struct stat file_stat;
    if (fstat(fd, &file_stat) == 0) {
        key = (int)file_stat.st_ino;
    }
    return key;
}

void *AwsrWrapper::getBuffer(int fd, unsigned int size, int is_input) {
    if (!mContext) {
        return nullptr;
    }
    int key = getFdIno(fd);
    auto it = mCacheMap.find(key);
    if (it == mCacheMap.end()) {
        void *buffer;
        awsr_create_buffer_from_fd(mContext, fd, size, is_input, &buffer);
        struct CacheItem item = {key, fd, buffer};
        mCacheList.push_front(item);
        ALOGV("Awsr buffer cache: add {%d %d %p}\n", key, fd, buffer);
        mCacheMap[key] = mCacheList.begin();
        if (mCacheList.size() > mCacheSize) {
            ALOGV("Awsr buffer cache: remove {%d %d %p}\n", mCacheList.back().key, mCacheList.back().fd, mCacheList.back().buffer);
            awsr_destroy_buffer(mCacheList.back().buffer);
            mCacheMap.erase(mCacheList.back().key);
            mCacheList.pop_back();
        }
        return buffer;
    } else {
        ALOGV("Awsr buffer cache: get {%d %d %p}\n", it->second->key, it->second->fd, it->second->buffer);
        // move list it to begin
        mCacheList.splice(mCacheList.begin(), mCacheList, it->second);
        return it->second->buffer;
    }
}

void AwsrWrapper::run(int fd_in, unsigned int in_size, int fd_out, unsigned int out_size) {
    if (mContext) {
        std::unique_lock<std::mutex> lock(mMutex);
        ALOGV("AwsrWrapper::run: fd: %d(0x%x) -> %d(0x%x)\n", fd_in, in_size, fd_out, out_size);
        void *input = getBuffer(fd_in, in_size, 1);
        void *output = getBuffer(fd_out, out_size, 0);
        awsr_set_buffer(mContext, input, output);
        awsr_run(mContext);
    }
}

bool AwsrWrapper::isSupport(int width, int height) {
    ALOGV("AwsrWrapper::isSupport(%d, %d) info(%d, %d)\n", width, height, mInfo->srcWidth, mInfo->srcHeight);
    if (width <= mInfo->srcWidth && height <= mInfo->srcHeight) {
        return true;
    }
    return false;
}

} // namespace sunxi