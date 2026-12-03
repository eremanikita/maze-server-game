#pragma once
// Игровая комната: игроки/зрители, машина состояний раунда
// (WAITING -> COUNTDOWN -> RACING -> FINISHED -> ...), счёт комнаты,
// broadcast-хелперы (TCP-сообщения в комнату, STATE по UDP).
// Комната НЕ зовёт сервер обратно (нет рекурсии): все последствия тика/ухода
// возвращаются структурой RoomEvent и обрабатываются GameServer'ом.
//
// Идентификация игроков (см. PROTOCOL.md «Идентификаторы игроков»):
//   id игрока (u32) = connId; слот (0 — создатель, 1 — второй) задаёт цвет
//   из PLAYER_PALETTE, порядок в списках сообщений комнаты и значение
//   ROUND_END.winner (u8-слот, 0xFF — победителя нет).
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "connection.h"
#include "game_core.h"
#include "maze/maze.h"
#include "maze/protocol.h"

namespace srv {

struct Connection;

// События, обработанные GameServer'ом ПОСЛЕ возврата из метода комнаты.
struct RoomEvent {
  // Раунд завершился победой (выход достигнут или соперник ушёл):
  // обновить top-scores, выдать ачивки, записать лог.
  bool round_ended = false;
  bool by_exit = true;         // true — победа выходом; false — уход соперника
  Connection* winner = nullptr;
  uint32_t race_ms = 0;        // длительность гонки (без отсчёта)
  bool hat_trick = false;      // победа подряд №3+ в этой комнате
  // Участники завершённого раунда (id, ник) — копия до дисконнектов.
  std::vector<std::pair<uint32_t, std::string>> round_players;

  bool lobby_dirty = false;    // изменился состав/состояние — разослать LOBBY_SYNC
  bool empty = false;          // 0 игроков и 0 зрителей — удалить комнату
  std::vector<Connection*> dead;  // связи с отказавшим TCP — закрыть
};

// Отправка кадра соединению (TCP). false — сокет умер (для RoomEvent::dead).
bool send_frame_to(Connection* c, maze::Msg type, const maze::Buffer& payload);

// Отправка закодированного сообщения (encode + frame + send_all).
template <class M>
bool send_msg_to(Connection* c, maze::Msg type, const M& m) {
  return send_frame_to(c, type, maze::encode(m));
}

class Room {
 public:
  // Создатель добавляется отдельным вызовом add_player (его события
  // обрабатывает сервер). udp_fd — сокет сервера для STATE-рассылки.
  Room(uint32_t id, const std::string& name, int udp_fd);

  // Управление составом. Допустимость (места/состояние/лобби) сервер уже
  // проверил; now_ms — время steady_clock сервера (мс от его старта).
  RoomEvent add_player(Connection* c, uint64_t now_ms);
  RoomEvent add_spectator(Connection* c);
  // Уход (LEAVE_ROOM или дисконнект TCP): в RACING сопернику засчитывается
  // победа (by_exit = false). Отправляет ROOM_LEFT ушедшему, ROOM_UPDATE
  // оставшимся.
  RoomEvent remove(Connection* c, uint64_t now_ms);

  // Один тик симуляции (30 Гц): фазы, физика, STATE по UDP.
  RoomEvent tick(uint64_t now_ms);

  // Ник игрока сменился (REGISTER/LOGIN) — разослать ROOM_UPDATE.
  RoomEvent notify_update();

  // Чат в комнату (область 1): игроки и зрители получают CHAT_MSG.
  RoomEvent chat_broadcast(const std::string& from, const std::string& text);

  // Справка/проверки.
  uint32_t id() const { return id_; }
  const std::string& name() const { return name_; }
  bool in_room(const Connection* c) const;
  bool is_player(const Connection* c) const;
  size_t player_count() const { return players_.size(); }
  size_t spectator_count() const { return spectators_.size(); }
  // Вход игроком возможен: WAITING и есть свободный слот.
  bool can_join_player() const;
  uint8_t state_code() const;     // код состояния комнаты для протокола
  // Данные для LOBBY_SYNC/ROOM_UPDATE (цвета — по слоту из палитры).
  maze::RoomInfo info() const;

  // Сид раунда — связка (id комнаты, номер раунда): детерминированная смесь,
  // чтобы лабиринты не повторялись между комнатами и раундами.
  static uint32_t round_seed(uint32_t room_id, uint32_t round_id);

 private:
  // Запуск нового раунда: генерация лабиринта, стартовые позиции, ROUND_START.
  void start_round(uint64_t now_ms, RoomEvent& ev);
  // Финиш раунда победой: счёт, ROUND_END, пауза FINISHED.
  void finish_round(int winner_slot, uint64_t now_ms, RoomEvent& ev);
  // Прерывание раунда без победителя (ROUND_END с winner = 0xFF).
  void abort_round(RoomEvent& ev);
  // Рассылка TCP-сообщения всем участникам комнаты (игроки + зрители).
  void broadcast(maze::Msg type, const maze::Buffer& payload, RoomEvent& ev);
  // Снимок STATE по UDP всем привязанным участникам (seq++ на комнату).
  void send_state(RoomEvent& ev);
  // Список игроков (в порядке слотов) для сообщений комнаты.
  std::vector<maze::PlayerInfo> player_infos() const;

  uint32_t id_ = 0;
  std::string name_;
  maze::RoomState state_ = maze::RoomState::Waiting;
  std::vector<Connection*> players_;     // <= cfg::MAX_PLAYERS_ROOM, порядок = слоты
  std::vector<Connection*> spectators_;
  int udp_fd_ = -1;                      // сокет сервера для STATE

  // Текущий раунд (валиден, когда state_ != Waiting).
  maze::Maze maze_;
  uint32_t round_id_ = 0;               // номер раунда в комнате (с 1)
  std::vector<gamecore::PlayerSim> sims_;  // параллелен players_ (по слотам)
  uint64_t phase_start_ms_ = 0;         // начало текущей фазы
  uint32_t race_ms_ = 0;                // время гонки (замораживается на финише)
  uint32_t seq_ = 0;                    // счётчик STATE-снимков комнаты
  std::map<uint32_t, uint32_t> streak_; // победы подряд (id соединения)
};

} // namespace srv
