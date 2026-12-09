/*
 * =====================================================================
 *  RC카 시연 프로그램 (demo)                         v1  2026-12-09
 * =====================================================================
 *  받침 위에 올린 차 1대를 노트북 USB 로 조종해 "바퀴가 어떻게 도는지" 보여 줍니다.
 *  노트북: docs/rc-car-demo-panel.html 을 크롬 · 엣지로 열고 [차 연결] → COM 포트 고르기
 *
 *  - 바퀴 계산은 게임 프로그램(main.cpp)과 같은 코드입니다:
 *    조이스틱 → Drive(mixTank · 최소 출력 · 부드러운 가속 · 배터리 보정) → L298N
 *    차에 저장된 설정(좌우 바꿈 · 방향 반전 · 최소 출력 · PWM)도 그대로 씁니다.
 *  - Wi-Fi · 무선(ESP-NOW)은 켜지 않습니다 → 다른 차들의 게임에 섞이지 않습니다.
 *  - 노트북 입력이 0.5초 동안 안 오면 멈춥니다 (게임과 같은 PAD_RX_TIMEOUT_MS).
 *  - 시연이 끝나면 게임 프로그램(esp32dev)을 다시 올리세요.
 *
 *  올리기 : pio run -e demo -t upload     (USB 로 올릴 때는 P5 선을 뽑으세요)
 *
 *  노트북 → 차 (한 줄씩, 115200)
 *    "J x y"  x · y = −100~100 (폰 조이스틱과 같은 형식, x = 오른쪽 +, y = 앞 +)
 *    "?"      차 정보 다시 보내기
 *  차 → 노트북
 *    "S <왼쪽 듀티> <오른쪽 듀티> <이름표> <연결>"   0.1초마다 (듀티 −255~255, 부호 = 방향)
 *    "I car=<번호> swap=<0/1> invL=.. invR=.. minL=.. minR=.. gain=<조향 배율> ver=<버전>"
 * =====================================================================
 */
#include <Arduino.h>
#include <string.h>
#include "../drive.h"
#include "analog_inputs.h"
#include "battery_monitor.h"
#include "drive_label.h"
#include "link_watch.h"
#include "motor_l298n.h"
#include "rcar_config.h"
#include "rgb_led.h"
#include "settings.h"
#include "web_proto.h"

#define DEMO_VERSION "demo-1"

static CarSettings S;
static L298NMotor motorL(cfg::PIN_L_EN, cfg::PIN_L_A, cfg::PIN_L_B, cfg::CH_MOTOR_L);  // OUT3·OUT4 (좌우 바꿈이면 OUT1·OUT2)
static L298NMotor motorR(cfg::PIN_R_EN, cfg::PIN_R_A, cfg::PIN_R_B, cfg::CH_MOTOR_R);  // OUT1·OUT2 (좌우 바꿈이면 OUT3·OUT4)
static Drive drive(motorL, motorR);
static rcar::BatteryMonitor battery;
static rcar::LinkWatch pad(cfg::PAD_RX_TIMEOUT_MS);
static int8_t joyX = 0, joyY = 0;
static uint32_t nextControl = 0, nextBattery = 0, nextStatus = 0, nextLed = 0;

static char line[48];
static size_t lineLen = 0;
static bool lineTooLong = false;

static bool due(uint32_t now, uint32_t& next, uint32_t period) {
  if ((int32_t)(now - next) < 0) return false;
  next = now + period;
  return true;
}

// 폰 화면과 같은 이름 (web_proto.cpp 의 labelStr 과 같게)
static const char* labelName(rcar::DriveLabel l) {
  switch (l) {
    case rcar::DriveLabel::Stop: return "stop";
    case rcar::DriveLabel::Forward: return "fwd";
    case rcar::DriveLabel::Back: return "back";
    case rcar::DriveLabel::Left: return "left";
    case rcar::DriveLabel::Right: return "right";
    case rcar::DriveLabel::SpinLeft: return "spinL";
    case rcar::DriveLabel::SpinRight: return "spinR";
    case rcar::DriveLabel::Blocked: return "blocked";
  }
  return "stop";
}

static void printInfo() {
  Serial.printf("I car=%u swap=%d invL=%d invR=%d minL=%d minR=%d gain=%.2f ver=%s\n", S.carId, (int)S.swapLR,
                (int)S.invertL, (int)S.invertR, S.minDutyL, S.minDutyR, cfg::STEER_GAIN, DEMO_VERSION);
}

// 받은 한 줄 처리. 조이스틱 해석은 게임 프로그램과 같은 parseWebCmd
static void handleLine(const char* s, size_t n, uint32_t now) {
  if (n == 1 && s[0] == '?') {
    printInfo();
    return;
  }
  rcar::WebCmd c;
  if (rcar::parseWebCmd(s, n, c) && c.kind == rcar::WebCmd::Kind::Joy) {
    pad.onRx(now);
    joyX = c.x;
    joyY = c.y;
  }
}

static void readSerial(uint32_t now) {
  while (Serial.available()) {
    char ch = (char)Serial.read();
    if (ch == '\r') continue;
    if (ch == '\n') {
      if (!lineTooLong && lineLen > 0) handleLine(line, lineLen, now);
      lineLen = 0;
      lineTooLong = false;
    } else if (lineLen < sizeof line - 1) {
      line[lineLen++] = ch;
      line[lineLen] = 0;
    } else {
      lineTooLong = true;  // 이상하게 긴 줄은 통째로 버림
    }
  }
}

void setup() {
  motorL.begin(cfg::MOTOR_PWM_HZ_DEFAULT);  // 가장 먼저 모터 정지 상태로
  motorR.begin(cfg::MOTOR_PWM_HZ_DEFAULT);
  Serial.begin(115200);
  ledBegin();
  analogInputsBegin();
  S = settingsLoad();  // 게임 프로그램과 같은 순서로 차 설정 적용
  if (S.swapLR) L298NMotor::swapPins(motorL, motorR);
  motorL.begin(S.pwmHz);
  motorR.begin(S.pwmHz);
  motorL.setInvert(S.invertL);
  motorR.setInvert(S.invertR);
  drive.setMinDuty(S.minDutyL, S.minDutyR);
  Serial.println();
  Serial.println("# RC-CAR demo: docs/rc-car-demo-panel.html");
  printInfo();
}

void loop() {
  uint32_t now = millis();
  readSerial(now);
  bool connected = pad.update(true, now);  // USB 는 늘 붙어 있음 → 0.5초 안에 J 가 왔는지만 봄

  if (due(now, nextBattery, 100)) battery.update(batteryPinVolts() * S.vbatK, now);

  if (due(now, nextControl, cfg::CONTROL_PERIOD_MS)) {  // main.cpp 와 같은 계산
    bool enabled = connected && battery.state() != rcar::BatteryState::Cutoff;
    float throttle = connected ? joyY / 100.0f : 0.0f;
    float steer = connected ? joyX / 100.0f * cfg::STEER_GAIN : 0.0f;
    drive.command(throttle, steer);
    drive.update(now, battery.filtered(), -1.0f, enabled);  // 앞 거리 제한 없음
  }

  if (due(now, nextStatus, 100)) {
    rcar::DriveLabel l = rcar::classifyDrive(drive.dutyL(), drive.dutyR(), false);
    Serial.printf("S %d %d %s %d\n", drive.dutyL(), drive.dutyR(), labelName(l), (int)connected);
  }

  if (due(now, nextLed, 50)) {  // 연결 = 초록, 기다림 = 파랑 깜빡임
    bool blinkOn = (now / 500) % 2 == 0;
    ledWrite(connected ? rcar::Rgb{0, cfg::LED_LEVEL, 0} : rcar::Rgb{0, 0, (uint8_t)(blinkOn ? cfg::LED_LEVEL : 0)});
  }
}
