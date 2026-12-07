/**
 * @file        tests/unit/xam/session_service_test.cpp
 * @brief       Online play's sessions: a host and a friend that joined it, two networks over UDP
 *              on the loopback; the XGI and XLiveBase messages on them
 *
 * @license     BSD 3-Clause License, as the rest of the SDK (LICENSE in the project root). Added on
 *              the recomp branch of ElGuslml/rexglue-sdk (RECOMP.md, change 91).
 */

#include "rex_test.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <rex/xam/user_profile.h>

#include "kernel/kernel_fixture.h"
#include "xam/online/session_service.h"
#include "xam/online/virtual_net.h"
#include "xam/xam_state.h"

using rex::test::Caller;
using rex::test::KernelFixture;
using namespace rex::xam::online;

namespace {

constexpr u32 kTitle = 0x41560830;
constexpr u32 kLoopback = 0x7F000001;
constexpr u32 kParty = 0x23;  // GROUP_LOBBY + HOST
constexpr u32 kGame = 0x42D;  // GROUP_GAME + HOST + JOIN_IN_PROGRESS_DISABLED
constexpr u32 kJoinedParty = 0x22;

struct Player {
  Player(u64 id, const std::string& name) {
    u16 port = 0;
    auto transport = CreateUdpTransport(0, &port, kLoopback);
    REQUIRE(transport);
    endpoint = Endpoint::Udp(kLoopback, port);
    net = std::make_unique<VirtualNet>(id, kTitle, std::move(transport));
    net->SetSelfName(name);
    sessions = std::make_unique<SessionService>(*net, id, name, [this](u32) { ++invites; });
  }
  ~Player() { net->Stop(); }
  Endpoint endpoint;
  std::unique_ptr<VirtualNet> net;
  std::unique_ptr<SessionService> sessions;
  std::atomic<int> invites = 0;
};

template <typename Condition>
bool WaitFor(Condition condition, int timeout_ms = 3000) {
  const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (std::chrono::steady_clock::now() < end) {
    if (condition()) {
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return condition();
}

}  // namespace

REX_TEST_CASE("Online play: a friend finds the host's match, by its mode", "[xam][online]") {
  Player host(0x0009000000000101ull, "Host");
  Player friend_(0x0009000000000102ull, "Friend");
  host.net->Start({});
  friend_.net->Start(host.endpoint);
  REQUIRE(WaitFor([&] { return friend_.net->GetHub() == host.net->GetSelf(); }));

  // The host's user: standard (not ranked) competitive.
  host.sessions->SetContext(0, SessionService::kContextGameType, 1);
  host.sessions->SetContext(0, SessionService::kContextGameMode, 8);
  host.sessions->SetContext(0, 3, 1);
  host.sessions->SetProperty(0, 0x1000000C, {0, 0, 0, 2});
  SessionInfo party_info, game_info;
  u64 nonce = 0;
  host.sessions->Create(0x1000, kParty, 0, 8, 0, &party_info, &nonce);
  host.sessions->JoinLocal(0x1000, {0}, {false});
  host.sessions->Create(0x2000, kGame, 0, 2, 0, &game_info, &nonce);
  host.sessions->JoinLocal(0x2000, {0}, {false});
  CHECK(party_info.xnkid != game_info.xnkid);
  CHECK((party_info.xnkid[0] & 0xF0) == 0x80);
  XNADDR host_addr{};
  host.net->GetTitleXnAddr(&host_addr);
  CHECK(std::memcmp(&game_info.host, &host_addr, sizeof(XNADDR)) == 0);

  const std::vector<std::pair<u32, u32>> query = {
      {SessionService::kContextGameType, 1}, {SessionService::kContextGameMode, 8}, {3, 2}};
  // Advertised at its creation, then again with the host's user in it.
  REQUIRE(WaitFor([&] {
    const auto results = friend_.sessions->Search(query, 30);
    return results.size() == 1 && results[0].filled_public == 1;
  }));
  const auto found = friend_.sessions->Search(query, 30);
  // Only the match (matchmaking), not the party; one of its two slots filled.
  CHECK(found[0].info.xnkid == game_info.xnkid);
  CHECK(found[0].max_public == 2);
  CHECK(found[0].filled_public == 1);
  CHECK(found[0].owner == host.net->GetSelf());
  bool has_name = false;
  for (const auto& property : found[0].properties) {
    if (property.id == SessionService::kPropertyHostName) {
      // "Host" in UTF-16 big endian, with its terminator.
      CHECK(property.value.size() == 10);
      CHECK(property.value[1] == 'H');
      has_name = true;
    }
  }
  CHECK(has_name);
  // Another mode (coop) or ranked: nothing.
  CHECK(friend_.sessions->Search({{SessionService::kContextGameMode, 7}}, 30).empty());
  CHECK(friend_.sessions->Search({{SessionService::kContextGameType, 0}}, 30).empty());

  // The party by its ID (an invite's search).
  const auto party = friend_.sessions->FindById(party_info.xnkid);
  REQUIRE(party);
  CHECK(party->flags == kParty);

  // The match full: no longer found.
  host.sessions->JoinRemote(0x2000, {friend_.net->GetSelf()}, {false});
  REQUIRE(WaitFor([&] { return friend_.sessions->Search(query, 30).empty(); }));
  const auto details = host.sessions->GetDetails(0x2000);
  REQUIRE(details);
  CHECK(details->members.size() == 2);
  host.sessions->LeaveRemote(0x2000, {friend_.net->GetSelf()});
  REQUIRE(WaitFor([&] { return friend_.sessions->Search(query, 30).size() == 1; }));
  // Deleted: gone.
  host.sessions->Delete(0x2000);
  REQUIRE(WaitFor([&] { return friend_.sessions->Search(query, 30).empty(); }));
}

REX_TEST_CASE("Online play: a friend in its own lobby is invited once to the host's party",
              "[xam][online]") {
  Player host(0x0009000000000201ull, "Host");
  Player friend_(0x0009000000000202ull, "Friend");
  host.net->Start({});
  friend_.net->Start(host.endpoint);
  REQUIRE(WaitFor([&] { return friend_.net->GetHub() == host.net->GetSelf(); }));

  SessionInfo party_info;
  u64 nonce = 0;
  host.sessions->Create(0x1000, kParty, 0, 8, 0, &party_info, &nonce);
  REQUIRE(WaitFor([&] { return friend_.sessions->FindById(party_info.xnkid).has_value(); }));
  // Not in its lobby yet: no invite.
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  CHECK(friend_.invites == 0);

  // Its own party (the online lobby): invited to the host's.
  SessionInfo own_info;
  friend_.sessions->Create(0x3000, kParty, 0, 8, 0, &own_info, &nonce);
  REQUIRE(WaitFor([&] { return friend_.invites == 1; }));
  const auto invite = friend_.sessions->GetAcceptedInvite();
  REQUIRE(invite);
  CHECK(invite->inviter == host.net->GetSelf());
  CHECK(invite->invitee == friend_.net->GetSelf());
  CHECK(invite->info.xnkid == party_info.xnkid);

  // The title leaves its party and joins the host's: no second invite.
  friend_.sessions->Delete(0x3000);
  SessionInfo joined = invite->info;
  friend_.sessions->Create(0x3001, kJoinedParty, 0, 8, 0, &joined, &nonce);
  CHECK(joined.xnkid == party_info.xnkid);
  host.sessions->Modify(0x1000, kParty, 8, 0);
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  CHECK(friend_.invites == 1);

  // The host's party closed to invites (matchmaking): not offered.
  Player other(0x0009000000000203ull, "Other");
  other.net->Start(host.endpoint);
  REQUIRE(WaitFor([&] { return other.net->GetHub() == host.net->GetSelf(); }));
  host.sessions->Modify(0x1000, kParty | SessionService::kInvitesDisabled, 8, 0);
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  SessionInfo other_own;
  other.sessions->Create(0x4000, kParty, 0, 8, 0, &other_own, &nonce);
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  CHECK(other.invites == 0);
}

REX_TEST_CASE("Online play: the XGI session messages fill the title's structures",
              "[xam][online]") {
  KernelFixture fixture;
  fixture.RunOnGuestThread([](Caller& c) {
    auto& xam = rex::xam::CurrentXAM();
    xam.GetUserProfile().SignInOnline({}, "0009000000ABCDEF");
    u16 port = 0;
    auto transport = CreateUdpTransport(0, &port, kLoopback);
    REQUIRE(transport);
    auto net = std::make_unique<VirtualNet>(0x0009000000ABCDEFull, kTitle, std::move(transport));
    XNADDR own{};
    net->GetTitleXnAddr(&own);
    xam.SetOnlineNet(std::move(net));
    REQUIRE(xam.GetOnlineSessions() != nullptr);

    // XSessionCreate of a hosted party: a new XSESSION_INFO and nonce.
    const u32 obj = c.Alloc(16);
    const u32 info = c.Alloc(60);
    const u32 nonce = c.Alloc(8);
    const u32 create = c.Alloc(28);
    const u32 fields[] = {obj, kParty, 8, 2, 0, info, nonce};
    for (u32 i = 0; i < 7; ++i) {
      c.Store32(create + 4 * i, fields[i]);
    }
    REQUIRE(c.XAM("XMsgInProcessCall", {0xFB, 0x000B0010, create, 28}) == 0);
    CHECK((c.Load8(info) & 0xF0) == 0x80);
    // The host's XNADDR, the title's own (its fields big endian, as the guest's).
    for (u32 i = 0; i < sizeof(XNADDR); ++i) {
      INFO(i);
      CHECK(c.Load8(info + 8 + i) == reinterpret_cast<const u8*>(&own)[i]);
    }
    const u64 nonce_value = (static_cast<u64>(c.Load32(nonce)) << 32) | c.Load32(nonce + 4);
    CHECK(nonce_value != 0);

    // The local user joins; XSessionGetDetails reports the session and its member.
    const u32 indices = c.Alloc(4);
    const u32 join = c.Alloc(20);
    c.Store32(join, obj);
    c.Store32(join + 4, 1);
    c.Store32(join + 12, indices);
    REQUIRE(c.XAM("XMsgInProcessCall", {0xFB, 0x000B0012, join, 20}) == 0);
    const u32 details = c.Alloc(128 + 16);
    const u32 get = c.Alloc(24);
    c.Store32(get, obj);
    c.Store32(get + 4, 128 + 16);
    c.Store32(get + 8, details);
    REQUIRE(c.XAM("XMsgInProcessCall", {0xFB, 0x000B001D, get, 24}) == 0);
    CHECK(c.Load32(details + 0) == 0);  // The host user.
    CHECK(c.Load32(details + 12) == kParty);
    CHECK(c.Load32(details + 16) == 8);
    CHECK(c.Load32(details + 20) == 2);
    CHECK(c.Load32(details + 24) == 7);  // Open public slots.
    CHECK(c.Load32(details + 32) == 1);  // Members.
    CHECK(c.Load32(details + 36) == 1);  // Returned.
    CHECK(c.Load32(details + 40) == 0);  // In the lobby.
    CHECK(((static_cast<u64>(c.Load32(details + 48)) << 32) | c.Load32(details + 52)) ==
          nonce_value);
    CHECK(c.Load32(details + 124) == details + 128);
    CHECK(c.Load32(details + 128) == 0x00090000);
    CHECK(c.Load32(details + 132) == 0x00ABCDEF);

    // XSessionStart: in game.
    const u32 start = c.Alloc(16);
    c.Store32(start, obj);
    REQUIRE(c.XAM("XMsgInProcessCall", {0xFB, 0x000B0014, start, 16}) == 0);
    REQUIRE(c.XAM("XMsgInProcessCall", {0xFB, 0x000B001D, get, 24}) == 0);
    CHECK(c.Load32(details + 40) == 2);

    // A search with no friend hosting: nothing found.
    const u32 results = c.Alloc(256);
    c.Store32(results, 0xFFFFFFFF);
    const u32 search = c.Alloc(36);
    c.Store32(search + 8, 10);
    c.Store32(search + 24, 256);
    c.Store32(search + 28, results);
    REQUIRE(c.XAM("XMsgInProcessCall", {0xFB, 0x000B001C, search, 36}) == 0);
    CHECK(c.Load32(results) == 0);

    // XUserMuteListQuery: nobody is muted.
    const u32 mute = c.Alloc(20);
    c.Store32(mute + 16, 1);
    CHECK(c.XAM("XMsgInProcessCall", {0xFC, 0x0005800E, mute, 20}) == 0);
    CHECK(c.Load32(mute + 16) == 0);

    // No invite accepted: XInviteGetAcceptedInfo fails.
    const u32 args = c.Alloc(32);
    CHECK(c.XAM("XMsgInProcessCall", {0xFC, 0x00058023, 0, args}) != 0);
  });
}
