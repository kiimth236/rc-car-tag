#pragma once
#include <stdint.h>
#include "rcar_types.h"

// 차마다 다른 설정 (NVS "rcar"). carId 0 = 아직 안 정함
struct CarSettings {
  uint8_t carId;
  rcar::Role role;
  bool invertL, invertR;
  int minDutyL, minDutyR;
  // 왼쪽 · 오른쪽 모터가 L298N 에 반대로 꽂힌 차 (왼쪽 = OUT1·OUT2, 오른쪽 = OUT3·OUT4) → 프로그램이 단자를 바꿔 씀.
  // invertL · minDutyL 등은 언제나 "차의 왼쪽 모터" 값 (단자가 아니라 바퀴 기준)
  bool swapLR;
  float vbatK;
  float hallThresholdMv;
  uint32_t pwmHz;
  char name[9];      // 화면 이름 (0~2글자, UTF-8 8바이트 이하 + 끝 0)
  uint16_t gameSec;  // 게임 시간(초), 추격차가 마지막 값을 기억
  float hallBase;    // 홀 기준값(mV, 추격차), 0 = 없음
};

CarSettings settingsDefaults();
CarSettings settingsLoad();  // "rcar" 에 없는 값은 예전 점검 프로그램("car1") 값 → 기본값 순서로
void settingsSave(const CarSettings& s);
void settingsClear();
