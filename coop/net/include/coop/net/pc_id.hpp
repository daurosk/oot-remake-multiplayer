#pragma once

// This PC's id (design-perma-ban-0144), for the joining game's PLAYER_ID and for the server's "own PC" (rule 1: the
// host's own game and PC are never matched or written down). Two parts at most: (a) the Windows MachineGuid
// (HKLM\SOFTWARE\Microsoft\Cryptography; under Wine/Proton /etc/machine-id instead, as a prefix's MachineGuid is new
// with each prefix; Linux: /etc/machine-id), (b) the SMBIOS system UUID (GetSystemFirmwareTable 'RSMB'; Linux:
// /sys/class/dmi/id/product_uuid when readable), kept behind kPcIdBoardPart. Neither needs admin rights. Filler values
// count as none (protocol::filler_pc_text). Each part goes through Argon2 salted with the host's public id, once per host
// for the run, off the game thread (the caller's thread: the network thread). No disk serials or MAC addresses; the raw
// texts never leave this file and are never logged.

#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "coop/protocol/player_id.hpp"

namespace coop::net {

// The board UUID part (owner yes 2026-12-17 via Coordinator #420): false leaves it out (MachineGuid / machine-id only).
inline constexpr bool kPcIdBoardPart = true;

// Where the texts come from (injected, so tests need no real PC). Empty text: none.
struct PcIdSources {
  std::function<std::string()> machine;
  std::function<std::string()> board;
};
PcIdSources real_pc_id_sources();

class PcId {
 public:
  explicit PcId(PcIdSources sources) : sources_(std::move(sources)) {}
  // Hardened parts for this host (0 to 2), made once per host for the run. Reads the texts on the first call only.
  std::vector<protocol::PcHardened> hardened_for(const protocol::IdPublicKey& host);
  // What PLAYER_ID carries and the server compares: the hardened parts keyed with the host's id.
  std::vector<protocol::PcPart> parts_for(const protocol::IdPublicKey& host);
  // How many parts this PC has (for the log line "PC id: N parts"); reads the texts if not read yet.
  std::size_t count();

 private:
  void read_texts();   // under mutex_
  PcIdSources sources_;
  std::mutex mutex_;
  std::optional<std::vector<std::pair<std::string, std::string>>> texts_;   // kind, text
  std::map<protocol::IdPublicKey, std::vector<protocol::PcHardened>> cache_;
};

// This process's own (real sources). Nothing is read until the first call of one of its methods: Solo never does.
PcId& this_pc();

}  // namespace coop::net
