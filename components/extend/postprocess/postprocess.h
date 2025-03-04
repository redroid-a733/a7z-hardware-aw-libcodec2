/*
 * Copyright (C) 2024  Allwinnertech
 * Author: SWC-GTD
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

#ifndef SUNXI_HWC_POST_PROCESS_H_
#define SUNXI_HWC_POST_PROCESS_H_

#include <memory>

#include <cutils/native_handle.h>
#include <hardware/hwcomposer_defs.h>
//#include <ui/GraphicBuffer.h>
//#include <ui/PixelFormat.h>
//#include <ui/Rect.h>

namespace android {

class PostProcess {
public:
    enum PPType {
        POST_PROCESS_SR,
    };
    static std::unique_ptr<PostProcess> create(PPType type);

    struct Input {
        int format;
        int width, height;
        hwc_rect_t crop;
        hwc_rect_t displayFrame;
        //hwc_transform_t transform;
    };

    struct Output {
        int width;
        int height;
        int width_align;
        int height_align;
        int scale;
    };

    virtual ~PostProcess() = default;
    virtual int initialize() = 0;
    virtual int terminated() = 0;
    virtual bool capable(const Input& in, Output& out) = 0;
    virtual int perform(const Input& in, const Output& out, int inputBufFd, int outputBufFd) = 0;
    virtual void disable() = 0;
    virtual void notifyAisrInfoShow() = 0;
    virtual void notifyAisrInfoClose() = 0;
    virtual void setC2SRAppName(char *name) = 0;
};

} // namespace android

#endif // !SUNXI_HWC_POST_PROCESS_H_
