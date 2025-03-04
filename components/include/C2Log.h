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

#ifndef ANDROID_COMPONENTS_INCLUDE_C2LOG_H_
#define ANDROID_COMPONENTS_INCLUDE_C2LOG_H_

#include <cutils/properties.h>
#include <errno.h>
#include <log/log.h>

#include <string>
#include <sys/syscall.h>

using namespace android;
#define c2_logv(fmt, arg...) \
  ALOGV("[%s] <%s:%u>: " fmt, COMPONENT_NAME, __FUNCTION__, __LINE__, ##arg)

#define c2_logd(fmt, arg...) \
  ALOGD("[%s] <%s:%u>: " fmt, COMPONENT_NAME, __FUNCTION__, __LINE__, ##arg)

#define c2_logi(fmt, arg...) \
  ALOGI("[%s] <%s:%u>: " fmt, COMPONENT_NAME, __FUNCTION__, __LINE__, ##arg)

#define c2_logw(fmt, arg...) \
  ALOGW("[%s] <%s:%u>: " fmt, COMPONENT_NAME, __FUNCTION__, __LINE__, ##arg)

#define c2_loge(fmt, arg...) \
  ALOGE("[%s] <%s:%u>: " fmt, COMPONENT_NAME, __FUNCTION__, __LINE__, ##arg)

#define C2_TRACE() \
  do {             \
    c2_logd("");   \
  } while (0)

#define C2_TRACE_VERBOSE() \
  do {                     \
    c2_logv("");           \
  } while (0)

const std::string CODEC2_DUMP_DIR("/data/vendor/codec2/");
const std::string INPUT_VDEC_DUMP_PATH(CODEC2_DUMP_DIR + "decode_input");
const std::string OUTPUT_VDEC_DUMP_PATH(CODEC2_DUMP_DIR + "decode_output");
const std::string INPUT_VENC_DUMP_PATH(CODEC2_DUMP_DIR + "encode_input");
const std::string OUTPUT_VENC_DUMP_PATH(CODEC2_DUMP_DIR + "encode_output");
const std::string DAT_DUMP_EXT("dat");
const std::string YUV_DUMP_EXT("yuv");


#define GENERATE_VDEC_INPUT_FILE_NAMES()                                  \
  {                                                                       \
    GETTIME(&mTimeStart, NULL);                                           \
    strcpy(mInFile, "");                                                  \
    sprintf(mInFile, "%s_%ld.%ld(%ld_%ld).%s",                            \
            INPUT_VDEC_DUMP_PATH.c_str(),                                 \
            mTimeStart.tv_sec, mTimeStart.tv_usec,                        \
            syscall(SYS_getpid), syscall(SYS_gettid),                     \
            DAT_DUMP_EXT.c_str()); \
  }

#define GENERATE_VDEC_OUTPUT_FILE_NAMES(width, height)                    \
  {                                                                       \
    GETTIME(&mTimeStart, NULL);                                           \
    strcpy(mOutFile, "");                                                 \
    sprintf(mOutFile, "%s_%dx%d_%ld.%ld(%ld_%ld).%s",                     \
            OUTPUT_VDEC_DUMP_PATH.c_str(), width, height,                 \
            mTimeStart.tv_sec, mTimeStart.tv_usec, syscall(SYS_getpid),   \
            syscall(SYS_gettid), YUV_DUMP_EXT.c_str());                   \
  }

#define GENERATE_VDEC_SR_OUTPUT_FILE_NAMES(width, height)                 \
  {                                                                       \
    GETTIME(&mTimeStart, NULL);                                           \
    strcpy(mSROutFile, "");                                               \
    sprintf(mSROutFile, "%s_c2sr_%dx%d_%ld.%ld(%ld_%ld).%s",              \
            OUTPUT_VDEC_DUMP_PATH.c_str(), width, height,                 \
            mTimeStart.tv_sec, mTimeStart.tv_usec, syscall(SYS_getpid),   \
            syscall(SYS_gettid), YUV_DUMP_EXT.c_str());                   \
  }

#define GENERATE_VENC_FILE_NAMES()                                        \
  {                                                                       \
    GETTIME(&mTimeStart, NULL);                                           \
    strcpy(mInFile, "");                                                  \
    sprintf(mInFile, "%s_%ld.%ld(%ld_%ld).%s",                            \
            INPUT_VENC_DUMP_PATH.c_str(), mTimeStart.tv_sec,              \
            mTimeStart.tv_usec, syscall(SYS_getpid), syscall(SYS_gettid), \
            YUV_DUMP_EXT.c_str());                                        \
    strcpy(mOutFile, "");                                                 \
    sprintf(mOutFile, "%s_%ld.%ld(%ld_%ld).%s",                           \
            OUTPUT_VENC_DUMP_PATH.c_str(), mTimeStart.tv_sec,             \
            mTimeStart.tv_usec, syscall(SYS_getpid), syscall(SYS_gettid), \
            DAT_DUMP_EXT.c_str()); \
  }

#define CREATE_DUMP_FILE(m_filename)                                     \
  {                                                                      \
    FILE *fp = fopen(m_filename, "wb");                                  \
    if (fp != NULL) {                                                    \
      c2_logv("Opened file %s", m_filename);                             \
      fclose(fp);                                                        \
    } else {                                                             \
      c2_loge("Could not open file %s %s", m_filename, strerror(errno)); \
    }                                                                    \
  }

#define DUMP_TO_FILE(m_filename, m_buf, m_size)                              \
  {                                                                          \
    FILE *fp = fopen(m_filename, "ab");                                      \
    if (fp != NULL && m_buf != NULL) {                                       \
      int size = static_cast<int>(m_size);                                   \
      int i = fwrite(m_buf, 1, size, fp);                                    \
      c2_logv("fwrite ret %d to write %d", i, size);                         \
      if (i != size) {                                                       \
        c2_loge("Error in fwrite, returned %d", i);                          \
        perror("Error in write to file");                                    \
      }                                                                      \
      fclose(fp);                                                            \
    } else {                                                                 \
      c2_loge("Could not write to file %s %s", m_filename, strerror(errno)); \
      if (fp != NULL) fclose(fp);                                            \
    }                                                                        \
  }

#endif
