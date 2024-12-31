/*
 * Copyright (C) 2021 by Allwinnertech Co. Ltd.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#ifndef ANDROID_COMPONENTS_ENCODERS_HEVC_HEVCENSOFTCCOMPONENT_H_
#define ANDROID_COMPONENTS_ENCODERS_HEVC_HEVCENSOFTCCOMPONENT_H_

#include "HwC2Component.h"
#include "HwC2Interface.h"
#include <VencParameterHelper.h>
#include <algorithm>
#include <inttypes.h>
#include <map>
#include <memory>
#include <media/stagefright/foundation/ColorUtils.h>
#include <utils/Vector.h>

#include "common/ihevc_typedefs.h"
#include "encoder/itt_video_api.h"
#include "encoder/ihevce_api.h"
#include "encoder/ihevce_plugin.h"

namespace android {

#define CODEC_MAX_CORES  4
#define MAX_B_FRAMES     1
#define MAX_RC_LOOKAHEAD 1

#define DEFAULT_B_FRAMES     0
#define DEFAULT_RC_LOOKAHEAD 0

#define HEVC_QP_MIN 1
#define HEVC_QP_MAX 51

constexpr int32_t kDefaultInitQP = 32;

struct HevcSoftEncComponent {
   public:
    HevcSoftEncComponent(const char* name,
                std::shared_ptr<VencParameterHelper> mParaHelper);

    // From SimpleC2Component
    c2_status_t onInit();
    c2_status_t onStart();
    c2_status_t onStop();
    void onReset();
    void onRelease();
    c2_status_t onFlush_sm();
    void process(const std::unique_ptr<C2Work>& work,
                 const std::shared_ptr<C2BlockPool>& pool);
    c2_status_t drain(uint32_t drainMode,
                      const std::shared_ptr<C2BlockPool>& pool);

    void setIntf(std::shared_ptr<HwC2Interface<void>::BaseParams> intf) {
        mIntf = intf;
    }

    std::shared_ptr<C2Buffer> createLinearBuffer(
        const std::shared_ptr<C2LinearBlock> &block);

    std::shared_ptr<C2Buffer> createLinearBuffer(
        const std::shared_ptr<C2LinearBlock> &block, size_t offset, size_t size);
    std::shared_ptr<C2Buffer> createGraphicBuffer(
        const std::shared_ptr<C2GraphicBlock> &block);

    std::shared_ptr<C2Buffer> createGraphicBuffer(
        const std::shared_ptr<C2GraphicBlock> &block, const C2Rect &crop);

    static constexpr uint32_t NO_DRAIN = ~0u;

    ~HevcSoftEncComponent();

   private:
    std::shared_ptr<HwC2Interface<void>::BaseParams> mIntf;
    ihevce_static_cfg_params_t mEncParams;
    size_t mNumCores;
    UWORD32 mIDRInterval;
    UWORD32 mIInterval;
    UWORD32 mBframes;
    IV_COLOR_FORMAT_T mIvVideoColorFormat;
    UWORD32 mHevcEncProfile;
    UWORD32 mHevcEncLevel;
    bool mStarted;
    bool mSpsPpsHeaderReceived;
    bool mSignalledEos;
    bool mSignalledError;
    void* mCodecCtx;
    MemoryBlockPool mConversionBuffers;
    std::map<void*, MemoryBlock> mConversionBuffersInUse;
    // configurations used by component in process
    // (TODO: keep this in intf but make them internal only)
    std::shared_ptr<VencParameterHelper> mParaHelper;
    std::shared_ptr<C2StreamIntraRefreshTuning::output> mIntraRefresh;
    std::shared_ptr<C2StreamUsageTuning::input> mUsage;
    std::shared_ptr<C2StreamPictureSizeInfo::input> mSize;
    std::shared_ptr<C2StreamFrameRateInfo::output> mFrameRate;
    std::shared_ptr<C2StreamRequestSyncFrameTuning::output> mRequestSync;
    std::shared_ptr<C2StreamBitrateInfo::output> mBitrate;
    std::shared_ptr<C2StreamBitrateModeTuning::output> mBitrateMode;
    std::shared_ptr<C2StreamComplexityTuning::output> mComplexity;
    std::shared_ptr<C2StreamQualityTuning::output> mQuality;
    std::shared_ptr<C2StreamProfileLevelInfo::output> mProfileLevel;
    std::shared_ptr<C2StreamSyncFrameIntervalTuning::output> mSyncFramePeriod;
    std::shared_ptr<C2StreamGopTuning::output> mGop;
    std::shared_ptr<C2StreamColorAspectsInfo::output> mColorAspects;
    std::shared_ptr<C2StreamPictureQuantizationTuning::output> mPictureQuantization;

    // profile
    nsecs_t mTimeStart = 0;
    nsecs_t mTimeEnd = 0;

    c2_status_t initEncParams();
    c2_status_t initEncoder();
    c2_status_t releaseEncoder();
    c2_status_t setEncodeArgs(ihevce_inp_buf_t* ps_encode_ip,
                              const C2GraphicView* const input,
                              uint64_t workIndex);
    void finishWork(uint64_t index, const std::unique_ptr<C2Work>& work,
                    const std::shared_ptr<C2BlockPool>& pool,
                    ihevce_out_buf_t* ps_encode_op);
    c2_status_t drainInternal(uint32_t drainMode,
                              const std::shared_ptr<C2BlockPool>& pool,
                              const std::unique_ptr<C2Work>& work);
    C2_DO_NOT_COPY(HevcSoftEncComponent);
};
}  // namespace android

#endif  // ANDROID_COMPONENTS_ENCODERS_HEVC_HEVCENSOFTCCOMPONENT_H_
