#include <C2DebugHelper.h>
#include <log/log.h>

namespace android {
bool C2DebugHelper::isDebugModeEnable(DEBUG_MODE mode) {
  static int32_t debug_mode = DEBUG_MODE::DEBUG_NONE;
  int32_t current_mode =
      property_get_int32(PROPERTY_CODEC2_DEBUG, DEBUG_MODE::DEBUG_NONE);
  if (debug_mode != current_mode) {
    debug_mode = current_mode;
  }
  return debug_mode & mode ? true : false;
}
}  // namespace android
