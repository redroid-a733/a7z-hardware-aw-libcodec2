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

//#define LOG_NDEBUG 0
#define ATRACE_TAG ATRACE_TAG_VIDEO
#include <utils/Trace.h>
#define LOG_TAG "C2WithAISR"
#include <log/log.h>
#include <utils/SystemClock.h>
#include "postprocess-sr.h"
#include "sunxi_g2d.h"
#include <fcntl.h>
#include "vdecoder.h"
#include <sys/mman.h>
#include <AwPowerAidlClient.h>

using com::softwinner::power::AwPowerAidlClient;

#define ALIGN(x, a) (((x) + (a)-1L) & ~((a)-1L))

static const char* PRESENT_PROP = "vendor.display.enhance_aisr_info_present";
static const char* CONFIG_AISR_LEVEL_PROP = "persist.vendor.display.config.aisr_level";
static const char* CONFIG_DEMO_MODE_PROP = "persist.vendor.display.config.aisr_demo_mode";
static const char* CONFIG_RATIO_LEVEL_PROP = "persist.vendor.display.config.aisr_ratio_level";
static const char* CONFIG_MIN_LENGTH_PROP = "persist.vendor.display.config.aisr_min_length";
static const char* CONFIG_MAX_LENGTH_PROP = "persist.vendor.display.config.aisr_max_length";
static const char* CONFIG_INFO_ENABLE_PROP = "persist.vendor.display.config.aisr_info_enable";
static const char* CONFIG_INFO_DURATION_PROP = "persist.vendor.display.config.aisr_info_duration";
static const char* CONFIG_DISABLE_DEMO_MODE_PROP = "vendor.display.aisr_disable_demo_mode";
static const char* CONFIG_SCALER_DEVICE_PROP = "persist.vendor.display.config.aisr_scaler_device";

namespace android {

PostProcessSR::PostProcessSR()  = default;
PostProcessSR::~PostProcessSR() = default;

static bool isTargetApp(const char *string) {
  bool ret = false;
  char propValue_topapp[PROPERTY_VALUE_MAX];
  property_get("vendor.codec2.top_app", propValue_topapp, "0");
  if (strstr(propValue_topapp, string) != NULL) {
    ret = true;
    ALOGV("Is Target App %s", propValue_topapp);
  }
  return ret;
}

int PostProcessSR::initialize()
{
    ATRACE_CALL();
    ALOGD("PostProcessSR::initialize\n");
    //base::SetMinimumLogSeverity(base::LogSeverity::INFO);
    mLastNotifyTime = -1;
    mInfoShow = false;
    mInitDone = true;
    mProp = "null";
    notifyAisrInfoChanged(nullptr);
    memset(&mCurrentInfo, 0, sizeof(mCurrentInfo));
    memset(mThreadName, 0, sizeof(mThreadName));
    mG2dWrapper = new G2dWrapper(property_get_int32(CONFIG_SCALER_DEVICE_PROP, 0));
    mThreadPool = new ThreadPool(2);
    return 0;
}

int PostProcessSR::terminated()
{
    ALOGD("PostProcessSR::terminated\n");
    mInitDone = false;
    AwPowerAidlClient::setBoost("de_min_res", -1);
    mThreadPool = nullptr;
    mG2dWrapper = nullptr;
    notifyAisrInfoChanged(nullptr);
    mLastNotifyTime = -1;
    mAwsrWrapperX4 = nullptr;
    mAwsrWrapperX3 = nullptr;
    mAwsrWrapperX2 = nullptr;
    memset(&mCurrentInfo, 0, sizeof(mCurrentInfo));
    memset(mThreadName, 0, sizeof(mThreadName));
    return 0;
}

void PostProcessSR::notifyAisrInfoChanged(AwsrPostProcessInfo *info)
{
    mDemoShow = (info != nullptr);
    if (info && property_get_bool(CONFIG_INFO_ENABLE_PROP, 0)) {
        mProp = std::to_string(info->left) + "," + std::to_string(info->top) + "," + std::to_string(info->right) + "," + std::to_string(info->bottom)
                + "\nInput: " + std::to_string(info->srcWidth) + "x" + std::to_string(info->srcHeight)
                + "\nOutput: " + std::to_string(info->dstWidth) + "x" + std::to_string(info->dstHeight);
        property_set(PRESENT_PROP, mProp.c_str());
        ALOGD("notifyAisrInfoChanged show %s", mProp.c_str());
        mInfoShow = true;
        ScopedTrace trace(ATRACE_TAG, mProp.c_str());
    } else if (mInfoShow) {
        property_set(PRESENT_PROP, nullptr);
        mInfoShow = false;
        ALOGD("notifyAisrInfoChanged hide");
        ScopedTrace trace(ATRACE_TAG, "AisrInfoHide");
    }
}

static inline int  width(const hwc_rect_t& rect) { return std::max(0, (rect.right  - rect.left)); }
static inline int height(const hwc_rect_t& rect) { return std::max(0, (rect.bottom - rect.top )); }

static inline int checkAisrRatio(const PostProcessSR::Input& in) {
    int inW = width(in.crop);
    int inH = height(in.crop);
    int inMin = std::min(inW, inH);
    int inMax = std::max(inW, inH);
    int maxLength = property_get_int32(CONFIG_MAX_LENGTH_PROP, 1080);
    if (inMin >= maxLength) {
        ALOGD("PostProcessSR input too large to SR (%dx%d) >= length(%d)\n",
                inW, inH, maxLength);
        return -1;
    }
    int minLength = property_get_int32(CONFIG_MIN_LENGTH_PROP, 64);
    if (inMin < minLength) {
        ALOGD("PostProcessSR input too small to SR (%dx%d) < length(%d)\n",
                inW, inH, minLength);
        return -1;
    }
    float l1 = 1.4, l2 = 1.4, l3 = 2.5, l4 = 3.5;
    char buf[PROPERTY_VALUE_MAX] = {};
    if (property_get(CONFIG_RATIO_LEVEL_PROP, buf, "") > 0) {
        sscanf(buf, "%f,%f,%f,%f", &l1, &l2, &l3, &l4);
    }
    int dw = width(in.displayFrame);
    int dh = height(in.displayFrame);
    if (inW > inH) {
        std::swap(dw, dh);
        ALOGV("swap dw dh");
    }
    float ratioW = 1.f * dw / inW;
    float ratioH = 1.f * dh / inH;
    float ratio = std::min(ratioW, ratioH);
    ALOGD("PostProcessSR ratio (%f %f) inMax %d\n %d %d %d %d", ratioW, ratioH, inMax, dw, dh, inW, inH);
    if (ratio < l1) {
        return -1;
    } else if (ratio < l2) {
        return -1; // no supported x1
    } else if (ratio < l3) {
        return 2;
    } else if (ratio < l4) {
        return 3;
    } else {
        return 4;
    }
}

bool PostProcessSR::capable(const Input& in, Output& out)
{
    ATRACE_CALL();
    ALOGD("PostProcessSR::capable %dx%d(%dx%d) displayFrame: [%d %d %d %d] format=0x%x\n",
            width(in.crop), height(in.crop), in.width, in.height,
            in.displayFrame.left, in.displayFrame.top, in.displayFrame.right, in.displayFrame.bottom,
            in.format);

    if (mInitDone && in.format == PIXEL_FORMAT_YV12) {
        int scale = checkAisrRatio(in);
        int level = property_get_int32(CONFIG_AISR_LEVEL_PROP, 0);
        ALOGD("Use Aisr level: %d\n", level);
        for (auto& config : AwsrModeArrays[level]) {
            ALOGD("Init info (%dx%d) config.scale: %d scale:%d\n", config.srcWidth, config.srcHeight, config.scale, scale);
            if (config.scale == scale) {
                switch (scale) {
                    case 2:
                        mAwsrWrapperX2 = new AwsrWrapper(config);
                        break;
                    case 3:
                        mAwsrWrapperX3 = new AwsrWrapper(config);
                        break;
                    case 4:
                        mAwsrWrapperX4 = new AwsrWrapper(config);
                        break;
                    default:
                        ALOGW("Unsupport info (%dx%d) scale: %d\n", config.srcWidth, config.srcHeight, config.scale);
                        break;
                }
            }
        }

        switch (scale) {
            case 2:
                mAwsrWrapper = mAwsrWrapperX2;
                break;
            case 3:
                mAwsrWrapper = mAwsrWrapperX3;
                break;
            case 4:
                mAwsrWrapper = mAwsrWrapperX4;
                break;
            default:
                ALOGD("Not support scale %d\n", scale);
                mAwsrWrapper = nullptr;
        }
        if (mAwsrWrapper) {
            int inW = width(in.crop);
            int inH = height(in.crop);
            int outW = inW * scale;
            int outH = inH * scale;
            mCurrentInfo.left = in.displayFrame.left;
            mCurrentInfo.top = in.displayFrame.top;
            mCurrentInfo.right = in.displayFrame.right;
            mCurrentInfo.bottom = in.displayFrame.bottom;

            ALOGD("%d %d %d %d %d %d %d %d", mCurrentInfo.srcWidth, mCurrentInfo.srcHeight, mCurrentInfo.dstWidth, mCurrentInfo.dstHeight,
            inW, inH, outW, outH);
            if ((mCurrentInfo.srcWidth != inW) || (mCurrentInfo.srcHeight != inH)
                || (mCurrentInfo.dstWidth != outW) || (mCurrentInfo.dstHeight != outH)) {
                mCurrentInfo.srcWidth = inW;
                mCurrentInfo.srcHeight = inH;
                mCurrentInfo.dstWidth = outW;
                mCurrentInfo.dstHeight = outH;
                mCurrentInfo.inSize = (in.width * in.height * 3) >> 1;
                mCurrentInfo.outSize = (outW * outH * 3) >> 1;
                mLastNotifyTime = android::uptimeMillis();
                if (isTargetApp(mThreadName))
                    notifyAisrInfoChanged(&mCurrentInfo);
            }
            mAwsrWrapper->update(in.crop.left, in.crop.top, in.crop.right, in.crop.bottom, in.width, in.height, mCurrentInfo.dstWidth, mCurrentInfo.dstHeight);
            out.width = outW;
            out.height = outH;
            out.width_align = ALIGN(outW, 32);
            out.height_align = ALIGN(outH, 32);
            out.scale = scale;
            ALOGV("out %dx%d_%dx%d", out.width, out.height, out.width_align, out.height_align);
            AwPowerAidlClient::setBoost("de_min_res", 0);
            return true;
        }
    }
    ALOGV("PostProcessSR info not match\n");
    notifyAisrInfoChanged(nullptr);
    return false;
}

int PostProcessSR::perform(const Input& in, const Output& out, int inputBufFd, int outputBufFd)
{
    ATRACE_CALL();
    ALOGV("PostProcessSR::perform %dx%d  to %dx%d\n", width(in.crop), height(in.crop), out.width, out.height);
    //int fd_in = in.source->data[0];
    //int fd_out = outBuf->handle->data[0];
    //if ((mCurrentInfo.srcWidth == width(in.crop)) && (mCurrentInfo.srcHeight == height(in.crop))
    //   && (mCurrentInfo.dstWidth == outBuf->width) && (mCurrentInfo.dstHeight == outBuf->height)) {
        // if (info.config.dstWidth != outBuf->stride) {
        //     ALOGE("AI-SR output width(%d) not equals to output buffer stride(%d)\n", info.config.dstWidth, outBuf->stride);
        //     return -1;
        // }
        //ALOGV("postprocess-sr: fd: %d(0x%x) -> %d(0x%x)\n", inputBufFd, mCurrentInfo.inSize, outputBufFd, mCurrentInfo.outSize);
        android::sp<ThreadPool> tp = mThreadPool;
        android::sp<AwsrWrapper> aw = mAwsrWrapper;
        android::sp<G2dWrapper> gw = mG2dWrapper;
        if (tp && aw && gw) {
            tp->schedule([&] {
                ATRACE_BEGIN("AwsrRun");
                aw->run(inputBufFd, mCurrentInfo.inSize, outputBufFd, mCurrentInfo.outSize);
                ATRACE_END();
            });

            // scaleUv don't need to call schedule because of GPU don't support
            // to call function in different thread
            ATRACE_BEGIN("scaleUV");
            gw->scaleUv(in, out, inputBufFd, outputBufFd);
            ATRACE_END();

            tp->waitForAll();
            if (!property_get_bool(CONFIG_DISABLE_DEMO_MODE_PROP, 0)) {
                int debug = property_get_int32(CONFIG_DEMO_MODE_PROP, 0);
                switch (debug) {
                    case 1:
                        ALOGV("PostProcessSR debug mode 1\n");
                        if (mDemoShow) {
                            ATRACE_BEGIN("DemoShow");
                            gw->demo(in, out, inputBufFd, outputBufFd);
                            ATRACE_END();
                        }
                        break;
                    case 2:
                        ALOGV("PostProcessSR debug mode 2\n");
                        gw->demo(in, out, inputBufFd, outputBufFd);
                        break;
                    case 3:
                        ALOGV("PostProcessSR debug mode 3\n");
                        gw->demo2(in, out, inputBufFd, outputBufFd);
                        break;
                    default:
                        break;
                }
            }
            if (mLastNotifyTime > 0) {
                if ((android::uptimeMillis() - mLastNotifyTime) >
                    property_get_int32(CONFIG_INFO_DURATION_PROP, 30000)) {
                    ALOGD("PostProcessSR info hide for duration end\n");
                    notifyAisrInfoChanged(nullptr);
                    mLastNotifyTime = -1;
                } else if (!mInfoShow && isTargetApp(mThreadName)) {
                    notifyAisrInfoChanged(&mCurrentInfo);
                }
            }
        }
    //}
    return 0;
}

void PostProcessSR::disable()
{
    ATRACE_CALL();
    ALOGD("PostProcessSR::disable\n");
    notifyAisrInfoChanged(nullptr);
    mLastNotifyTime = -1;
    mAwsrWrapper = nullptr;
    memset(&mCurrentInfo, 0, sizeof(mCurrentInfo));
    memset(mThreadName, 0, sizeof(mThreadName));
}

void PostProcessSR::setC2SRAppName(char *name)
{
    strcpy(mThreadName, name);
    ALOGD("setC2SRAppName %s", mThreadName);
}

void PostProcessSR::notifyAisrInfoShow()
{
    if (mLastNotifyTime != -1) {
        ALOGD("PostProcessSR::notifyAisrInfoShow\n");
        notifyAisrInfoChanged(&mCurrentInfo);
    }
}

void PostProcessSR::notifyAisrInfoClose()
{
    ALOGD("PostProcessSR::notifyAisrInfoClose\n");
    notifyAisrInfoChanged(nullptr);
}

} // namespace android
