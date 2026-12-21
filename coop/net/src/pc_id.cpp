#include "coop/net/pc_id.hpp"

#include <cstdint>
#include <cstring>
#include <fstream>
#include <sstream>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifndef RRF_SUBKEY_WOW6464KEY  // missing in older MinGW headers
#define RRF_SUBKEY_WOW6464KEY 0x00010000
#endif
#endif

namespace coop::net {

namespace {

std::string read_first_line(const char* path) {
  std::ifstream in(path, std::ios::binary);
  std::string line;
  if (!in || !std::getline(in, line)) return {};
  while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) line.pop_back();
  return line;
}

#ifdef _WIN32
bool under_wine() {
  const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
  return ntdll != nullptr && GetProcAddress(ntdll, "wine_get_version") != nullptr;
}

std::string machine_guid() {
  wchar_t value[128] = {};
  DWORD size = sizeof value;
  if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Cryptography", L"MachineGuid",
                   RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, value, &size) != ERROR_SUCCESS) {
    return {};
  }
  std::string out;
  for (const wchar_t* p = value; *p != 0 && out.size() < 64; ++p) out += static_cast<char>(*p < 128 ? *p : '?');
  return out;
}

// The SMBIOS type 1 (System Information) UUID, as 32 hex digits.
std::string board_uuid() {
  const DWORD rsmb = 'RSMB';
  const UINT size = GetSystemFirmwareTable(rsmb, 0, nullptr, 0);
  if (size < 8 || size > (1u << 20)) return {};
  std::vector<std::uint8_t> raw(size);
  if (GetSystemFirmwareTable(rsmb, 0, raw.data(), size) != size) return {};
  // RawSMBIOSData: u8 calling method, u8 major, u8 minor, u8 DMI revision, u32 length, then the table.
  std::uint32_t length = 0;
  std::memcpy(&length, raw.data() + 4, 4);
  const std::size_t end = std::min<std::size_t>(raw.size(), 8 + static_cast<std::size_t>(length));
  std::size_t at = 8;
  while (at + 4 <= end) {
    const std::uint8_t type = raw[at];
    const std::uint8_t formatted = raw[at + 1];
    if (formatted < 4 || at + formatted > end) break;
    if (type == 1 && formatted >= 0x19) {
      static constexpr char kHex[] = "0123456789abcdef";
      std::string out;
      for (std::size_t i = 0; i < 16; ++i) {
        const std::uint8_t b = raw[at + 8 + i];
        out += kHex[b >> 4];
        out += kHex[b & 15];
      }
      return out;
    }
    if (type == 127) break;
    // Past the formatted part, then its strings up to the double 0.
    std::size_t s = at + formatted;
    while (s + 1 < end && !(raw[s] == 0 && raw[s + 1] == 0)) ++s;
    at = s + 2;
  }
  return {};
}
#endif

}  // namespace

PcIdSources real_pc_id_sources() {
  PcIdSources s;
#ifdef _WIN32
  s.machine = [] {
    if (under_wine()) {
      std::string id = read_first_line("Z:\\etc\\machine-id");
      return id.empty() ? read_first_line("Z:\\var\\lib\\dbus\\machine-id") : id;
    }
    return machine_guid();
  };
  s.board = [] { return board_uuid(); };
#else
  s.machine = [] {
    std::string id = read_first_line("/etc/machine-id");
    return id.empty() ? read_first_line("/var/lib/dbus/machine-id") : id;
  };
  s.board = [] { return read_first_line("/sys/class/dmi/id/product_uuid"); };
#endif
  return s;
}

void PcId::read_texts() {
  if (texts_) return;
  texts_.emplace();
  const auto take = [&](const char* kind, const std::function<std::string()>& source) {
    if (!source) return;
    std::string text = source();
    if (!protocol::filler_pc_text(text)) texts_->emplace_back(kind, std::move(text));
  };
  take("machine", sources_.machine);
  if (kPcIdBoardPart) take("board", sources_.board);
}

std::vector<protocol::PcHardened> PcId::hardened_for(const protocol::IdPublicKey& host) {
  std::lock_guard lock(mutex_);
  read_texts();
  if (const auto it = cache_.find(host); it != cache_.end()) return it->second;
  std::vector<protocol::PcHardened> parts;
  for (const auto& [kind, text] : *texts_) {
    if (parts.size() >= protocol::kMaxPcParts) break;
    if (auto h = protocol::harden_pc_text(kind, text, host)) parts.push_back(*h);
  }
  if (cache_.size() >= 16) cache_.clear();   // (a run that met many hosts: made again when needed)
  cache_[host] = parts;
  return parts;
}

std::vector<protocol::PcPart> PcId::parts_for(const protocol::IdPublicKey& host) {
  std::vector<protocol::PcPart> out;
  for (const protocol::PcHardened& h : hardened_for(host)) out.push_back(protocol::pc_part_for_host(h, host));
  return out;
}

std::size_t PcId::count() {
  std::lock_guard lock(mutex_);
  read_texts();
  return texts_->size();
}

PcId& this_pc() {
  static PcId pc(real_pc_id_sources());
  return pc;
}

}  // namespace coop::net
