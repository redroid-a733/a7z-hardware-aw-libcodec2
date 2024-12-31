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

#include "postprocess.h"
#ifdef CONF_SUPPORT_AISR
#include "postprocess-sr.h"
#endif

namespace android {

std::unique_ptr<PostProcess> PostProcess::create(PostProcess::PPType type)
{
    switch (type) {
        case PostProcess::POST_PROCESS_SR:
#ifdef CONF_SUPPORT_AISR
            return std::make_unique<PostProcessSR>();
#else
            return nullptr;
#endif
        default:
            return nullptr;
    }
}

} // namespace android
