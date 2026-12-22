#include "coop/host/session.hpp"

#include <algorithm>
#include <chrono>
#include <utility>

#include "coop/host/event_owner.hpp"
#include "coop/protocol/codec.hpp"

namespace coop::host {

Session::Session(net::Client& client, SessionSettings settings)
    : sampler_(settings.sampler),
      heal_(settings.flag_heal),
      test_drop_(std::move(settings.test_drop_flags)),
      client_(client),
      on_event_(std::move(settings.on_event)),
      game_frame_age_us_(std::move(settings.game_frame_age_us)),
      presence_(settings.presence) {
  sharing_ = settings.shared.has_value();
  if (settings.shared) {
    watcher_.emplace(std::move(*settings.shared), FlagRole::player);
    watcher_->set_learn_pickups(settings.learn_pickups);
    if (settings.clock) watcher_->set_clock(settings.clock);
  }
}

FrameReport Session::frame(const std::optional<PlayerReading>& reading, FlagStore* flags) {
  FrameReport report;
  std::vector<Inbound> inbox;
  std::uint8_t number = 0;
  {
    std::lock_guard lock(net_mutex_);
    report.connected = client_.state() == net::State::connected;
    if (report.connected) report.server_now_us = client_.server_now_us();
    number = client_.player_number();
    // Race mode (coop/protocol/race.hpp): once this session's host says on, our flags stay ours for as long as
    // this session lives. Turned off again, nothing is pushed or pulled: sharing comes back with a new session.
    if (client_.race()) race_ = true;
    inbox.swap(inbox_);
    if (std::exchange(reset_lost_, false)) reset_owed_ = true;
  }

  // What the network thread handed over, in the order it came. receive()
  // only queues; the game is touched below.
  for (auto& in : inbox) {
    if (const auto* control = std::get_if<Control>(&in)) {
      switch (*control) {
        case Control::reset:
          reset_sampler_ = true;
          if (watcher_) watcher_->reset();
          heal_.reset();
          break;
        case Control::become_host:
          heal_.reset();
          if (watcher_) {
            if (watcher_->role() != FlagRole::host) watcher_->set_role(FlagRole::host);
            // Also when we were host already: after a reconnect the server
            // needs our table again. Row 669: as FLAG_RESET when our save load's was refused in the drop (a
            // FLAG_SNAPSHOT only adds what the server lacks: the guests would keep the group's older values).
            if (std::exchange(reset_owed_, false)) {
              watcher_->request_table_reset();
            } else {
              watcher_->request_snapshot();
            }
          }
          break;
        case Control::become_player:
          heal_.reset();
          reset_owed_ = false;  // row 669: the new host's save is the group's now
          // Only on a real change: set_role drops a snapshot being held.
          if (watcher_ && watcher_->role() != FlagRole::player) {
            watcher_->set_role(FlagRole::player);
          }
          break;
      }
    } else if (const auto* digest = std::get_if<protocol::FlagDigest>(&std::get<protocol::Message>(in))) {
      if (watcher_ && !race_) heal_.receive(*digest);
    } else if (const auto* ask = std::get_if<protocol::FlagDigestAsk>(&std::get<protocol::Message>(in))) {
      if (watcher_ && !race_ && watcher_->role() == FlagRole::host) heal_.asked(*ask);
    } else if (watcher_ && !race_) {
      if (const auto* state = std::get_if<protocol::FlagState>(&std::get<protocol::Message>(in))) {
        // The owner's check of the heal (LICHII_COOP_TEST_DROP_FLAG): a guest ignores the first FLAG_STATE that
        // carries the named item, once, as if it had been lost.
        if (!test_dropped_ && watcher_->role() == FlagRole::player &&
            std::any_of(state->flags.begin(), state->flags.end(), [&](const protocol::FlagEntry& e) {
              return std::find(test_drop_.begin(), test_drop_.end(), e.key) != test_drop_.end();
            })) {
          test_dropped_ = true;
          report.heal_lines.push_back("coop: flags: heal: test: one FLAG_STATE ignored (" +
                                      std::to_string(state->flags.size()) +
                                      " flags, LICHII_COOP_TEST_DROP_FLAG); the heal should bring it within ~30 s");
          continue;
        }
        heal_.note_state(state->flags);
      } else if (const auto* reset = std::get_if<protocol::FlagReset>(&std::get<protocol::Message>(in))) {
        heal_.note_state(reset->flags);  // the host's values after its save load: a guest-ahead fold they move ends
      }
      watcher_->receive(std::get<protocol::Message>(in));
    }
  }

  // Every frame, connected or not: a title while not connected matters at the
  // next connection (FlagWatcher::set_title, player report #96).
  if (watcher_) watcher_->set_title(title_up_);

  std::vector<Outbound> out;
  if (report.connected) {
    std::vector<Outgoing> sampled;
    {
      std::lock_guard lock(sampler_mutex_);
      if (std::exchange(reset_sampler_, false)) sampler_.reset();
      sampler_.set_player_number(number);
      const std::uint64_t sample_us =
          frame_aligned_us(report.server_now_us, game_frame_age_us_ ? game_frame_age_us_() : 0);
      // Row 391: with frame stamps, the present's own time too, so a stalled game frame goes out as a still sample.
      sampled = sampler_.frame(reading, sample_us, title_up_, game_frame_age_us_ ? report.server_now_us : 0);
    }
    for (const Outgoing& m : sampled) {
      protocol::Message message;
      if (protocol::decode(m.bytes, message) == protocol::Error::none) {
        out.emplace_back(std::move(message));
      }
    }
    // fix-owner-deku-blocks-resync-0152: on the title our game is in no scene; the server is told once (an empty
    // OBJECT_PRESENT with no scene). A save that loads back into the scene we left is then an entry the server sees,
    // so it replays that scene's world (blocks where the others left them, broken webs) as for any player who comes
    // in. Before, nothing was sent on the title, the scene never changed for the server, and the reloaded room kept
    // the map's places. Only Hookshot knows the title (set_title_up); nothing changes elsewhere.
    if (title_up_ && !title_told_) {
      title_told_ = true;
      out.emplace_back(protocol::Message{protocol::ObjectPresent{}});
    } else if (!title_up_) {
      title_told_ = false;
    }
    if (watcher_ && flags != nullptr && !race_) {
      // No Link to read: the game is loading (FlagWatcher::set_loading). Hookshot's title menu up is never play
      // either, Link or not (forest-temple-a: a host's save load through it was not seen as one, and the old
      // save's floors were put back into the new save, once a frame).
      watcher_->set_loading(!reading.has_value() || title_up_);
      // C2-5: our Link's event, for the reward guard (FlagWatcher::set_our_event); not read: the last word stays.
      watcher_->set_our_event(reading && reading->event_running
                                  ? std::optional<bool>(our_link_in_event(*reading->event_running, reading->event_whose))
                                  : std::nullopt);
      watcher_->set_scene(scene_readable_);
      queue_flags(watcher_->frame(*flags), out);
      report.progress_lines = watcher_->take_progress_lines();
      // design-flag-heal-0142: the host's digest every 15 s and its answers to asks (a plain FLAG_STATE); a guest
      // compares the host's and asks for buckets that differ twice (probe: logs only).
      const bool settled = !watcher_->settling() && !watcher_->holding() && !watcher_->table_owed() && !watcher_->run();
      FlagHealStep step = heal_.frame(*watcher_, *flags, watcher_->role() == FlagRole::host, settled,
                                      report.server_now_us, report.heal_lines);
      if (!step.answer.empty()) out.emplace_back(FlagChanges{std::move(step.answer)});
      if (step.digest) out.emplace_back(protocol::Message{std::move(*step.digest)});
      if (step.ask) out.emplace_back(protocol::Message{std::move(*step.ask)});
    }
  } else if (watcher_ && flags != nullptr && !race_) {
    // H4 (design-progress-loss-0152 phase 3): our counts are still followed in a drop.
    watcher_->frame_away(*flags, !reading.has_value());
  }
  if (watcher_) {
    report.hosting = watcher_->role() == FlagRole::host;
    report.holding = watcher_->holding();
    report.hold_timeout = watcher_->take_hold_timeout();
    report.window_for = watcher_->window_for();
    report.window_hold = watcher_->window_hold();
    report.window_held_for = watcher_->window_held_for();
    report.window_held_by = watcher_->window_held_by();
    report.window_held_frames = watcher_->window_held_frames();
    report.window_stretches = watcher_->window_stretches();
    report.host_reset = watcher_->take_reset();
    report.table_owed = watcher_->table_owed();
    report.received = watcher_->take_received();
    if (const auto seen = watcher_->take_save_load()) {
      report.save_load = true;
      report.save_load_flags = seen->flags;
      report.save_load_frames = seen->frames;
      report.save_load_native = seen->native;
      report.save_load_retry = seen->retry;
      report.save_load_kept = seen->kept;
    }
    if (race_) {  // no snapshot comes in race mode: the game is never held for one
      report.holding = false;
      report.hold_timeout = false;
    }
  }
  report.race = race_;
  report.queued = out.size();

  if (!out.empty()) {
    {
      std::lock_guard lock(net_mutex_);
      for (auto& o : out) outbox_.push_back(std::move(o));
    }
    wake_.notify_one();
  }
  return report;
}

void Session::queue_flags(const std::vector<Outgoing>& out, std::vector<Outbound>& to) {
  FlagChanges changes;
  FlagTable table;
  bool has_table = false;
  for (const Outgoing& m : out) {
    protocol::Message message;
    if (protocol::decode(m.bytes, message) != protocol::Error::none) continue;
    if (auto* set = std::get_if<protocol::FlagSet>(&message)) {
      changes.flags.insert(changes.flags.end(), set->flags.begin(), set->flags.end());
    } else if (auto* state = std::get_if<protocol::FlagState>(&message)) {
      changes.flags.insert(changes.flags.end(), state->flags.begin(), state->flags.end());
    } else if (auto* reset = std::get_if<protocol::FlagReset>(&message)) {
      // The host's save load: sent as FLAG_RESET, in its own message.
      to.emplace_back(protocol::Message{std::move(*reset)});
    } else if (auto* load = std::get_if<protocol::FlagLoad>(&message)) {
      // design-reset-fence-seq-0144: the ack of a host save load, in its place. The changes gathered before it were
      // made before it, so they go first; the ones after it (the frame's FLAG_SET) follow it.
      if (!changes.flags.empty()) to.emplace_back(std::exchange(changes, FlagChanges{}));
      to.emplace_back(protocol::Message{*load});
    } else if (auto* ack = std::get_if<protocol::FlagDeltaAck>(&message)) {
      // design-progress-loss-0152 phase 3: a player's count change our game added, before the total it is in.
      if (!changes.flags.empty()) to.emplace_back(std::exchange(changes, FlagChanges{}));
      to.emplace_back(protocol::Message{*ack});
    } else if (auto* part = std::get_if<protocol::FlagSnapshot>(&message)) {
      // The client splits the table again; it wants it whole.
      table.flags.insert(table.flags.end(), part->flags.begin(), part->flags.end());
      has_table = true;
    }
  }
  if (!changes.flags.empty()) to.emplace_back(std::move(changes));
  if (has_table) to.emplace_back(std::move(table));
}

void Session::service() {
  std::lock_guard lock(net_mutex_);
  for (auto& out : outbox_) send(out);
  outbox_.clear();
  // Held (set_held): no frame() comes, so the last sample goes again from here,
  // or the others would fade us out and delete our puppet (docs/puppet.md).
  if (held_.load(std::memory_order_relaxed) && client_.state() == net::State::connected) {
    // A WELCOME while held: the status and equipment too (no frame() comes to
    // send them after its reset), so the new connection's others see our gear.
    std::vector<Outgoing> again;
    {
      std::lock_guard lock(sampler_mutex_);
      const std::uint64_t now = client_.server_now_us();
      if (std::exchange(welcomed_held_, false)) {
        again = sampler_.hold_reconnected(now);
      } else if (auto one = sampler_.hold(now)) {
        again.push_back(std::move(*one));
      }
    }
    for (const Outgoing& o : again) {
      protocol::Message message;
      if (protocol::decode(o.bytes, message) == protocol::Error::none) client_.send(message);
    }
  } else {
    welcomed_held_ = false;  // the frames after the release send it (frame()'s reset)
  }
  client_.service(0);
  while (auto event = client_.next_event()) {
    handle(*event);
    if (!on_event_) continue;
    // Row 544: the game's handlers run under the network lock, on the pump: one that waits on the game is seen.
    const auto from = std::chrono::steady_clock::now();
    on_event_(*event, client_);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - from);
    if (ms.count() >= kSlowHoldMs) {
      note_slow_hold(static_cast<std::uint32_t>(ms.count()),
                     "service: the handlers of event " + std::to_string(static_cast<int>(event->kind)));
    }
  }
}

void Session::send(Outbound& out) {
  if (auto* message = std::get_if<protocol::Message>(&out)) {
    if (const auto* reset = std::get_if<protocol::FlagReset>(message)) {
      // False when we no longer host, or not connected. Row 669: refused in a drop, it is not lost: the
      // reconnect's table goes out as FLAG_RESET instead (frame(), Control::become_host).
      if (!client_.send_flag_reset(reset->flags) && client_.state() != net::State::connected) reset_lost_ = true;
    } else {
      client_.send(*message);
    }
  } else if (auto* changes = std::get_if<FlagChanges>(&out)) {
    // FLAG_SET, or FLAG_STATE when we host. When it cannot go (a drop), a
    // player's watcher still holds the changes as unanswered and sends them
    // after the reconnect; a host sends its whole table then.
    client_.set_flags(changes->flags);
  } else {
    // False when we no longer host; the new host sends its own.
    client_.send_flag_snapshot(std::get<FlagTable>(out).flags);
  }
}

void Session::handle(const net::Event& event) {
  using net::EventKind;
  const bool sharing = sharing_;
  switch (event.kind) {
    case EventKind::welcomed:
    case EventKind::reconnected: {
      inbox_.emplace_back(Control::reset);
      welcomed_held_ = held_.load(std::memory_order_relaxed);
      std::lock_guard lock(presence_mutex_);
      presence_.on_welcome(event.welcome);
      break;
    }
    case EventKind::disconnected: {
      std::lock_guard lock(presence_mutex_);
      presence_.clear();
      break;
    }
    case EventKind::message: {
      {
        std::lock_guard lock(presence_mutex_);
        presence_.apply(event.message);
        // Report 37: how old another game's sample is here sets how late it is drawn.
        if (const auto* sample = std::get_if<protocol::PlayerSample>(&event.message)) {
          presence_.seen(sample->player_number, sample->time.server_time_us, client_.server_now_us());
        } else if (const auto* pose = std::get_if<protocol::PlayerPose>(&event.message);
                   pose != nullptr && pose->time.sequence != 0) {
          // fix-players-choppy-0144: the limbs are drawn with that delay too (show_delay.hpp seen_pose).
          // Link's own body pose only (sequence set; a piece's or copy's pose rides the same send with 0).
          presence_.seen_pose(pose->player_number, *pose, client_.server_now_us());
        }
      }
      // FLAG_STATE comes to the watcher as its flag_state event, which the
      // client also gives for its own answers as host.
      if (sharing && std::holds_alternative<protocol::FlagSnapshot>(event.message)) {
        inbox_.emplace_back(event.message);
      }
      // design-flag-heal-0142: the host's flag digest, compared on the game thread (frame()); a guest's ask, answered
      // there by the host.
      if (sharing && (std::holds_alternative<protocol::FlagDigest>(event.message) ||
                      std::holds_alternative<protocol::FlagDigestAsk>(event.message))) {
        inbox_.emplace_back(event.message);
      }
      // design-reset-fence-seq-0144: the server's room and load number at our join, for the watcher's acks.
      if (sharing && std::holds_alternative<protocol::FlagLoad>(event.message)) {
        inbox_.emplace_back(event.message);
      }
      // design-progress-loss-0152 phase 3: as host, a player's count change, for our game to add and ack.
      if (sharing && std::holds_alternative<protocol::FlagDelta>(event.message)) {
        inbox_.emplace_back(event.message);
      }
      // Who made a shared change (the chat notices): the server's FLAG_ORIGIN,
      // or, as host, the asker of a FLAG_SET our client answers next.
      if (sharing && std::holds_alternative<protocol::FlagOrigin>(event.message)) {
        inbox_.emplace_back(event.message);
      } else if (const auto* set = std::get_if<protocol::FlagSet>(&event.message); sharing && set) {
        inbox_.emplace_back(protocol::Message{protocol::FlagOrigin{set->player_number, set->flags}});
      }
      break;
    }
    case EventKind::flag_state:
      if (sharing) inbox_.emplace_back(protocol::Message{protocol::FlagState{event.player, event.flags}});
      break;
    case EventKind::flag_reset:
      if (sharing) inbox_.emplace_back(protocol::Message{protocol::FlagReset{event.player, event.flags, event.load}});
      break;
    case EventKind::host_changed:
      inbox_.emplace_back(client_.is_host() ? Control::become_host : Control::become_player);
      break;
    default:
      break;
  }
}

bool Session::send_in_order(const protocol::Message& message) {
  std::lock_guard lock(net_mutex_);
  // A reconnect frame() has not taken yet (WELCOME's reset or HOST's role still in the inbox, or the HOST not in):
  // its table (request_snapshot / request_table_reset) is not queued yet and must go first. Refused: asked again.
  if (!client_.is_host() ||
      std::any_of(inbox_.begin(), inbox_.end(), [](const Inbound& in) { return std::holds_alternative<Control>(in); })) {
    return false;
  }
  for (auto& out : outbox_) send(out);
  outbox_.clear();
  return client_.send(message);
}

void Session::wait(std::uint32_t max_ms) {
  std::unique_lock lock(net_mutex_);
  wake_.wait_for(lock, std::chrono::milliseconds(max_ms),
                 [this] { return woken_ || !outbox_.empty(); });
  woken_ = false;
}

void Session::wake() {
  {
    std::lock_guard lock(net_mutex_);
    woken_ = true;
  }
  wake_.notify_all();
}

}  // namespace coop::host
