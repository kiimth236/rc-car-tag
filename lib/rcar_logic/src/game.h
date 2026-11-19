#pragma once
#include <stdint.h>
#include "protocol.h"
#include "rcar_types.h"

namespace rcar {

struct GameConfig {
  uint32_t countdownMs;     // 3000
  uint32_t chaserLockMs;    // 잡은 뒤 추격차 정지 1000
  uint32_t statusPeriodMs;  // 200
  uint32_t resendMs;        // START 반복 간격 50
  uint32_t startRepeatMs;   // START 반복 시간 300
  uint32_t runnerAliveMs;   // 이 안에 상태가 왔으면 "켜져 있음" 1000
  uint32_t chaserLostMs;    // 도주차가 추격차를 못 보면 대기로 2000
  uint32_t offlineCatchMs;  // 참가 도주차가 이만큼 조용하면 잡힘 10000
  uint32_t pickMs;          // 추격차 센서가 울린 뒤 폰에서 누구인지 고르는 시간 5000
  uint16_t gameSecDefault;  // 게임 시간 기본 180초
};

constexpr GameConfig kDefaultGameConfig{3000, 1000, 200, 50, 300, 1000, 2000, 10000, 5000, 180};

// 게임 시간 단계: dir +1/−1 = 30초 더하기/빼기, 0 = 맞추기만. 결과는 항상 60~300, 30의 배수 (30 배수 아니면 아래로 내림)
uint16_t stepGameSeconds(uint16_t cur, int dir);

class Game {
 public:
  Game(Role role, uint8_t carId, const GameConfig& cfg = kDefaultGameConfig);

  bool onStartPressed(uint32_t now);  // 시작했으면 true
  void onHallTriggered(uint32_t now);  // 추격차 앞 센서가 자석을 봄 → hallArmed 면 고르기 시작 (급정지)
  void onMessage(const Message& m, uint32_t now);
  void tick(uint32_t now);

  bool popOutgoing(Message& out);
  bool takeBrake();  // 급정지 신호 (한 번 읽으면 지워짐)
  void setBatteryDeciV(uint8_t v) { battDeciV_ = v; }

  Phase phase() const { return phase_; }
  bool caught() const { return caught_; }
  uint16_t round() const { return round_; }
  bool motorsEnabled(uint32_t now) const;
  bool hallArmed() const;  // 추격차 · 폰 연결 · 게임 중 · 안 잡힌 참가 도주차 있음 · 고르는 중 아님
  LedPattern led(uint32_t now) const;
  uint32_t countdownMsLeft(uint32_t now) const;

  // 잡기 고르기 (추격차): 센서가 울리면 멈추고 폰에 안 잡힌 참가 도주차 버튼 + 취소를 pickMs 동안 보임
  bool picking() const { return picking_; }
  uint8_t pickSeq() const { return pickSeq_; }       // 고르기 번호: 새로 열 때마다 +1 (폰이 C 에 같이 보냄)
  uint8_t pickCandidates(uint32_t now) const;        // 열려 있으면(마감 전) participants & ~caught, 아니면 0
  uint32_t pickMsLeft(uint32_t now) const;           // 열려 있으면 남은 ms, 아니면 0
  bool onPick(uint8_t id, uint8_t seq, uint32_t now);  // 그 차를 잡음 (seq 가 지금 고르기이고 후보일 때만 true) → 끝 · 잠깐 잠금 · 상태 바로 보냄
  void onPickCancel(uint8_t seq, uint32_t now);      // 취소 (seq 가 지금 고르기일 때만): 아무도 안 잡고 바로 다시 달림

  // 화면 모드 · 참가 고르기 · 시간 · 이름
  UiMode mode() const { return mode_; }
  bool setMode(UiMode m);       // 참가 중(카운트다운·게임 중) Lobby 떠나기는 거부(false)
  void onSelect(uint32_t now);  // SELECT 버튼
  void setPhoneOk(bool ok);     // 추격차가 고르는 중에 false 가 되면 고르기를 바로 끝냄 (아무도 안 잡음)
  void setName(const char* utf8);  // validName 아니면 무시
  const char* name() const { return name_; }
  const char* peerName(uint8_t id) const;  // 1~4, 모르면 ""
  void setGameSeconds(uint16_t sec);       // stepGameSeconds(sec, 0) 으로 맞춰 저장
  uint16_t gameSeconds() const { return gameSec_; }
  void toggleParticipant(uint8_t id, uint32_t now);  // 추격차·Lobby·Idle/Over 에서만, eligible 인 차만
  uint8_t eligibleMask(uint32_t now) const;          // 추격차: 고를 수 있는 도주차
  uint8_t participantsMask(uint32_t now) const;      // 대기: eligible & ~제외 (추격차가 Lobby 일 때만, 아니면 0), 판 중: 이번 판 참가
  uint8_t caughtMask() const { return caughtSet_; }
  Winner winner() const { return winner_; }
  bool spectating() const { return spectating_; }  // 이번 판 관전 (카운트다운·게임 중만, 결과 화면에서는 false)
  uint32_t msLeft(uint32_t now) const;  // 카운트다운: 카운트다운 남은 ms, 게임 중: 게임 남은 ms, 결과: 끝난 순간 남은 ms, 대기 0
  bool roundRunningNearby(uint32_t now) const;  // 내가 또는 최근 본 추격차가 카운트다운·게임 중

 private:
  struct Peer {
    bool seen;
    uint32_t lastMs;  // 아무 메시지나 마지막으로 들은 시각
    uint16_t round;
    Phase phase;
    Role role;
    UiMode mode;
    bool phoneOk;
    bool caught;
    char name[kNameBytes + 1];
  };
  static bool reached(uint32_t now, uint32_t t) { return (int32_t)(now - t) >= 0; }
  static uint8_t carBit(uint8_t id) { return (uint8_t)(1u << id); }
  bool running() const { return phase_ == Phase::Countdown || phase_ == Phase::Playing; }
  bool pickOpen(uint32_t now) const;  // 고르는 중이고 마감 전
  bool inRound() const { return (participants_ & carBit(id_)) && !spectating_; }  // 이번 판 참가 (도주차)
  Message make(MsgType t, uint32_t now) const;
  void push(const Message& m);
  void beginRound(uint16_t round, Phase p, uint32_t msLeft, uint32_t now);
  void toIdle();
  void notePeer(const Message& m, uint32_t now);
  void runnerFollowChaser(const Message& m, uint32_t now);
  void chaserTick(uint32_t now);

  Role role_;
  uint8_t id_;
  GameConfig cfg_;
  UiMode mode_ = UiMode::Menu;
  Phase phase_ = Phase::Idle;
  uint16_t round_ = 0;
  bool caught_ = false;
  bool brake_ = false;
  bool phoneOk_ = false;
  bool spectating_ = false;
  Winner winner_ = Winner::None;
  uint8_t battDeciV_ = 0;
  uint16_t gameSec_;
  char name_[kNameBytes + 1] = {};
  uint32_t countdownEnd_ = 0, gameEnd_ = 0, lockUntil_ = 0, nextStatus_ = 0;
  uint32_t overMsLeft_ = 0;  // 결과 화면에 보일 남은 시간 (판이 끝난 순간 값)
  uint32_t startRepeatUntil_ = 0, nextStartRepeat_ = 0;
  bool picking_ = false;  // 추격차: 센서가 울려 폰에서 누구인지 고르는 중
  uint32_t pickUntil_ = 0;
  uint8_t pickSeq_ = 0;
  uint32_t lastChaserSeen_ = 0;
  Peer peers_[5] = {};        // 차 번호 1~4
  uint8_t excluded_ = 0;      // 추격차: 대기 화면에서 뺀 차 (비트 i = 차 i)
  uint8_t participants_ = 0;  // 이번 판 참가 (추격차가 정함, 도주차는 받은 값)
  uint8_t caughtSet_ = 0;     // 이번 판 잡힘 (추격차가 정함, 도주차는 받은 값)
  Message queue_[8];
  uint8_t qHead_ = 0, qCount_ = 0;
};

}  // namespace rcar
