#include <Arduino.h>
#include <string.h>
#include <unity.h>
#include "game.h"
#include "hall_detector.h"

using namespace rcar;

void setUp() {}
void tearDown() {}

// 차 최대 4대(추격 1번, 도주 2·3·4번)를 10ms마다 tick 하고 서로 메시지를 전달.
// put(id, nullptr) = 그 차를 뺌(꺼짐·재부팅). mute[id] = 그 차가 보내는 메시지만 사라짐(받기는 됨)
struct World {
  Game* car[5] = {};
  bool mute[5] = {};
  uint32_t lastSent[5] = {};  // 그 차가 마지막으로 메시지를 보낸(전달된) 시각
  uint32_t now = 0;
  void put(uint8_t id, Game* g) { car[id] = g; }
  void step(uint32_t ms) {
    for (uint32_t t = 0; t < ms; t += 10) {
      now += 10;
      for (uint8_t i = 1; i <= 4; i++) if (car[i]) car[i]->tick(now);
      Message out[64];
      int n = 0;
      for (uint8_t i = 1; i <= 4; i++) {
        if (!car[i]) continue;
        Message m;
        while (car[i]->popOutgoing(m)) {
          if (mute[i] || n == 64) continue;
          out[n++] = m;
          lastSent[i] = now;
        }
      }
      for (int k = 0; k < n; k++)
        for (uint8_t i = 1; i <= 4; i++)
          if (car[i] && i != out[k].from) car[i]->onMessage(out[k], now);
    }
  }
  void stepTo(uint32_t t) { if ((int32_t)(t - now) > 0) step(t - now); }
};

// 게임 대기 화면 + 폰 연결
static void lobby(Game& g) {
  g.setMode(UiMode::Lobby);
  g.setPhoneOk(true);
}
static constexpr uint8_t carBit(uint8_t id) { return (uint8_t)(1u << id); }
// 추격차 앞 센서가 자석을 보고, 폰에서 id 번을 누름
static void catchBy(World& w, Game& c, uint8_t id) {
  c.onHallTriggered(w.now);
  TEST_ASSERT_TRUE(c.onPick(id, c.pickSeq(), w.now));
}
// 추격차 1번 + 도주차 2·3번(+4번)이 게임 중이 될 때까지
static void startPlaying(World& w, Game& c, Game& r2, Game& r3, Game* r4 = nullptr) {
  lobby(c); lobby(r2); lobby(r3);
  w.put(1, &c); w.put(2, &r2); w.put(3, &r3);
  if (r4) { lobby(*r4); w.put(4, r4); }
  w.step(500);
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));
  w.step(3500);
  TEST_ASSERT_EQUAL(Phase::Playing, c.phase());
}

void test_pick_enters_only_when_armed() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2), r3(Role::Runner, 3);
  lobby(c); lobby(r2); lobby(r3);
  w.put(1, &c); w.put(2, &r2); w.put(3, &r3);
  w.step(500);
  TEST_ASSERT_FALSE(c.hallArmed());  // 대기 중
  c.onHallTriggered(w.now);
  TEST_ASSERT_FALSE(c.picking());
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));
  w.step(1000);
  TEST_ASSERT_FALSE(c.hallArmed());  // 카운트다운 중
  c.onHallTriggered(w.now);
  TEST_ASSERT_FALSE(c.picking());
  w.step(2500);
  TEST_ASSERT_TRUE(c.hallArmed());
  TEST_ASSERT_EQUAL_UINT8(0, c.pickCandidates(w.now));  // 고르는 중이 아니면 0
  TEST_ASSERT_EQUAL_UINT32(0, c.pickMsLeft(w.now));
  c.takeBrake();
  c.onHallTriggered(w.now);
  TEST_ASSERT_TRUE(c.picking());
  TEST_ASSERT_FALSE(c.hallArmed());  // 고르는 중에는 다시 안 들어감
  TEST_ASSERT_TRUE(c.takeBrake());
  TEST_ASSERT_FALSE(c.motorsEnabled(w.now));
  TEST_ASSERT_EQUAL(LedPattern::ChaserLocked, c.led(w.now));
  TEST_ASSERT_EQUAL_UINT8(0b1100, c.pickCandidates(w.now));
  TEST_ASSERT_EQUAL_UINT32(5000, c.pickMsLeft(w.now));
  w.step(2000);
  c.onHallTriggered(w.now);  // 고르는 중 또 울려도 시간이 늘지 않음
  TEST_ASSERT_UINT32_WITHIN(20, 3000, c.pickMsLeft(w.now));
  TEST_ASSERT_FALSE(c.motorsEnabled(w.now));
  TEST_ASSERT_TRUE(r2.motorsEnabled(w.now));  // 도주차는 고르기 동안 그대로 달림
  TEST_ASSERT_TRUE(r3.motorsEnabled(w.now));
}
void test_pick_catches_only_candidate() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2), r3(Role::Runner, 3);
  startPlaying(w, c, r2, r3);
  TEST_ASSERT_FALSE(c.onPick(2, c.pickSeq(), w.now));  // 고르는 중이 아님
  TEST_ASSERT_EQUAL_UINT8(0, c.caughtMask());
  c.onHallTriggered(w.now);
  TEST_ASSERT_FALSE(c.onPick(4, c.pickSeq(), w.now));  // 참가 아님
  TEST_ASSERT_FALSE(c.onPick(1, c.pickSeq(), w.now));  // 나
  TEST_ASSERT_FALSE(c.onPick(0, c.pickSeq(), w.now));
  TEST_ASSERT_FALSE(c.onPick(9, c.pickSeq(), w.now));
  TEST_ASSERT_TRUE(c.picking());
  TEST_ASSERT_TRUE(c.onPick(3, c.pickSeq(), w.now));
  TEST_ASSERT_FALSE(c.picking());
  TEST_ASSERT_EQUAL_UINT8(carBit(3), c.caughtMask());
  TEST_ASSERT_FALSE(c.motorsEnabled(w.now));  // 잡은 뒤 1초 잠금
  r3.takeBrake();
  w.step(20);
  TEST_ASSERT_TRUE(r3.caught());
  TEST_ASSERT_TRUE(r3.takeBrake());
  TEST_ASSERT_FALSE(r3.motorsEnabled(w.now));
  TEST_ASSERT_FALSE(r2.caught());
  w.step(1000);
  TEST_ASSERT_TRUE(c.motorsEnabled(w.now));
  TEST_ASSERT_EQUAL(Phase::Playing, c.phase());
  c.onHallTriggered(w.now);
  TEST_ASSERT_EQUAL_UINT8(carBit(2), c.pickCandidates(w.now));  // 이미 잡힌 3번은 버튼에 없음
  TEST_ASSERT_FALSE(c.onPick(3, c.pickSeq(), w.now));
  TEST_ASSERT_TRUE(c.picking());
}
void test_pick_cancel_drives_again() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2), r3(Role::Runner, 3);
  startPlaying(w, c, r2, r3);
  c.onHallTriggered(w.now);
  w.step(500);
  c.onPickCancel(c.pickSeq(), w.now);
  TEST_ASSERT_FALSE(c.picking());
  TEST_ASSERT_TRUE(c.motorsEnabled(w.now));  // 잠금 없이 바로
  TEST_ASSERT_EQUAL(LedPattern::RoleSolid, c.led(w.now));
  TEST_ASSERT_EQUAL_UINT8(0, c.caughtMask());
  TEST_ASSERT_EQUAL_UINT8(0, c.pickCandidates(w.now));
  TEST_ASSERT_TRUE(c.hallArmed());
  w.step(300);
  TEST_ASSERT_FALSE(r2.caught());
  TEST_ASSERT_FALSE(r3.caught());
}
void test_pick_times_out_after_5s() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2), r3(Role::Runner, 3);
  startPlaying(w, c, r2, r3);
  c.onHallTriggered(w.now);
  uint32_t t0 = w.now;
  w.stepTo(t0 + 4990);
  TEST_ASSERT_TRUE(c.picking());
  TEST_ASSERT_EQUAL_UINT32(10, c.pickMsLeft(w.now));
  TEST_ASSERT_FALSE(c.motorsEnabled(w.now));
  w.stepTo(t0 + 5000);
  TEST_ASSERT_FALSE(c.picking());
  TEST_ASSERT_EQUAL_UINT32(0, c.pickMsLeft(w.now));
  TEST_ASSERT_TRUE(c.motorsEnabled(w.now));
  TEST_ASSERT_EQUAL_UINT8(0, c.caughtMask());
  TEST_ASSERT_FALSE(c.onPick(2, c.pickSeq(), w.now));  // 늦게 누름 → 무시
  TEST_ASSERT_EQUAL_UINT8(0, c.caughtMask());
}
void test_pick_one_candidate_no_auto_catch() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2);
  lobby(c); lobby(r2);
  w.put(1, &c); w.put(2, &r2);
  w.step(500);
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));
  w.step(3500);
  c.onHallTriggered(w.now);
  TEST_ASSERT_EQUAL_UINT8(carBit(2), c.pickCandidates(w.now));
  w.step(1000);
  TEST_ASSERT_TRUE(c.picking());  // 하나만 남아도 직접 눌러야 함
  TEST_ASSERT_EQUAL_UINT8(0, c.caughtMask());
  TEST_ASSERT_EQUAL(Phase::Playing, c.phase());
  TEST_ASSERT_TRUE(r2.motorsEnabled(w.now));
  TEST_ASSERT_TRUE(c.onPick(2, c.pickSeq(), w.now));
  w.step(300);
  TEST_ASSERT_EQUAL(Phase::Over, c.phase());
  TEST_ASSERT_EQUAL(Winner::Chaser, c.winner());
  TEST_ASSERT_EQUAL(Phase::Over, r2.phase());
  TEST_ASSERT_EQUAL(LedPattern::Caught, r2.led(w.now));
}
void test_pick_ends_when_time_runs_out() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2);
  lobby(c); lobby(r2);
  c.setGameSeconds(60);
  w.put(1, &c); w.put(2, &r2);
  w.step(500);
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));
  uint32_t t0 = w.now;
  w.stepTo(t0 + 3000 + 60000 - 2000);
  c.onHallTriggered(w.now);
  TEST_ASSERT_TRUE(c.picking());
  w.stepTo(t0 + 3000 + 60000 + 100);
  TEST_ASSERT_EQUAL(Phase::Over, c.phase());
  TEST_ASSERT_EQUAL(Winner::Runners, c.winner());
  TEST_ASSERT_FALSE(c.picking());
  TEST_ASSERT_EQUAL_UINT8(0, c.pickCandidates(w.now));
  TEST_ASSERT_FALSE(c.onPick(2, c.pickSeq(), w.now));
  TEST_ASSERT_EQUAL(Winner::Runners, c.winner());
  TEST_ASSERT_EQUAL(LedPattern::Caught, c.led(w.now));
}
void test_pick_needs_phone() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2), r3(Role::Runner, 3);
  startPlaying(w, c, r2, r3);
  c.setPhoneOk(false);  // 추격차 폰 끊김 → 고를 수 없으니 센서도 안 씀
  TEST_ASSERT_FALSE(c.hallArmed());
  c.onHallTriggered(w.now);
  TEST_ASSERT_FALSE(c.picking());
  c.setPhoneOk(true);
  TEST_ASSERT_TRUE(c.hallArmed());
  c.onHallTriggered(w.now);
  TEST_ASSERT_TRUE(c.picking());
  w.step(500);
  c.setPhoneOk(false);  // 고르는 중에 폰이 끊김 → 바로 끝, 아무도 안 잡음
  TEST_ASSERT_FALSE(c.picking());
  TEST_ASSERT_EQUAL_UINT8(0, c.pickCandidates(w.now));
  TEST_ASSERT_EQUAL_UINT8(0, c.caughtMask());
  TEST_ASSERT_FALSE(c.onPick(2, c.pickSeq(), w.now));
}
void test_pick_seq_rejects_stale_tap() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2), r3(Role::Runner, 3);
  startPlaying(w, c, r2, r3);
  uint8_t s0 = c.pickSeq();
  c.onHallTriggered(w.now);
  uint8_t s1 = c.pickSeq();
  TEST_ASSERT_TRUE(s1 != s0);  // 새 고르기마다 번호가 바뀜
  c.onPickCancel(s1, w.now);
  TEST_ASSERT_FALSE(c.picking());
  w.step(100);
  c.onHallTriggered(w.now);
  uint8_t s2 = c.pickSeq();
  TEST_ASSERT_TRUE(s2 != s1);
  TEST_ASSERT_FALSE(c.onPick(2, s1, w.now));  // 지난 고르기 화면에서 늦게 누른 것 → 무시
  c.onPickCancel(s1, w.now);                  // 지난 취소도 무시
  TEST_ASSERT_TRUE(c.picking());
  TEST_ASSERT_EQUAL_UINT8(0, c.caughtMask());
  TEST_ASSERT_TRUE(c.onPick(2, s2, w.now));
  TEST_ASSERT_EQUAL_UINT8(carBit(2), c.caughtMask());
}
void test_pick_deadline_before_tick() {
  Game c(Role::Chaser, 1);
  c.setMode(UiMode::Lobby);
  c.setPhoneOk(true);
  Message st = makeMessage(MsgType::Status, 2, 0);
  st.role = (uint8_t)Role::Runner; st.mode = (uint8_t)UiMode::Lobby; st.phoneOk = 1;
  c.onMessage(st, 0);
  TEST_ASSERT_TRUE(c.onStartPressed(0));
  for (uint32_t t = 10; t <= 3100; t += 10) c.tick(t);
  st.phase = (uint8_t)Phase::Playing; st.round = 1;
  c.onMessage(st, 3100);
  c.onHallTriggered(3100);
  TEST_ASSERT_EQUAL_UINT8(carBit(2), c.pickCandidates(8099));
  // tick 없이 마감 시각이 됨 → 후보 0, 남은 시간 0, 눌러도 안 잡힘
  TEST_ASSERT_EQUAL_UINT8(0, c.pickCandidates(8100));
  TEST_ASSERT_EQUAL_UINT32(0, c.pickMsLeft(8100));
  TEST_ASSERT_FALSE(c.onPick(2, c.pickSeq(), 8100));
  TEST_ASSERT_EQUAL_UINT8(0, c.caughtMask());
}
void test_pick_candidate_goes_offline() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2), r3(Role::Runner, 3);
  startPlaying(w, c, r2, r3);
  uint32_t off = w.lastSent[3];
  w.put(3, nullptr);  // 3번 꺼짐
  w.stepTo(off + 6000);
  c.onHallTriggered(w.now);
  TEST_ASSERT_EQUAL_UINT8(0b1100, c.pickCandidates(w.now));
  w.stepTo(off + 10100);  // 고르는 중에 3번이 꺼진 것으로 잡힘 → 버튼에서 빠짐
  TEST_ASSERT_TRUE(c.picking());
  TEST_ASSERT_EQUAL_UINT8(carBit(2), c.pickCandidates(w.now));
  TEST_ASSERT_FALSE(c.onPick(3, c.pickSeq(), w.now));
  c.onPickCancel(c.pickSeq(), w.now);
  // 마지막 후보가 고르는 중에 꺼지면 고르기도 끝, 추격팀 우승
  uint32_t off2 = w.lastSent[2];
  w.put(2, nullptr);
  w.stepTo(off2 + 7000);
  c.onHallTriggered(w.now);
  TEST_ASSERT_TRUE(c.picking());
  TEST_ASSERT_EQUAL_UINT8(carBit(2), c.pickCandidates(w.now));
  w.stepTo(off2 + 10100);
  TEST_ASSERT_EQUAL(Phase::Over, c.phase());
  TEST_ASSERT_EQUAL(Winner::Chaser, c.winner());
  TEST_ASSERT_FALSE(c.picking());
  TEST_ASSERT_EQUAL_UINT8(0, c.pickCandidates(w.now));
}
// 센서 + 게임: 자석을 댄 채로 두면 고른(또는 취소한) 뒤 다시 고르기가 열리지 않음. 떼었다 대야 열림
static void sense(World& w, Game& c, HallDetector& h, float mv, uint32_t ms) {
  for (uint32_t t = 0; t < ms; t += 10) {
    if (h.update(mv, c.hallArmed())) c.onHallTriggered(w.now);
    w.step(10);
  }
}
void test_hall_and_game_rearm_after_pick() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2), r3(Role::Runner, 3), r4(Role::Runner, 4);
  startPlaying(w, c, r2, r3, &r4);
  HallDetector h;
  h.setBaseline(1650.0f);
  h.setThreshold(30.0f);
  sense(w, c, h, 1650.0f, 200);
  TEST_ASSERT_FALSE(c.picking());
  sense(w, c, h, 1700.0f, 100);  // 자석이 닿음
  TEST_ASSERT_TRUE(c.picking());
  TEST_ASSERT_TRUE(c.onPick(2, c.pickSeq(), w.now));
  sense(w, c, h, 1700.0f, 3000);  // 그대로 붙어 있음 (잠금 1초가 지나도)
  TEST_ASSERT_FALSE(c.picking());
  TEST_ASSERT_TRUE(c.hallArmed());  // 게임은 받을 준비가 됐지만 센서가 다시 울리지 않음
  sense(w, c, h, 1650.0f, 100);  // 떼었다가
  sense(w, c, h, 1700.0f, 100);  // 다시 닿음 → 열림
  TEST_ASSERT_TRUE(c.picking());
  c.onPickCancel(c.pickSeq(), w.now);
  sense(w, c, h, 1700.0f, 3000);  // 취소 뒤에도 붙어 있으면 안 열림
  TEST_ASSERT_FALSE(c.picking());
  sense(w, c, h, 1650.0f, 100);  // 떼었다가
  TEST_ASSERT_FALSE(c.picking());
  sense(w, c, h, 1700.0f, 100);  // 다시 닿음
  TEST_ASSERT_TRUE(c.picking());
  TEST_ASSERT_EQUAL_UINT8(0b11000, c.pickCandidates(w.now));
}
void test_pick_cleared_on_new_round() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2), r3(Role::Runner, 3);
  startPlaying(w, c, r2, r3);
  catchBy(w, c, 2);
  catchBy(w, c, 3);
  w.step(300);
  TEST_ASSERT_EQUAL(Phase::Over, c.phase());
  TEST_ASSERT_FALSE(c.picking());
  TEST_ASSERT_FALSE(c.hallArmed());  // 결과 화면
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));
  w.step(3500);
  TEST_ASSERT_TRUE(c.hallArmed());
  TEST_ASSERT_FALSE(c.picking());
  TEST_ASSERT_EQUAL_UINT8(0, c.caughtMask());
}

void test_new_car_starts_in_menu_motors_off() {
  Game r(Role::Runner, 2), c(Role::Chaser, 1);
  TEST_ASSERT_EQUAL(UiMode::Menu, r.mode());
  TEST_ASSERT_EQUAL(UiMode::Menu, c.mode());
  TEST_ASSERT_EQUAL(Phase::Idle, r.phase());
  TEST_ASSERT_FALSE(r.motorsEnabled(0));
  TEST_ASSERT_FALSE(c.motorsEnabled(0));
}
void test_select_from_solo_returns_menu() {
  Game r(Role::Runner, 2);
  TEST_ASSERT_TRUE(r.setMode(UiMode::Solo));
  TEST_ASSERT_TRUE(r.motorsEnabled(0));
  TEST_ASSERT_EQUAL(LedPattern::RoleSolid, r.led(0));
  r.onSelect(0);
  TEST_ASSERT_EQUAL(UiMode::Menu, r.mode());
  TEST_ASSERT_FALSE(r.motorsEnabled(0));
  TEST_ASSERT_EQUAL(LedPattern::IdleBlink, r.led(0));
}
void test_start_needs_participant() {
  World w;
  Game c(Role::Chaser, 1);
  lobby(c);
  w.put(1, &c);
  w.step(500);
  TEST_ASSERT_FALSE(c.onStartPressed(w.now));
  TEST_ASSERT_EQUAL(Phase::Idle, c.phase());
  TEST_ASSERT_EQUAL_UINT16(0, c.round());
}
void test_eligible_requires_lobby_and_phone() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2), r3(Role::Runner, 3);
  lobby(c); lobby(r2);
  r3.setPhoneOk(true);  // 3번은 메뉴
  w.put(1, &c); w.put(2, &r2); w.put(3, &r3);
  w.step(500);
  TEST_ASSERT_EQUAL_UINT8(0b0100, c.eligibleMask(w.now));
  r3.setMode(UiMode::Lobby);
  r3.setPhoneOk(false);  // 대기 화면이지만 폰 끊김
  w.step(500);
  TEST_ASSERT_EQUAL_UINT8(0b0100, c.eligibleMask(w.now));
  TEST_ASSERT_EQUAL_UINT8(0b0100, c.participantsMask(w.now));
}
void test_toggle_excludes_and_new_runner_defaults_in() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2), r3(Role::Runner, 3), r4(Role::Runner, 4);
  lobby(c); lobby(r2); lobby(r3);
  w.put(1, &c); w.put(2, &r2); w.put(3, &r3);
  w.step(500);
  TEST_ASSERT_EQUAL_UINT8(0b1100, c.participantsMask(w.now));
  c.toggleParticipant(2, w.now);
  TEST_ASSERT_EQUAL_UINT8(0b1000, c.participantsMask(w.now));
  lobby(r4);
  w.put(4, &r4);
  w.step(500);
  TEST_ASSERT_EQUAL_UINT8(0b11000, c.participantsMask(w.now));  // 새 차는 기본 참가
  c.toggleParticipant(3, w.now);
  TEST_ASSERT_EQUAL_UINT8(0b10000, c.participantsMask(w.now));
  c.toggleParticipant(3, w.now);
  TEST_ASSERT_EQUAL_UINT8(0b11000, c.participantsMask(w.now));
}
void test_start_ignored_in_countdown() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2);
  lobby(c); lobby(r2);
  w.put(1, &c); w.put(2, &r2);
  w.step(500);
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));
  TEST_ASSERT_FALSE(c.onStartPressed(w.now));
  w.step(100);
  TEST_ASSERT_FALSE(c.onStartPressed(w.now));
  TEST_ASSERT_EQUAL_UINT16(1, c.round());
  TEST_ASSERT_EQUAL_UINT16(1, r2.round());
  TEST_ASSERT_EQUAL(Phase::Countdown, c.phase());
}
void test_time_up_runners_win() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2);
  lobby(c); lobby(r2);
  c.setGameSeconds(60);
  w.put(1, &c); w.put(2, &r2);
  w.step(500);
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));
  uint32_t t0 = w.now;
  w.stepTo(t0 + 3000 + 60000 - 100);
  TEST_ASSERT_EQUAL(Phase::Playing, c.phase());
  TEST_ASSERT_EQUAL(Phase::Playing, r2.phase());
  w.stepTo(t0 + 3000 + 60000 + 300);
  TEST_ASSERT_EQUAL(Phase::Over, c.phase());
  TEST_ASSERT_EQUAL(Phase::Over, r2.phase());
  TEST_ASSERT_EQUAL(Winner::Runners, c.winner());
  TEST_ASSERT_EQUAL(Winner::Runners, r2.winner());
  TEST_ASSERT_EQUAL(LedPattern::RoleSolid, r2.led(w.now));
  TEST_ASSERT_EQUAL(LedPattern::Caught, c.led(w.now));
  TEST_ASSERT_FALSE(c.motorsEnabled(w.now));
  TEST_ASSERT_FALSE(r2.motorsEnabled(w.now));
}
void test_all_caught_chaser_wins_before_time() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2), r3(Role::Runner, 3);
  lobby(c); lobby(r2); lobby(r3);
  w.put(1, &c); w.put(2, &r2); w.put(3, &r3);
  w.step(500);
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));
  w.step(3500);
  catchBy(w, c, 2);
  w.step(300);
  TEST_ASSERT_EQUAL(Phase::Playing, c.phase());  // 3번이 남음
  TEST_ASSERT_EQUAL_UINT8(carBit(2), c.caughtMask());
  catchBy(w, c, 3);
  w.step(300);
  TEST_ASSERT_EQUAL(Phase::Over, c.phase());
  TEST_ASSERT_EQUAL(Winner::Chaser, c.winner());
  TEST_ASSERT_EQUAL(Phase::Over, r2.phase());
  TEST_ASSERT_EQUAL(Phase::Over, r3.phase());
  TEST_ASSERT_EQUAL(Winner::Chaser, r3.winner());
  TEST_ASSERT_EQUAL(LedPattern::ChaserWin, c.led(w.now));
  TEST_ASSERT_EQUAL(LedPattern::Caught, r2.led(w.now));
}
void test_offline_runner_caught_after_10s() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2), r3(Role::Runner, 3);
  lobby(c); lobby(r2); lobby(r3);
  w.put(1, &c); w.put(2, &r2); w.put(3, &r3);
  w.step(500);
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));
  w.step(3500);
  uint32_t off = w.lastSent[3];
  w.put(3, nullptr);  // 3번 꺼짐
  w.stepTo(off + 9900);
  TEST_ASSERT_EQUAL_UINT8(0, c.caughtMask());
  TEST_ASSERT_FALSE(c.takeBrake());
  w.stepTo(off + 10100);
  TEST_ASSERT_EQUAL_UINT8(carBit(3), c.caughtMask());
  TEST_ASSERT_FALSE(c.takeBrake());              // 꺼진 차 잡힘은 급정지 없음
  TEST_ASSERT_TRUE(c.motorsEnabled(w.now));      // 잠금도 없음
  TEST_ASSERT_EQUAL(Phase::Playing, c.phase());
  TEST_ASSERT_EQUAL_UINT8(0b1100, c.participantsMask(w.now));  // 참가 목록은 그대로
  catchBy(w, c, 2);
  w.step(300);
  TEST_ASSERT_EQUAL(Phase::Over, c.phase());
  TEST_ASSERT_EQUAL(Winner::Chaser, c.winner());
}
void test_offline_caught_runner_adopts_caught() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2), r3(Role::Runner, 3);
  lobby(c); lobby(r2); lobby(r3);
  w.put(1, &c); w.put(2, &r2); w.put(3, &r3);
  w.step(500);
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));
  w.step(3500);
  r3.takeBrake();
  w.mute[3] = true;  // 3번은 살아 있지만 보내는 메시지가 추격차에 안 닿음
  w.step(10500);
  TEST_ASSERT_EQUAL_UINT8(carBit(3), c.caughtMask());
  TEST_ASSERT_TRUE(r3.caught());
  TEST_ASSERT_TRUE(r3.takeBrake());
  TEST_ASSERT_FALSE(r3.motorsEnabled(w.now));
  TEST_ASSERT_FALSE(r3.hallArmed());
  TEST_ASSERT_EQUAL(Phase::Playing, r3.phase());
}
void test_runner_reboot_rejoins_playing() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2), r3(Role::Runner, 3);
  lobby(c); lobby(r2); lobby(r3);
  w.put(1, &c); w.put(2, &r2); w.put(3, &r3);
  w.step(500);
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));
  w.step(4000);
  Game r2b(Role::Runner, 2);  // 재부팅: 메뉴, 대기
  w.put(2, &r2b);
  w.step(300);
  TEST_ASSERT_EQUAL(UiMode::Lobby, r2b.mode());
  TEST_ASSERT_EQUAL(Phase::Playing, r2b.phase());
  TEST_ASSERT_EQUAL_UINT16(1, r2b.round());
  TEST_ASSERT_FALSE(r2b.caught());
  TEST_ASSERT_FALSE(r2b.spectating());
  TEST_ASSERT_TRUE(r2b.motorsEnabled(w.now));
  TEST_ASSERT_FALSE(r2b.hallArmed());  // 도주차는 센서 없음
  TEST_ASSERT_TRUE(c.hallArmed());
  w.step(500);
  TEST_ASSERT_EQUAL(Phase::Playing, c.phase());
  TEST_ASSERT_EQUAL_UINT8(0b1100, c.participantsMask(w.now));
  TEST_ASSERT_EQUAL_UINT8(0, c.caughtMask());
}
void test_runner_reboot_rejoins_caught() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2), r3(Role::Runner, 3);
  lobby(c); lobby(r2); lobby(r3);
  w.put(1, &c); w.put(2, &r2); w.put(3, &r3);
  w.step(500);
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));
  w.step(3500);
  catchBy(w, c, 3);
  w.step(300);
  TEST_ASSERT_EQUAL_UINT8(carBit(3), c.caughtMask());
  Game r3b(Role::Runner, 3);
  w.put(3, &r3b);
  w.step(300);
  TEST_ASSERT_EQUAL(Phase::Playing, r3b.phase());
  TEST_ASSERT_EQUAL(UiMode::Lobby, r3b.mode());
  TEST_ASSERT_TRUE(r3b.caught());
  TEST_ASSERT_FALSE(r3b.motorsEnabled(w.now));
  TEST_ASSERT_FALSE(r3b.hallArmed());
  TEST_ASSERT_EQUAL(LedPattern::Caught, r3b.led(w.now));
  TEST_ASSERT_EQUAL(Phase::Playing, c.phase());  // 2번이 남음
}
void test_lobby_runner_midround_becomes_spectator() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2), r4(Role::Runner, 4);
  lobby(c); lobby(r2); lobby(r4);
  w.put(1, &c); w.put(2, &r2); w.put(4, &r4);
  w.step(500);
  c.toggleParticipant(4, w.now);  // 4번 빼기
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));
  w.step(300);
  TEST_ASSERT_TRUE(r4.spectating());
  TEST_ASSERT_EQUAL(Phase::Countdown, r4.phase());
  TEST_ASSERT_FALSE(r4.motorsEnabled(w.now));
  w.step(3500);
  TEST_ASSERT_EQUAL(Phase::Playing, r4.phase());
  TEST_ASSERT_FALSE(r4.motorsEnabled(w.now));
  TEST_ASSERT_FALSE(r4.hallArmed());
  TEST_ASSERT_EQUAL(LedPattern::IdleBlink, r4.led(w.now));
  r4.onSelect(w.now);
  TEST_ASSERT_FALSE(r4.setMode(UiMode::Solo));
  TEST_ASSERT_FALSE(r4.setMode(UiMode::Menu));
  TEST_ASSERT_FALSE(r4.onStartPressed(w.now));
  TEST_ASSERT_EQUAL(UiMode::Lobby, r4.mode());
  TEST_ASSERT_TRUE(r4.spectating());
  TEST_ASSERT_EQUAL(Phase::Playing, r4.phase());
  catchBy(w, c, 2);
  w.step(300);
  TEST_ASSERT_EQUAL(Phase::Over, r4.phase());
  TEST_ASSERT_EQUAL(Winner::Chaser, r4.winner());
  r4.onSelect(w.now);
  TEST_ASSERT_EQUAL(UiMode::Lobby, r4.mode());
  TEST_ASSERT_EQUAL(Phase::Idle, r4.phase());
  TEST_ASSERT_FALSE(r4.spectating());
  TEST_ASSERT_TRUE(r4.motorsEnabled(w.now));
}
void test_menu_runner_becomes_spectator() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2), r4(Role::Runner, 4);
  lobby(c); lobby(r2);
  r4.setPhoneOk(true);  // 4번은 메뉴
  w.put(1, &c); w.put(2, &r2); w.put(4, &r4);
  w.step(500);
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));
  w.step(200);
  TEST_ASSERT_EQUAL(UiMode::Lobby, r4.mode());
  TEST_ASSERT_TRUE(r4.spectating());
  TEST_ASSERT_FALSE(r4.motorsEnabled(w.now));
  TEST_ASSERT_EQUAL_UINT8(carBit(2), c.participantsMask(w.now));
}
void test_solo_runner_leaving_solo_midround_spectates() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2), r4(Role::Runner, 4);
  lobby(c); lobby(r2);
  r4.setMode(UiMode::Solo); r4.setPhoneOk(true);
  w.put(1, &c); w.put(2, &r2); w.put(4, &r4);
  w.step(500);
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));
  w.step(3500);
  TEST_ASSERT_FALSE(r4.spectating());
  TEST_ASSERT_TRUE(r4.motorsEnabled(w.now));
  r4.onSelect(w.now);
  TEST_ASSERT_EQUAL(UiMode::Menu, r4.mode());
  w.step(300);
  TEST_ASSERT_TRUE(r4.spectating());
  TEST_ASSERT_EQUAL(UiMode::Lobby, r4.mode());
  TEST_ASSERT_EQUAL(Phase::Playing, r4.phase());
  TEST_ASSERT_FALSE(r4.motorsEnabled(w.now));
}
void test_solo_runner_in_start_bit_forced_lobby() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2);
  lobby(c); lobby(r2);
  w.put(1, &c); w.put(2, &r2);
  w.step(500);
  TEST_ASSERT_TRUE(r2.setMode(UiMode::Solo));  // START 바로 전에 혼자 놀기로
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));
  TEST_ASSERT_EQUAL_UINT8(carBit(2), c.participantsMask(w.now));
  w.step(100);
  TEST_ASSERT_EQUAL(UiMode::Lobby, r2.mode());
  TEST_ASSERT_EQUAL(Phase::Countdown, r2.phase());
  TEST_ASSERT_FALSE(r2.spectating());
  TEST_ASSERT_FALSE(r2.motorsEnabled(w.now));
}
void test_solo_runner_ignores_round() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2), r4(Role::Runner, 4);
  lobby(c); lobby(r2);
  r4.setMode(UiMode::Solo); r4.setPhoneOk(true);
  w.put(1, &c); w.put(2, &r2); w.put(4, &r4);
  w.step(500);
  TEST_ASSERT_EQUAL_UINT8(carBit(2), c.eligibleMask(w.now));  // 혼자 놀기 차는 고를 수 없음
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));
  w.step(200);
  TEST_ASSERT_EQUAL(Phase::Idle, r4.phase());
  TEST_ASSERT_TRUE(r4.motorsEnabled(w.now));
  w.step(3500);
  TEST_ASSERT_EQUAL(Phase::Idle, r4.phase());
  TEST_ASSERT_EQUAL(UiMode::Solo, r4.mode());
  TEST_ASSERT_FALSE(r4.spectating());
  TEST_ASSERT_TRUE(r4.motorsEnabled(w.now));
  TEST_ASSERT_EQUAL(LedPattern::RoleSolid, r4.led(w.now));
}
void test_participant_cannot_leave_lobby_midround() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2);
  lobby(c); lobby(r2);
  w.put(1, &c); w.put(2, &r2);
  w.step(500);
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));
  w.step(500);
  TEST_ASSERT_FALSE(r2.setMode(UiMode::Menu));
  r2.onSelect(w.now);
  TEST_ASSERT_EQUAL(UiMode::Lobby, r2.mode());
  TEST_ASSERT_EQUAL(Phase::Countdown, r2.phase());
  w.step(3000);
  TEST_ASSERT_FALSE(r2.setMode(UiMode::Solo));
  r2.onSelect(w.now);
  TEST_ASSERT_EQUAL(UiMode::Lobby, r2.mode());
  TEST_ASSERT_EQUAL(Phase::Playing, r2.phase());
  TEST_ASSERT_FALSE(c.setMode(UiMode::Menu));
  c.onSelect(w.now);
  TEST_ASSERT_EQUAL(UiMode::Lobby, c.mode());
  TEST_ASSERT_EQUAL(Phase::Playing, c.phase());
}
void test_over_select_returns_lobby_idle() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2);
  lobby(c); lobby(r2);
  w.put(1, &c); w.put(2, &r2);
  w.step(500);
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));
  w.step(3500);
  catchBy(w, c, 2);
  w.step(300);
  TEST_ASSERT_EQUAL(Phase::Over, c.phase());
  c.onSelect(w.now);
  TEST_ASSERT_EQUAL(Phase::Idle, c.phase());
  TEST_ASSERT_EQUAL(UiMode::Lobby, c.mode());
  TEST_ASSERT_TRUE(c.motorsEnabled(w.now));
  w.step(300);
  TEST_ASSERT_EQUAL(Phase::Idle, r2.phase());  // 추격차가 대기로 → 도주차도 대기
  TEST_ASSERT_FALSE(r2.caught());
}
void test_restart_keeps_game_seconds() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2);
  lobby(c); lobby(r2);
  c.setGameSeconds(120);
  w.put(1, &c); w.put(2, &r2);
  w.step(500);
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));
  w.step(3500);
  catchBy(w, c, 2);
  w.step(300);
  TEST_ASSERT_EQUAL(Phase::Over, c.phase());
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));
  TEST_ASSERT_EQUAL_UINT16(120, c.gameSeconds());
  TEST_ASSERT_EQUAL_UINT16(2, c.round());
  TEST_ASSERT_EQUAL(Winner::None, c.winner());
}
void test_restart_uses_all_eligible() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2), r3(Role::Runner, 3);
  lobby(c); lobby(r2); lobby(r3);
  w.put(1, &c); w.put(2, &r2); w.put(3, &r3);
  w.step(500);
  c.toggleParticipant(2, w.now);
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));
  w.step(3500);
  catchBy(w, c, 3);
  w.step(300);
  TEST_ASSERT_EQUAL(Phase::Over, c.phase());
  TEST_ASSERT_EQUAL_UINT8(0b1000, c.participantsMask(w.now));  // 결과 화면은 지난 판
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));  // 다시 하기
  TEST_ASSERT_EQUAL_UINT8(0b1100, c.participantsMask(w.now));
  w.step(100);
  TEST_ASSERT_EQUAL(Phase::Countdown, r2.phase());
  TEST_ASSERT_FALSE(r2.spectating());
  // 다시 하기는 제외 목록도 비움 → 다음 대기 화면에서 2번은 기본 참가
  w.step(3500);
  catchBy(w, c, 2);
  catchBy(w, c, 3);
  w.step(300);
  TEST_ASSERT_EQUAL(Phase::Over, c.phase());
  c.onSelect(w.now);
  TEST_ASSERT_EQUAL(Phase::Idle, c.phase());
  TEST_ASSERT_EQUAL_UINT8(0b1100, c.participantsMask(w.now));
}
void test_runner_follows_chaser_game_seconds() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2);
  lobby(c); lobby(r2);
  c.setGameSeconds(60);
  r2.setGameSeconds(180);
  w.put(1, &c); w.put(2, &r2);
  w.step(500);
  TEST_ASSERT_EQUAL_UINT16(60, r2.gameSeconds());
  c.setGameSeconds(stepGameSeconds(c.gameSeconds(), +1));
  w.step(300);
  TEST_ASSERT_EQUAL_UINT16(90, r2.gameSeconds());
}
void test_runner_msleft_synced() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2);
  lobby(c); lobby(r2);
  c.setGameSeconds(60);
  w.put(1, &c); w.put(2, &r2);
  w.step(500);
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));
  uint32_t t0 = w.now;
  w.step(3500);
  for (int i = 0; i < 20; i++) {
    if (i == 10) {  // 도주차 시계가 어긋난 것처럼 엉뚱한 남은 시간을 한 번 받음 → 그 값을 따르고, 다음 상태로 다시 맞춤
      Message skew = makeMessage(MsgType::Status, 1, 1);
      skew.role = (uint8_t)Role::Chaser; skew.phase = (uint8_t)Phase::Playing;
      skew.participants = carBit(2); skew.gameSec = 60; skew.msLeft = 12345;
      r2.onMessage(skew, w.now);
      TEST_ASSERT_EQUAL_UINT32(12345, r2.msLeft(w.now));
    }
    w.step(2730);
    int32_t d = (int32_t)r2.msLeft(w.now) - (int32_t)c.msLeft(w.now);
    TEST_ASSERT_TRUE(d >= -50 && d <= 50);
    TEST_ASSERT_EQUAL(Phase::Playing, r2.phase());
  }
  // 끝나기 1초 전부터 추격차 메시지가 안 닿음 → 도주차는 남은 시간 0에서 멈추고 스스로 끝내지 않음
  w.stepTo(t0 + 3000 + 59000);
  w.mute[1] = true;
  w.stepTo(t0 + 3000 + 60000 + 500);
  TEST_ASSERT_EQUAL_UINT32(0, r2.msLeft(w.now));
  TEST_ASSERT_EQUAL(Phase::Playing, r2.phase());
  TEST_ASSERT_EQUAL(Phase::Over, c.phase());
  w.mute[1] = false;
  w.step(300);
  TEST_ASSERT_EQUAL(Phase::Over, r2.phase());
  TEST_ASSERT_EQUAL(Winner::Runners, r2.winner());
}
void test_peer_name_shared_and_bad_name_dropped() {
  static const char* kMinsu = "\xeb\xaf\xbc\xec\x88\x98";  // "민수"
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2);
  r2.setName(kMinsu);
  TEST_ASSERT_EQUAL_STRING(kMinsu, r2.name());
  r2.setName("abc");  // 3글자는 거부
  TEST_ASSERT_EQUAL_STRING(kMinsu, r2.name());
  TEST_ASSERT_EQUAL_STRING("", c.peerName(2));
  w.put(1, &c); w.put(2, &r2);
  w.step(300);
  TEST_ASSERT_EQUAL_STRING(kMinsu, c.peerName(2));
  Message bad = makeMessage(MsgType::Status, 2, 0);
  bad.role = (uint8_t)Role::Runner;
  memcpy(bad.name, "abc", 3);
  c.onMessage(bad, w.now);
  TEST_ASSERT_EQUAL_STRING(kMinsu, c.peerName(2));
  Message full = makeMessage(MsgType::Status, 2, 0);  // 8바이트 꽉 참 (끝 0 없음)
  full.role = (uint8_t)Role::Runner;
  memcpy(full.name, "ABCDEFGH", 8);
  c.onMessage(full, w.now);
  TEST_ASSERT_EQUAL_STRING(kMinsu, c.peerName(2));
  TEST_ASSERT_EQUAL_STRING("", c.peerName(0));
  TEST_ASSERT_EQUAL_STRING("", c.peerName(5));
  TEST_ASSERT_EQUAL_STRING("", c.peerName(3));
}
void test_msleft_counts_down() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2);
  lobby(c); lobby(r2);
  w.put(1, &c); w.put(2, &r2);
  w.step(500);
  TEST_ASSERT_EQUAL_UINT32(0, c.msLeft(w.now));
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));
  uint32_t t0 = w.now;
  TEST_ASSERT_TRUE(c.msLeft(w.now) <= 3000 && c.msLeft(w.now) > 2900);
  w.step(1000);
  TEST_ASSERT_UINT32_WITHIN(20, 2000, c.msLeft(w.now));
  w.stepTo(t0 + 3000);
  TEST_ASSERT_EQUAL(Phase::Playing, c.phase());
  TEST_ASSERT_UINT32_WITHIN(20, 180000, c.msLeft(w.now));
  w.step(1000);
  TEST_ASSERT_UINT32_WITHIN(20, 179000, c.msLeft(w.now));
  TEST_ASSERT_UINT32_WITHIN(50, 179000, r2.msLeft(w.now));
}
void test_round_running_nearby_for_solo_car() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2), r4(Role::Runner, 4);
  lobby(c); lobby(r2);
  r4.setMode(UiMode::Solo);
  w.put(1, &c); w.put(2, &r2); w.put(4, &r4);
  w.step(500);
  TEST_ASSERT_FALSE(r4.roundRunningNearby(w.now));
  TEST_ASSERT_FALSE(c.roundRunningNearby(w.now));
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));
  TEST_ASSERT_TRUE(c.roundRunningNearby(w.now));
  w.step(200);
  TEST_ASSERT_TRUE(r4.roundRunningNearby(w.now));
  w.step(3500);
  TEST_ASSERT_TRUE(r4.roundRunningNearby(w.now));
  catchBy(w, c, 2);
  w.step(300);
  TEST_ASSERT_EQUAL(Phase::Over, c.phase());
  TEST_ASSERT_FALSE(r4.roundRunningNearby(w.now));
  TEST_ASSERT_FALSE(c.roundRunningNearby(w.now));
}
void test_step_game_seconds_clamps() {
  TEST_ASSERT_EQUAL_UINT16(210, stepGameSeconds(180, +1));
  TEST_ASSERT_EQUAL_UINT16(150, stepGameSeconds(180, -1));
  TEST_ASSERT_EQUAL_UINT16(300, stepGameSeconds(300, +1));
  TEST_ASSERT_EQUAL_UINT16(60, stepGameSeconds(60, -1));
  TEST_ASSERT_EQUAL_UINT16(60, stepGameSeconds(75, -1));
  TEST_ASSERT_EQUAL_UINT16(60, stepGameSeconds(75, 0));
  TEST_ASSERT_EQUAL_UINT16(60, stepGameSeconds(0, 0));
  TEST_ASSERT_EQUAL_UINT16(300, stepGameSeconds(999, 0));
  Game c(Role::Chaser, 1);
  TEST_ASSERT_EQUAL_UINT16(180, c.gameSeconds());
  c.setGameSeconds(999);
  TEST_ASSERT_EQUAL_UINT16(300, c.gameSeconds());
  c.setGameSeconds(0);
  TEST_ASSERT_EQUAL_UINT16(60, c.gameSeconds());
}
void test_runner_dismissed_over_stays_idle() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2);
  lobby(c); lobby(r2);
  w.put(1, &c); w.put(2, &r2);
  w.step(500);
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));
  w.step(3500);
  catchBy(w, c, 2);
  w.step(300);
  TEST_ASSERT_EQUAL(Phase::Over, r2.phase());
  r2.onSelect(w.now);
  TEST_ASSERT_EQUAL(Phase::Idle, r2.phase());
  TEST_ASSERT_EQUAL(UiMode::Lobby, r2.mode());
  TEST_ASSERT_FALSE(r2.caught());
  w.step(1000);
  TEST_ASSERT_EQUAL(Phase::Over, c.phase());
  TEST_ASSERT_EQUAL(Phase::Idle, r2.phase());
  TEST_ASSERT_TRUE(r2.motorsEnabled(w.now));
}

void test_spectator_can_select_after_over() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2), r4(Role::Runner, 4);
  lobby(c); lobby(r2); lobby(r4);
  w.put(1, &c); w.put(2, &r2); w.put(4, &r4);
  w.step(500);
  c.toggleParticipant(4, w.now);  // 4번 빼기 → 관전
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));
  w.step(3500);
  TEST_ASSERT_TRUE(r4.spectating());
  catchBy(w, c, 2);
  w.step(300);
  TEST_ASSERT_EQUAL(Phase::Over, r4.phase());
  TEST_ASSERT_FALSE(r4.spectating());  // 판이 끝나면 관전도 끝 → 결과 화면에서 SELECT 가능
  TEST_ASSERT_EQUAL(Winner::Chaser, r4.winner());
  TEST_ASSERT_EQUAL(LedPattern::Caught, r4.led(w.now));  // 결과 LED 는 winner 로 정함
  TEST_ASSERT_EQUAL(Phase::Over, c.phase());
  r4.onSelect(w.now);
  TEST_ASSERT_EQUAL(UiMode::Lobby, r4.mode());
  TEST_ASSERT_EQUAL(Phase::Idle, r4.phase());
  w.step(300);
  TEST_ASSERT_EQUAL(Phase::Idle, r4.phase());  // 추격차가 아직 결과 화면이어도 다시 Over 로 가지 않음
  TEST_ASSERT_FALSE(r4.spectating());
}
void test_over_keeps_remaining_time() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2);
  lobby(c); lobby(r2);
  c.setGameSeconds(60);
  w.put(1, &c); w.put(2, &r2);
  w.step(500);
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));
  uint32_t t0 = w.now;
  w.stepTo(t0 + 3000 + 20000);  // 40초 남음
  catchBy(w, c, 2);
  w.step(300);
  TEST_ASSERT_EQUAL(Phase::Over, c.phase());
  TEST_ASSERT_EQUAL(Phase::Over, r2.phase());
  uint32_t left = c.msLeft(w.now);
  TEST_ASSERT_UINT32_WITHIN(400, 40000, left);  // 끝난 순간의 남은 시간
  w.step(2000);
  TEST_ASSERT_EQUAL_UINT32(left, c.msLeft(w.now));  // 결과 화면 동안 멈춰 있음
  int32_t d = (int32_t)r2.msLeft(w.now) - (int32_t)left;
  TEST_ASSERT_TRUE(d >= -50 && d <= 50);
  c.onSelect(w.now);
  TEST_ASSERT_EQUAL_UINT32(0, c.msLeft(w.now));  // 대기로 가면 0
}
void test_over_time_up_reports_zero() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2);
  lobby(c); lobby(r2);
  c.setGameSeconds(60);
  w.put(1, &c); w.put(2, &r2);
  w.step(500);
  TEST_ASSERT_TRUE(c.onStartPressed(w.now));
  w.step(3000 + 60000 + 300);
  TEST_ASSERT_EQUAL(Phase::Over, c.phase());
  TEST_ASSERT_EQUAL(Phase::Over, r2.phase());
  TEST_ASSERT_EQUAL_UINT32(0, c.msLeft(w.now));
  TEST_ASSERT_EQUAL_UINT32(0, r2.msLeft(w.now));
}
void test_chaser_outside_lobby_advertises_no_participants() {
  World w;
  Game c(Role::Chaser, 1), r2(Role::Runner, 2);
  lobby(r2);
  c.setPhoneOk(true);  // 추격차는 메뉴
  w.put(1, &c); w.put(2, &r2);
  w.step(500);
  TEST_ASSERT_EQUAL_UINT8(carBit(2), c.eligibleMask(w.now));
  TEST_ASSERT_EQUAL_UINT8(0, c.participantsMask(w.now));
  TEST_ASSERT_EQUAL_UINT8(0, r2.participantsMask(w.now));  // 도주차 화면에도 참가 없음
  c.setMode(UiMode::Solo);
  w.step(300);
  TEST_ASSERT_EQUAL_UINT8(0, c.participantsMask(w.now));
  TEST_ASSERT_EQUAL_UINT8(0, r2.participantsMask(w.now));
  c.setMode(UiMode::Lobby);
  w.step(300);
  TEST_ASSERT_EQUAL_UINT8(carBit(2), c.participantsMask(w.now));
  TEST_ASSERT_EQUAL_UINT8(carBit(2), r2.participantsMask(w.now));
}

void setup() {
  delay(2000);
  UNITY_BEGIN();
  RUN_TEST(test_new_car_starts_in_menu_motors_off);
  RUN_TEST(test_select_from_solo_returns_menu);
  RUN_TEST(test_start_needs_participant);
  RUN_TEST(test_eligible_requires_lobby_and_phone);
  RUN_TEST(test_toggle_excludes_and_new_runner_defaults_in);
  RUN_TEST(test_start_ignored_in_countdown);
  RUN_TEST(test_time_up_runners_win);
  RUN_TEST(test_all_caught_chaser_wins_before_time);
  RUN_TEST(test_offline_runner_caught_after_10s);
  RUN_TEST(test_offline_caught_runner_adopts_caught);
  RUN_TEST(test_runner_reboot_rejoins_playing);
  RUN_TEST(test_runner_reboot_rejoins_caught);
  RUN_TEST(test_lobby_runner_midround_becomes_spectator);
  RUN_TEST(test_menu_runner_becomes_spectator);
  RUN_TEST(test_solo_runner_leaving_solo_midround_spectates);
  RUN_TEST(test_solo_runner_in_start_bit_forced_lobby);
  RUN_TEST(test_solo_runner_ignores_round);
  RUN_TEST(test_participant_cannot_leave_lobby_midround);
  RUN_TEST(test_over_select_returns_lobby_idle);
  RUN_TEST(test_restart_keeps_game_seconds);
  RUN_TEST(test_restart_uses_all_eligible);
  RUN_TEST(test_runner_follows_chaser_game_seconds);
  RUN_TEST(test_runner_msleft_synced);
  RUN_TEST(test_peer_name_shared_and_bad_name_dropped);
  RUN_TEST(test_msleft_counts_down);
  RUN_TEST(test_round_running_nearby_for_solo_car);
  RUN_TEST(test_step_game_seconds_clamps);
  RUN_TEST(test_runner_dismissed_over_stays_idle);
  RUN_TEST(test_spectator_can_select_after_over);
  RUN_TEST(test_over_keeps_remaining_time);
  RUN_TEST(test_over_time_up_reports_zero);
  RUN_TEST(test_chaser_outside_lobby_advertises_no_participants);
  RUN_TEST(test_pick_enters_only_when_armed);
  RUN_TEST(test_pick_catches_only_candidate);
  RUN_TEST(test_pick_cancel_drives_again);
  RUN_TEST(test_pick_times_out_after_5s);
  RUN_TEST(test_pick_one_candidate_no_auto_catch);
  RUN_TEST(test_pick_ends_when_time_runs_out);
  RUN_TEST(test_pick_needs_phone);
  RUN_TEST(test_pick_seq_rejects_stale_tap);
  RUN_TEST(test_pick_deadline_before_tick);
  RUN_TEST(test_pick_candidate_goes_offline);
  RUN_TEST(test_hall_and_game_rearm_after_pick);
  RUN_TEST(test_pick_cleared_on_new_round);
  UNITY_END();
}

void loop() {}
