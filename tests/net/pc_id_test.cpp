// This PC's id (coop/net/pc_id.hpp, design-perma-ban-0144): injected sources, filler values, per-host parts, read once.

#include <doctest/doctest.h>

#include <string>

#include "coop/net/pc_id.hpp"

using coop::net::PcId;
using coop::net::PcIdSources;

TEST_CASE("pc id: two parts per host, different for each host, the texts read once and never filler") {
  int reads = 0;
  PcIdSources s;
  s.machine = [&] { ++reads; return std::string("6f1c2a9e-4b7d-4e2a-9c3b-8d1e5f0a7b26"); };
  s.board = [&] { ++reads; return std::string("4c4c4544-0042-3510-8052-b4c04f4d3533"); };
  PcId pc(s);
  CHECK(reads == 0);   // (nothing read until asked: Solo never asks)
  coop::protocol::IdPublicKey a{}, b{};
  a.fill(1);
  b.fill(2);
  const auto pa = pc.parts_for(a);
  CHECK(reads == 2);
  REQUIRE(pa.size() == (coop::net::kPcIdBoardPart ? 2u : 1u));
  const auto pb = pc.parts_for(b);
  REQUIRE(pb.size() == pa.size());
  CHECK(pa[0] != pb[0]);
  CHECK(pc.parts_for(a) == pa);   // (the same host: the same parts, from the cache)
  CHECK(reads == 2);
  CHECK(pc.count() == pa.size());
}

TEST_CASE("pc id: filler and missing texts count as none") {
  PcIdSources s;
  s.machine = [] { return std::string(); };
  s.board = [] { return std::string("03000200-0400-0500-0006-000700080009"); };
  PcId pc(s);
  coop::protocol::IdPublicKey host{};
  CHECK(pc.parts_for(host).empty());
  CHECK(pc.count() == 0);
  PcId none{PcIdSources{}};
  CHECK(none.parts_for(host).empty());
}
