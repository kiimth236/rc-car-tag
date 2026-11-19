#pragma once
#include <stdint.h>

namespace rcar {

struct HallConfig {
  float thresholdMv;   // |값 − 기준| 이 이 이상이면 "가까움"
  int confirmSamples;  // 연속 몇 번이면 잡힘 (10ms 간격 × 5 = 50ms). 멀어짐도 이만큼 연속이어야 다시 잼
  float driftAlpha;    // 대기 중 기준값이 따라가는 비율
  float releaseRatio;  // 울린 뒤 |값 − 기준| 이 기준 × 이 값 미만이면 "멀어짐" → 다시 잼
};

constexpr HallConfig kDefaultHallConfig{30.0f, 5, 0.01f, 0.5f};

// 추격차 앞 센서: 자석(도주차)이 다가오면 한 번 울림.
// 한 번 울린 뒤에는 자석이 멀어졌다가(기준 근처) 다시 와야 또 울림 → 붙어 있는 동안 계속 울리지 않음
class HallDetector {
 public:
  explicit HallDetector(const HallConfig& cfg = kDefaultHallConfig) : cfg_(cfg) {}
  void setBaseline(float mv) { baseline_ = mv; }
  void setThreshold(float mv) { cfg_.thresholdMv = mv; }
  // armed = 게임 중이고 고르는 중이 아님. 자석이 다가온 순간에만 true
  bool update(float mv, bool armed);
  void reset() { count_ = 0; awayCount_ = 0; fired_ = false; }
  float delta() const { return delta_; }
  float baseline() const { return baseline_; }
  float threshold() const { return cfg_.thresholdMv; }

 private:
  HallConfig cfg_;
  float baseline_ = 0.0f;
  float delta_ = 0.0f;
  int count_ = 0;
  int awayCount_ = 0;
  bool fired_ = false;
};

}  // namespace rcar
