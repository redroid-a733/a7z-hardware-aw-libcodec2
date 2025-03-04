/*
 * Copyright (C) 2024  Allwinnertech
 * Author: yajianz <yajianz@allwinnertech.com>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#pragma once

#include <list>
#include <unordered_map>
#include <mutex>
#include <utils/RefBase.h>
#include <awsr_mode.h>
#include <ai-sr.h>

namespace sunxi {

class AwsrWrapper : public ::android::RefBase {

  public:
    AwsrWrapper(const AwsrModeInfo &info, int cacheSize = 20);
    void update(int l, int t, int r, int b, int sW, int sH, int dW, int dH);
    void run(int fd_in, unsigned int in_size, int fd_out, unsigned int out_size);
    bool isSupport(int width, int height);

private:
    ~AwsrWrapper();
    void clearCache();
    void *getBuffer(int fd, unsigned int size, int is_input);
    const AwsrModeInfo *mInfo;
    int mParams[8];
    Awsr_Context_t *mContext;
    std::mutex mMutex;
    int mCacheSize;
    struct CacheItem {
        int key;
        int fd;
        void *buffer;
    };
    std::list<struct CacheItem> mCacheList;
    std::unordered_map<int, std::list<struct CacheItem>::iterator> mCacheMap;
};

} // namespace sunxi
