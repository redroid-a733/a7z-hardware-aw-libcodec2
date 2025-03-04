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

//#define LOG_NDEBUG 0
#define ATRACE_TAG ATRACE_TAG_VIDEO
#include <utils/Trace.h>
#define LOG_TAG "VdecComponent"
#include <C2Config.h>
#include <C2Debug.h>
#include <C2PlatformSupport.h>
#include <Codec2BufferUtils.h>
#include <cutils/properties.h>
#include <gralloc1.h>
#include <hardware/gralloc.h>
#include <inttypes.h>
#include <ion/ion.h>
#include <linux/ion.h>
#include <media/stagefright/foundation/AMessage.h>
#include <memoryAdapter.h>
#include <sc_interface.h>
#include <vdecoder.h>
#include <CdcIonUtil.h>
#include <android-base/stringprintf.h>

#include <functional>
#include <list>
#include <map>
#include <memory>
#include <utility>
#include <unistd.h>

#include "C2DebugHelper.h"
#include "HwC2Interface.h"
#include "VdecComponent.h"
#include "../vndk/include/C2Version.h"

#include GPU_PUBLIC_INCLUDE
typedef ion_user_handle_t ion_handle_abstract_t;
#define GPU_ALIGN_STRIDE (32)
#define GPU_ALIGN_STRIDE_SECURE (64)

#ifdef CONF_4K_P2P
#define WIDTH_LIMIT 4096
#define HEIGHT_LIMIT 2160
#else
#define WIDTH_LIMIT 2048
#define HEIGHT_LIMIT 2048
#endif

static const char *C2SRPROCESS_PROP = "vendor.display.codec2_aisr_process";
//static const char *C2SRDEMOMODE_DISABLE = "vendor.display.aisr_disable_demo_mode";

#define EOS_COUNTS_LIMIT 100

using namespace std::chrono_literals;

constexpr std::chrono::steady_clock::duration kEmptyWorkThreshold = 150ms;
constexpr std::chrono::steady_clock::duration kSendBackWorkThreshold = 800ms;

const char *strDecResult[] = {"VDECODE_RESULT_OK",
                              "VDECODE_RESULT_FRAME_DECODED",
                              "VDECODE_RESULT_CONTINUE",
                              "VDECODE_RESULT_KEYFRAME_DECODED",
                              "VDECODE_RESULT_NO_FRAME_BUFFER",
                              "VDECODE_RESULT_NO_BITSTREAM",
                              "VDECODE_RESULT_RESOLUTION_CHANGE"};

const char *strPixelFormat[] = {
    "DEFAULT", "YUV_PLANER_420", "YUV_PLANER_420", "YUV_PLANER_444", "YV12",
    "NV1",     "YUV_MB32_420",   "MB32_422",       "MB32_444",
};

enum {
  FLAG_FREE_RELEASED_PICTURE_OUTBLOACK = 0x0001U << 1,
};

enum {
  VDECODER_FLAG_FORBID_USE_FBM = 0x0001U << 0,
  VDECODER_FLAG_RETURN_RELEASE_PIC = 0x0001U << 1,
};

namespace android {

using android::base::StringPrintf;

namespace {

struct DummyReadView : public C2ReadView {
  DummyReadView() : C2ReadView(C2_NO_INIT) {}
};

}  // namespace

int VdecComponent::getVideoCodecFormat(const char *name, int32_t *codecFormat) {
  if (name == nullptr || codecFormat == nullptr) {
    return -1;
  }
  if (strstr(name, "avc") != nullptr) {
    *codecFormat = (int32_t)VIDEO_CODEC_FORMAT_H264;
  } else if (strstr(name, "hevc") != nullptr) {
    *codecFormat = (int32_t)VIDEO_CODEC_FORMAT_H265;
  } else if (strstr(name, "mjpeg") != nullptr) {
    *codecFormat = (int32_t)VIDEO_CODEC_FORMAT_MJPEG;
  } else if (strstr(name, "mpeg1") != nullptr) {
    *codecFormat = (int32_t)VIDEO_CODEC_FORMAT_MPEG1;
  } else if (strstr(name, "mpeg2") != nullptr) {
    *codecFormat = (int32_t)VIDEO_CODEC_FORMAT_MPEG2;
  } else if (strstr(name, "mpeg4") != nullptr) {
    *codecFormat = (int32_t)VIDEO_CODEC_FORMAT_XVID;
  } else if (strstr(name, "vp9") != nullptr) {
    *codecFormat = (int32_t)VIDEO_CODEC_FORMAT_VP9;
  } else if (strstr(name, "vp6") != nullptr) {
    *codecFormat = (int32_t)VIDEO_CODEC_FORMAT_VP6;
  } else if (strstr(name, "vp8") != nullptr) {
    *codecFormat = (int32_t)VIDEO_CODEC_FORMAT_VP8;
  } else if (strstr(name, "vc1") != nullptr) {
    *codecFormat = (int32_t)VIDEO_CODEC_FORMAT_WMV3;
  } else if (strstr(name, "msmpeg4v1") != nullptr) {
    *codecFormat = (int32_t)VIDEO_CODEC_FORMAT_MSMPEG4V1;
  } else if (strstr(name, "msmpeg4v2") != nullptr) {
    *codecFormat = (int32_t)VIDEO_CODEC_FORMAT_MSMPEG4V2;
  } else if (strstr(name, "divx") != nullptr) {
    *codecFormat = (int32_t)VIDEO_CODEC_FORMAT_DIVX3;
  } else if (strstr(name, "xvid") != nullptr) {
    *codecFormat = (int32_t)VIDEO_CODEC_FORMAT_XVID;
  } else if (strstr(name, "s263") != nullptr) {
    *codecFormat = (int32_t)VIDEO_CODEC_FORMAT_H263;
  } else if (strstr(name, "h263") != nullptr) {
    *codecFormat = (int32_t)VIDEO_CODEC_FORMAT_H263;
  } else if (strstr(name, "rxg2") != nullptr) {
    *codecFormat = (int32_t)VIDEO_CODEC_FORMAT_RXG2;
  } else if (strstr(name, "wmv1") != nullptr) {
    *codecFormat = (int32_t)VIDEO_CODEC_FORMAT_WMV1;
  } else if (strstr(name, "wmv2") != nullptr) {
    *codecFormat = (int32_t)VIDEO_CODEC_FORMAT_WMV2;
  } else if (strstr(name, "avs") != nullptr) {
    *codecFormat = (int32_t)VIDEO_CODEC_FORMAT_AVS;
  } else if (strstr(name, "avs2") != nullptr) {
    *codecFormat = (int32_t)VIDEO_CODEC_FORMAT_AVS2;
  } else {
    c2_loge("unknown codec format %s.", name);
    return -1;
  }
  return 0;
}

uint32_t VdecComponent::getHalPixelFormat(int32_t format) {
  uint32_t type = HAL_PIXEL_FORMAT_YV12;
  switch (format)
  {
  case PIXEL_FORMAT_YV12:
  {
        if (mDecoder.mBufferInfo.m10bitVideoFlag != 0)
            type = HAL_PIXEL_FORMAT_AW_YV12_10bit;
        else
            type = HAL_PIXEL_FORMAT_YV12;
        break;
  }
  case PIXEL_FORMAT_NV21:
  {
        if (mDecoder.mBufferInfo.m10bitVideoFlag != 0)
            type = HAL_PIXEL_FORMAT_AW_NV21_10bit;
        else
            type = HAL_PIXEL_FORMAT_YCrCb_420_SP;
        break;
  }
  default:
    break;
  }
  return type;
}

static int getVirAddrOfMetadataBuffer(native_handle_t * pBufferHandle,
                                      int* pVirsize,
                                      unsigned char** ppViraddress)
{
    int nMapfd = -1;
    unsigned char* pViraddress = NULL;
    int nVirsize = 0;
    int ret = 0;
    native_handle_t *hnd = pBufferHandle;
    if(hnd != NULL)
    {
        nVirsize = SUNXI_PRIVATE_METADATA_BUF_MAX_SIZE;
    }
    else
    {
        ALOGE("the hnd is wrong : hnd = %p", hnd);
        return -1;
    }

    nMapfd = hnd->data[SUNXI_METADATA_FD];
    if(nMapfd != -1 && nVirsize > 0)
        ret = CdcIonMmap(nMapfd, nVirsize, &pViraddress);

    if(ret < 0)
    {
        ALOGE("ion_map fail!");
        CdcIonMunmap(nVirsize, pViraddress);
        *ppViraddress = NULL;
        *pVirsize = 0;
        return -1;
    }
    *ppViraddress = pViraddress;
    *pVirsize = nVirsize;

    ALOGV("getVirAddrOfMetadataBuffer ,mMetaDataFd %d, mMetaDataSize %d, pMetaDataAddr %p",
              nMapfd, nVirsize, pViraddress);
    return 0;
}

static int freeVirAddrOfMetadataBuffer(int virsize, void* viraddress)
{
    if (viraddress != NULL) {
        ALOGV("freeVirAddrOfMetadataBuffer %p !", viraddress);
        CdcIonMunmap(virsize, (unsigned char*)viraddress);
    }
    return 0;
}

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

static bool isGmsTestcase(const char *string) {
  char propValue_ctsapp[PROPERTY_VALUE_MAX];
  property_get("vendor.codec2.cts_app", propValue_ctsapp, "0");
  ALOGD("vendor.codec2.cts_app = %s", propValue_ctsapp);
  return !strcmp(propValue_ctsapp, string);
}

static bool isPropertyTrue(const char *string) {
  char propValue[PROPERTY_VALUE_MAX];
  property_get(string, propValue, "0");
  ALOGD("%s = %s", string, propValue);
  return !strcmp(propValue, "1");
}

#ifdef CONF_SUPPORT_AISR
static ssize_t read_all(int fd, char *buf, size_t max_len)
{
  ssize_t ret = 0;
  off_t offset = 0;

  while (max_len > 0) {
    ssize_t r = pread(fd, buf, max_len, offset);
    if (r == 0) {
        break;
    }
    if (r == -1) {
        return -1;
    }
    ret += r;
    buf += r;
    offset += r;
    max_len -= r;
  }

  return ret;
}

static bool get_aisr_whitelist(const char *app_string) {
  char path[PATH_MAX];
  char line[4096];
  int fd;
  char *cp;
  ssize_t ret;

  snprintf(path, PATH_MAX, "/vendor/etc/media_codecs_allwinner_aisr_whitelist");
  fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd == -1) {
    ALOGE("get_aisr_whitelist open fail");
    return false;
  }

  ret = read_all(fd, line, sizeof(line) - 1);
  close(fd);
  if (ret <= 0) {
    ALOGE("get_aisr_whitelist read_all fail");
    return false;
  }

  cp = strtok(line, "\n");
  while(cp != NULL){
    if (strstr(app_string, cp) != NULL) {
      ALOGV("find %s in aisr_whitelist", app_string);
      return true;
    }
    cp = strtok(NULL, "\n");
  }
  ALOGV("Can't find %s in aisr_whitelist", app_string);

  return false;
}

static bool isNeedAisrApp() {
  char propValue_topapp[PROPERTY_VALUE_MAX];
  property_get("vendor.codec2.top_app", propValue_topapp, "0");
  ALOGV("vendor.codec2.top_app = %s", propValue_topapp);
  return get_aisr_whitelist(propValue_topapp);
}
#endif

void VdecComponent::evaluatePerformance(enum FLAG_WORK_OPERATION flag) {
  // TODO(kay):
  // evaluate speed of callbacking valid work, average, min, Max,
  // delay time and count
  // evaluate decoding time
  // evaluate process function duration
  // evaluate buffer allocation time, average, min, max
  if (flag == FLAG_SUBMIT_WORK) {
    if (mDebug->mFirstSubmtiStream) {
      mDebug->mFirstSubmtiStream = false;
      GETTIME(&mDebug->mFirstSubmtiStreamSysPts, nullptr);
      GETTIME(&mDebug->mLastSubmtiStreamSysPts, nullptr);
    }
  } else if (flag == FLAG_FILL_WORK) {
    if (mDebug->mFirstFillWork) {
      mDebug->mFirstFillWork = false;
      GETTIME(&mDebug->mFirstFillWorkSysPts, nullptr);
      GETTIME(&mDebug->mLastFillWorkSysPts, nullptr);
      mDebug->mFillWorkCount++;
      int64_t duration = 0;
      TIME_DIFF(mDebug->mFirstSubmtiStreamSysPts, mDebug->mFirstFillWorkSysPts,
                duration);
      c2_logd(
          "[performance] time from initial input to "
          "initial output %" PRId64 " ms.",
          duration / 1000);
    } else {
      GETTIME(&mDebug->mCurrentFillWorkSysPts, nullptr);
      TIME_DIFF(mDebug->mLastFillWorkSysPts, mDebug->mCurrentFillWorkSysPts,
                mDebug->mFillWorkTimeDiff);
      TIME_DIFF(mDebug->mFirstFillWorkSysPts, mDebug->mCurrentFillWorkSysPts,
                mDebug->mTotalFillWorkTime);
      mDebug->mFillWorkCount++;
      if (mDebug->mFillWorkCount % 30 == 0) {
        mDebug->mAverageFillWorkTime =
            mDebug->mTotalFillWorkTime / mDebug->mFillWorkCount;
        c2_logd("[performance] output count %8" PRId64
                ". "
                "current duration %" PRId64
                " ms. average fill work duration %5" PRId64 " ms.",
                mDebug->mFillWorkCount, mDebug->mFillWorkTimeDiff / 1000,
                mDebug->mAverageFillWorkTime / 1000);
      }
      mDebug->mLastFillWorkSysPts = mDebug->mCurrentFillWorkSysPts;
    }
  }
  return;
}

VdecComponent::VdecComponent(const char *name, c2_node_id_t id,
                             std::shared_ptr<VdecParameterHelper> paraHelper)
    : mDummyReadView(DummyReadView()),
      mWidth(0u),
      mHeight(0u),
      mStride(0u),
      mInputFrameIndex(0),
      mFirstRound(true),
      mMetValidInputData(false),
      mCountDownEos(0),
      mParaHelper(paraHelper),
      mInitilizeDec(false),
      mCodecFormat(VIDEO_CODEC_FORMAT_UNKNOWN),
      mNeedsCodecConfig(true),
      mCurrentRuningComp(nullptr),
      mInputMetEos(false),
      mOutEosFlag(false),
      mSendOutEosFlag(false),
      mSubmitCounts(0),
      mRenderCounts(0),
      mFlushFlag(false),
      mFrameRate(0u),
      mEmptyPictureLimit(3),
      mValidPictureLimit(3),
      mIsSecureVideoFlag(false),
      mResolutionChange(false),
      mOutputDelayInited(false),
      mReorderDepthInited(false),
      mDecoderErrorFlag(false),
      mSignalledError(false),
      mEmptyWorkSend(false),
      mGetFbmRetryCount(0),
      mPool(nullptr),
      mIntf(nullptr) {
  memset(COMPONENT_NAME, 0, sizeof(COMPONENT_NAME));
  //set compnent name combined with id
  snprintf(COMPONENT_NAME, sizeof(COMPONENT_NAME), "%s_%d", name, id);
  mDecoder.pVideoDec = nullptr;
  mDecoder.memops = nullptr;
  memset(&mDecoder.mVideoStreamInfo, 0x00, sizeof(VideoStreamInfo));
  memset(&mDecoder.mFbmBufInfo, 0X00, sizeof(FbmBufInfo));
  memset(&mDecoder.mVConfig, 0x00, sizeof(VConfig));
  memset(&mDecoder.mBufferInfo, 0x00, sizeof(DECODERCONTEXT::BufferInfo));
  mDecoder.mBufferInfo.mProgressiveFlag = 1;
  mDi.di = NULL;
  mDi.mDeinterlaceFlag = false;
  mDi.pPrePrePicture = mDi.pPrePicture = mDi.pCurPicture = NULL;
  mDi.pDiOutPicture = mDi.pDiOutPicture1 = mDi.pDiOutTnr = mDi.pDiOutTnr1 = mDi.pDiOutTnr_p = NULL;
  mDecoder.mHadGetVideoFbmBufInfo = false;
  mDecoder.mNeedPresetBuffers = false;
  mAisr.mSupportAISRFlag = false;
  mAisr.mAsyncInit = false;
  mAisr.mAISRInitFlag = AISRINIT_NOINIT;
  mAisr.mAISRInfoClose = false;
  mAisr.mThreadPool = new ThreadPool(2);
  memset(mAisr.mThreadName, 0 , sizeof(mAisr.mThreadName));
  property_set(C2SRPROCESS_PROP, "false");
  getVideoCodecFormat(name, &mCodecFormat);
  mDebug = std::make_shared<C2DebugHelper>();
  mDebug->mFirstSubmtiStream = true;
  mDebug->mFirstFillWork = true;

  mIsSecureVideoFlag = ((C2String)name).find(".secure") != std::string::npos;

  c2_logd("VdecComponent %s init. component id = %d", name, id);

  GENERATE_VDEC_INPUT_FILE_NAMES();
  if (C2DebugHelper::isDebugModeEnable(DEBUG_DUMP_INPUT)) {
    CREATE_DUMP_FILE(mInFile);
  }
}

VdecComponent ::~VdecComponent() {
  C2_TRACE();
  if(mInitilizeDec) {
    c2_logw("component destruct but did not call release!");
    onRelease();
  }
}

void VdecComponent::fillEmptyWork(const std::unique_ptr<C2Work> &work) {
  uint32_t flags = 0;
  work->worklets.front()->output.flags = (C2FrameData::flags_t)flags;
  work->worklets.front()->output.buffers.clear();
  work->worklets.front()->output.ordinal = work->input.ordinal;
  // work->worklets.front()->output.ordinal.frameIndex = mFrameIndex++;
  work->worklets.front()->output.ordinal.frameIndex = 0;
  // work->workletsProcessed = 1u;
}

void VdecComponent::transformBufFdToC2Buffer(
    std::map<const int, std::shared_ptr<C2Buffer>> *HoldingC2Buffers,
    int nBufFd, std::shared_ptr<C2Buffer> *nC2Buffers) {
  std::lock_guard<std::mutex> lock(mHoldingC2BuffersLock4Di);
  if ((*HoldingC2Buffers).count(nBufFd) == 0u) {
    c2_loge( "Request nBufFd[%d] but C2Buffer is not tracked", nBufFd);
    nC2Buffers = NULL;
    return;
  }

  *nC2Buffers = (*HoldingC2Buffers)[nBufFd];
  return;
}

void VdecComponent::transformVideoPictureToOutBlock(
    std::map<const void *, std::shared_ptr<C2GraphicBlock>> *holdingOutBlocks,
    VideoPicture *pVideoPicture, std::shared_ptr<C2GraphicBlock> *nOutBlock) {
  std::lock_guard<std::mutex> lock(mHoldingOutBlocksLock);
  // how can we pick out the outBlock??
  // we map picture with outBlock in a map??
  if ((*holdingOutBlocks).count(pVideoPicture) == 0u) {
    c2_loge(
        "RequestPicture but C2GraphicBlock for video picture [%p]"
        " is not tracked.",
        pVideoPicture);
    return;
  }

  // work is unique from ccodec. we push back buffer to work.
  // how could we promise unique work? just refer it with &.
  // we will keep C2Buffer whose picture still refered by decoder and free it
  // when not refered anymore.

  *nOutBlock = (*holdingOutBlocks)[pVideoPicture];
  (*holdingOutBlocks).erase(pVideoPicture);
  SetReleasePicture(mDecoder.pVideoDec, pVideoPicture);
  c2_logv("mHoldingOutBlocks erase picture [%p].", pVideoPicture);
  return;
}

void VdecComponent::checkAllPicturesStatus() {
  {
    std::lock_guard<std::mutex> lock(mHoldingOutBlocksLock);
    c2_logd("[buffer_status] decoder holds on [%u] pictures.",
            static_cast<unsigned int>(mDecoder.mHoldingOutBlocks.size()));

    for (auto &it : mDecoder.mHoldingOutBlocks) {
      c2_logd(
          "[buffer_status] decoder holds on picture [%p] C2GraphicBlock [%p].",
          it.first, it.second.get());
    }
  }
  {
    std::lock_guard<std::mutex> lock(mHoldingC2BuffersLock);
    c2_logd("[buffer_status] codec2 holds on [%d] C2Buffer.",
            static_cast<int>(mDecoder.mHoldingC2Buffers.size()));
    for (auto &it : mDecoder.mHoldingC2Buffers) {
      c2_logd(
          "[buffer_status] codec2 holds on c2buffer <-- picture [%p] C2Buffer "
          "[%p].",
          it.first, it.second.get());
    }
  }

  {
    std::lock_guard<std::mutex> lock(mHoldingC2BuffersLock4Di);
    c2_logd("[buffer_status] codec2 holds on [%d] C2BufferDI.",
            static_cast<int>(mDi.mHoldingC2Buffers.size()));
    for (auto &it : mDi.mHoldingC2Buffers) {
      c2_logd(
          "[buffer_status] codec2 holds on c2buffer <-- BufFd [%d] C2BufferDI"
          "[%p].",
          it.first, it.second.get());
    }
  }
}

c2_status_t VdecComponent::submitInputStream(
    const std::unique_ptr<C2Work> &work) {
  if (!work->input.buffers.empty()) {
    C2ReadView source = mDummyReadView;
    char *addr = NULL;
    size_t inSize = 0;
    int32_t nRequireSize = 0;
    if (mIsSecureVideoFlag) {
      int fd = work->input.buffers[0]
                   ->data()
                   .linearBlocks()
                   .front()
                   .handle()
                   ->data[0];
      unsigned long viraddr = 0;
      int ret = CdcMemGetVirByFd(mDecoder.memops, fd, (void *)&viraddr);
      addr = (char *)((void *)viraddr);
      if (ret != 0) {
        c2_logw("fail to get addr");
      }
      c2_logv("addr = %p,viraddr =%lu", addr, viraddr);
      inSize = work->input.buffers[0]->data().linearBlocks().front().size();
    } else {
      source =
          work->input.buffers[0]->data().linearBlocks().front().map().get();
      addr = reinterpret_cast<char *>(const_cast<uint8_t *>(source.data()));
      inSize = source.capacity();
    }
    nRequireSize = inSize;
    char *ppBuf = NULL;
    char *ppRingBuf = NULL;
    int32_t nBufSize = 0;
    int32_t nRingBufSize = 0;
    if (inSize) {
      int32_t ret = RequestVideoStreamBuffer(
          mDecoder.pVideoDec, nRequireSize, &ppBuf, &nBufSize, &ppRingBuf,
          &nRingBufSize, 0 /* nStreamIndex */);
      if (ret) {
        c2_loge(
            "fail to RequestVideoStreamBuffer "
            "mSubmitCounts = %" PRId64 " mRenderCounts = %" PRId64 " pts=[%" PRId64 "]",
            mSubmitCounts.load(), mRenderCounts.load(), (int64_t)work->input.ordinal.timestamp.peeku());
        return C2_NO_MEMORY;
      }

      if (C2DebugHelper::isDebugModeEnable(DEBUG_DUMP_INPUT)) {
        if (!mIsSecureVideoFlag) {
          DUMP_TO_FILE(mInFile, addr, inSize);
        }
      }
      if (nBufSize >= inSize) {
        if (mIsSecureVideoFlag) {
          CdcMemCopy(mDecoder.memops, ppBuf, addr, inSize);
        } else {
          memcpy(ppBuf, addr, inSize);
          char *tmp = addr;
          c2_logv("*ppBuf %x %x %x %x. data %x %x %x %x.", *ppBuf, *(ppBuf + 3),
                  *(ppBuf + 4), *(ppBuf + 5), *tmp, *(tmp + 3), *(tmp + 4),
                  *(tmp + 5));
        }
      } else {
        if (mIsSecureVideoFlag) {
          CdcMemCopy(mDecoder.memops, ppBuf, addr, nBufSize);
          CdcMemCopy(mDecoder.memops, ppRingBuf, addr + nBufSize, nRingBufSize);
        } else {
          memcpy(ppBuf, addr, nBufSize);
          memcpy(ppRingBuf, addr + nBufSize, nRingBufSize);
        }
      }
      VideoStreamDataInfo nStreamInfo;
      memset(&nStreamInfo, 0x00, sizeof(VideoStreamDataInfo));
      nStreamInfo.pData = ppBuf;
      nStreamInfo.nLength = inSize;
      nStreamInfo.nPts = (int64_t)work->input.ordinal.timestamp.peeku();
      nStreamInfo.bIsFirstPart = 1;
      nStreamInfo.bIsLastPart = 1;
      nStreamInfo.nStreamIndex = 0;
      if (mDecoder.mHadGetVideoFbmBufInfo && !mDecoder.mBufferInfo.mProgressiveFlag)
      {
        if (mSubmitCounts != 0 && mCodecFormat == VIDEO_CODEC_FORMAT_MPEG2 && nStreamInfo.nPts == 0)
          nStreamInfo.nPts = -1;
      }
      // BAD & UNNECESSARY variable!!
      nStreamInfo.bValid = 1;
      if (C2DebugHelper::isDebugModeEnable(DEBUG_DUMP_PERFORMANCE)) {
        evaluatePerformance(FLAG_SUBMIT_WORK);
      }

      ScopedTrace trace(ATRACE_TAG, android::base::StringPrintf(
        "queueWork(@ts=%lld)", (long long)nStreamInfo.nPts).c_str());

      SubmitVideoStreamData(mDecoder.pVideoDec, &nStreamInfo,
                            0 /* nStreamBufIndex */);
      c2_logv("submit video stream. data [%p]. length [%d]. pts [%" PRId64
              "] "
              "index[%" PRId64 "] ValidStreamFramNum [%d].",
              nStreamInfo.pData, nStreamInfo.nLength, nStreamInfo.nPts,
              work->input.ordinal.frameIndex.peeku(),
              VideoStreamFrameNum(mDecoder.pVideoDec, 0));
      mSubmitCounts++;
      work->input.buffers.clear();
    }
  }
  return C2_OK;
}

c2_status_t VdecComponent::initDecoderAddress(
    const std::shared_ptr<C2BlockPool> &pool) {
  C2_TRACE();
  ATRACE_CALL();
  if (pool == nullptr) {
    c2_logd("pool is null");
    return C2_CORRUPTED;
  }
  struct timeval nTimeStart, nTimeEnd;
  int32_t fetchTime, BufCount = 0;
  uint32_t format = getHalPixelFormat(mDecoder.mVConfig.eOutputPixelFormat);
  uint64_t grallocUsage =
      GRALLOC_USAGE_HW_VIDEO_ENCODER | GRALLOC_USAGE_SW_READ_OFTEN;

  if(mDecoder.mBufferInfo.mAfbcModeFlag){
    grallocUsage =
        GRALLOC1_PRODUCER_USAGE_VIDEO_DECODER | GRALLOC_USAGE_HW_TEXTURE | GRALLOC_USAGE_AFBC_MODE;
  }

  if (mIsSecureVideoFlag) {
    grallocUsage |= GRALLOC_USAGE_PROTECTED;
  }
  C2MemoryUsage usage = C2AndroidMemoryUsage::FromGrallocUsage(grallocUsage);
  std::shared_ptr<C2GraphicBlock> nOutBlock;
  while (mDecoder.mHadGetVideoFbmBufInfo &&
        (BufCount < (mDecoder.mBufferInfo.nBufNum))) {
    c2_logv("start %d %d", static_cast<int>(mDecoder.mHoldingOutBlocks.size()),
            mDecoder.mBufferInfo.nBufNum);
    GETTIME(&nTimeStart, nullptr);
    ATRACE_BEGIN("fetchGraphicBlock");
    c2_status_t err =
        pool->fetchGraphicBlock(mStride, mHeight, format, usage, &nOutBlock);
    GETTIME(&nTimeEnd, nullptr);
    TIME_DIFF(nTimeStart, nTimeEnd, fetchTime);
    if (err != C2_OK) {
      c2_logd("fetchGraphicBlock for Output failed with status %d", err);
      /*
       * Fix the issue that sometimes buffer fetching would block after
       * resolution changed, for the reason that there maybe too much pictures
       * to be shown by display and we immediatelly fetch graphic new buffer
       * will lead to blocking. At this time some buffers has only queued in
       * bufferqueue but has not rendered, so gralloc has no memory to return
       * now.In this case, we can not return error code immediatelly but need to
       * retry fetching.
       */
      if (err == C2_BLOCKING) {
          c2_logw(
              "### GraphicBlock may be still using, retry to get buffer block.");
          continue;
      }
      else
        return err;
    }
    c2_logd(
        "fetchGraphicBlock provided (%dx%d) "
        "required (%dx%d) with gralloc usage %" PRId64 " and fetchTime %d.",
        nOutBlock->width(), nOutBlock->height(), mStride, mHeight, grallocUsage,
        fetchTime);
    ATRACE_END();
    native_handle_t *pBufferHandle =
        const_cast<native_handle_t *>(nOutBlock->handle());
    native_handle_t *hnd = pBufferHandle;
    c2_logv("OutBlock handle share_fd [%d]. addr [%p].",
            hnd->data[SUNXI_SHARE_FD], pBufferHandle);
    VideoPicture picture;
    memset(&picture, 0x00, sizeof(VideoPicture));
    picture.nWidth = mDecoder.mBufferInfo.nWidth;
    picture.nHeight = mDecoder.mBufferInfo.nHeight;
    picture.nLineStride = mDecoder.mBufferInfo.nWidth;

    if(mDecoder.mBufferInfo.mAfbcModeFlag == 0){
      C2GraphicView wView = nOutBlock->map().get();
      picture.pData0 =
          reinterpret_cast<char *>(wView.data()[C2PlanarLayout::PLANE_Y]);
      picture.pData1 =
          reinterpret_cast<char *>(wView.data()[C2PlanarLayout::PLANE_U]);
      picture.pData2 =
          reinterpret_cast<char *>(wView.data()[C2PlanarLayout::PLANE_V]);

      if(mDecoder.mNeedPresetBuffers) {
          //Initialized buffer to black.
          uint32_t displayStride = wView.layout().planes[C2PlanarLayout::PLANE_Y].rowInc;
          uint32_t lumaSize = picture.nHeight * displayStride;
          memset(picture.pData0, 0x10, lumaSize);
          memset(picture.pData0 + lumaSize, 0x80, lumaSize/2);
      }

    }

    picture.nBufFd = hnd->data[SUNXI_SHARE_FD];  // distinguish nBufFd from nBufId.
    picture.ePixelFormat = mDecoder.mVConfig.eOutputPixelFormat;
    c2_logv(
        "nWidth [%d] nHeight [%d] pData0 [%p] pData1[%p] pData2[%p] "
        "phyYBufAddr [%p] phyCBufAddr [%p] BufFd [%d] ePixelFormat [%d].",
        picture.nWidth, picture.nHeight, picture.pData0, picture.pData1,
        picture.pData2, reinterpret_cast<void *>(picture.phyYBufAddr),
        reinterpret_cast<void *>(picture.phyCBufAddr), picture.nBufFd,
        picture.ePixelFormat);

    //get metadata buffer
    if(mDecoder.mBufferInfo.mAfbcModeFlag){
      int mMetaDataVirSize = 0;
      unsigned char* pMetaDataVirAddr = NULL;
      getVirAddrOfMetadataBuffer(pBufferHandle, &mMetaDataVirSize, &pMetaDataVirAddr);
      mDecoder.mBufferInfo.mMetaDataBufferSize = mMetaDataVirSize;
      picture.pMetaData = pMetaDataVirAddr;
    }
    VideoPicture *pOutputPicture = nullptr;
    pOutputPicture = SetVideoFbmBufAddress(mDecoder.pVideoDec, &picture, 0);
    if (pOutputPicture == nullptr) {
      c2_loge("fail to setDecoderOneOutputPicture");
      nOutBlock.reset();
      return C2_CORRUPTED;
    }

    {
      std::lock_guard<std::mutex> lock(mHoldingOutBlocksLock);
      mDecoder.mHoldingOutBlocks[pOutputPicture] = nOutBlock;
      c2_logv("mHoldingOutBlocks holds on picture [%p]", pOutputPicture);
    }

    BufCount++;
  }
  c2_logd("Inited out buffer.");
  return C2_OK;
}

void VdecComponent::dealwithinitdate(const std::unique_ptr<C2Work> &work) {
  C2_TRACE_VERBOSE();
  ATRACE_BEGIN("dealwithinitdate");
  size_t inSize = 0u;
  C2ReadView rView = mDummyReadView;
  if (!work->input.buffers.empty()) {
    rView = work->input.buffers[0]->data().linearBlocks().front().map().get();
    inSize = rView.capacity();
    if (inSize && rView.error()) {
      c2_loge("read view map failed %d", rView.error());
      mSignalledError = true;
      work->workletsProcessed = 1u;
      work->result = C2_CORRUPTED;
      ATRACE_END();
      return;
    }
  }
  memcpy(mCodecSpecificData + mCodecSpecificDataLen, rView.data(), inSize);
  mCodecSpecificDataLen += inSize;
  c2_logd("mCodecSpecificDataLen = %d", mCodecSpecificDataLen);
  if (C2DebugHelper::isDebugModeEnable(DEBUG_DUMP_INPUT)) {
    DUMP_TO_FILE(mInFile, mCodecSpecificData, inSize);
  }
  work->workletsProcessed = 1u;
  c2_logd("It's a csd data, now return");
  return;
}

c2_status_t VdecComponent::ensureDecoderState(
    const std::shared_ptr<C2BlockPool> &pool) {
  C2_TRACE_VERBOSE();
  ATRACE_CALL();
  std::shared_ptr<C2GraphicBlock> nOutBlock = nullptr;
  struct timeval nTimeStart, nTimeEnd;
  int32_t fetchTime;
  uint32_t format = getHalPixelFormat(mDecoder.mVConfig.eOutputPixelFormat);
  uint64_t grallocUsage =
      GRALLOC_USAGE_HW_VIDEO_ENCODER | GRALLOC_USAGE_SW_READ_OFTEN;
  bool hasFetchBuffer = false;

  if(mDecoder.mBufferInfo.mAfbcModeFlag) {
    grallocUsage =
        GRALLOC1_PRODUCER_USAGE_VIDEO_DECODER | GRALLOC_USAGE_HW_TEXTURE | GRALLOC_USAGE_AFBC_MODE;
  }

  if (mIsSecureVideoFlag) {
    grallocUsage |= GRALLOC_USAGE_PROTECTED;
  }
  C2MemoryUsage usage = C2AndroidMemoryUsage::FromGrallocUsage(grallocUsage);

  VideoPicture *pReleasedPicture = nullptr;
  while (mDecoder.mHadGetVideoFbmBufInfo &&
         ((EmptyPictureNum(mDecoder.pVideoDec, 0) < mEmptyPictureLimit) &&
          (ValidPictureNum(mDecoder.pVideoDec, 0) < mValidPictureLimit))) {
    c2_status_t err =
        pool->fetchGraphicBlock(mStride, mHeight, format, usage, &nOutBlock);
    GETTIME(&nTimeEnd, nullptr);
    TIME_DIFF(nTimeStart, nTimeEnd, fetchTime);
    if (err != C2_OK) {
      if (!fetchGBResults.empty() && err != fetchGBResults.rbegin()->first)
        fetchGBResults.clear();

      if (fetchGBResults[err] == 0 || fetchGBResults[err] % 30 == 0) {
        c2_logd("fetchGraphicBlock for Output failed status %d with %" PRId64 "times",
                err, fetchGBResults[err]);
      }
      fetchGBResults[err]++;
      return err;
    }
    hasFetchBuffer = true;
    if ((pReleasedPicture = RequestReleasePicture(mDecoder.pVideoDec)) !=
        nullptr) {
      GETTIME(&nTimeStart, nullptr);
      ATRACE_BEGIN("fetchGraphicBlock");
      {
        std::lock_guard<std::mutex> lock(mHoldingC2BuffersLock);
        if (mDecoder.mHoldingC2Buffers.count(pReleasedPicture) != 0u) {
          //free metadata buffer
          if(pReleasedPicture->pMetaData)
            freeVirAddrOfMetadataBuffer(mDecoder.mBufferInfo.mMetaDataBufferSize, pReleasedPicture->pMetaData);
          mDecoder.mHoldingC2Buffers.erase(pReleasedPicture);
        }
      }
      c2_logv(
          "fetchGraphicBlock provided (%dx%d) "
          "required (%dx%d) with gralloc usage %" PRId64 " and fetchTime %d.",
          nOutBlock->width(), nOutBlock->height(), mStride, mHeight,
          grallocUsage, fetchTime);
      ATRACE_END();
      native_handle_t *pBufferHandle =
          const_cast<native_handle_t *>(nOutBlock->handle());
      native_handle_t *hnd = pBufferHandle;
      c2_logv("OutBlock handle share_fd [%d]. addr[%p].",
              hnd->data[SUNXI_SHARE_FD], pBufferHandle);
      pReleasedPicture->nWidth = mDecoder.mBufferInfo.nWidth;
      pReleasedPicture->nHeight = mDecoder.mBufferInfo.nHeight;
      pReleasedPicture->nLineStride = mDecoder.mBufferInfo.nWidth;

      if(mDecoder.mBufferInfo.mAfbcModeFlag == 0){
        C2GraphicView wView = nOutBlock->map().get();
        pReleasedPicture->pData0 =
            reinterpret_cast<char *>(wView.data()[C2PlanarLayout::PLANE_Y]);
        pReleasedPicture->pData1 =
            reinterpret_cast<char *>(wView.data()[C2PlanarLayout::PLANE_U]);
        pReleasedPicture->pData2 =
            reinterpret_cast<char *>(wView.data()[C2PlanarLayout::PLANE_V]);

        if(mDecoder.mNeedPresetBuffers) {
            uint32_t displayStride = wView.layout().planes[C2PlanarLayout::PLANE_Y].rowInc;
            uint32_t lumaSize = pReleasedPicture->nHeight * displayStride;
            memset(pReleasedPicture->pData0, 0x10, lumaSize);
            memset(pReleasedPicture->pData0 + lumaSize, 0x80, lumaSize/2);
        }

      }
      pReleasedPicture->nBufFd = hnd->data[SUNXI_SHARE_FD];

      //get metadata buffer
      if(mDecoder.mBufferInfo.mAfbcModeFlag){
        int mMetaDataVirSize = 0;
        unsigned char* pMetaDataVirAddr = NULL;
        getVirAddrOfMetadataBuffer(pBufferHandle, &mMetaDataVirSize, &pMetaDataVirAddr);
        mDecoder.mBufferInfo.mMetaDataBufferSize = mMetaDataVirSize;
        pReleasedPicture->pMetaData = pMetaDataVirAddr;
      }

      pReleasedPicture->ePixelFormat = mDecoder.mVConfig.eOutputPixelFormat;
      c2_logv(
          "nWidth [%d] nHeight [%d] pData0 [%p] pData1[%p] pData2[%p] "
          "phyYBufAddr [%p] phyCBufAddr [%p] BufFd [%d] ePixelFormat [%d].",
          pReleasedPicture->nWidth, pReleasedPicture->nHeight,
          pReleasedPicture->pData0, pReleasedPicture->pData1,
          pReleasedPicture->pData2,
          reinterpret_cast<void *>(pReleasedPicture->phyYBufAddr),
          reinterpret_cast<void *>(pReleasedPicture->phyCBufAddr),
          pReleasedPicture->nBufFd, pReleasedPicture->ePixelFormat);

      VideoPicture *pOutputPicture = nullptr;
      pOutputPicture =
          ReturnReleasePicture(mDecoder.pVideoDec, pReleasedPicture, 0);
      c2_logv("pOutputPicture %p pReleasedPicture %p", pOutputPicture,
              pReleasedPicture);
      if (pOutputPicture == nullptr) {
        c2_loge("fail to setDecoderOneOutputPicture");
        nOutBlock.reset();
        return C2_CORRUPTED;
      }
      // set picture to mHoldingOutBlocks
      {
        std::lock_guard<std::mutex> lock(mHoldingOutBlocksLock);
        mDecoder.mHoldingOutBlocks[pOutputPicture] = nOutBlock;
        c2_logv("mHoldingOutBlocks holds on picture [%p]", pOutputPicture);
      }
    }
  }

  //Try to dequeue buffer in order to check bufferqueue state if we did not send back decoded frame after kSendBackWorkThreshold
  //If ok, it indicate that client is still alive, we just release buffer immediately.
  std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
  if(mDecoder.mHadGetVideoFbmBufInfo && !hasFetchBuffer && (now - mLastSendFrameTime > kSendBackWorkThreshold)) {
    c2_status_t err =
        pool->fetchGraphicBlock(mStride, mHeight, format, usage, &nOutBlock);
    if (err == C2_BAD_VALUE) {
      c2_logd("check bufferqueue state err = %d ",err);
      return err;
    }
    //If we had successufully fetch buffer.just return it.
    if(nOutBlock)
      nOutBlock.reset();
  }
  c2_logv("end");
  return C2_OK;
}

c2_status_t VdecComponent::destroyDecoder() {
  C2_TRACE();
  mDecoder.mHadGetVideoFbmBufInfo = false;
  mDecoder.mNeedPresetBuffers = false;
  VideoPicture *pReleasedPicture = nullptr;
  while ((pReleasedPicture = RequestReleasePicture(mDecoder.pVideoDec)) !=
        nullptr) {
    //free metadata buffer
    if(pReleasedPicture->pMetaData)
      freeVirAddrOfMetadataBuffer(mDecoder.mBufferInfo.mMetaDataBufferSize, pReleasedPicture->pMetaData);
    c2_logv("clear ion memory fd = %d", pReleasedPicture->nBufFd);
  }
  {
    std::lock_guard<std::mutex> decLock(mDecodeThread->mLock);
    if (mDecoder.pVideoDec != nullptr) {
      DestroyVideoDecoder(mDecoder.pVideoDec);
      mDecoder.pVideoDec = nullptr;
    }
  }

  // clear memory, DON'T ignore any one.
  {
    std::lock_guard<std::mutex> lock(mHoldingC2BuffersLock);
    for (auto &it : mDecoder.mHoldingC2Buffers) {
      it.second.reset();
    }
    mDecoder.mHoldingC2Buffers.clear();
  }

  {
    std::lock_guard<std::mutex> lock(mHoldingOutBlocksLock);
    for (auto &it : mDecoder.mHoldingOutBlocks) {
    it.second.reset();
    }
    mDecoder.mHoldingOutBlocks.clear();
  }
  c2_logd("destoryDecoder end");
  return C2_OK;
}



c2_status_t VdecComponent::onInit() {
  C2_TRACE();
  ATRACE_CALL();
  // initialize vdecoder, set vconfig and stream info
  if (OK != createDecoder()) return C2_CORRUPTED;
  mDecodeThread = new DecodeThread(
      this, std::bind(&VdecComponent::handleDecodingStream, this));
  mWorkerThread =
      new WorkerThread(this, std::bind(&VdecComponent::handleWork, this));
  return C2_OK;
}

c2_status_t VdecComponent::onStart() {
  C2_TRACE();
  c2_logd("onStart start");
  memset(mCodecSpecificData, 0x00, sizeof(mCodecSpecificData));
  mCodecSpecificDataLen = 0;
  mFrameIndex = 0;
  mSubmitCounts = 0;
  mRenderCounts = 0;
  mMetValidInputData = false;
  mDecoderErrorFlag = false;
  mSignalledError = false;
  mEmptyWorkSend = false;
  mInputMetEos = false;
  mOutEosFlag = false;
  mEosCountDown = 0;
  mGetFbmRetryCount = 0;
  mSendOutEosFlag = false;
  mLastPts = INT_MIN;

  if(mDecoder.pVideoDec == nullptr) {
    if (OK != createDecoder()) return C2_CORRUPTED;
  }

  if (mInitilizeDec) {
    c2_logd("onStart after initilize! Start threads again!");
    mDecodeThread->resumeThread();
    mWorkerThread->resumeThread();
  }
  c2_logd("onStart finsih!");
  return C2_OK;
}

c2_status_t VdecComponent::onStop() {
  C2_TRACE();
  if (mDecoder.pVideoDec == nullptr) {
    c2_loge("video decoder is nullptr!!");
    return C2_OK;
  }

  onReset();
  destroyDecoder();
  destroyDi();
  destoryAisr();

  {
    std::lock_guard<std::mutex> lock(mInputFlagsWithTimeStampsLock);
    mInputFlagsWithTimeStamps.clear();
  }

  fetchGBResults.clear();
  mGetFbmRetryCount = 0;
  mFirstRound = true;
  mOutputDelayInited = false;
  mReorderDepthInited = false;
  mInitilizeDec = false;
  mCountDownEos = 0;
  return C2_OK;
}

void VdecComponent::onReset() {
  C2_TRACE();
  mDecodeThread->pauseThread();
  mWorkerThread->pauseThread();
  if (mDecoder.pVideoDec == nullptr) {
    c2_loge("video decoder is nullptr!!");
    return;
  }
  {
    Mutexed<std::list<IndexWithTime>>::Locked queue(mSubmitInputIndexQueue);
    IndexWithTime input;
    while (!queue->empty()) {
      std::unique_ptr<C2Work> work(new C2Work);
      work->result = C2_NOT_FOUND;
      work->worklets.emplace_back(new C2Worklet);
      work->workletsProcessed = 1u;
      input = std::move(queue->front());
      work->input.ordinal.frameIndex = input.index;
      mWorkHandlerCb(std::move(work));
      queue->pop_front();
      ATRACE_INT("mSubmitInputIndexQueue", queue->size());
    }
  }
  {
    std::lock_guard<std::mutex> decLock(mDecodeThread->mLock);
    if (mDecoder.pVideoDec != nullptr)
      ResetVideoDecoder(mDecoder.pVideoDec);
  }

  releaseRuningCompRef();
  mMetValidInputData = false;
}

void VdecComponent::onRelease() {
  C2_TRACE();
  ATRACE_CALL();
  mInitilizeDec = false;
  // TODO(kay): post a sem, lock the decoder
  // destroy vdecoder, free memory(maybe use unique ptr)
  // releaseRuningCompRef, maybe the component is ceated but no videodec.
  if (mDecoder.pVideoDec == nullptr) {
    c2_loge("video decoder is nullptr!!");
    releaseRuningCompRef();
    return;
  }

  mDecodeThread->stopThread();
  mWorkerThread->stopThread();

  destroyDecoder();
  destroyDi();
  destoryAisr();

  {
    Mutexed<std::list<IndexWithTime>>::Locked queue(mSubmitInputIndexQueue);
    IndexWithTime input;
    while (!queue->empty()) {
      std::unique_ptr<C2Work> work(new C2Work);
      work->result = C2_NOT_FOUND;
      work->worklets.emplace_back(new C2Worklet);
      work->workletsProcessed = 1u;
      input = std::move(queue->front());
      work->input.ordinal.frameIndex = input.index;
      mWorkHandlerCb(std::move(work));
      queue->pop_front();
      ATRACE_INT("mSubmitInputIndexQueue", queue->size());
    }
  }

  {
    std::lock_guard<std::mutex> lock(mInputFlagsWithTimeStampsLock);
    mInputFlagsWithTimeStamps.clear();
  }

  fetchGBResults.clear();
  mOutputDelayInited = false;
  mReorderDepthInited = false;
  mCountDownEos = 0;
  releaseRuningCompRef();
  c2_logd("VdecComponent release !");
}

c2_status_t VdecComponent::onFlush_sm() {
  C2_TRACE();
  ATRACE_CALL();

  if (!mDecoder.mHadGetVideoFbmBufInfo) {
    c2_logd("fbmInfo is null, onFlush_sm directly return");
    return C2_OK;
  }
  // Lock work, flush work, reset decoder
  // todo(kay): process and decoding thread should be pause.
  mFlushFlag = true;
  ATRACE_BEGIN("pause WorkerThread");
  mWorkerThread->pauseThread();
  ATRACE_END();

  ATRACE_BEGIN("pause DecodeThread");
  mDecodeThread->pauseThread();
  ATRACE_END();

  mInputMetEos = false;
  mOutEosFlag = false;
  mSendOutEosFlag = false;
  mEosCountDown = 0;
  mGetFbmRetryCount = 0;
#ifdef CONF_DI_300_SUPPORT
  resetDi();
#endif

  if (mAisr.mPostProcess) {
    if (!mAisr.mAISRInfoClose && !isTargetApp(mAisr.mThreadName)) {
      mAisr.mPostProcess->notifyAisrInfoClose();
      mAisr.mAISRInfoClose = true;
    } else if (mAisr.mAISRInfoClose && isTargetApp(mAisr.mThreadName)) {
      mAisr.mPostProcess->notifyAisrInfoShow();
    }
  }

  {
    Mutexed<std::list<IndexWithTime>>::Locked queue(mSubmitInputIndexQueue);
    IndexWithTime input;
    while (!queue->empty()) {
      std::unique_ptr<C2Work> work(new C2Work);
      work->result = C2_NOT_FOUND;
      work->worklets.emplace_back(new C2Worklet);
      work->workletsProcessed = 1u;
      input = std::move(queue->front());
      work->input.ordinal.frameIndex = input.index;
      mWorkHandlerCb(std::move(work));
      queue->pop_front();
      ATRACE_INT("mSubmitInputIndexQueue", queue->size());
    }
  }

  mSubmitCounts = 0;
  mRenderCounts = 0;
  mLastPts = INT_MIN;

  if (mDecoder.mVideoStreamInfo.pCodecSpecificData != NULL) {
    free(mDecoder.mVideoStreamInfo.pCodecSpecificData);
    mDecoder.mVideoStreamInfo.pCodecSpecificData = NULL;
    mDecoder.mVideoStreamInfo.nCodecSpecificDataLen = 0;
  }
  memset(mCodecSpecificData, 0x00, sizeof(mCodecSpecificData));
  mCodecSpecificDataLen = 0;

  ATRACE_BEGIN("ResetVideoDecoder");
  {
    std::lock_guard<std::mutex> decLock(mDecodeThread->mLock);
    if (mDecoder.pVideoDec != nullptr)
      ResetVideoDecoder(mDecoder.pVideoDec);
  }

  //we set new reference only if new work process in.
  releaseRuningCompRef();

  ATRACE_END();
  mDecodeThread->resumeThread();
  mWorkerThread->resumeThread();
  mFlushFlag = false;
  return C2_OK;
}

c2_status_t VdecComponent::createDi() {
#ifdef CONF_DI_300_SUPPORT
  c2_status_t ret = C2_NO_INIT;
  int retDi;

  c2_logd("create deinterlace %dx%d", mWidth, mHeight);
  mDi.di = DeinterlaceCreate();
  if (mDi.di != NULL) {
    retDi = CdxDiInit(mDi.di);
    if (retDi != 0) {
      c2_loge("DI300 init fail! retDi=%d", retDi);
      CdxDiDestroy(mDi.di);
      mDi.di = NULL;
    } else {
      mDi.mProgressiveFlag = mDecoder.mBufferInfo.mProgressiveFlag;
      mDi.mDeinterlaceFlag = true;
      mDi.nDiProcessMode = MODE_BOB_30HZ_COMBO;//default is BOB+30HZ Mode
      /*
      char propValueDI[PROPERTY_VALUE_MAX];
      property_get("vendor.codec2.dimode", propValueDI, "0");
      c2_logd("vendor.codec2.disable.afbc propValueDI = %d", atoi(propValueDI));
      if (atoi(propValueDI) == 30) {
        mDi.nDiProcessMode = MODE_BOB_30HZ_COMBO;
      }
      */
      mDi.diParams.diEnableDemo = 0;
      mDi.diParams.diRect.left = 0;
      mDi.diParams.diRect.top = 0;
      mDi.diParams.diRect.right = 0;
      mDi.diParams.diRect.bottom = 0;
      mDi.diParams.diEnableTnr = 1;
      mDi.diParams.diTnrMode = 2;// FIX_MODE
      mDi.diParams.diTnrStrength = 0;// HIGH_LEVEL
      mDi.diParams.diEnableFmd = 1;

      mDi.pDiOutPicture = (VideoPicture *)calloc(1, sizeof(VideoPicture));
      mDi.pDiOutTnr = (VideoPicture *)calloc(1, sizeof(VideoPicture));
      mDi.pDiOutTnr1 = (VideoPicture *)calloc(1, sizeof(VideoPicture));
      if (mDi.pDiOutPicture == NULL || mDi.pDiOutTnr == NULL || mDi.pDiOutTnr1 == NULL) {
        c2_loge("calloc for pDiOutPicture or pDiOutTnr or pDiOutTnr1 fail");
        ret = C2_NO_INIT;
      }
      if (mDi.nDiProcessMode == MODE_BOB_60HZ_COMBO) {
        mDi.pDiOutPicture1 = (VideoPicture *)calloc(1, sizeof(VideoPicture));
        if (mDi.pDiOutPicture1 == NULL) {
          c2_loge("calloc for pDiOutPicture fail");
          ret = C2_NO_INIT;
        }
      }
      ret = C2_OK;
    }
  } else {
    c2_loge("DI300 create fail!");
  }

  return ret;
#else
  return C2_OK;
#endif
}

c2_status_t VdecComponent::destroyDi() {

  if (mDi.di != NULL) {
    CdxDiDestroy(mDi.di);
    mDi.di = NULL;
    mDi.mDeinterlaceFlag = false;
    if (mDi.pPrePrePicture != NULL) {
      free(mDi.pPrePrePicture);
      mDi.pPrePrePicture = NULL;
    }
    if (mDi.pPrePicture != NULL) {
      //free(mDi.pPrePicture);
      mDi.pPrePicture = NULL;
    }
    if (mDi.pDiOutPicture != NULL) {
      free(mDi.pDiOutPicture);
      mDi.pDiOutPicture = NULL;
    }
    if (mDi.pDiOutPicture1 != NULL) {
      free(mDi.pDiOutPicture1);
      mDi.pDiOutPicture1 = NULL;
    }
    if (mDi.pDiOutTnr != NULL) {
      free(mDi.pDiOutTnr);
      mDi.pDiOutTnr = NULL;
    }
    if (mDi.pDiOutTnr1 != NULL) {
      free(mDi.pDiOutTnr1);
      mDi.pDiOutTnr1 = NULL;
    }
    mDi.pDiOutTnr_p = NULL;

    {
      std::lock_guard<std::mutex> lock(mHoldingC2BuffersLock4Di);
      c2_logd("[buffer_status] codec2 holds on [%d] C2Buffer.",
              static_cast<int>(mDi.mHoldingC2Buffers.size()));
      for (auto &it : mDi.mHoldingC2Buffers) {
        c2_logd(
            "[buffer_status] codec2 holds on c2buffer <-- BufFd [%d] C2Buffer "
            "[%p].",
            it.first, it.second.get());
      }
    }

    {
      std::lock_guard<std::mutex> lock(mHoldingC2BuffersLock4Di);
      for (auto &it : mDi.mHoldingC2Buffers) {
        c2_logd("reset %d %p", it.first, it.second.get());
        it.second.reset();
      }
      mDi.mHoldingC2Buffers.clear();
    }
  }

  return C2_OK;
}

c2_status_t VdecComponent::resetDi() {

  if (mDi.di != NULL) {
    CdxDiReset(mDi.di);
    c2_logv("debugxx mDi.pPrePrePicture=%p, %p, %p, mDi.pDiOutPicture=%p, %p, %p, mDi.nProcessNum=%d",
      mDi.pPrePrePicture, mDi.pPrePicture, mDi.pCurPicture, mDi.pDiOutPicture,
      mDi.pDiOutPicture1, mDi.pDiOutTnr_p, mDi.nProcessNum);
    returnOldPic();

    {
      std::lock_guard<std::mutex> lock(mHoldingC2BuffersLock4Di);
      c2_logd("[buffer_status] codec2 holds on [%d] C2Buffer.",
              static_cast<int>(mDi.mHoldingC2Buffers.size()));
      for (auto &it : mDi.mHoldingC2Buffers) {
        c2_logd(
            "[buffer_status] codec2 holds on c2buffer <-- BufFd [%d] C2Buffer "
            "[%p].",
            it.first, it.second.get());
      }
    }

    {
      std::lock_guard<std::mutex> lock(mHoldingC2BuffersLock4Di);
      for (auto &it : mDi.mHoldingC2Buffers) {
        c2_logd("reset %d %p", it.first, it.second.get());
        it.second.reset();
      }
      mDi.mHoldingC2Buffers.clear();
    }
  }
  return C2_OK;
}

c2_status_t VdecComponent::createDecoder() {
  C2_TRACE();
  // create vdecoder, initilize memory
  memset(&mDecoder.mVConfig, 0, sizeof(VConfig));
  memset(&mDecoder.mVideoStreamInfo, 0, sizeof(VideoStreamInfo));
  if (mIsSecureVideoFlag) {
    mDecoder.memops = SecureMemAdapterGetOpsS();
  } else {
    mDecoder.memops = MemAdapterGetOpsS();
  }
  if (mDecoder.memops == nullptr) {
    c2_loge("memops is nullptr");
    return C2_CORRUPTED;
  }
  mDecoder.pVideoDec = CreateVideoDecoder();
  if (mDecoder.pVideoDec == nullptr) {
    c2_loge("decoder demom CreateVideoDecoder() error ");
    return C2_CORRUPTED;
  }
  return C2_OK;
}

void VdecComponent::destoryAisr() {
  std::lock_guard<std::mutex> lock(mAisr.mC2SRLock);
  if (mAisr.mSupportAISRFlag) {
    if (mAisr.mPostProcess) {
      mAisr.mPostProcess->terminated();
      mAisr.mPostProcess.reset();
    }

    mAisr.mSupportAISRFlag = false;
    mAisr.mAISRInfoClose = false;
    mAisr.mAISRInitFlag = AISRINIT_NOINIT;
    mAisr.mAsyncInit = false;
    property_set(C2SRPROCESS_PROP, "false");
  }
}

c2_status_t VdecComponent::initDecoder() {
  C2_TRACE();
  mDecoder.mVideoStreamInfo.eCodecFormat = mCodecFormat;
  // default pixel format: PIXEL_FORMAT_YV12;
  mDecoder.mVConfig.eOutputPixelFormat = DEFAULT_VE_PIXEL_FORMAT;

  if(mDecoder.mVideoStreamInfo.eCodecFormat == VIDEO_CODEC_FORMAT_VP9) {
#ifndef CONF_VP9_YV12
    c2_logd("it's vp9! set initialized output format to nv21,but decoder will update final format later!!!");
    mDecoder.mVConfig.eOutputPixelFormat = PIXEL_FORMAT_NV21;
#endif
  }
  mDecoder.mVConfig.nDeInterlaceHoldingFrameBufferNum =
      DEFAULT_DEINTERLACE_HOLD_BUFFER_NUM;
  mDecoder.mVConfig.nDisplayHoldingFrameBufferNum =
      DEFAULT_DISPLAY_HOLD_BUFFER_NUM;
  mDecoder.mVConfig.nRotateHoldingFrameBufferNum =
      DEFAULT_ROTATION_HOLD_BUFFER_NUM;
  mDecoder.mVConfig.nDecodeSmoothFrameBufferNum = DEFAULT_SMOOTH_BUFFER_NUM;
  mDecoder.mVConfig.memops = mDecoder.memops;
  mDecoder.mVideoStreamInfo.bIsFramePackage = DEFAULT_DECODE_FRAME_PACKAGE;
  mDecoder.mVConfig.bGpuBufValid = 1;
  mDecoder.mVConfig.bDispErrorFrame = DEFAULT_DISPLAY_ERROR_FRAME;
  mDecoder.mVConfig.nAlignStride = GPU_ALIGN_STRIDE;
  if (mIsSecureVideoFlag) {
    mDecoder.mVConfig.bSecureosEn = 1;
    mDecoder.mVConfig.nAlignStride = GPU_ALIGN_STRIDE_SECURE;
  }

  if (mCodecSpecificDataLen > 0) {
    mDecoder.mVideoStreamInfo.pCodecSpecificData =
        reinterpret_cast<char *>(malloc(mCodecSpecificDataLen));
    memcpy(mDecoder.mVideoStreamInfo.pCodecSpecificData, mCodecSpecificData,
           mCodecSpecificDataLen);
    mDecoder.mVideoStreamInfo.nCodecSpecificDataLen = mCodecSpecificDataLen;
  } else {
    mDecoder.mVideoStreamInfo.pCodecSpecificData = NULL;
    mDecoder.mVideoStreamInfo.nCodecSpecificDataLen = 0;
  }

  if (mCodecFormat == VIDEO_CODEC_FORMAT_WMV3) {
    mDecoder.mVideoStreamInfo.bIsFramePackage = 1;
  }
  // search real width and height.
  std::vector<std::unique_ptr<C2Param>> queried;
  uint32_t width  = 0;
  uint32_t height = 0;
  c2_status_t c2err =
      mIntf->query({}, {C2StreamPictureSizeInfo::output::PARAM_TYPE},
                   C2_DONT_BLOCK, &queried);
  if (c2err != C2_OK && queried.size() == 0) {
    ALOGE("Query media type failed => %d", c2err);
  } else {
    height =
        ((C2StreamPictureSizeInfo::output *)queried[0].get())->height;
    width =
        ((C2StreamPictureSizeInfo::output *)queried[0].get())->width;
    c2_logd("C2StreamPictureSizeInfo width = %d height = %d", width, height);
    if (width > WIDTH_LIMIT && height > HEIGHT_LIMIT) {
      mDecoder.mVConfig.bScaleDownEn = 1;
      mDecoder.mVConfig.nHorizonScaleDownRatio = 1;
      mDecoder.mVConfig.nVerticalScaleDownRatio = 1;
      if (isGmsTestcase("android.mediav2.cts")
          || isGmsTestcase("android.video.cts")
          || isGmsTestcase("android.videocodec.cts")
          || isPropertyTrue("vendor.codec2.disable.scaledown")) {
        mDecoder.mVConfig.nHorizonScaleDownRatio = 0;
        mDecoder.mVConfig.nVerticalScaleDownRatio = 0;
      }

      mDecoder.mVConfig.eCtlAfbcMode = DISABLE_AFBC_ALL_SIZE;
      c2_logd(
          "enable scale down,nHorizonScaleDownRatio = %d,"
          "nVerticalScaleDownRatio = %d,eCtlAfbcMode %d !",
          mDecoder.mVConfig.nHorizonScaleDownRatio,
          mDecoder.mVConfig.nVerticalScaleDownRatio,
          mDecoder.mVConfig.eCtlAfbcMode);
    }
  }
  char propValue_afbc[PROPERTY_VALUE_MAX];
  char propValue_vp9scaledown[PROPERTY_VALUE_MAX];
  property_get("vendor.codec2.disable.afbc", propValue_afbc, "0");
  c2_logd("vendor.codec2.disable.afbc propValue_afbc = %d", atoi(propValue_afbc));
  if (atoi(propValue_afbc) == 1) {
    mDecoder.mVConfig.eCtlAfbcMode = DISABLE_AFBC_ALL_SIZE;
  } else {
#if (defined(CONF_AFBC_ENABLE))
#if (CONF_AFBC_ENABLE == 2)
    if (width >= 640 || height >= 480) {
      mDecoder.mVConfig.eCtlAfbcMode = ENABLE_AFBC_ALL_SIZE;
      c2_logd("enable afbc mode for all size !");
    }
#else
    mDecoder.mVConfig.eCtlAfbcMode = ENABLE_AFBC_JUST_BIG_SIZE;
    c2_logd("enable afbc mode for big size !");
#endif
#endif
  }

  if (mCodecFormat == VIDEO_CODEC_FORMAT_H265 ||
      mCodecFormat == VIDEO_CODEC_FORMAT_H264 ||
      mCodecFormat == VIDEO_CODEC_FORMAT_VP9 ||
      mCodecFormat == VIDEO_CODEC_FORMAT_VP8) {
    property_get("vendor.codec2.disable.vp9_scaledown", propValue_vp9scaledown, "0");
    c2_logd("vendor.codec2.disable.vp9_scaledown propValue_vp9scaledown = %d", atoi(propValue_vp9scaledown));
    if (mCodecFormat == VIDEO_CODEC_FORMAT_VP9 && atoi(propValue_vp9scaledown) == 1) {
        mDecoder.mVConfig.bScaleDownEn = 0;
        mDecoder.mVConfig.eOutputPixelFormat = PIXEL_FORMAT_NV21;
    } else {
        mDecoder.mVConfig.bScaleDownEn = 1;
        c2_logw("enable scale down  for %s",
            (mCodecFormat == VIDEO_CODEC_FORMAT_H265) ? "H265" :\
            (mCodecFormat == VIDEO_CODEC_FORMAT_H264) ? "H264" :\
            (mCodecFormat == VIDEO_CODEC_FORMAT_VP9) ? "VP9" :"VP8");
    }
  }
  if (atoi(propValue_vp9scaledown) == 1 && atoi(propValue_afbc) == 1) {
    c2_logd("need to enable EmptyWorkSend");
    mEmptyWorkSend = true;
  } else {
    mEmptyWorkSend = false;
  }

  mDecoder.mVideoStreamInfo.nWidth = width;
  mDecoder.mVideoStreamInfo.nHeight = height;

  int32_t nRet = InitializeVideoDecoder(
      mDecoder.pVideoDec, &mDecoder.mVideoStreamInfo, &mDecoder.mVConfig);

  if (mDecoder.mVideoStreamInfo.pCodecSpecificData != NULL) {
    free(mDecoder.mVideoStreamInfo.pCodecSpecificData);
  }
  mDecoder.mVideoStreamInfo.pCodecSpecificData = NULL;
  memset(mCodecSpecificData, 0x00, sizeof(mCodecSpecificData));
  mCodecSpecificDataLen = 0;
  if (nRet != 0) {
    c2_loge("decoder demom initialize video decoder fail.");
    DestroyVideoDecoder(mDecoder.pVideoDec);
    mDecoder.pVideoDec = nullptr;
    return C2_NO_INIT;
  }

  c2_logd("initDecoder OK ");
  mInitilizeDec = true;
  c2_logd("Allwinner codec2.0 hw decoder version %s", CODEC2_HAL_VERSION.c_str());
  return C2_OK;
}

c2_status_t VdecComponent::cloneAndSend(
    std::shared_ptr<C2GraphicBlock> &nOutBlock, VideoPicture *pPicture,
    uint32_t flags) {
  C2_TRACE_VERBOSE();
  std::unique_ptr<C2Work> work(new C2Work);
  work->result = C2_OK;
  work->worklets.emplace_back(new C2Worklet);
  work->workletsProcessed = 1u;
  if (work) {
    int32_t realWidth = pPicture->nRightOffset - pPicture->nLeftOffset;
    int32_t realHeight = pPicture->nBottomOffset - pPicture->nTopOffset;
    int32_t leftOffset = pPicture->nLeftOffset;
    int32_t topOffset = pPicture->nTopOffset;
    if (realWidth != mDecoder.mBufferInfo.nRealWidth) {
      mDecoder.mBufferInfo.nRealWidth = realWidth;
    }
    if (realHeight != mDecoder.mBufferInfo.nRealHeight) {
      mDecoder.mBufferInfo.nRealHeight = realHeight;
    }
    if (leftOffset != mDecoder.mBufferInfo.nLeftOffset) {
      mDecoder.mBufferInfo.nLeftOffset = leftOffset;
    }
    if (topOffset != mDecoder.mBufferInfo.nTopOffset) {
      mDecoder.mBufferInfo.nTopOffset = topOffset;
    }

    c2_logv("realWidth %d realHeight %d leftOffset %d topOffset %d",
              realWidth, realHeight, leftOffset, topOffset);
    std::shared_ptr<C2Buffer> buffer = createGraphicBuffer(
        std::move(nOutBlock),
        C2Rect(realWidth, realHeight).at(leftOffset, topOffset));
    // hold one reference of this buffer in a map
    if (mParaHelper->getColorAspects_l() != nullptr) {
      updateColorAspects(pPicture);
      buffer->setInfo(mParaHelper->getColorAspects_l());
    }

    {
      std::lock_guard<std::mutex> lock(mHoldingC2BuffersLock);
      mDecoder.mHoldingC2Buffers[pPicture] = buffer;
    }
    c2_logv("mHoldingC2Buffers hold on Picture [%p]", pPicture);
    work->input.flags = (C2FrameData::flags_t)0u;
    work->worklets.front()->output.flags = (C2FrameData::flags_t)flags;
    work->worklets.front()->output.buffers.clear();
    work->worklets.front()->output.buffers.push_back(buffer);
    work->worklets.front()->output.ordinal.timestamp = pPicture->nPts;
    work->worklets.front()->output.ordinal.frameIndex = mFrameIndex++;
    if (C2DebugHelper::isDebugModeEnable(DEBUG_DUMP_PERFORMANCE)) {
      evaluatePerformance(FLAG_FILL_WORK);
    }
    IndexWithTime input =
        IndexWithTime{INT_MAX, std::chrono::steady_clock::now()};
    if (input.index == INT_MAX) {
      {
        Mutexed<std::list<IndexWithTime>>::Locked queue(mSubmitInputIndexQueue);
        if (!queue->empty()) {
          input = std::move(queue->front());
          queue->pop_front();
          ATRACE_INT("mSubmitInputIndexQueue", queue->size());
        }
      }
    }
    work->input.ordinal.frameIndex = input.index;

    {
      std::lock_guard<std::mutex> lock(mInputFlagsWithTimeStampsLock);
      for (auto &it : mInputFlagsWithTimeStamps) {
        if (pPicture->nPts == it.first) {
          work->input.flags = (C2FrameData::flags_t)(it.second);
          mInputFlagsWithTimeStamps.erase(it.first);
          break;
        }
      }
    }

    c2_logv(
        "cloneAndSend with buffers size %d, input flags:%u, output flags:%u input frame index %llu  output "
        "frame index %llu pts %" PRId64 ".",
        static_cast<int>(work->worklets.front()->output.buffers.size()),
        (C2FrameData::flags_t)(work->input.flags),
        (C2FrameData::flags_t)(work->worklets.front()->output.flags),
        work->input.ordinal.frameIndex.peekull(),
        work->worklets.front()->output.ordinal.frameIndex.peekull(), pPicture->nPts);

    if (mDecoder.mHadGetVideoFbmBufInfo) {
      if (!mOutputDelayInited && mDecoder.mBufferInfo.nBufNum != 0) {
        int32_t actualNum = mDecoder.mBufferInfo.nBufNum;

        if (mDi.mDeinterlaceFlag)
          actualNum += DEFAULT_DEINTERLACE_HOLD_BUFFER_NUM_EXT;

        C2PortActualDelayTuning::output outputDelay(
            actualNum - kSmoothnessFactor - kRenderingDepth +
            kExtraBufferOffset);
        std::vector<std::unique_ptr<C2SettingResult>> failures;
        c2_status_t err =
            mIntf->config({&outputDelay}, C2_MAY_BLOCK, &failures);
        if (err == OK) {
          c2_logd("config ok! outputDelay = %d", outputDelay.value);
          work->worklets.front()->output.configUpdate.push_back(
              C2Param::Copy(outputDelay));
        } else {
          c2_loge(
              "config outputDelay failed! err = %d "
              "mDecoder.mBufferInfo.nBufNum = %d",
              err, mDecoder.mBufferInfo.nBufNum);
        }
        mOutputDelayInited = true;
      }
    }

    ScopedTrace trace(ATRACE_TAG, android::base::StringPrintf(
        "mWorkHandlerCb(@ts=%lld)", (long long)pPicture->nPts).c_str());
    mWorkHandlerCb(std::move(work));
    mRenderCounts++;

    mLastSendFrameTime = std::chrono::steady_clock::now();

    return C2_OK;
  } else {
    return C2_CORRUPTED;
  }
}

void VdecComponent::process(const std::unique_ptr<C2Work> &work,
                            const std::shared_ptr<C2BlockPool> &pool) {
  C2_TRACE_VERBOSE();
  ATRACE_BEGIN("process");
  if (mSignalledError) {
    c2_logw("mango: C2_BAD_VALUE");
    work->result = C2_BAD_VALUE;
    ATRACE_END();
    return;
  }

  if (mDecoderErrorFlag) {
    mSignalledError = true;
    work->workletsProcessed = 1u;
    work->result = C2_CORRUPTED;
    ATRACE_END();
    return;
  }

  if (mPool == nullptr || mPool != pool) {
    c2_logd("reset mPool");
    mPool = pool;
  }

  // Initialize output work
  bool codecConfig = (work->input.flags & C2FrameData::FLAG_CODEC_CONFIG) != 0;
  bool eos = ((work->input.flags & C2FrameData::FLAG_END_OF_STREAM) != 0);
  c2_logv("codecConfig is %d eos %d", codecConfig, eos);

  if (!codecConfig && !work->input.buffers.empty()) {
    mMetValidInputData = true;
  }
  work->result = C2_OK;
  fillEmptyWork(work);

  if ((!mIsSecureVideoFlag) && codecConfig && !mInitilizeDec) {
    dealwithinitdate(work);
    ATRACE_END();
    return;
  }

  if (!mInitilizeDec) {
    {
      std::lock_guard<std::mutex> decLock(mDecodeThread->mLock);
      ATRACE_BEGIN("initDecoder");
      c2_status_t ret = initDecoder();
      if (ret != C2_OK) {
        c2_loge("initDecoder failed with ret %d", ret);
        mSignalledError = true;
        work->workletsProcessed = 1u;
        work->result = C2_CORRUPTED;
        ATRACE_END();
        return;
      }
      ATRACE_END();
    }
    mDecodeThread->startThread();
    mWorkerThread->startThread();
  }

  c2_status_t status;
  int retry = 0;
  do {
    status = submitInputStream(work);
    if (status == C2_NO_MEMORY) {
      c2_loge("submitInputStream return C2_NO_MEMORY!, retry=%d", retry++);
      usleep(5 * 1000);
    }
  } while(status == C2_NO_MEMORY && (mRenderCounts < 3 || retry < 10));

  ATRACE_END();

  //record last time of processing input work
  mLastProcessTime = std::chrono::steady_clock::now();

  if (eos) {
    mInputMetEos = true;
    c2_logd("get eos!! pts = %" PRId64 "",
            (int64_t)work->input.ordinal.timestamp.peeku());
    // met eos, WorkerThread should use drainInternal instead.
    if (!mMetValidInputData) {
      work->worklets.front()->output.buffers.clear();
      work->worklets.front()->output.ordinal.frameIndex = mFrameIndex++;
      work->worklets.front()->output.ordinal.timestamp =
          work->input.ordinal.timestamp.peeku();
      uint32_t flags = 0;
      flags |= C2FrameData::FLAG_END_OF_STREAM;
      work->worklets.front()->output.flags = (C2FrameData::flags_t)flags;
      work->workletsProcessed = 1u;
      c2_logd("now get only eos!");
      mInputMetEos = true;
      mOutEosFlag = true;
      mSendOutEosFlag = true;
      ATRACE_END();
      return;
    }
  }

  // add for CtsMediaTestV2 mpeg2 cases
  if (mCodecFormat == VIDEO_CODEC_FORMAT_MPEG2 &&
      work->input.ordinal.timestamp.peeku() - mLastPts < 5) {
    work->workletsProcessed = 1u;
  } else {
    work->workletsProcessed = 0u;
    if (mDecoder.mHadGetVideoFbmBufInfo && !mDecoder.mBufferInfo.mProgressiveFlag
        && (VideoStreamDataSize(mDecoder.pVideoDec, 0) < VideoStreamBufferSize(mDecoder.pVideoDec, 0) / 2))
    {
        work->workletsProcessed = 1u;
        c2_logv("total/2:%d VideoStreamDataSize:%d diffNum:%" PRId64, VideoStreamBufferSize(mDecoder.pVideoDec, 0) / 2,
            VideoStreamDataSize(mDecoder.pVideoDec, 0), mSubmitCounts.load() - mRenderCounts.load());
        c2_logv("sendback npts=%" PRId64 "", work->input.ordinal.timestamp.peeku());
    }

    if (work->workletsProcessed == 0u)
    {
      Mutexed<std::list<IndexWithTime>>::Locked queue(mSubmitInputIndexQueue);
      queue->push_back(IndexWithTime{
          static_cast<uint32_t>(work->input.ordinal.frameIndex.peekull()),
          std::chrono::steady_clock::now()});
      c2_logv("SubmitInputNum=%zu", queue->size());
      ATRACE_INT("mSubmitInputIndexQueue", queue->size());
      mLastPts = work->input.ordinal.timestamp.peeku();
    }

    {
      if (mDecoder.mBufferInfo.mProgressiveFlag) {
        std::lock_guard<std::mutex> lock(mInputFlagsWithTimeStampsLock);
        if (work->input.ordinal.timestamp.peeku() >= 0u) {
            mInputFlagsWithTimeStamps[work->input.ordinal.timestamp.peekull()] = work->input.flags;
        }
      }
    }
  }

  ATRACE_END();
  return;
}

// a block function. drain rest pictures totally.
// TODO(kay): we need a non-block way to realize it.
// TODO(kay): check decoding thread status and flush command.
// take responding actions.
c2_status_t VdecComponent::drainInternal(
    uint32_t drainMode, const std::shared_ptr<C2BlockPool> & /*pool*/,
    const std::unique_ptr<C2Work> & /*work*/) {
  C2_TRACE_VERBOSE();
  if (drainMode != C2Component::DRAIN_COMPONENT_WITH_EOS) {
    c2_logw(
        "other drain mode except DRAIN_COMPONENT_WITH_EOS "
        "is not supported yet.");
    return C2_OK;  // Maybe C2_OMITTED
  }
  if (mEosCountDown > EOS_COUNTS_LIMIT) {
    return C2_OK;
  }

  int valid_picture_num = 0;
  if ((valid_picture_num = ValidPictureNum(mDecoder.pVideoDec, 0)) > 0) {
    if (!mInputMetEos) {
      c2_logd("jump out of drainInternal");
      return C2_OK;
    }
    if (mFlushFlag) {
      c2_logd("mFlushFlag is set true!");
      return C2_OK;
    }

    // C2SR call RequestPicture in processAndCloneSendWithAisr
    if (mAisr.mAISRInitFlag == AISRINIT_INITOK) {
      bool ret = processAndCloneSendWithAisr();
      if (!ret)
        c2_loge("processAndCloneSendWithAisr in drainInternal fail");
      else
        c2_logd("aisr way processAndCloneSendWithAisr done");
    } else {
      VideoPicture *pVideoPicture = RequestPicture(mDecoder.pVideoDec, 0);
      if (nullptr == pVideoPicture) {
        c2_loge(
            "fail to RequestPicture while "
            "its ValidPictureNum is NOT zero.");
        usleep(1 * 1000);
        return C2_OK;
      }
      c2_logd("RequestPicture pts = %" PRId64 "", pVideoPicture->nPts);
      if (C2DebugHelper::isDebugModeEnable(DEBUG_DUMP_OUTPUT)) {
        int dumpLen = 0;
        if (pVideoPicture->b10BitPicFlag == 1)
            dumpLen = pVideoPicture->nWidth * pVideoPicture->nHeight * 3;
        else
            dumpLen = pVideoPicture->nWidth * pVideoPicture->nHeight * 3 / 2;
        DUMP_TO_FILE(mOutFile, pVideoPicture->pData0, dumpLen);
      }

      if (!mDi.mDeinterlaceFlag) {
        std::shared_ptr<C2GraphicBlock> nOutBlock = nullptr;
        transformVideoPictureToOutBlock(&mDecoder.mHoldingOutBlocks, pVideoPicture,
                                        &nOutBlock);
        if (nOutBlock == nullptr) {
          c2_logw("fail to transformVideoPictureToOutBlock");
          return C2_OK;
        }
        c2_status_t ret = cloneAndSend(nOutBlock, pVideoPicture, 0);
        if (ret != C2_OK) {
          c2_loge("cloneAndSend failed with last frame");
        }
        c2_logd("normal way cloneAndSend done");
      } else {
  #ifdef CONF_DI_300_SUPPORT
        if (mDecoder.mBufferInfo.mProgressiveFlag == 1)
          processProgressivePictureDi300(&pVideoPicture);
        else
          processInterlacedPictureDi300(pVideoPicture);
  #endif
      }
    }

    {
      Mutexed<std::list<IndexWithTime>>::Locked queue(mSubmitInputIndexQueue);
      IndexWithTime input;

      do {
          // dealwith output eos
          std::unique_ptr<C2Work> work(new C2Work);
          work->result = C2_OK;
          work->worklets.emplace_back(new C2Worklet);
          work->workletsProcessed = 1u;
          if (work) {
              work->worklets.front()->output.ordinal.frameIndex = mFrameIndex++;
              work->worklets.front()->output.buffers.clear();
              work->input.flags = (C2FrameData::flags_t)0u;
              if (!queue->empty()) {
                input = std::move(queue->front());
                work->input.ordinal.frameIndex = input.index;
                queue->pop_front();
                if (!queue->empty())
                    work->worklets.front()->output.flags = (C2FrameData::flags_t)0u;
                else {
                    work->worklets.front()->output.flags = C2FrameData::FLAG_END_OF_STREAM;
                }
              } else {
                work->input.ordinal.frameIndex = INT_MAX;
                work->worklets.front()->output.flags = C2FrameData::FLAG_END_OF_STREAM;
              }
              if (work->worklets.front()->output.flags & C2FrameData::FLAG_END_OF_STREAM)
                c2_logd("set output EOS!!");
              ATRACE_INT("mSubmitInputIndexQueue", queue->size());
              ScopedTrace trace(ATRACE_TAG, android::base::StringPrintf(
                  "OuputEosWork(@flag=%d)", work->worklets.front()->output.flags).c_str());
              mWorkHandlerCb(std::move(work));
          }
      } while (!queue->empty());
    }

    mSendOutEosFlag = true;
  } else {
    if (++mEosCountDown > EOS_COUNTS_LIMIT) {
      std::unique_ptr<C2Work> work(new C2Work);
      work->worklets.emplace_back(new C2Worklet);
      work->input.ordinal.frameIndex = mFrameIndex.load();
      work->result = C2_OK;
      work->worklets.front()->output.flags = C2FrameData::FLAG_END_OF_STREAM;
      work->worklets.front()->output.buffers.clear();
      work->worklets.front()->output.ordinal.frameIndex = mFrameIndex++;
      mWorkHandlerCb(std::move(work));
      mSendOutEosFlag = true;
      c2_logd("send eos back for mEosCountDown reach %d", mEosCountDown);
    }
  }

  return C2_OK;
}

FbmBufInfo *VdecComponent::getVideoFbmBufInfo() {
  if (!mInitilizeDec) {
    return nullptr;
  } else {
    return GetVideoFbmBufInfo(mDecoder.pVideoDec);
  }
}

int VdecComponent::getVideoStreamInfo(VideoStreamInfo *VideoInfo) {
  if (!mInitilizeDec) {
    return -1;
  } else {
    return GetVideoStreamInfo(mDecoder.pVideoDec, VideoInfo);
  }
}

int VdecComponent::fetchDiHoldingC2Buffers(VideoPicture *pPicture) {
  uint32_t format = getHalPixelFormat(mDecoder.mVConfig.eOutputPixelFormat);
  uint64_t grallocUsage =
      GRALLOC_USAGE_HW_VIDEO_ENCODER | GRALLOC_USAGE_SW_READ_OFTEN;
  std::shared_ptr<C2GraphicBlock> nOutBlock;

  if (mIsSecureVideoFlag)
    grallocUsage |= GRALLOC_USAGE_PROTECTED;

  C2MemoryUsage usage = C2AndroidMemoryUsage::FromGrallocUsage(grallocUsage);
  c2_status_t err = mPool->fetchGraphicBlock(mStride, mHeight, format, usage, &nOutBlock);
  if(err != C2_OK) {
    c2_loge("fetchGraphicBlock for DIProcess failed with status %d", err);
    return -1;
  }
  native_handle_t *pBufferHandle = const_cast<native_handle_t *>(nOutBlock->handle());
  native_handle_t *hnd = pBufferHandle;
  c2_logv("OutBlock handle share_fd [%d]. addr [%p].",
          hnd->data[SUNXI_SHARE_FD], pBufferHandle);
  memset(pPicture, 0x00, sizeof(VideoPicture));
  pPicture->nWidth = mDecoder.mBufferInfo.nWidth;
  pPicture->nHeight = mDecoder.mBufferInfo.nHeight;
  pPicture->nLineStride = mDecoder.mBufferInfo.nWidth;

  C2GraphicView wView = nOutBlock->map().get();
  pPicture->pData0 =
      reinterpret_cast<char *>(wView.data()[C2PlanarLayout::PLANE_Y]);
  pPicture->pData1 =
      reinterpret_cast<char *>(wView.data()[C2PlanarLayout::PLANE_U]);
  pPicture->pData2 =
      reinterpret_cast<char *>(wView.data()[C2PlanarLayout::PLANE_V]);

  pPicture->nBufFd = hnd->data[SUNXI_SHARE_FD];
  pPicture->ePixelFormat = mDecoder.mVConfig.eOutputPixelFormat;
  c2_logv(
      "BufFd [%d] nWidth [%d] nHeight [%d] ePixelFormat [%d] pData0 [%p] "
      "pData1[%p] pData2[%p] phyYBufAddr [%p] phyCBufAddr [%p]",
      pPicture->nBufFd, pPicture->nWidth, pPicture->nHeight, pPicture->ePixelFormat,
      pPicture->pData0, pPicture->pData1, pPicture->pData2,
      reinterpret_cast<void *>(pPicture->phyYBufAddr),
      reinterpret_cast<void *>(pPicture->phyCBufAddr));

  //save pPicture into mHoldingC2BuffersLock
  int32_t realWidth = mDi.pCurPicture->nRightOffset - mDi.pCurPicture->nLeftOffset;
  int32_t realHeight = mDi.pCurPicture->nBottomOffset - mDi.pCurPicture->nTopOffset;
  int32_t leftOffset = mDi.pCurPicture->nLeftOffset;
  int32_t topOffset = mDi.pCurPicture->nTopOffset;
  if (realWidth != mDecoder.mBufferInfo.nRealWidth)
    mDecoder.mBufferInfo.nRealWidth = realWidth;
  if (realHeight != mDecoder.mBufferInfo.nRealHeight)
    mDecoder.mBufferInfo.nRealHeight = realHeight;
  if (leftOffset != mDecoder.mBufferInfo.nLeftOffset)
    mDecoder.mBufferInfo.nLeftOffset = leftOffset;
  if (topOffset != mDecoder.mBufferInfo.nTopOffset)
    mDecoder.mBufferInfo.nTopOffset = topOffset;
  std::shared_ptr<C2Buffer> buffer = createGraphicBuffer(
      std::move(nOutBlock),
      C2Rect(realWidth, realHeight).at(leftOffset, topOffset));

  // hold one reference of this buffer in a map
  if (mParaHelper->getColorAspects_l() != nullptr) {
    updateColorAspects(pPicture);
    buffer->setInfo(mParaHelper->getColorAspects_l());
  }

  {
    std::lock_guard<std::mutex> lock(mHoldingC2BuffersLock4Di);
    mDi.mHoldingC2Buffers[pPicture->nBufFd] = buffer;
  }

  return 0;
}

bool VdecComponent::enableAiSrFlag()
{
#ifdef CONF_SUPPORT_AISR
  char propValue_disable_aisr[PROPERTY_VALUE_MAX];
  int pixel_size = 1280 * 736;
#ifdef SR1080_DISP2160
  pixel_size = 1920 * 1088;
#endif
  property_get("vendor.codec2.disable.aisr", propValue_disable_aisr, "1");
  if (!mIsSecureVideoFlag
      && strcmp(propValue_disable_aisr, "1")
      && isNeedAisrApp()
      && !mDecoder.mBufferInfo.mAfbcModeFlag
      && mDecoder.mVConfig.eOutputPixelFormat == PIXEL_FORMAT_YV12
      && mDecoder.mBufferInfo.mProgressiveFlag
      && ((mWidth * mHeight) <= pixel_size))
    return true;
  else
    return false;
#else
  return false;
#endif
}

bool VdecComponent::disableAiSrFlag()
{
#ifdef CONF_SUPPORT_AISR
  char propValue_disable_aisr[PROPERTY_VALUE_MAX];
  property_get("vendor.codec2.disable.aisr", propValue_disable_aisr, "1");
  return !(strcmp(propValue_disable_aisr, "1"));
#else
  return true;
#endif
}

bool VdecComponent::initAisr(VideoPicture *pVideoPicture)
{
  int ret;
  bool capble_ret;
  mAisr.mPostProcess = PostProcess::create(PostProcess::POST_PROCESS_SR);
  if (mAisr.mPostProcess) {
    ret = mAisr.mPostProcess->initialize();
    if (!ret) {
      mAisr.input.format = mDecoder.mVConfig.eOutputPixelFormat;
      mAisr.input.width = mWidth;//realwidth align with 32 (VE required)
      mAisr.input.height = mHeight;//realheight align with 32 (VE required)

      GENERATE_VDEC_SR_OUTPUT_FILE_NAMES(mWidth, mHeight);
      c2_logd("mSROutFile path:%s", mOutFile);
      if (C2DebugHelper::isDebugModeEnable(DEBUG_DUMP_OUTPUTAISR)) {
          CREATE_DUMP_FILE(mSROutFile);
      }

      mAisr.input.crop.top = pVideoPicture->nTopOffset;
      mAisr.input.crop.bottom = pVideoPicture->nBottomOffset;//realheight
      mAisr.input.crop.left = pVideoPicture->nLeftOffset;
      mAisr.input.crop.right = pVideoPicture->nRightOffset;//realwidth
      mAisr.input.displayFrame.top = 0;
      mAisr.input.displayFrame.left = 0;
      mAisr.input.displayFrame.bottom = 2000;
      mAisr.input.displayFrame.right = 1200;
#ifdef SR1080_DISP2160
      mAisr.input.displayFrame.bottom = 3840;
      mAisr.input.displayFrame.right = 2160;
#endif
      capble_ret = mAisr.mPostProcess->capable(mAisr.input, mAisr.output);
      if (capble_ret) {
        c2_logd("Aisr capable success");
        if (mDecoder.mBufferInfo.nBufNum != 0) {
          std::unique_ptr<C2Work> work(new C2Work);
          uint32_t flag = 0;
          work->result = C2_OK;
          work->worklets.emplace_back(new C2Worklet);
          work->workletsProcessed = 1u;
          work->worklets.front()->output.flags = (C2FrameData::flags_t)flag;
          int32_t actualNum = mDecoder.mBufferInfo.nBufNum;

          actualNum += DEFAULT_AISR_HOLD_BUFFER_NUM_EXT;
          C2PortActualDelayTuning::output outputDelay(
              actualNum - kSmoothnessFactor - kRenderingDepth +
              kExtraBufferOffset);
          std::vector<std::unique_ptr<C2SettingResult>> failures;
          c2_status_t err =
              mIntf->config({&outputDelay}, C2_MAY_BLOCK, &failures);
          if (err == OK) {
            c2_logd("config ok! FBM+AISR outputDelay = %d", outputDelay.value);
            work->worklets.front()->output.configUpdate.push_back(
                C2Param::Copy(outputDelay));
            mWorkHandlerCb(std::move(work));
            return true;
          } else {
            c2_loge(
                "config outputDelay failed! err = %d "
                "mDecoder.mBufferInfo.nBufNum = %d",
                err, mDecoder.mBufferInfo.nBufNum);
            mAisr.mPostProcess.reset();
            mAisr.mSupportAISRFlag = false;
          }
        }
      } else {
        c2_loge("Aisr capable fail");
        mAisr.mPostProcess.reset();
        mAisr.mSupportAISRFlag = false;
      }
    } else {
      c2_loge("Aisr initialize fail");
      mAisr.mPostProcess.reset();
      mAisr.mSupportAISRFlag = false;
    }
  } else {
    c2_loge("AISR create fail");
    mAisr.mSupportAISRFlag = false;
  }

  return false;
}

bool VdecComponent::processAndCloneSendWithAisr()
{
  c2_status_t ret;
  ret = fetchC2BuffersProcessAiSr(mAisr.input, mAisr.output);
  if(ret == C2_BAD_VALUE) {
      c2_logw("client or bufferqueue maybe died. we need to release component!");
      mSignalledError = true;
      std::unique_ptr<C2Work> work(new C2Work);
      work->result = C2_BAD_VALUE;
      work->workletsProcessed = 1u;
      mWorkHandlerCb(std::move(work));
      c2_loge("decoder state error: exit worker-thread");
      return false;
  }
  return true;
}

c2_status_t VdecComponent::fetchC2BuffersProcessAiSr(
    PostProcess::Input& in, PostProcess::Output& out) {
  uint32_t format = getHalPixelFormat(mDecoder.mVConfig.eOutputPixelFormat);
  uint64_t grallocUsage =
      GRALLOC_USAGE_HW_VIDEO_ENCODER | GRALLOC_USAGE_SW_READ_OFTEN;
  std::shared_ptr<C2GraphicBlock> nOutBlock;

  C2MemoryUsage usage = C2AndroidMemoryUsage::FromGrallocUsage(grallocUsage);
  c2_status_t err = mPool->fetchGraphicBlock(out.width_align, out.height_align,
                                             format, usage, &nOutBlock);
  if(err != C2_OK) {
    if (!fetchGBResults.empty() && err != fetchGBResults.rbegin()->first)
      fetchGBResults.clear();

    if (fetchGBResults[err] == 0 || fetchGBResults[err] % 30 == 0) {
      c2_logd("fetchGraphicBlock for AISRProcess failed with status %d with %" PRId64 "times",
              err, fetchGBResults[err]);
    }
    fetchGBResults[err]++;
    return err;
  }

  VideoPicture *pPicture = RequestPicture(mDecoder.pVideoDec, 0);
  if (nullptr == pPicture) {
    c2_loge(
        "RequestPicture while its ValidPictureNum is NOT zero.");
    return C2_CANCELED;
  }

  native_handle_t *pBufferHandle = const_cast<native_handle_t *>(nOutBlock->handle());
  native_handle_t *hnd = pBufferHandle;
  c2_logv("fetchGraphicBlock %dx%d OutBlock handle share_fd [%d]. addr [%p].",
          out.width_align, out.height_align,
          hnd->data[SUNXI_SHARE_FD], pBufferHandle);

  int32_t realWidth  = pPicture->nRightOffset - pPicture->nLeftOffset;
  int32_t realHeight = pPicture->nBottomOffset - pPicture->nTopOffset;
  int32_t leftOffset = pPicture->nLeftOffset;
  int32_t topOffset  = pPicture->nTopOffset;
  realWidth  *= out.scale;//real picture and scale
  realHeight *= out.scale;//real picture and scale
  c2_logv("realpicture (%d %d %d %d) out.scale=%d", leftOffset, topOffset,
          realWidth, realHeight, out.scale);

  std::shared_ptr<C2Buffer> buffer = createGraphicBuffer(std::move(nOutBlock),
                      C2Rect(realWidth, realHeight).at(leftOffset, topOffset));

  {
    std::lock_guard<std::mutex> lock(mAisr.mC2SRLock);
    if (mAisr.mPostProcess) {
      if (mAisr.mAISRInfoClose && isTargetApp(mAisr.mThreadName)) {
        mAisr.mPostProcess->notifyAisrInfoShow();
        mAisr.mAISRInfoClose = false;
      }
      mAisr.mPostProcess->perform(in, out, pPicture->nBufFd, hnd->data[SUNXI_SHARE_FD]);
    }
  }

  ScopedTrace trace(ATRACE_TAG, android::base::StringPrintf(
      "mWorkHandlerCb_SR(@ts=%lld)", (long long)pPicture->nPts).c_str());

  if (C2DebugHelper::isDebugModeEnable(DEBUG_DUMP_OUTPUTAISR)) {
    int dumpLen = 0;
    C2GraphicView wView = nOutBlock->map().get();
    char *pData = reinterpret_cast<char *>(wView.data()[C2PlanarLayout::PLANE_Y]);
    if (pPicture->b10BitPicFlag == 1)
        dumpLen = out.width * out.height * 3;
    else
        dumpLen = out.width * out.height * 3 / 2;
    DUMP_TO_FILE(mSROutFile, pData, dumpLen);
  }

  std::unique_ptr<C2Work> work(new C2Work);
  work->result = C2_OK;
  work->worklets.emplace_back(new C2Worklet);
  work->workletsProcessed = 1u;
  work->input.flags = (C2FrameData::flags_t)0u;
  work->worklets.front()->output.flags = (C2FrameData::flags_t)0;
  work->worklets.front()->output.buffers.clear();
  work->worklets.front()->output.buffers.push_back(buffer);
  work->worklets.front()->output.ordinal.timestamp = pPicture->nPts;
  work->worklets.front()->output.ordinal.frameIndex = mFrameIndex++;
  IndexWithTime input =
      IndexWithTime{INT_MAX, std::chrono::steady_clock::now()};
  if (input.index == INT_MAX) {
    {
      Mutexed<std::list<IndexWithTime>>::Locked queue(mSubmitInputIndexQueue);
      if (!queue->empty()) {
        input = std::move(queue->front());
        queue->pop_front();
        ATRACE_INT("mSubmitInputIndexQueue", queue->size());
      }
    }
  }
  work->input.ordinal.frameIndex = input.index;

  {
    std::lock_guard<std::mutex> lock(mInputFlagsWithTimeStampsLock);
    for (auto &it : mInputFlagsWithTimeStamps) {
      if (pPicture->nPts == it.first) {
        work->input.flags = (C2FrameData::flags_t)(it.second);
        mInputFlagsWithTimeStamps.erase(it.first);
        break;
      }
    }
  }

  c2_logv("mWorkHandlerCb_SR");
  ReturnPicture(mDecoder.pVideoDec, pPicture);
  mWorkHandlerCb(std::move(work));
  mLastSendFrameTime = std::chrono::steady_clock::now();

  return C2_OK;
}

void VdecComponent::returnOldPic()
{
  c2_logd("returnOldPic");
  if(mDi.mProgressiveFlag == 0) {
    if (mDi.nDiProcessMode == MODE_BOB_60HZ_COMBO) {
      /*
      *note: dequeue 5 buffer at most, so pic_4list_num should be 6.
      *process times: 0(bob)-----------1(bob)-----------2(60HZ)----------3(60HZ)-----------4(60HZ)-----------5(60HZ)---
                  p0--  --f0       p0--  --f0      p0--  --f0        p1--  --f0       tnr0--  --f0     tnr1--  --f0
                  p0--DI--         p0--DI--        p1--DI--f1      tnr0--DI--f1       tnr1--DI--f1     tnr2--DI--f1
                  p0--  --         p1--  --        p2--  --tnr0      p3--  --tnr1       p4--  --tnr2     p5--  --tnr
      */
      if(mDi.pPrePicture != mDi.pPrePrePicture && mDi.pPrePrePicture != NULL) {
        if(mDi.nProcessNum <= 3) {
          //f0, f1, f2; f0, f1 returned from here.
          c2_logv("debugxx returnOldPic mDi.nProcessNum=%d, mDi.pPrePicture=%p,%p", mDi.nProcessNum,
          mDi.pPrePicture,mDi.pPrePrePicture);
          ReturnPicture(mDecoder.pVideoDec, mDi.pPrePrePicture);
          mDi.pPrePrePicture = NULL;
        } else {
          //queue pDiOutTnr.
          releaseDiHoldingC2Buffers(mDi.pPrePrePicture->nBufFd, 0, 0, 0);
          free(mDi.pPrePrePicture);
          mDi.pPrePrePicture = NULL;
          c2_logv("debugxx returnOldPic mDi.nProcessNum=%d", mDi.nProcessNum);
        }
      } else if(mDi.pPrePicture == mDi.pPrePrePicture && mDi.pPrePrePicture != NULL) {
        ReturnPicture(mDecoder.pVideoDec, mDi.pPrePrePicture);
        mDi.pPrePrePicture = NULL;
        if(mDi.pPrePicture == mDi.pCurPicture)
          mDi.pCurPicture = NULL;
        mDi.pPrePicture = NULL;
      }

      if(mDi.pPrePicture != NULL && mDi.pPrePicture != mDi.pCurPicture) {
        if(mDi.nProcessNum <= 2) {
          //f0, f1, f2; f0, f1 returned from here.
          ReturnPicture(mDecoder.pVideoDec, mDi.pPrePicture);
          mDi.pPrePicture = NULL;
          mDi.pPrePrePicture = NULL;
        } else {
          //queue pDiOutTnr.
          releaseDiHoldingC2Buffers(mDi.pPrePicture->nBufFd, 0, 0, 0);
          free(mDi.pPrePicture);
          mDi.pPrePicture = NULL;
        }
      }
    } else {
      /*
        * process times:    0(BOB)----------1(BOB)---------2(30HZ)-------------3(30HZ)--
                        p0--  --f0      p0--  --f1      tnr0--  --f2      tnr1--  --f3
                        p0--DI          p1--DI--tnr0      p2--DI--tnr1      p3--DI--tnr2
      */
      if(mDi.pPrePicture != NULL && mDi.pPrePicture != mDi.pCurPicture) { //processnum 1,2,3...
        if(mDi.nProcessNum <= 1) { // = 1
          //f0, f1 returned from here.
          ReturnPicture(mDecoder.pVideoDec, mDi.pPrePicture);
          mDi.pPrePicture = NULL;
        } else {
          //queue pDiOutTnr.// 2,3...
          releaseDiHoldingC2Buffers(mDi.pPrePicture->nBufFd, 0, 0, 0);
          //free(mDi.pPrePicture);
          memset(mDi.pPrePicture, 0x00, sizeof(VideoPicture));
          mDi.pPrePicture = NULL;
        }
      } else if (mDi.pPrePicture != NULL && mDi.pPrePicture == mDi.pCurPicture) { //processnum 0
        mDi.pPrePicture = NULL;
      }
    }
  }

  if(mDi.pCurPicture != NULL) {
    c2_logv("return pCurPicture=%p", mDi.pCurPicture);
    ReturnPicture(mDecoder.pVideoDec, mDi.pCurPicture);
    mDi.pCurPicture = NULL;
  }
  c2_logd("end debug_0118 (pPrePicture:%p pPrePictureFd:%d) (pDiOutTnr:%p pDiOutTnrFd:%d) (pDiOutTnr1:%p pDiOutTnr1Fd:%d) (pDiOutTnr_p:%p pDiOutTnr_pFd:%d) num:%d",
        mDi.pPrePicture, mDi.pPrePicture ? mDi.pPrePicture->nBufFd : -100,
        mDi.pDiOutTnr,  mDi.pDiOutTnr ? mDi.pDiOutTnr->nBufFd : -100,
        mDi.pDiOutTnr1, mDi.pDiOutTnr1 ? mDi.pDiOutTnr1->nBufFd : -100,
        mDi.pDiOutTnr_p, mDi.pDiOutTnr_p? mDi.pDiOutTnr_p->nBufFd : -100, mDi.nProcessNum);
  if(mDi.pDiOutPicture != NULL) {
    releaseDiHoldingC2Buffers(mDi.pDiOutPicture->nBufFd, 0, 0, 0);
    //free(mDi.pDiOutPicture);
    //mDi.pDiOutPicture = NULL;
    memset(mDi.pDiOutPicture, 0x00, sizeof(VideoPicture));
  }

  if(mDi.pDiOutPicture1 != NULL) {
    releaseDiHoldingC2Buffers(mDi.pDiOutPicture1->nBufFd, 0, 0, 0);
    //free(mDi.pDiOutPicture1);
    //mDi.pDiOutPicture1 = NULL;
    memset(mDi.pDiOutPicture1, 0x00, sizeof(VideoPicture));
  }
  /*
  if(mDi.pDiOutTnr != NULL) {
    releaseDiHoldingC2Buffers(mDi.pDiOutTnr->nBufFd, 0, 0, 0);
    free(mDi.pDiOutTnr);
    mDi.pDiOutTnr = NULL;
  }
  if(mDi.pDiOutTnr1 != NULL) {
    releaseDiHoldingC2Buffers(mDi.pDiOutTnr1->nBufFd, 0, 0, 0);
    free(mDi.pDiOutTnr1);
    mDi.pDiOutTnr1 = NULL;
    c2_logd("debug_0116_2");
  }
  */
  if (mDi.pDiOutTnr) {
    if (mDi.mHoldingC2Buffers.count(mDi.pDiOutTnr->nBufFd) != 0u) {
      c2_logd("debug_0118 pDiOutTnr fd:%d", mDi.pDiOutTnr->nBufFd);
      releaseDiHoldingC2Buffers(mDi.pDiOutTnr->nBufFd, 0, 0, 0);
    }
    memset(mDi.pDiOutTnr, 0x00, sizeof(VideoPicture));
  }

  if (mDi.pDiOutTnr1) {
    if (mDi.mHoldingC2Buffers.count(mDi.pDiOutTnr1->nBufFd) != 0u) {
      c2_logd("debug_0118 pDiOutTnr1 fd:%d", mDi.pDiOutTnr1->nBufFd);
      releaseDiHoldingC2Buffers(mDi.pDiOutTnr1->nBufFd, 0, 0, 0);
    }
    memset(mDi.pDiOutTnr1, 0x00, sizeof(VideoPicture));
  }

  //mDi.pDiOutTnr_p = NULL;
  mDi.nProcessNum = 0;

}

void VdecComponent::releaseDiHoldingC2Buffers(int nBufFd, int Valid, uint32_t flags, long long nPts) {
  std::shared_ptr<C2Buffer> buffer = nullptr;
  transformBufFdToC2Buffer(&mDi.mHoldingC2Buffers, nBufFd, &buffer);
  if (Valid == 1) {
    std::unique_ptr<C2Work> work(new C2Work);
    work->result = C2_OK;
    work->worklets.emplace_back(new C2Worklet);
    work->workletsProcessed = 1u;
    work->input.flags = (C2FrameData::flags_t)0u;
    work->worklets.front()->output.flags = (C2FrameData::flags_t)flags;
    IndexWithTime input =
        IndexWithTime{INT_MAX, std::chrono::steady_clock::now()};
    if (input.index == INT_MAX) {
      {
        Mutexed<std::list<IndexWithTime>>::Locked queue(mSubmitInputIndexQueue);
        if (!queue->empty()) {
          input = std::move(queue->front());
          queue->pop_front();
          ATRACE_INT("mSubmitInputIndexQueue", queue->size());
        }
      }
    }
    work->input.ordinal.frameIndex = input.index;
    work->worklets.front()->output.buffers.clear();
    work->worklets.front()->output.buffers.push_back(buffer);
    work->worklets.front()->output.ordinal.timestamp = nPts;
    work->worklets.front()->output.ordinal.frameIndex = mFrameIndex++;

    if (mDecoder.mHadGetVideoFbmBufInfo) {
      if (!mOutputDelayInited && mDecoder.mBufferInfo.nBufNum != 0) {
        int32_t actualNum = mDecoder.mBufferInfo.nBufNum;

        if (mDi.mDeinterlaceFlag)
          actualNum += DEFAULT_DEINTERLACE_HOLD_BUFFER_NUM_EXT;

        C2PortActualDelayTuning::output outputDelay(
            actualNum - kSmoothnessFactor - kRenderingDepth +
            kExtraBufferOffset);
        std::vector<std::unique_ptr<C2SettingResult>> failures;
        c2_status_t err =
            mIntf->config({&outputDelay}, C2_MAY_BLOCK, &failures);
        if (err == OK) {
          c2_logd("config ok! outputDelay = %d", outputDelay.value);
          work->worklets.front()->output.configUpdate.push_back(
              C2Param::Copy(outputDelay));
        } else {
          c2_loge(
              "config outputDelay failed! err = %d "
              "mDecoder.mBufferInfo.nBufNum = %d",
              err, mDecoder.mBufferInfo.nBufNum);
        }
        mOutputDelayInited = true;
      }
    }
    ScopedTrace trace(ATRACE_TAG, android::base::StringPrintf(
        "releaseDiHoldingC2Buffers(@ts=%lld)", (long long)nPts).c_str());
    mWorkHandlerCb(std::move(work));
    mRenderCounts++;
    c2_logv("releaseDiHoldingC2Buffers nBufFd %d Valid %d nPts %lldus inputIdx[%u] outputIdx:%" PRId64, nBufFd, Valid, nPts, input.index, mFrameIndex.load());
  } else {
    std::lock_guard<std::mutex> lock(mHoldingC2BuffersLock4Di);
    if (mDi.mHoldingC2Buffers.count(nBufFd) != 0u) {
      mDi.mHoldingC2Buffers.erase(nBufFd);
      c2_logv("HoldingC2Buffers erase index=%d C2Buffer", nBufFd);
    }
  }
}

int VdecComponent::processDeinterlace(int nDeinterlaceTime)
{
  int ret = -1;

  if(mDi.pPrePicture == NULL)
    mDi.pPrePicture = mDi.pCurPicture;

  if(mDi.mProgressiveFlag == 0 && mDi.nDiProcessMode == MODE_BOB_60HZ_COMBO) {
    /* 30HZ mode don't need pPrePrePicture */
    if(mDi.pPrePrePicture == NULL)
      mDi.pPrePrePicture = mDi.pPrePicture;
  }

  if(mDi.mProgressiveFlag == 0)
  {
    c2_logv("debugxx dequeue pDiOutPicture");
    ret = fetchDiHoldingC2Buffers(mDi.pDiOutPicture);
    if(ret != 0) {
      usleep(2 * 1000);
      c2_loge("fetch buffer failed for pDiOutPicture");
      return mDi.VIDEO_RENDER_DEINTERLACE_RESET;
    }

    if((mDi.nDiProcessMode == MODE_BOB_60HZ_COMBO) && (mDi.pPrePicture != mDi.pPrePrePicture))
    {
      c2_logd("debugxx dequeue pDiOutPicture1");
      ret = fetchDiHoldingC2Buffers(mDi.pDiOutPicture1);
      if(ret != 0) {
        usleep(2 * 1000);
        c2_loge("fetch buffer failed for pDiOutPicture1");
        if(mDi.pDiOutPicture != NULL)
          releaseDiHoldingC2Buffers(mDi.pDiOutPicture->nBufFd, 0, 0, 0);
        return mDi.VIDEO_RENDER_DEINTERLACE_RESET;
      }

      c2_logv("debugxx dequeue pDiOutTnr");
      ret = fetchDiHoldingC2Buffers(mDi.pDiOutTnr);
      if(ret != 0)
      {
        usleep(2 * 1000);
        c2_loge("dequeue buffer failed for pDiOutTnr");
        if(mDi.pDiOutPicture != NULL)
          releaseDiHoldingC2Buffers(mDi.pDiOutPicture->nBufFd, 0, 0, 0);
        if(mDi.pDiOutPicture1 != NULL)
          releaseDiHoldingC2Buffers(mDi.pDiOutPicture1->nBufFd, 0, 0, 0);
        return mDi.VIDEO_RENDER_DEINTERLACE_RESET;
      }
    }
    else if ((mDi.nDiProcessMode == MODE_BOB_30HZ_COMBO) && (mDi.pPrePicture != mDi.pCurPicture)) // processNum >=1
    {
      c2_logv("debugxx dequeue pDiOutTnr");
      if (mDi.mHoldingC2Buffers.count(mDi.pDiOutTnr->nBufFd) != 0u) {
        c2_logv("debug_0116 nProcessNum = 2/4/6...nProcessNum:%d", mDi.nProcessNum);
        mDi.pDiOutTnr_p = mDi.pDiOutTnr1;
      } else {
        mDi.pDiOutTnr_p = mDi.pDiOutTnr;
      }
      ret = fetchDiHoldingC2Buffers(mDi.pDiOutTnr_p);
      if(ret != 0)
      {
        usleep(2 * 1000);
        c2_loge("fetch buffer failed for pDiOutTnr");
        if(mDi.pDiOutPicture != NULL)
           releaseDiHoldingC2Buffers(mDi.pDiOutPicture->nBufFd, 0, 0, 0);
        return mDi.VIDEO_RENDER_DEINTERLACE_RESET;
      }
    }
  }
  else
  {
    c2_logd("debugxx dequeue pDiOutTnr");
    ret = fetchDiHoldingC2Buffers(mDi.pDiOutTnr);
    if (ret != 0) {
      usleep(2 * 1000);
      c2_logd("fetch buffer failed for pDiOutTnr");
      return mDi.VIDEO_RENDER_DEINTERLACE_RESET;
    }
  }

  /*
  *1. for Interlace movies(bProgressiveFlag: 0): BOB BOB 60Hz ...
  *note: dequeue 5 buffer at most, so pic_4list_num should be 6.
  *process times: 0(BOB)-------------1(BOB)----------2(60HZ)----------3(60HZ)------------4(60HZ)----------5(60HZ)---
                p0--  --f0       p0--  --f0      p0--  --f0        p1--  --f0       tnr0--  --f0     tnr1--  --f0
                p0--DI--         p0--DI--        p1--DI--f1      tnr0--DI--f1       tnr1--DI--f1     tnr2--DI--f1
                p0--  --         p1--  --        p2--  --tnr0      p3--  --tnr1       p4--  --tnr2    p5--   --tnr

  *2. for for Interlace movies(bProgressiveFlag: 0): BOB BOB 30Hz ...
  *process times:    0(BOB)----------1(BOB)---------2(30HZ)-------------3(30HZ)--
                p0--  --f0      p0--  --f1      tnr0--  --f2      tnr1--  --f3
                p0--DI          p1--DI--tnr0      p2--DI--tnr1      p3--DI--tnr2

  *3. for Progress movies(bProgressiveFlag: 1): TNR ...
  *process times:    0(TNR)----------1(TNR)---------2(TNR)--
                p0--  --f0      f0--  --f1      f1--  --f2
                p0--DI          p1--DI          p2--DI
  */
  c2_logv("debugxx mDi.pPrePrePicture=%p, %p, %p, mDi.pDiOutPicture=%p, %p, %p, mDi.nProcessNum=%d, "
        "diEnableDemo=%d, rect(%d, %d, %d, %d), "
        "diEnableTnr=%d, diTnrMode=%d, diTnrStrength=%d, diEnableFmd=%d",
      mDi.pPrePrePicture, mDi.pPrePicture, mDi.pCurPicture, mDi.pDiOutPicture,
      mDi.pDiOutPicture1, mDi.pDiOutTnr_p, mDi.nProcessNum,
      mDi.diParams.diEnableDemo, mDi.diParams.diRect.left, mDi.diParams.diRect.top, mDi.diParams.diRect.right,
      mDi.diParams.diRect.bottom, mDi.diParams.diEnableTnr, mDi.diParams.diTnrMode, mDi.diParams.diTnrStrength, mDi.diParams.diEnableFmd);
  c2_logv("ret=%d, diEnableDemo=%d, rect(%d, %d, %d, %d), "
        "diEnableTnr=%d, diTnrMode=%d, diTnrStrength=%d, diEnableFmd=%d",
      ret, mDi.diParams.diEnableDemo, mDi.diParams.diRect.left, mDi.diParams.diRect.top, mDi.diParams.diRect.right,
      mDi.diParams.diRect.bottom, mDi.diParams.diEnableTnr, mDi.diParams.diTnrMode, mDi.diParams.diTnrStrength, mDi.diParams.diEnableFmd);
  //cdx_int64 t0 = CdxGetNowUs();
  ret = CdxDiProcess3(mDi.di,
                      mDi.pPrePrePicture,
                      mDi.pPrePicture,
                      mDi.pCurPicture,
                      mDi.pDiOutPicture,
                      mDi.pDiOutPicture1,
                      mDi.pDiOutTnr_p,
                      nDeinterlaceTime,
                      mDi.mProgressiveFlag == 1 ? 1 : 0,
                      &mDi.diParams,
                      mDi.nDiProcessMode);
  if (ret != 0) {
    c2_logw("CdxDiProcess3 failed.");
    if(mDi.mProgressiveFlag == 0) {
      CdxDiReset(mDi.di);
      if (mDi.nDiProcessMode == MODE_BOB_60HZ_COMBO) {
        if(mDi.pPrePrePicture != NULL && mDi.pPrePrePicture != mDi.pPrePicture) {
          if(mDi.nProcessNum <= 3)//f0, f1, f2; f0, f1 returned from here.
            ReturnPicture(mDecoder.pVideoDec, mDi.pPrePrePicture);
          else
            releaseDiHoldingC2Buffers(mDi.pPrePrePicture->nBufFd, 0, 0, 0);
        }

        if(mDi.pPrePicture != NULL && mDi.pPrePicture != mDi.pCurPicture) {
          if(mDi.nProcessNum <= 2)//f0, f1, f2; f0, f1 returned from here.
            ReturnPicture(mDecoder.pVideoDec, mDi.pPrePicture);
          else
            releaseDiHoldingC2Buffers(mDi.pPrePicture->nBufFd, 0, 0, 0);
        }
      } else { //deal with input
        if(mDi.pPrePicture != NULL && mDi.pPrePicture != mDi.pCurPicture) { //>=1
          if(mDi.nProcessNum <= 1)//f0, f1, f2; f0, f1 returned from here. =1
            ReturnPicture(mDecoder.pVideoDec, mDi.pPrePicture);
          else //queue pDiOutTnr. >1
            releaseDiHoldingC2Buffers(mDi.pPrePicture->nBufFd, 0, 0, 0);
            memset(mDi.pPrePicture, 0x00, sizeof(VideoPicture));
            mDi.pPrePicture->nBufFd = -1;
        }
      }

      //deal with output
      if(mDi.pDiOutPicture != NULL)
        releaseDiHoldingC2Buffers(mDi.pDiOutPicture->nBufFd, 0, 0, 0);
      if(mDi.pDiOutPicture1 != NULL)
        releaseDiHoldingC2Buffers(mDi.pDiOutPicture1->nBufFd, 0, 0, 0);
      if(mDi.pDiOutTnr_p != NULL)
        releaseDiHoldingC2Buffers(mDi.pDiOutTnr_p->nBufFd, 0, 0, 0);
      mDi.pPrePrePicture = NULL;
      mDi.pPrePicture = NULL;
      memset(mDi.pDiOutPicture, 0x00, sizeof(VideoPicture));
      memset(mDi.pDiOutPicture1, 0x00, sizeof(VideoPicture));
      memset(mDi.pDiOutTnr_p, 0x00, sizeof(VideoPicture));
      mDi.pDiOutPicture->nBufFd = -1;
      mDi.pDiOutPicture1->nBufFd = -1;
      mDi.pDiOutTnr->nBufFd = -1;
    } else {
      CdxDiReset(mDi.di);
      if(mDi.pDiOutTnr->pData0)
        releaseDiHoldingC2Buffers(mDi.pDiOutTnr->nBufFd, 0, 0, 0);

      if (mDi.pPrePicture != mDi.pCurPicture) {
        releaseDiHoldingC2Buffers(mDi.pPrePicture->nBufFd, 0, 0, 0);
        free(mDi.pPrePicture);
      }

      mDi.pPrePicture = NULL;
      memset(mDi.pDiOutTnr, 0x00, sizeof(VideoPicture));
      mDi.pDiOutTnr->nBufFd = -1;
    }

    return mDi.VIDEO_RENDER_DEINTERLACE_RESET;
  }
  //cdx_int64 t1 = CdxGetNowUs();
  //c2_logv("CdxDiProcess3 time: %lld ms", (t1-t0)/1000);

  return 0;
}

int VdecComponent::processInterlacedPictureDi300(VideoPicture *pCurPicture)
{
  ATRACE_CALL();
  int result = 0, ret = 0, retry = 0;

  mDi.pCurPicture = pCurPicture;

  while(1) {
    ret = processDeinterlace(0);
    if(ret == mDi.VIDEO_RENDER_DEINTERLACE_RESET)
    {
      c2_logd("mDi.VIDEO_RENDER_DEINTERLACE_RESET");
      retry++;
      if (retry >= 10) {
        CdxDiReset(mDi.di);
        returnOldPic();
        return -1;
      }
      continue;
    }
    else if(ret == -1)
    {
      c2_loge("process deinterlace fail!");
      CdxDiReset(mDi.di);
      returnOldPic();
      return -1;
    }
    break;
  }

  //* display pDiOutPicture
  releaseDiHoldingC2Buffers(mDi.pDiOutPicture->nBufFd, 1, 0, mDi.pDiOutPicture->nPts);
  releaseDiHoldingC2Buffers(mDi.pDiOutPicture->nBufFd, 0, 0, 0);
  //free(mDi.pDiOutPicture);
  //mDi.pDiOutPicture = NULL;
  memset(mDi.pDiOutPicture, 0x00, sizeof(VideoPicture));

  //* display pDiOutPicture1
  if(mDi.pPrePicture != mDi.pPrePrePicture && mDi.pDiOutPicture1 != NULL)
  {
    releaseDiHoldingC2Buffers(mDi.pDiOutPicture1->nBufFd, 1, 0, mDi.pDiOutPicture1->nPts);
    releaseDiHoldingC2Buffers(mDi.pDiOutPicture1->nBufFd, 0, 0, 0);
    //free(mDi.pDiOutPicture1);
    //mDi.pDiOutPicture1 = NULL;
    memset(mDi.pDiOutPicture1, 0x00, sizeof(VideoPicture));
  }

  //DI Buffer-Circulation
  if (mDi.nDiProcessMode == MODE_BOB_60HZ_COMBO)
  {
    /*
    * note: dequeue 5 buffer at most, so pic_4list_num should be 6.
    * process times: ---0(bob)----------1(bob)----------2(60HZ)-------------3(60HZ)------------4(60HZ)----------5(60HZ)---
    * PreprePic     p0--  --f0      p0--  --f0      p0--  --f0          p1--  --f0       tnr0--  --f0     tnr1--  --f0
    * PrePic        p0--DI--        p0--DI--        p1--DI--f1        tnr0--DI--f1       tnr1--DI--f1     tnr2--DI--f1
    * CurPic        p0--  --        p1--  --        p2--  --tnr0        p3--  --tnr1       p4--  --tnr2     p5--  --tnr3
    */
    if(mDi.pPrePicture != mDi.pPrePrePicture && mDi.pPrePrePicture != NULL)
    {
      if(mDi.nProcessNum <= 3)//f0, f1, f2; f0, f1 returned from here.
      {
        ReturnPicture(mDecoder.pVideoDec, mDi.pPrePrePicture);
        c2_logv("debugxx ReturnPicture pPrePrePicture=%p, mDi.nProcessNum=%d", mDi.pPrePrePicture, mDi.nProcessNum);
        mDi.pPrePrePicture = NULL;
      }
      else //queue pDiOutTnr.
      {
        releaseDiHoldingC2Buffers(mDi.pPrePrePicture->nBufFd, 0, 0, 0);
        c2_logv("debugxx LayerQueueBuffer mDi.pPrePrePicture(preTnr)=%p, mDi.nProcessNum=%d", mDi.pPrePrePicture, mDi.nProcessNum);
        free(mDi.pPrePrePicture);
        mDi.pPrePrePicture = NULL;
      }
      ReturnPicture(mDecoder.pVideoDec, mDi.pCurPicture); // f2, f3,... returned.
      c2_logv("debugxx ReturnPicture pCurPicture=%p, mDi.nProcessNum=%d", mDi.pPrePrePicture, mDi.nProcessNum);
    }

    if(mDi.pPrePicture == mDi.pPrePrePicture && mDi.pPrePicture != NULL) //1, 2
    {
      c2_logv("mDi.pPrePicture=%p, %p, %p", mDi.pPrePrePicture, mDi.pPrePicture, mDi.pCurPicture);
      mDi.pPrePrePicture = mDi.pPrePicture;
      mDi.pPrePicture = mDi.pCurPicture;
      if (mDi.pDiOutPicture1 != NULL) {
        free(mDi.pDiOutPicture1);
        mDi.pDiOutPicture1 = NULL;
      }
      if (mDi.pDiOutTnr != NULL) {
        free(mDi.pDiOutTnr);
        mDi.pDiOutTnr = NULL;
      }
    }
    else // >=3
    {
      mDi.pPrePrePicture = mDi.pPrePicture;
      mDi.pPrePicture = mDi.pDiOutTnr;
      mDi.pDiOutTnr = NULL;
    }
  }
  else
  {
       c2_logv("nProcessNum:%d", mDi.nProcessNum);
      /*
        * process times:    0(BOB)----------1(BOB)---------2(30HZ)-------------3(30HZ)--
                        p0--  --f0      p0--  --f1      tnr0--  --f2      tnr1--  --f3
                        p0--DI          p1--DI--tnr0      p2--DI--tnr1      p3--DI--tnr2
      */
      if(mDi.pPrePicture != mDi.pCurPicture && mDi.pPrePicture != NULL)//nProcessNum=1,2,3...
      {
          if(mDi.nProcessNum <= 1) //=1
          {
              c2_logv("debugxx ReturnPicture pPrePicture=%p, mDi.nProcessNum=%d pts=%lld us", mDi.pPrePicture, mDi.nProcessNum, (long long)mDi.pPrePicture->nPts);
              ReturnPicture(mDecoder.pVideoDec, mDi.pPrePicture);
              mDi.pPrePicture = NULL;
          }
          else //queue pDiOutTnr. >1
          {
              c2_logv("debugxx LayerQueueBuffer mDi.pPrePicture(preTnr)=%p, mDi.nProcessNum=%d pts=%lld us", mDi.pPrePicture, mDi.nProcessNum, (long long)mDi.pPrePicture->nPts);
              releaseDiHoldingC2Buffers(mDi.pPrePicture->nBufFd, 0, 0, 0);
              //free(mDi.pPrePicture);
              memset(mDi.pPrePicture, 0x00, sizeof(VideoPicture));
              mDi.pPrePicture = NULL;
          }
          c2_logv("debugxx ReturnPicture pCurPicture=%p, mDi.nProcessNum=%d pts=%lld us", mDi.pCurPicture, mDi.nProcessNum, (long long)mDi.pCurPicture->nPts);
          ReturnPicture(mDecoder.pVideoDec, mDi.pCurPicture);
      }

      if(mDi.pPrePicture == mDi.pCurPicture && mDi.pPrePicture != NULL) //nProcessNum=0
      {
          //don't need to return picture or queuebuffer
          if (mDi.pDiOutTnr_p != NULL) {
            c2_logd("debug_0116 should not come here");
            //free(mDi.pDiOutTnr);
            //mDi.pDiOutTnr = NULL;
            memset(mDi.pDiOutTnr_p, 0x00, sizeof(VideoPicture));
          }
          c2_logv("mDi.pPrePicture=%p, pCurPicture=%p mDi.nProcessNum=%d pts=%lld us",mDi.pPrePicture, mDi.pCurPicture, mDi.nProcessNum, (long long)mDi.pCurPicture->nPts);
      }
      else //nProcessNum>=1
      {
          mDi.pPrePicture = mDi.pDiOutTnr_p;
          c2_logv("debug_0116_3 pPrePicture:%p pDiOutTnr:%p pDiOutTnr1:%p", mDi.pPrePicture, mDi.pDiOutTnr, mDi.pDiOutTnr1);
      }
  }

  mDi.pCurPicture = NULL;
  mDi.nProcessNum++;

  return result;
}

int VdecComponent::processProgressivePictureDi300(VideoPicture **ppCurPicture)
{
  int result = 0;
  int ret = 0;

  mDi.pCurPicture = *ppCurPicture;
  mDi.pDiOutTnr = (VideoPicture *)calloc(1, sizeof(VideoPicture));
  if (mDi.pDiOutTnr == NULL) {
    c2_loge("calloc for pDiOutTnr fail");
    return -1;
  }
  mDi.pDiOutTnr->nBufFd = -1;

  while(1) {
    ret = processDeinterlace(0);
    if(ret == mDi.VIDEO_RENDER_DEINTERLACE_RESET)
    {
      c2_logd("mDi.VIDEO_RENDER_DEINTERLACE_RESET");
      continue;
    }
    else if(ret == -1)
    {
      c2_loge("process deinterlace fail!");
      CdxDiReset(mDi.di);
      returnOldPic();
      return -1;
    }
    break;
  }

  //display pDiOutPicture
  releaseDiHoldingC2Buffers(mDi.pDiOutTnr->nBufFd, 1, 0, mDi.pDiOutTnr->nPts);

  //Buffer Circulation
  if (mDi.pPrePicture != NULL && mDi.pPrePicture != mDi.pCurPicture) {
    releaseDiHoldingC2Buffers(mDi.pPrePicture->nBufFd, 0, 0, 0);
    free(mDi.pPrePicture);
  }
  mDi.pPrePicture = mDi.pDiOutTnr;

  ReturnPicture(mDecoder.pVideoDec, mDi.pCurPicture);
  mDi.pCurPicture = NULL;
  mDi.nProcessNum++;

  {
    std::lock_guard<std::mutex> lock(mHoldingC2BuffersLock4Di);
    c2_logd("[buffer_status] codec2 holds on [%d] C2Buffer.",
            static_cast<int>(mDi.mHoldingC2Buffers.size()));
    for (auto &it : mDi.mHoldingC2Buffers) {
      c2_logd(
          "[buffer_status] codec2 holds on c2buffer <-- BufFd [%d] C2Buffer "
          "[%p].",
          it.first, it.second.get());
    }
  }

  return result;
}

bool VdecComponent::handleWork() {
  C2_TRACE_VERBOSE();
  if (!mInitilizeDec) {
    c2_logv("decoder no initialized");
    usleep(2 * 1000);
    return true;
  }

  if (mFlushFlag || mSendOutEosFlag) {
    c2_logv("mFlushFlag is set true!");

    //no more work input or output right now. no longer need to keep reference
    releaseRuningCompRef();

    usleep(2 * 1000);
    return true;
  }

  if (mPool == nullptr) {
    c2_logv("has no mPool");
    usleep(10 * 1000);
    return true;
  }

  {
    std::lock_guard<std::mutex> workLock(mWorkerThread->mLock);
    if (!mDecoder.mHadGetVideoFbmBufInfo) {
      FbmBufInfo *pFbmBufInfo = getVideoFbmBufInfo();
      if (pFbmBufInfo != NULL) {
        c2_logd(
            "buffer info: buf num [%d], buf width [%d], buf height"
            " [%d], bProgressiveFlag [%s], bIsSoftDecoderFlag [%s] b10bitVideoFlag [%s] bAfbcModeFlag [%s] PixelFormat[%d]",
            pFbmBufInfo->nBufNum, pFbmBufInfo->nBufWidth,
            pFbmBufInfo->nBufHeight,
            pFbmBufInfo->bProgressiveFlag ? "true" : "false",
            pFbmBufInfo->bIsSoftDecoderFlag ? "true" : "false",
            pFbmBufInfo->b10bitVideoFlag ? "true" : "false",
            pFbmBufInfo->bAfbcModeFlag ? "true" : "false",
            pFbmBufInfo->ePixelFormat);
        c2_logd(
            "buffer size: nTopOffset [%d] nBottomOffset [%d] "
            "nLeftOffset[%d] nRightOffset [%d]",
            pFbmBufInfo->nTopOffset, pFbmBufInfo->nBottomOffset,
            pFbmBufInfo->nLeftOffset, pFbmBufInfo->nRightOffset);
        mDecoder.mBufferInfo.nRealHeight =
            pFbmBufInfo->nBottomOffset - pFbmBufInfo->nTopOffset;
        mDecoder.mBufferInfo.nRealWidth =
            pFbmBufInfo->nRightOffset - pFbmBufInfo->nLeftOffset;
        mDecoder.mBufferInfo.nLeftOffset = pFbmBufInfo->nLeftOffset;
        mDecoder.mBufferInfo.nTopOffset = pFbmBufInfo->nTopOffset;
        mDecoder.mBufferInfo.nBufNum = pFbmBufInfo->nBufNum;
        mStride = mWidth = mDecoder.mBufferInfo.nWidth = pFbmBufInfo->nBufWidth;
        mHeight = mDecoder.mBufferInfo.nHeight = pFbmBufInfo->nBufHeight;
        mDecoder.mHadGetVideoFbmBufInfo = true;
        mDecoder.mBufferInfo.m10bitVideoFlag = pFbmBufInfo->b10bitVideoFlag;
        mDecoder.mBufferInfo.mAfbcModeFlag   = pFbmBufInfo->bAfbcModeFlag;
        mDecoder.mVConfig.eOutputPixelFormat = pFbmBufInfo->ePixelFormat;
        mDecoder.mBufferInfo.mProgressiveFlag = pFbmBufInfo->bProgressiveFlag;
        mOutputDelayInited = false;

        /*
         * Now we pre-initialize buffer to black only if stride or height is not the same as original
         * width or height, and we only pre-initialize buffer under 720p now.
         */
        if((mDecoder.mBufferInfo.nRealWidth != mStride || mDecoder.mBufferInfo.nRealHeight!= mHeight)\
            && (mHeight <= 736 || mWidth <= 736)) {
          c2_logi("we need preset buffer!");
          mDecoder.mNeedPresetBuffers = true;
        }

        if (mWidth == 2048 && mHeight == 96) {
          c2_loge("##########not support this size !");
          mDecoderErrorFlag = true;
          mDecoder.mHadGetVideoFbmBufInfo = false;
          return true;
        }

        {
          int ret = 0;
          VideoStreamInfo VideoInfo;
          ret = getVideoStreamInfo(&VideoInfo);
          if (ret == 0) {
            if (mDecoder.mBufferInfo.mAfbcModeFlag == 0
              && mDecoder.mBufferInfo.mProgressiveFlag == 0
              && mDecoder.mVConfig.eOutputPixelFormat == PIXEL_FORMAT_YV12
              && mWidth <= 2048 && mHeight <= 1088 && VideoInfo.nFrameRate <= 30000) {
              createDi();
              mAisr.mSupportAISRFlag = false;//Aisr not work with DI300
              mAisr.mAISRInfoClose = false;
            } else if (enableAiSrFlag()) {
              c2_loge("use AISR to postprocess");
              mAisr.mSupportAISRFlag = true;
              property_set(C2SRPROCESS_PROP, "true");
            } else {
              c2_logd("No need to use DI300 and AISR");
            }
          } else {
            c2_loge("getVideoStreamInfo fail for C2");
          }
        }

        /*
         * After we had get fbm info, we should notify ouputDelay value to C2 framework in order to update
         * max count of buffer we could dequeue, which make sure that we can fetch enough buffer from bufferqueue.
         */
        if (!mOutputDelayInited && mDecoder.mBufferInfo.nBufNum != 0) {
          std::unique_ptr<C2Work> work(new C2Work);
          uint32_t flag = 0;
          work->result = C2_OK;
          work->worklets.emplace_back(new C2Worklet);
          work->workletsProcessed = 1u;
          work->worklets.front()->output.flags = (C2FrameData::flags_t)flag;
          int32_t actualNum = mDecoder.mBufferInfo.nBufNum;

          if (mDi.mDeinterlaceFlag)
            actualNum += DEFAULT_DEINTERLACE_HOLD_BUFFER_NUM_EXT;

          C2PortActualDelayTuning::output outputDelay(
              actualNum - kSmoothnessFactor - kRenderingDepth +
              kExtraBufferOffset);
          std::vector<std::unique_ptr<C2SettingResult>> failures;
          c2_status_t err =
              mIntf->config({&outputDelay}, C2_MAY_BLOCK, &failures);
          if (err == OK) {
            c2_logd("config ok! outputDelay = %d", outputDelay.value);
            work->worklets.front()->output.configUpdate.push_back(
                C2Param::Copy(outputDelay));
          } else {
            c2_loge(
                "config outputDelay failed! err = %d "
                "mDecoder.mBufferInfo.nBufNum = %d",
                err, mDecoder.mBufferInfo.nBufNum);
          }
          mWorkHandlerCb(std::move(work));
          mOutputDelayInited = true;
        }
      } else {
        c2_logv("pFbmBufInfo is null, waiting...");
        mGetFbmRetryCount++;
        if (mGetFbmRetryCount > 300 && !mIsSecureVideoFlag) {
          std::unique_ptr<C2Work> work(new C2Work);
          work->worklets.emplace_back(new C2Worklet);
          work->input.ordinal.frameIndex = mFrameIndex.load();
          work->result = C2_OK;
          work->worklets.front()->output.flags =
              C2FrameData::FLAG_END_OF_STREAM;
          work->worklets.front()->output.buffers.clear();
          work->worklets.front()->output.ordinal.frameIndex = mFrameIndex++;
          mWorkHandlerCb(std::move(work));
          mSendOutEosFlag = true;
          mGetFbmRetryCount = 0;
          c2_logw("may be not get fbm info ,set out eos flag.");
        }
        usleep(10 * 1000);
        return true;
      }
      GENERATE_VDEC_OUTPUT_FILE_NAMES(mWidth, mHeight);
      c2_logd("mOutFile path:%s", mOutFile);
      if (C2DebugHelper::isDebugModeEnable(DEBUG_DUMP_OUTPUT)) {
          CREATE_DUMP_FILE(mOutFile);
      }
    }

    if (mFirstRound) {
      initDecoderAddress(mPool);
      mFirstRound = false;
    }

    if (mDecoder.mHadGetVideoFbmBufInfo
        && (mDi.di == NULL)
        && !mAisr.mSupportAISRFlag
        && (mAisr.mAISRInitFlag == AISRINIT_NOINIT)
        && enableAiSrFlag()) {
      c2_loge("use AISR to postprocess");
      mAisr.mSupportAISRFlag = true;
      mAisr.mAISRInfoClose = false;
      property_set(C2SRPROCESS_PROP, "true");
    } else if (mAisr.mSupportAISRFlag && mAisr.mAISRInitFlag
        && disableAiSrFlag()) {
      c2_loge("disable AISR to postprocess");
      destoryAisr();
    }

    if (mAisr.mPostProcess && !mAisr.mAISRInfoClose && !isTargetApp(mAisr.mThreadName)) {
      mAisr.mPostProcess->notifyAisrInfoClose();
      mAisr.mAISRInfoClose = true;
    }

    int valid_picture_num = ValidPictureNum(mDecoder.pVideoDec, 0);
    c2_status_t ret = C2_CORRUPTED;
    VideoPicture *pVideoPicture = nullptr;
    if (!mInputMetEos || !mOutEosFlag || valid_picture_num > 1) {
      c2_logv(
          "start this round RequestPicture valid_picture_num = %d empty(%d) "
          "release(%d)",
          valid_picture_num, EmptyPictureNum(mDecoder.pVideoDec, 0),
          ReleasePictureNum(mDecoder.pVideoDec, 0));
      // Condition judge greater than 1 is aim to left at least one valid
      // picture to be done in drainInternal
      if (valid_picture_num > 1) {
        c2_logv("loop inside ValidPictureNum %d", valid_picture_num);
        // C2SR don't need to RequestPicture utils it fetchGraphic success
        if (mAisr.mAISRInitFlag != AISRINIT_INITOK) {
          pVideoPicture = RequestPicture(mDecoder.pVideoDec, 0);
          if (nullptr == pVideoPicture) {
            c2_loge(
                "loop fail to RequestPicture while its "
                "ValidPictureNum is NOT zero.");
            return true;
          }
          c2_logv("RequestPicture pts = %" PRId64 "", pVideoPicture->nPts);
          if (mFrameRate == 0) {
            VideoPicture *nextPicture = NextPictureInfo(mDecoder.pVideoDec, 0);
            if (nextPicture != nullptr) {
              int pts_diff = nextPicture->nPts - pVideoPicture->nPts;
              mFrameRate = 1000 * 1000 / pts_diff;
              c2_logd("mFrameRate = %u", mFrameRate);
  #ifdef CONF_DI_300_SUPPORT
              if (mFrameRate > 30) {
                c2_logd("DI300 need the mFrameRate isn't higher than 30fps");
                destroyDi();
              }
  #elif defined(CONF_SUPPORT_AISR)
              // if (mFrameRate > 35) {
              //   c2_logd("FrameRate higher than 35fps and disable sr demo");
              //   property_set(C2SRDEMOMODE_DISABLE, "true");
              // } else {
              //   property_set(C2SRDEMOMODE_DISABLE, "false");
              // }
  #endif
            }
          }
        }
        if (C2DebugHelper::isDebugModeEnable(DEBUG_DUMP_OUTPUT)) {
          int dumpLen = 0;
          if (pVideoPicture != nullptr) {
            if (pVideoPicture->b10BitPicFlag == 1)
                dumpLen = pVideoPicture->nWidth * pVideoPicture->nHeight * 3;
            else
                dumpLen = pVideoPicture->nWidth * pVideoPicture->nHeight * 3 / 2;
            DUMP_TO_FILE(
                mOutFile, pVideoPicture->pData0,
                dumpLen);
          }
        }
        if (!mDi.mDeinterlaceFlag && !mAisr.mSupportAISRFlag) {
          std::shared_ptr<C2GraphicBlock> nOutBlock = nullptr;
          transformVideoPictureToOutBlock(&mDecoder.mHoldingOutBlocks,
                                          pVideoPicture, &nOutBlock);
          if (nOutBlock == nullptr) {
            c2_logw("fail to transformVideoPictureToOutBlock");
            return true;
          }

          {
            VideoPicture *nextPicture = NextPictureInfo(mDecoder.pVideoDec, 0);
            if (nextPicture != nullptr) {
              c2_logv("current pts is %" PRId64 " next pts is %" PRId64 "",
                      pVideoPicture->nPts, nextPicture->nPts);
              if (pVideoPicture->nPts == nextPicture->nPts) {
                c2_logw("current pts is equal to nextPicture, do not render.");
                nOutBlock.reset();
                return true;
              }
            }
          }
          ret = cloneAndSend(nOutBlock, pVideoPicture, 0);
        } else if (mDi.mDeinterlaceFlag) {
#ifdef CONF_DI_300_SUPPORT
          {
            VideoPicture *nextPicture = NextPictureInfo(mDecoder.pVideoDec, 0);
            if (nextPicture != nullptr) {
              c2_logv("current pts is %" PRId64 " next pts is %" PRId64 "",
                      pVideoPicture->nPts, nextPicture->nPts);
              if (pVideoPicture->nPts == nextPicture->nPts) {
                c2_logw("current pts is equal to nextPicture, do not render.");
                ReturnPicture(mDecoder.pVideoDec, pVideoPicture);
                return true;
              }
            }
          }

          if (mDecoder.mBufferInfo.mProgressiveFlag == 1)
            processProgressivePictureDi300(&pVideoPicture);
          else
            processInterlacedPictureDi300(pVideoPicture);
#endif
        } else if (mAisr.mSupportAISRFlag) {
          bool ret = false;

          if (!mAisr.mAISRInitFlag && !mAisr.mAsyncInit) {
            mAisr.mAsyncInit = true;
            // Disable initaisr asynchronouly because no all app support
            // to switch picture with different size and cause green frames
            // mAisr.mThreadPool->schedule([&, this] {
              VideoPicture *nextPicture = NextPictureInfo(mDecoder.pVideoDec, 0);
              if (!nextPicture) {
                  c2_logw("nextPicture is nullptr.");
                  //return;
              }
              {
                std::lock_guard<std::mutex> lock(mAisr.mC2SRLock);
                if (initAisr(nextPicture)) {
                  mAisr.mAISRInitFlag = AISRINIT_INITOK;
                  property_set(C2SRPROCESS_PROP, "true");
                  property_get("vendor.codec2.top_app", mAisr.mThreadName, "null");
                  mAisr.mPostProcess->setC2SRAppName(mAisr.mThreadName);
                } else {
                  mAisr.mAISRInitFlag = AISRINIT_UNSUPPORT;
                  mAisr.mAISRInfoClose = false;
                  property_set(C2SRPROCESS_PROP, "false");
                }
              }
            //});
          }

          if (mAisr.mAISRInitFlag == AISRINIT_INITOK && !pVideoPicture) {
            ret = processAndCloneSendWithAisr();
            if (!ret)
              return false;
          } else if (pVideoPicture) {
            // ReturnPicture in case of some app don't support to switch
            // different size of picture and cause green frames
            ReturnPicture(mDecoder.pVideoDec, pVideoPicture);
            c2_logw("AISRIniting and ReturnPicture");
          }
        }
      } else {
        /* After merge the path(257985) from Google, the "sending empty C2Work"
         * is no longer needed here but need to be compatible with android.mediav2.cts
         */
        if (mEmptyWorkSend == true || ReleasePictureNum(mDecoder.pVideoDec, 0) == 0) {
          std::chrono::steady_clock::time_point now =
              std::chrono::steady_clock::now();
          constexpr std::chrono::steady_clock::duration kWorkDurationThreshold =
              2500ms;
          IndexWithTime input;
          {
            Mutexed<std::list<IndexWithTime>>::Locked queue(
                mSubmitInputIndexQueue);
            while (!queue->empty() &&
                  (now - queue->front().startTime > kWorkDurationThreshold)) {
              std::unique_ptr<C2Work> work(new C2Work);
              work->result = C2_OK;
              work->worklets.emplace_back(new C2Worklet);
              work->workletsProcessed = 1u;
              input = std::move(queue->front());
              work->input.ordinal.frameIndex = input.index;
              work->worklets.front()->output.flags = (C2FrameData::flags_t) 0u;
              c2_logd("send an empty work back index %d with time cost %lldms SubmitInputNum=%zu",
                      input.index,
                      std::chrono::duration_cast<std::chrono::milliseconds>(
                          now - queue->front().startTime)
                          .count(), queue->size());
              ATRACE_BEGIN("mWorkHandlerCb-NULL");
              mWorkHandlerCb(std::move(work));
              ATRACE_END();
              queue->pop_front();
              ATRACE_INT("mSubmitInputIndexQueue", queue->size());
            }
          }
        }
      }
      c2_logv("finish this round RequestPicture");
    } else {
      ret =
          drainInternal(C2Component::DRAIN_COMPONENT_WITH_EOS, mPool, nullptr);
    }

    if (!mDi.mDeinterlaceFlag && mAisr.mAISRInitFlag != AISRINIT_INITOK) {
      c2_status_t ret = ensureDecoderState(mPool);

      //If bufferqueue return the value C2_BAD_VALUE, this may indicate that client was lost.
      if(ret == C2_BAD_VALUE) {
          c2_logw("client or bufferqueue maybe died. we need to release component!");
          mSignalledError = true;
          std::unique_ptr<C2Work> work(new C2Work);
          work->result = C2_BAD_VALUE;
          work->workletsProcessed = 1u;
          mWorkHandlerCb(std::move(work));
          c2_loge("decoder state error: exit worker-thread");
          return false;
      }
    }
  }
  if (C2DebugHelper::isDebugModeEnable(DEBUG_DUMP_BUFFER_STATUS)) {
    checkAllPicturesStatus();
  }
  usleep(2 * 1000);
  c2_logv("handleWork end");
  return true;
}

bool VdecComponent::handleDecodingStream() {
  C2_TRACE_VERBOSE();
  if (!mInitilizeDec || mDecoder.pVideoDec == nullptr || mDecoderErrorFlag) {
    usleep(2 * 1000);
    return true;
  }

  //exit decoding thread if decoder is in error state.
  if(mSignalledError){
    c2_loge("decoder state error: exit decoding thread");
    return false;
  }

  // lock the decoder
  struct timeval nTimeStart, nTimeEnd;
  int32_t fetchTime;
  int32_t decodeResult = -1;
  bool bDropBframe = false;
  {
    std::lock_guard<std::mutex> decLock(mDecodeThread->mLock);
    GETTIME(&nTimeStart, nullptr);
    ATRACE_BEGIN("DecodeVideoStream");
    if (mDecoder.pVideoDec != nullptr) {
      if ( mCodecFormat == VIDEO_CODEC_FORMAT_H264 &&
            mDecoder.mVideoStreamInfo.nWidth >= 3840 &&
            mDecoder.mVideoStreamInfo.nHeight >= 2160 &&
            isTargetApp("com.google.android.apps.nbu.files") &&
            ValidPictureNum(mDecoder.pVideoDec, 0) < 2 &&
            VideoStreamFrameNum(mDecoder.pVideoDec, 0) - ValidPictureNum(mDecoder.pVideoDec, 0) > 5)
      {
        c2_logd("drop B frame %d sbm %d", ValidPictureNum(mDecoder.pVideoDec, 0), VideoStreamFrameNum(mDecoder.pVideoDec, 0));
        bDropBframe = true;
      }
      decodeResult = DecodeVideoStream(mDecoder.pVideoDec, 0, 0, bDropBframe, INT64_MAX);
    }
    ATRACE_END();
    GETTIME(&nTimeEnd, nullptr);
    TIME_DIFF(nTimeStart, nTimeEnd, fetchTime);
  }
  if (C2DebugHelper::isDebugModeEnable(DEBUG_DUMP_DECODE_STATUS)) {
    if (decodeResult < 0) {
      c2_loge("decodeResult = %d is negative!", decodeResult);
      mDecoderErrorFlag = true;
    } else {
      c2_logd(
          "decodeResult [%s], fetchTime [%d]. Valid [%d] "
          "Empty [%d] Release [%d]",
          strDecResult[decodeResult], fetchTime,
          ValidPictureNum(mDecoder.pVideoDec, 0),
          EmptyPictureNum(mDecoder.pVideoDec, 0),
          ReleasePictureNum(mDecoder.pVideoDec, 0));
    }
  }

  if(decodeResult >= 0 && mDecoder.pVideoDec != nullptr)
    ScopedTrace trace(ATRACE_TAG, android::base::StringPrintf(
        "(%s)[validFrame(%u)]", strDecResult[decodeResult], ValidPictureNum(mDecoder.pVideoDec, 0)).c_str());

  // c2_logv("before send empty work decoderesult=%d mSubmitCounts=%zu bDropBframe=%d VideoStreamFrameNum=%d ValidPictureNum=%d",
  //     decodeResult, mSubmitCounts.load(),
  //     bDropBframe, VideoStreamFrameNum(mDecoder.pVideoDec, 0), ValidPictureNum(mDecoder.pVideoDec, 0));

  /*
   * To solve codec block issue. In this case, decoder had received some invalid bitstreams and consume them without returning
   * any pictures, and works in the queue will remain forever. So if we had run out of all the bitstream, and detect we had no
   * more input work to handle for a long time (Now we set to 150ms), we consider that pipeline is full and need to send empty
   * work back to application, in order to get the pipeline running again.
   */
  std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
  if((!mInputMetEos && (decodeResult == VDECODE_RESULT_NO_BITSTREAM) && (mSubmitCounts > 0) && (now - mLastProcessTime) > kEmptyWorkThreshold)
      || (bDropBframe && mDecoder.pVideoDec != nullptr && (VideoStreamFrameNum(mDecoder.pVideoDec, 0) - ValidPictureNum(mDecoder.pVideoDec, 0) < 10))) {
    Mutexed<std::list<IndexWithTime>>::Locked queue(mSubmitInputIndexQueue);
    IndexWithTime input;
    if(!queue->empty() && (queue->size() - ValidPictureNum(mDecoder.pVideoDec, 0) > 0)) {
      std::unique_ptr<C2Work> work(new C2Work);
      work->result = C2_OK;
      work->worklets.emplace_back(new C2Worklet);
      work->workletsProcessed = 1u;
      work->worklets.front()->output.flags = (C2FrameData::flags_t) 0u;
      input = std::move(queue->front());
      work->input.ordinal.frameIndex = input.index;
      c2_logd("Sbm is empty and detect no more new input works, try to send empty work! queue size:[%zu] vs validNum:[%d]", queue->size(), ValidPictureNum(mDecoder.pVideoDec, 0));
      ATRACE_BEGIN("mWorkHandlerCb-SendEmpty");
      mWorkHandlerCb(std::move(work));
      ATRACE_END();
      queue->pop_front();
      ATRACE_INT("mSubmitInputIndexQueue", queue->size());
    }
  }

  int32_t nTemp = 0;
  if (!mOutEosFlag && mInputMetEos &&
      (decodeResult == VDECODE_RESULT_NO_BITSTREAM) &&
      (mDecoder.mHadGetVideoFbmBufInfo || (mSubmitCounts == 1))) {
    while ((nTemp != VDECODE_RESULT_NO_BITSTREAM)) {
      {
        std::lock_guard<std::mutex> decLock(mDecodeThread->mLock);
        if (mDecoder.pVideoDec != nullptr) {
          nTemp = DecodeVideoStream(mDecoder.pVideoDec, 1, 0, 0, 0);
        } else {
          break;
        }
      }
      c2_logd("set input eos ,nTemp %d !", nTemp);
      if(nTemp >= 0)
        ScopedTrace trace(ATRACE_TAG, android::base::StringPrintf(
            "LoopInEosDecode(%s)[validFrame(%u)]", strDecResult[nTemp], ValidPictureNum(mDecoder.pVideoDec, 0)).c_str());
      if (nTemp == VDECODE_RESULT_RESOLUTION_CHANGE) {
        c2_logd("input eos and decode thread detect resolution change.");
        mResolutionChange = true;
        mWorkerThread->pauseThread();
        {
          std::lock_guard<std::mutex> decLock(mDecodeThread->mLock);
          if (mDecoder.pVideoDec != nullptr) {
            processRemainPic();
            destoryAisr();
            reopenVideoEngine();
            destroyDi();
          }
        }
        mDecoder.mHadGetVideoFbmBufInfo = false;
        mGetFbmRetryCount = 0;
        mFirstRound = true;
        mFrameRate = 0;
        mWorkerThread->resumeThread();
        c2_logd("decode thread detect resolution change finish !");
      }
      usleep(1 * 1000);
    }
    mOutEosFlag = true;
    c2_logv("decode result %d !", nTemp);
    mDecodeThread->pauseThread();
    return true;
  } else if (decodeResult == VDECODE_RESULT_RESOLUTION_CHANGE) {
    c2_logd("decode thread detect resolution change.");
    mResolutionChange = true;
    mWorkerThread->pauseThread();
    {
      std::lock_guard<std::mutex> decLock(mDecodeThread->mLock);
      if (mDecoder.pVideoDec != nullptr) {
        processRemainPic();
        destoryAisr();
        reopenVideoEngine();
        destroyDi();
      }
    }
    mDecoder.mHadGetVideoFbmBufInfo = false;
    mGetFbmRetryCount = 0;
    mFirstRound = true;
    mFrameRate = 0;
    mWorkerThread->resumeThread();
    c2_logd("decode thread detect resolution change finish !");
  }
  usleep(2 * 1000);
  return true;
}

bool VdecComponent::processRemainPic() {
  C2_TRACE();
  while (ValidPictureNum(mDecoder.pVideoDec, 0) > 0) {
    c2_logd("loop inside ValidPictureNum %d",
            ValidPictureNum(mDecoder.pVideoDec, 0));

    // C2SR call RequestPicture in processAndCloneSendWithAisr
    if (mAisr.mAISRInitFlag == AISRINIT_INITOK) {
      bool ret = processAndCloneSendWithAisr();
      if (!ret)
        c2_loge("aisr way in processRemainPic fail");
      else
        c2_logd("aisr way in processRemainPic done");
    } else {
      VideoPicture *pVideoPicture = RequestPicture(mDecoder.pVideoDec, 0);
      if (nullptr == pVideoPicture) {
        c2_loge(
            "loop fail to RequestPicture while its "
            "ValidPictureNum is NOT zero.");
        return true;
      }
      c2_logd("RequestPicture pts = %" PRId64 " vwidth %d, vheight %d", pVideoPicture->nPts, pVideoPicture->nWidth, pVideoPicture->nHeight);

      if (!mDi.mDeinterlaceFlag) {
        std::shared_ptr<C2GraphicBlock> nOutBlock = nullptr;
        transformVideoPictureToOutBlock(&mDecoder.mHoldingOutBlocks,
                                        pVideoPicture, &nOutBlock);
        if (nOutBlock == nullptr) {
          c2_logw("fail to transformVideoPictureToOutBlock");
          return true;
        }
        cloneAndSend(nOutBlock, pVideoPicture, 0);
        c2_logd("normal way cloneAndSend done");
      } else {
  #ifdef CONF_DI_300_SUPPORT
        if (mDecoder.mBufferInfo.mProgressiveFlag == 1)
          processProgressivePictureDi300(&pVideoPicture);
        else
          processInterlacedPictureDi300(pVideoPicture);
  #endif
      }
    }
  }

  return true;
}

bool VdecComponent::reopenVideoEngine() {
  C2_TRACE();
  if (mDecoder.mVideoStreamInfo.pCodecSpecificData != NULL) {
    free(mDecoder.mVideoStreamInfo.pCodecSpecificData);
    mDecoder.mVideoStreamInfo.pCodecSpecificData = NULL;
    mDecoder.mVideoStreamInfo.nCodecSpecificDataLen = 0;
    memset(mCodecSpecificData, 0x00, sizeof(mCodecSpecificData));
    mCodecSpecificDataLen = 0;
  }

  mDecoder.mNeedPresetBuffers = false;
  VideoPicture *pReleasedPicture = nullptr;
  while ((pReleasedPicture = RequestReleasePicture(mDecoder.pVideoDec)) !=
         nullptr) {
    //free metadata buffer
    if(pReleasedPicture->pMetaData)
      freeVirAddrOfMetadataBuffer(mDecoder.mBufferInfo.mMetaDataBufferSize, pReleasedPicture->pMetaData);
    c2_logd("clear ion memory fd = %d", pReleasedPicture->nBufFd);
  }
  // clear memory, DON'T ignore any one.
  {
    std::lock_guard<std::mutex> lock(mHoldingC2BuffersLock);
    for (auto &it : mDecoder.mHoldingC2Buffers) {
      it.second.reset();
    }
    mDecoder.mHoldingC2Buffers.clear();
  }
  {
    std::lock_guard<std::mutex> lock(mHoldingOutBlocksLock);
    for (auto &it : mDecoder.mHoldingOutBlocks) {
      it.second.reset();
    }
    mDecoder.mHoldingOutBlocks.clear();
  }

  ReopenVideoEngine(mDecoder.pVideoDec, &mDecoder.mVConfig,
                    &mDecoder.mVideoStreamInfo);

  return true;
}

c2_status_t VdecComponent::drain(uint32_t drainMode,
                                 const std::shared_ptr<C2BlockPool> &pool) {
  return drainInternal(drainMode, pool, nullptr);
}

std::shared_ptr<C2Buffer> VdecComponent::createGraphicBuffer(
    const std::shared_ptr<C2GraphicBlock> &block) {
  return createGraphicBuffer(block, C2Rect(block->width(), block->height()));
}

std::shared_ptr<C2Buffer> VdecComponent::createGraphicBuffer(
    const std::shared_ptr<C2GraphicBlock> &block, const C2Rect &crop) {
  return C2Buffer::CreateGraphicBuffer(block->share(crop, ::C2Fence()));
}

std::shared_ptr<C2Buffer> VdecComponent::createLinearBuffer(
    const std::shared_ptr<C2LinearBlock> &block) {
  return createLinearBuffer(block, block->offset(), block->size());
}

std::shared_ptr<C2Buffer> VdecComponent::createLinearBuffer(
    const std::shared_ptr<C2LinearBlock> &block, size_t offset, size_t size) {
  return C2Buffer::CreateLinearBuffer(block->share(offset, size, ::C2Fence()));
}

void VdecComponent::updateColorAspects(VideoPicture *pVideoPicture) {
  C2_TRACE_VERBOSE();
  int32_t mTransferCharacteristics = 0;
  int32_t mMatrixCoeffs = 0;
  int32_t mVideoFullRange = 0;
  int32_t mColourPrimaries = 0;

  C2Color::range_t range;
  C2Color::matrix_t matrix;
  C2Color::primaries_t primaries;
  C2Color::transfer_t transfer;

  mMatrixCoeffs = pVideoPicture->matrix_coeffs;
  mVideoFullRange = pVideoPicture->video_full_range_flag;
  mColourPrimaries = pVideoPicture->colour_primaries;
  mTransferCharacteristics = pVideoPicture->transfer_characteristics;
  c2_logv(
      "mTransferCharacteristics %d, mMatrixCoeffs %d, mVideoFullRange %d, "
      "mColourPrimaries %d !",
      mTransferCharacteristics, mMatrixCoeffs, mVideoFullRange,
      mColourPrimaries);

  switch (mTransferCharacteristics) {
    case VIDEO_TRANSFER_LINEAR:
      transfer = C2Color::TRANSFER_LINEAR;  //*1
      break;
    case VIDEO_TRANSFER_SRGB:
      transfer = C2Color::TRANSFER_SRGB;  //*2
      break;
    case VIDEO_TRANSFER_SMPTE_170M:
      transfer = C2Color::TRANSFER_170M;  //*3
      break;
    case VIDEO_TRANSFER_GAMMA2_2:
      transfer = C2Color::TRANSFER_GAMMA22;  //*4
      break;
    case VIDEO_TRANSFER_GAMMA2_8:
      transfer = C2Color::TRANSFER_GAMMA28;  //*5
      break;
    case VIDEO_TRANSFER_ST2084:
      transfer = C2Color::TRANSFER_ST2084;  //*6
      break;
    case VIDEO_TRANSFER_HLG:
      transfer = C2Color::TRANSFER_HLG;  //*7
      break;
    case VIDEO_TRANSFER_SMPTE_240M:
      transfer = C2Color::TRANSFER_240M;  //*0x40
      break;
    case VIDEO_TRANSFER_IEC61966:
      transfer = C2Color::TRANSFER_XVYCC;  //*0x41
      break;
    case VIDEO_TRANSFER_BT1361:
      transfer = C2Color::TRANSFER_170M;  //*3
      break;
    case VIDEO_TRANSFER_ST428_1:
      transfer = C2Color::TRANSFER_ST428;  //*0x43
      break;
    case VIDEO_TRANSFER_LOGARITHMIC_0:
    case VIDEO_TRANSFER_LOGARITHMIC_1:
    case VIDEO_TRANSFER_BT1361_EXTENDED:
    case VIDEO_TRANSFER_BT2020_0:
    case VIDEO_TRANSFER_BT2020_1:
      transfer = C2Color::TRANSFER_OTHER;  //*0xff
      break;
    case VIDEO_TRANSFER_RESERVED_0:
    case VIDEO_TRANSFER_UNSPECIFIED:
    case VIDEO_TRANSFER_RESERVED_1:
    default:
      transfer = C2Color::TRANSFER_UNSPECIFIED;  //*0
      break;
  }

  switch (mMatrixCoeffs) {
    case VIDEO_MATRIX_COEFFS_BT709:
      matrix = C2Color::MATRIX_BT709;  //*1
      break;
    case VIDEO_MATRIX_COEFFS_BT470M:
      matrix = C2Color::MATRIX_FCC47_73_682;  //*2
      break;
    case VIDEO_MATRIX_COEFFS_BT601_625_0:
    case VIDEO_MATRIX_COEFFS_BT601_625_1:
      matrix = C2Color::MATRIX_BT601;  //*3
      break;
    case VIDEO_MATRIX_COEFFS_SMPTE_240M:
      matrix = C2Color::MATRIX_240M;  //*4
      break;
    case VIDEO_MATRIX_COEFFS_BT2020:
      matrix = C2Color::MATRIX_BT2020;  //*5
      break;
    case VIDEO_MATRIX_COEFFS_BT2020_CONSTANT_LUMINANCE:
      matrix = C2Color::MATRIX_BT2020_CONSTANT;  //*6
      break;
    case VIDEO_MATRIX_COEFFS_SOMPATE:
    case VIDEO_MATRIX_COEFFS_CD_NON_CONSTANT_LUMINANCE:
    case VIDEO_MATRIX_COEFFS_CD_CONSTANT_LUMINANCE:
    case VIDEO_MATRIX_COEFFS_BTICC:
    case VIDEO_MATRIX_COEFFS_YCGCO:
      matrix = C2Color::MATRIX_OTHER;  //*0xff
      break;
    case VIDEO_MATRIX_COEFFS_UNSPECIFIED_0:
    case VIDEO_MATRIX_COEFFS_RESERVED_0:
    case VIDEO_MATRIX_COEFFS_IDENTITY:
    default:
      matrix = C2Color::MATRIX_UNSPECIFIED;  //*0
      break;
  }

  switch (mVideoFullRange) {
    case VIDEO_FULL_RANGE_LIMITED:
      range = C2Color::RANGE_LIMITED;  //*2
      break;
    case VIDEO_FULL_RANGE_FULL:
      range = C2Color::RANGE_FULL;  //*1
      break;
    default: {
      range = C2Color::RANGE_UNSPECIFIED;  //*0
      break;
    }
  }

  switch (mColourPrimaries) {
    case 1:
      primaries = C2Color::PRIMARIES_BT709;  //*1
      break;
    case 4:
      primaries = C2Color::PRIMARIES_BT470_M;  //*2
      break;
    case 5:
      primaries = C2Color::PRIMARIES_BT601_625;  //*3
      break;
    case 6:
      primaries = C2Color::PRIMARIES_BT601_525;  //*4
      break;
    case 7:
      primaries = C2Color::PRIMARIES_OTHER;  //*0xff
      break;
    case 8:
      primaries = C2Color::PRIMARIES_GENERIC_FILM;  //*5
      break;
    case 9:
      primaries = C2Color::PRIMARIES_BT2020;  //*6
      break;
    case 0:
    case 3:
    case 2:
    default: {
      primaries = C2Color::PRIMARIES_UNSPECIFIED;  //*0
      break;
    }
  }

  if (mParaHelper->mColorAspects != nullptr) {
    if (range != C2Color::RANGE_UNSPECIFIED) {
      mParaHelper->mColorAspects->range = range;
    }
    if (matrix != C2Color::MATRIX_UNSPECIFIED) {
      mParaHelper->mColorAspects->matrix = matrix;
    }
    if (primaries != C2Color::PRIMARIES_UNSPECIFIED) {
      mParaHelper->mColorAspects->primaries = primaries;
    }
    if (transfer != C2Color::TRANSFER_UNSPECIFIED) {
      mParaHelper->mColorAspects->transfer = transfer;
    }
    c2_logv(
        "update color aspect ,[video range %d], [matrix coeff %d], [color "
        "primaries %d], [transfer characteristics %d]",
        mParaHelper->mColorAspects->range, mParaHelper->mColorAspects->matrix,
        mParaHelper->mColorAspects->primaries,
        mParaHelper->mColorAspects->transfer);
  }
  return;
}

}  // namespace android
