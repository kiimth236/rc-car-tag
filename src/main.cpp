/*
 * RC카 본 프로그램 — 폰 웹 조종(Wi-Fi AP + WebSocket) + ESP-NOW 술래잡기
 * 폰: Wi-Fi RCAR-<차 번호> (비밀번호 rcartag<차 번호>) 에 붙고 브라우저에서 http://192.168.4.1
 * 차 번호 · 역할 · 보정값은 점검 프로그램(car1_test)의 r · m · n · c · k 로 먼저 저장하세요.
 * 추격차는 앞 센서 근처에 자석(도주차)이 없는 곳에서 켜세요 (켤 때 1초 동안 홀 센서 기준값을 잽니다).
 * 도주차는 센서 없이 자석만 답니다. 추격차 센서가 울리면 추격차가 멈추고, 추격차 폰에서 누구를 잡았는지 고릅니다.
 */
#include <Arduino.h>
#include <esp_system.h>
#include <math.h>
#include <string.h>
#include "analog_inputs.h"
#include "battery_monitor.h"
#include "drive.h"
#include "drive_label.h"
#include "drive_math.h"
#include "game.h"
#include "hall_detector.h"
#include "led_patterns.h"
#include "link_watch.h"
#include "motor_l298n.h"
#include "radio.h"
#include "rcar_config.h"
#include "rgb_led.h"
#include "settings.h"
#include "sonar.h"
#include "web_control.h"
#include "web_proto.h"

static CarSettings S;
static L298NMotor motorL(cfg::PIN_L_EN, cfg::PIN_L_A, cfg::PIN_L_B, cfg::CH_MOTOR_L);  // OUT3·OUT4
static L298NMotor motorR(cfg::PIN_R_EN, cfg::PIN_R_A, cfg::PIN_R_B, cfg::CH_MOTOR_R);  // OUT1·OUT2
static Drive drive(motorL, motorR);
static rcar::BatteryMonitor battery;
static uint8_t battDeciV = 0;
static float sonarHist[3] = {-1, -1, -1};
static uint8_t sonarIdx = 0;
static float frontCm = -1;  // −1 = 미검출 또는 안 쏨
static uint32_t nextControl = 0, nextSonar = 0, nextBattery = 0, nextLed = 0, nextLog = 0, nextHall = 0, nextUi = 0;
static rcar::HallDetector hall;
static rcar::Game* game = nullptr;  // 항상 만듦 (차 번호 0 이어도 화면·혼자 놀기용). 무선 게임은 1~4번만
static bool radioOk = false;        // Wi-Fi AP · ESP-NOW 시작됨
static bool espNow = false;         // ESP-NOW 로 게임 메시지를 주고받음 (radioOk && 차 번호 1~4)
static rcar::Phase prevPhase = rcar::Phase::Idle;

// 폰 입력: 조이스틱 J 가 0.5초 안 오면 끊김으로 봄
static rcar::LinkWatch pad(cfg::PAD_RX_TIMEOUT_MS);
static int8_t joyX = 0, joyY = 0;  // 마지막 조이스틱 (−100~100)
static bool everConnected = false;
static bool lastEnabled = false;  // 진단 로그용: 마지막 제어 주기에 모터가 허용됐는가
static uint32_t lastConnected = 0;  // 마지막으로 "연결"이었던 시각 (phoneOk 유예용)

static constexpr size_t kStateJsonCap = 640;  // web_control.cpp 의 kJsonCap 과 같게

static bool due(uint32_t now, uint32_t& next, uint32_t period) {
  if ((int32_t)(now - next) < 0) return false;
  next = now + period;
  return true;
}

static void blinkBoot(rcar::Rgb c, int times) {
  for (int i = 0; i < times; i++) { ledWrite(c); delay(150); ledWrite({0, 0, 0}); delay(150); }
}

// 시리얼 로그용 모드 이름
static const char* modeName(rcar::UiMode m) {
  switch (m) {
    case rcar::UiMode::Menu: return "\xEB\xA9\x94\xEB\x89\xB4";                                       // "메뉴"
    case rcar::UiMode::Lobby: return "\xEA\xB2\x8C\xEC\x9E\x84";                                      // "게임"
    case rcar::UiMode::Solo: return "\xED\x98\xBC\xEC\x9E\x90 \xEB\x86\x80\xEA\xB8\xB0";              // "혼자 놀기"
    case rcar::UiMode::Rename: return "\xEC\x9D\xB4\xEB\xA6\x84 \xEB\xB0\x94\xEA\xBE\xB8\xEA\xB8\xB0";  // "이름 바꾸기"
  }
  return "?";
}

// 폰 명령 하나를 게임·주행 입력에 반영
static void handleCmd(rcar::Game& g, const rcar::WebCmd& c, uint32_t now) {
  using K = rcar::WebCmd::Kind;
  switch (c.kind) {
    case K::Joy:
      pad.onRx(now);
      joyX = c.x;
      joyY = c.y;
      break;
    case K::Select:
      g.onSelect(now);
      break;
    case K::Start:
      if (g.mode() != rcar::UiMode::Menu) g.onStartPressed(now);  // 메뉴 고르기는 페이지가 M 으로 보냄
      break;
    case K::Pick:  // 추격차가 고르는 중일 때만 Game 이 받아들임
      if (c.id == 0) {
        if (g.picking() && c.seq == g.pickSeq()) Serial.println("[\xEC\x9E\xA1\xEA\xB8\xB0] \xEC\xB7\xA8\xEC\x86\x8C");  // "[잡기] 취소"
        g.onPickCancel(c.seq, now);  // 지난 고르기 화면의 취소는 무시
      } else if (g.onPick(c.id, c.seq, now)) {  // 번호가 다르거나 마감이 지났으면 무시
        Serial.printf("[\xEC\x9E\xA1\xEA\xB8\xB0] %u\xEB\xB2\x88 \xEC\x9E\xA1\xEC\x9D\x8C\n", c.id);  // "[잡기] %u번 잡음"
      }
      break;
    case K::Mode:
      g.setMode(c.mode);  // 참가·관전 중에는 Game 이 거부
      break;
    case K::Time: {
      rcar::Phase ph = g.phase();
      if (S.role == rcar::Role::Chaser && g.mode() == rcar::UiMode::Lobby &&
          (ph == rcar::Phase::Idle || ph == rcar::Phase::Over)) {
        g.setGameSeconds(rcar::stepGameSeconds(g.gameSeconds(), c.dir));
        if (g.gameSeconds() != S.gameSec) {  // 추격차만 기억 (도주차는 추격차 값을 따름)
          S.gameSec = g.gameSeconds();
          settingsSave(S);
        }
      }
      break;
    }
    case K::Toggle:
      g.toggleParticipant(c.id, now);
      break;
    case K::Name:
      if (g.mode() == rcar::UiMode::Rename) {
        g.setName(c.name);  // 이상한 이름은 Game 이 무시 → 저장도 안 됨
        if (strcmp(S.name, g.name()) != 0) {
          strncpy(S.name, g.name(), sizeof S.name - 1);
          S.name[sizeof S.name - 1] = 0;
          settingsSave(S);
        }
        g.setMode(rcar::UiMode::Menu);
      }
      break;
    default:
      break;
  }
}

// 폰에 보낼 상태 JSON 을 만들어 웹 태스크에 넘김
static void publishState(rcar::Game& g, uint32_t now) {
  rcar::UiSnapshot s{};
  s.id = S.carId;
  s.role = S.role;
  s.name = g.name();
  s.mode = g.mode();
  s.phase = g.phase();
  s.spectating = g.spectating();
  s.caughtMe = g.caught();
  s.lock = !g.motorsEnabled(now);
  s.participants = g.participantsMask(now);
  s.caughtMask = g.caughtMask();
  s.eligible = g.eligibleMask(now);
  s.msLeft = g.msLeft(now);
  s.gameSec = g.gameSeconds();
  s.winner = g.winner();
  s.label = rcar::classifyDrive(drive.dutyL(), drive.dutyR(), drive.frontBlocked());
  s.battDeciV = battDeciV;
  s.bs = battery.state();
  s.distCm = frontCm >= 0 ? (int16_t)lroundf(fminf(frontCm, 9999.0f)) : -1;  // 안 쏠 때는 frontCm = −1
  s.names[0] = "";
  for (uint8_t i = 1; i <= 4; i++) s.names[i] = g.peerName(i);  // 내 칸은 Game 이 내 이름을 돌려줌
  s.pickMask = g.pickCandidates(now);  // 추격차가 고르는 중(마감 전)일 때만 0 이 아님
  s.pickMsLeft = g.pickMsLeft(now);
  s.pickSeq = g.pickSeq();
  static char json[kStateJsonCap];
  if (rcar::buildStateJson(s, json, sizeof json) > 0) webPublish(json);
}

void setup() {
  motorL.begin(cfg::MOTOR_PWM_HZ_DEFAULT);  // 가장 먼저 모터 정지 상태로
  motorR.begin(cfg::MOTOR_PWM_HZ_DEFAULT);
  Serial.begin(115200);
  ledBegin();
  analogInputsBegin();
  if (cfg::SONAR_INSTALLED) sonarBegin();
  S = settingsLoad();
  if (S.swapLR) L298NMotor::swapPins(motorL, motorR);  // 모터가 좌우 반대로 꽂힌 차: 왼쪽 = OUT1·OUT2, 오른쪽 = OUT3·OUT4
  motorL.begin(S.pwmHz);
  motorR.begin(S.pwmHz);
  motorL.setInvert(S.invertL);
  motorR.setInvert(S.invertR);
  drive.setMinDuty(S.minDutyL, S.minDutyR);

  esp_reset_reason_t rr = esp_reset_reason();
  // "[RC카] 차 %d번 %s · 직전 리셋 원인 %d%s"
  Serial.printf("\n[RC\xEC\xB9\xB4] \xEC\xB0\xA8 %d\xEB\xB2\x88 %s \xC2\xB7 \xEC\xA7\x81\xEC\xA0\x84 \xEB\xA6\xAC\xEC\x85\x8B \xEC\x9B\x90\xEC\x9D\xB8 %d%s\n", S.carId,
                S.role == rcar::Role::Chaser ? "\xEC\xB6\x94\xEA\xB2\xA9" : "\xEB\x8F\x84\xEC\xA3\xBC", (int)rr,
                rr == ESP_RST_BROWNOUT ? " (\xEC\xA0\x84\xEC\x95\x95 \xEB\xB6\x80\xEC\xA1\xB1! \xEB\xB0\xB0\xEC\x84\xA0\xC2\xB7\xEC\xBB\xA4\xED\x8C\xA8\xEC\x8B\x9C\xED\x84\xB0\xC2\xB7\xEB\xB0\xB0\xED\x84\xB0\xEB\xA6\xAC \xED\x99\x95\xEC\x9D\xB8)" : "");
  // "설정: 좌우 바꿈 %d · 방향 반전 L%d R%d · 최소 출력 L%d R%d · PWM %uHz"  (점검 프로그램 w · m · n · f 로 저장한 값)
  Serial.printf("\xEC\x84\xA4\xEC\xA0\x95: \xEC\xA2\x8C\xEC\x9A\xB0 \xEB\xB0\x94\xEA\xBF\x88 %d \xC2\xB7 \xEB\xB0\xA9\xED\x96\xA5 \xEB\xB0\x98\xEC\xA0\x84 L%d R%d \xC2\xB7 \xEC\xB5\x9C\xEC\x86\x8C \xEC\xB6\x9C\xEB\xA0\xA5 L%d R%d \xC2\xB7 PWM %uHz\n",
                (int)S.swapLR, (int)S.invertL, (int)S.invertR, S.minDutyL, S.minDutyR, (unsigned)S.pwmHz);
  if (rr == ESP_RST_BROWNOUT) blinkBoot({cfg::LED_LEVEL, 0, cfg::LED_LEVEL}, 3);  // 보라 3번
  // "[주의] 차 번호가 없습니다. car1_test 의 r 명령으로 정하세요 (지금은 혼자 놀기만)."
  if (S.carId == 0) Serial.println("[\xEC\xA3\xBC\xEC\x9D\x98] \xEC\xB0\xA8 \xEB\xB2\x88\xED\x98\xB8\xEA\xB0\x80 \xEC\x97\x86\xEC\x8A\xB5\xEB\x8B\x88\xEB\x8B\xA4. car1_test \xEC\x9D\x98 r \xEB\xAA\x85\xEB\xA0\xB9\xEC\x9C\xBC\xEB\xA1\x9C \xEC\xA0\x95\xED\x95\x98\xEC\x84\xB8\xEC\x9A\x94 (\xEC\xA7\x80\xEA\xB8\x88\xEC\x9D\x80 \xED\x98\xBC\xEC\x9E\x90 \xEB\x86\x80\xEA\xB8\xB0\xEB\xA7\x8C).");

  rcar::GameConfig gc = rcar::kDefaultGameConfig;
  gc.offlineCatchMs = cfg::RUNNER_OFFLINE_CATCH_MS;
  gc.gameSecDefault = cfg::GAME_SEC_DEFAULT;
  game = new rcar::Game(S.role, S.carId, gc);
  game->setName(S.name);
  game->setGameSeconds(S.gameSec);

  if (S.role == rcar::Role::Chaser) {  // 홀 센서는 추격차 앞에만 (도주차는 자석만)
    hall.setThreshold(S.hallThresholdMv);
    float sum = 0;
    for (int i = 0; i < 50; i++) { sum += hallReadMv(); delay(20); }  // 1초 평균 (자석 없는 곳에서 켜기)
    hall.setBaseline(sum / 50);
    // "홀 기준값 %.1f mV (저장값 %.1f mV) · 잡힘 기준 %.1f mV"
    Serial.printf("\xED\x99\x80 \xEA\xB8\xB0\xEC\xA4\x80\xEA\xB0\x92 %.1f mV (\xEC\xA0\x80\xEC\x9E\xA5\xEA\xB0\x92 %.1f mV) \xC2\xB7 \xEC\x9E\xA1\xED\x9E\x98 \xEA\xB8\xB0\xEC\xA4\x80 %.1f mV\n", hall.baseline(), S.hallBase,
                  hall.threshold());
    // 지난 판 시작 때 저장한 값과 많이 다르면 알려 줌 (켤 때 자석이 가까웠을 수 있음). 값은 바꾸지 않음
    float diff = fabsf(hall.baseline() - S.hallBase);
    if (S.hallBase > 0 && diff >= hall.threshold())
      // "[주의] 켤 때 잰 값이 저장값과 %.1f mV 다름 - 자석 근처에서 켰으면 자석을 치우고 다시 켜세요"
      Serial.printf("[\xEC\xA3\xBC\xEC\x9D\x98] \xEC\xBC\xA4 \xEB\x95\x8C \xEC\x9E\xB0 \xEA\xB0\x92\xEC\x9D\xB4 \xEC\xA0\x80\xEC\x9E\xA5\xEA\xB0\x92\xEA\xB3\xBC %.1f mV \xEB\x8B\xA4\xEB\xA6\x84 - \xEC\x9E\x90\xEC\x84\x9D \xEA\xB7\xBC\xEC\xB2\x98\xEC\x97\x90\xEC\x84\x9C \xEC\xBC\xB0\xEC\x9C\xBC\xEB\xA9\xB4 \xEC\x9E\x90\xEC\x84\x9D\xEC\x9D\x84 \xEC\xB9\x98\xEC\x9A\xB0\xEA\xB3\xA0 \xEB\x8B\xA4\xEC\x8B\x9C \xEC\xBC\x9C\xEC\x84\xB8\xEC\x9A\x94\n", diff);
  }
  radioOk = radioBegin(S.carId);  // Wi-Fi AP 는 차 번호와 상관없이 항상 (0번이면 RCAR-0)
  espNow = radioOk && S.carId >= 1 && S.carId <= 4;
  // "Wi-Fi AP·ESP-NOW %s%s"
  Serial.printf("Wi-Fi AP\xC2\xB7" "ESP-NOW %s%s\n", radioOk ? "\xEC\xA4\x80\xEB\xB9\x84\xEB\x90\xA8" : "\xEC\x8B\x9C\xEC\x9E\x91 \xEC\x8B\xA4\xED\x8C\xA8!",
                radioOk && !espNow ? " (\xEC\xB0\xA8 \xEB\xB2\x88\xED\x98\xB8 0: \xEA\xB2\x8C\xEC\x9E\x84 \xEB\xAC\xB4\xEC\x84\xA0 \xEC\x95\x88 \xEC\x94\x80)" : "");
  webBegin();
  // "폰: Wi-Fi RCAR-%u (비밀번호 %s%u) 접속 -> http://192.168.4.1"
  Serial.printf("\xED\x8F\xB0: Wi-Fi RCAR-%u (\xEB\xB9\x84\xEB\xB0\x80\xEB\xB2\x88\xED\x98\xB8 %s%u) \xEC\xA0\x91\xEC\x86\x8D -> http://192.168.4.1\n", S.carId, cfg::AP_PASS_PREFIX, S.carId);
}

void loop() {
  uint32_t now = millis();
  rcar::Game& g = *game;

  // 폰 명령 → 게임 · 조이스틱
  rcar::WebCmd wc;
  while (webPollCmd(wc)) handleCmd(g, wc, now);
  bool connected = pad.update(webClientConnected(), now);
  if (connected) {
    everConnected = true;
    lastConnected = now;
  }
  g.setPhoneOk(everConnected && (uint32_t)(now - lastConnected) < cfg::PHONE_GRACE_MS);  // 잠깐 끊겨도 게임 대기 유지

  // 무선 (차 번호 0 은 받은 것을 버리기만)
  rcar::Message m;
  while (radioOk && radioReceive(m)) {
    if (espNow) g.onMessage(m, now);
  }

  if (due(now, nextBattery, 100)) {
    battery.update(batteryPinVolts() * S.vbatK, now);
    battDeciV = (uint8_t)constrain((int)(battery.filtered() * 10.0f + 0.5f), 0, 255);
    g.setBatteryDeciV(battDeciV);
  }

  // 추격차 앞 센서: 자석(도주차)이 다가오면 멈추고 폰에서 누구인지 고르기. 한 번 울린 뒤에는 자석이 멀어졌다가 와야 또 울림
  if (S.role == rcar::Role::Chaser && due(now, nextHall, 10)) {
    if (hall.update(hallReadMv(), g.hallArmed())) {
      g.onHallTriggered(now);
      // "[센서] 변화량 %.1f mV - 폰에서 누구를 잡았는지 고르세요 (%u초)"
      Serial.printf("[\xEC\x84\xBC\xEC\x84\x9C] \xEB\xB3\x80\xED\x99\x94\xEB\x9F\x89 %.1f mV - \xED\x8F\xB0\xEC\x97\x90\xEC\x84\x9C \xEB\x88\x84\xEA\xB5\xAC\xEB\xA5\xBC \xEC\x9E\xA1\xEC\x95\x98\xEB\x8A\x94\xEC\xA7\x80 \xEA\xB3\xA0\xEB\xA5\xB4\xEC\x84\xB8\xEC\x9A\x94 (%u\xEC\xB4\x88)\n",
                    hall.delta(), (unsigned)((g.pickMsLeft(now) + 999) / 1000));
    }
  }

  // 초음파: 추격차는 항상. 도주차는 혼자 놀기이고 주변에 진행 중인 판이 없을 때만 (소리가 섞이지 않게)
  // 센서를 달지 않은 구성(cfg::SONAR_INSTALLED = false)에서는 아예 쏘지 않음 → frontCm = −1 ("--", 앞 거리 제한 없음)
  bool sonarOn = cfg::SONAR_INSTALLED &&
                 (S.role == rcar::Role::Chaser || (g.mode() == rcar::UiMode::Solo && !g.roundRunningNearby(now)));
  if (!sonarOn) {
    frontCm = -1;
    sonarHist[0] = sonarHist[1] = sonarHist[2] = -1;  // 다시 쏠 때 옛 값이 섞이지 않게
  } else if (due(now, nextSonar, cfg::SONAR_PERIOD_MS)) {
    sonarHist[sonarIdx] = sonarReadCm();
    sonarIdx = (sonarIdx + 1) % 3;
    frontCm = rcar::median3Distance(sonarHist[0], sonarHist[1], sonarHist[2]);
  }

  g.tick(now);
  while (g.popOutgoing(m)) {
    if (espNow) radioSend(m);
  }
  if (g.takeBrake()) drive.brakeNow(now);

  // 판이 카운트다운으로 들어가는 순간(대기→ · 끝→ 둘 다) 지금 홀 기준값을 저장 (다음에 켤 때 비교용)
  rcar::Phase ph = g.phase();
  if (S.role == rcar::Role::Chaser && ph == rcar::Phase::Countdown && prevPhase != rcar::Phase::Countdown &&
      fabsf(hall.baseline() - S.hallBase) > 1.0f) {
    S.hallBase = hall.baseline();
    settingsSave(S);
  }
  prevPhase = ph;

  if (due(now, nextControl, cfg::CONTROL_PERIOD_MS)) {
    bool enabled = connected && battery.state() != rcar::BatteryState::Cutoff && g.motorsEnabled(now);
    lastEnabled = enabled;
    float throttle = connected ? joyY / 100.0f : 0.0f;
    float steer = connected ? joyX / 100.0f * cfg::STEER_GAIN : 0.0f;
    drive.command(throttle, steer);
    drive.update(now, battery.filtered(), S.role == rcar::Role::Chaser ? frontCm : -1.0f, enabled);  // 앞 거리 제한은 추격차만
  }

  if (due(now, nextLed, 20)) {
    ledWrite(rcar::patternColor(g.led(now), S.role, S.carId, g.countdownMsLeft(now), battery.state(), now,
                                cfg::LED_LEVEL));
  }

  if (due(now, nextUi, cfg::UI_PUSH_MS)) publishState(g, now);

  // 진단: 조이스틱을 밀거나 모터가 도는 동안은 0.25초마다 찍음
  bool moving = joyX != 0 || joyY != 0 || drive.dutyL() != 0 || drive.dutyR() != 0;
  if (moving && (int32_t)(nextLog - now) > 250) nextLog = now;
  if (due(now, nextLog, moving ? 250 : 1000)) {
    // "폰 %s · 모드 %s · 배터리 %.2fV (%d) · 단계 %d · 판 %u · 잡힘 %d · 앞 %.1fcm · 홀Δ %.1fmV"
    Serial.printf("\xED\x8F\xB0 %s \xC2\xB7 \xEB\xAA\xA8\xEB\x93\x9C %s \xC2\xB7 \xEB\xB0\xB0\xED\x84\xB0\xEB\xA6\xAC %.2fV (%d) \xC2\xB7 \xEB\x8B\xA8\xEA\xB3\x84 %d \xC2\xB7 \xED\x8C\x90 %u \xC2\xB7 \xEC\x9E\xA1\xED\x9E\x98 %d \xC2\xB7 \xEC\x95\x9E %.1fcm \xC2\xB7 \xED\x99\x80\xCE\x94 %.1fmV",
                  connected ? "\xEC\x97\xB0\xEA\xB2\xB0" : "\xEB\x8C\x80\xEA\xB8\xB0", modeName(g.mode()), battery.filtered(), (int)battery.state(),
                  (int)g.phase(), g.round(), (int)g.caught(), frontCm, hall.delta());
    // " · 조이 %d,%d · 출력 L%d R%d · 허용 %d"  (조이 = 폰에서 온 값 x,y / 출력 = 모터 듀티, 부호가 방향 / 허용 = 모터를 돌려도 되는가)
    Serial.printf(" \xC2\xB7 \xEC\xA1\xB0\xEC\x9D\xB4 %d,%d \xC2\xB7 \xEC\xB6\x9C\xEB\xA0\xA5 L%d R%d \xC2\xB7 \xED\x97\x88\xEC\x9A\xA9 %d\n", (int)joyX, (int)joyY, drive.dutyL(), drive.dutyR(), (int)lastEnabled);
  }
}
