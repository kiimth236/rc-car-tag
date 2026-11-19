#include "hall_detector.h"
#include <math.h>

namespace rcar {

bool HallDetector::update(float mv, bool armed) {
  delta_ = fabsf(mv - baseline_);
  if (fired_) {  // 울린 뒤: 자석이 멀어진 것이 연속으로 보여야 다시 잼 (armed 와 상관없이)
    if (delta_ < cfg_.thresholdMv * cfg_.releaseRatio) {
      if (++awayCount_ >= cfg_.confirmSamples) {
        fired_ = false;
        awayCount_ = 0;
      }
    } else {
      awayCount_ = 0;
    }
  }
  if (!armed) {
    count_ = 0;
    if (delta_ < cfg_.thresholdMv * 0.25f) baseline_ += cfg_.driftAlpha * (mv - baseline_);  // 온도 변화만 따라감
    return false;
  }
  if (fired_) return false;
  if (delta_ >= cfg_.thresholdMv) {
    if (++count_ >= cfg_.confirmSamples) {
      count_ = 0;
      fired_ = true;
      return true;
    }
  } else {
    count_ = 0;
  }
  return false;
}

}  // namespace rcar
