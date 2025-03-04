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

#include <mutex>
#include <utils/RefBase.h>
#include <postprocess.h>
#include "AwsrWrapper.h"
#include "G2dWrapper.h"

#include "ThreadPool.h"
#include <cutils/properties.h>

using namespace sunxi;

namespace android {

struct AwsrPostProcessInfo {
    int left;
    int top;
    int right;
    int bottom;
    unsigned int srcWidth;
    unsigned int srcHeight;
    unsigned int dstWidth;
    unsigned int dstHeight;
    unsigned int inSize;
    unsigned int outSize;
};

class PostProcessSR : public PostProcess {
public:
    PostProcessSR();
   ~PostProcessSR();

    int initialize() override;
    int terminated() override;
    bool capable(const Input& in, Output& out) override;
    int perform(const Input& in, const Output& out, int inputBufFd, int outputBufFd) override;
    void disable() override;
    void notifyAisrInfoShow() override;
    void notifyAisrInfoClose() override;
    void setC2SRAppName(char *name) override;

private:
    AwsrPostProcessInfo mCurrentInfo;
    android::sp<AwsrWrapper> mAwsrWrapper;
    android::sp<AwsrWrapper> mAwsrWrapperX2;
    android::sp<AwsrWrapper> mAwsrWrapperX3;
    android::sp<AwsrWrapper> mAwsrWrapperX4;
    android::sp<G2dWrapper> mG2dWrapper;
    android::sp<ThreadPool> mThreadPool;
    long mLastNotifyTime = -1;
    bool mInfoShow = false;
    bool mDemoShow = false;
    bool mInitDone = false;
    void notifyAisrInfoChanged(AwsrPostProcessInfo *info);
    std::string mProp;
    char mThreadName[PROPERTY_VALUE_MAX];
};

} // namespace android
