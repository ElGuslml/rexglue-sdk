/**
 * @file        xam/online/virtual_net.cpp
 * @brief       Online play: the virtual network under XNet (see virtual_net.h)
 *
 * @license     BSD 3-Clause License, as the rest of the SDK (LICENSE in the project root). Added on
 *              the recomp branch of ElGuslml/rexglue-sdk (RECOMP.md, change 90).
 */

#include "xam/online/virtual_net.h"

#include <algorithm>
#include <cstring>
#include <format>

#include "xam/categories.h"

namespace rex::xam::online {

namespace {

/**
 * A frame: "RXNP", version, type, flags, 0, source peer, destination peer (0: whoever receives
 * it, for a hello to an address), then the type's payload. Little endian.
 */
constexpr u8 kMagic[4] = {'R', 'X', 'N', 'P'};
constexpr size_t kHeaderSize = 24;
constexpr size_t kFlagsOffset = 6;
constexpr u8 kFlagForwarded = 0x01;

/** The XNADDR's mark of one of the virtual network's: abOnline begins with it, then the id. */
constexpr u8 kXnAddrMagic[4] = {'R', 'X', 'N', 'P'};

/** The WSA error of the XNet calls given an address that is not the virtual network's. */
constexpr u32 kWSAEINVAL = 10022;

/**
 * QoS: the bandwidth reported (nothing measures it: a broadband connection), the time a target
 * has to answer, the time between probes.
 */
constexpr u32 kQosBitsPerSec = 4000000;
constexpr auto kQosTimeout = std::chrono::milliseconds(2000);
constexpr auto kQosProbeInterval = std::chrono::milliseconds(50);
/**
 * Connections: a pending connect pings this often and gives up after kConnectTimeout; a
 * connected peer is pinged every kKeepAlive and lost after kLostAfter without a frame.
 */
constexpr auto kConnectPing = std::chrono::milliseconds(250);
constexpr auto kConnectTimeout = std::chrono::seconds(10);
constexpr auto kKeepAlive = std::chrono::seconds(2);
constexpr auto kLostAfter = std::chrono::seconds(15);
constexpr auto kHelloInterval = std::chrono::seconds(1);

void Put16(std::vector<u8>& out, u16 v) {
  out.push_back(static_cast<u8>(v));
  out.push_back(static_cast<u8>(v >> 8));
}

void Put32(std::vector<u8>& out, u32 v) {
  Put16(out, static_cast<u16>(v));
  Put16(out, static_cast<u16>(v >> 16));
}

void Put64(std::vector<u8>& out, u64 v) {
  Put32(out, static_cast<u32>(v));
  Put32(out, static_cast<u32>(v >> 32));
}

/** Reads a frame's little endian fields; ok turns false at the first read past its end. */
struct Reader {
  const u8* data;
  size_t size;
  size_t at = 0;
  bool ok = true;

  bool Has(size_t n) {
    if (at + n > size) {
      ok = false;
      return false;
    }
    return true;
  }
  u8 U8() { return Has(1) ? data[at++] : 0; }
  u16 U16() {
    if (!Has(2)) {
      return 0;
    }
    const u16 v = static_cast<u16>(data[at] | (data[at + 1] << 8));
    at += 2;
    return v;
  }
  u32 U32() {
    const u32 lo = U16();
    return lo | (static_cast<u32>(U16()) << 16);
  }
  u64 U64() {
    const u64 lo = U32();
    return lo | (static_cast<u64>(U32()) << 32);
  }
  const u8* Bytes(size_t n) {
    if (!Has(n)) {
      return nullptr;
    }
    const u8* p = data + at;
    at += n;
    return p;
  }
  size_t Left() const { return at <= size ? size - at : 0; }
};

u64 Mix(u64 x) {
  x ^= x >> 33;
  x *= 0xFF51AFD7ED558CCDull;
  x ^= x >> 33;
  x *= 0xC4CEB9FE1A85EC53ull;
  x ^= x >> 33;
  return x;
}

/**
 * A peer's virtual IN_ADDR: 10.x.y.z from its id (the same on every PC while it is free), never
 * .0 or .255.
 */
u32 HashInAddr(u64 id, u32 salt) {
  u32 host = static_cast<u32>(Mix(id + salt * 0x9E3779B97F4A7C15ull)) & 0x00FFFFFF;
  const u8 last = static_cast<u8>(host);
  if (last == 0 || last == 255) {
    host ^= 0x01;
  }
  return 0x0A000000 | host;
}

void MakeXnAddr(u64 id, u32 in_addr, XNADDR* addr) {
  std::memset(addr, 0, sizeof(*addr));
  addr->ina = in_addr;
  addr->inaOnline = in_addr;
  addr->wPortOnline = VirtualNet::kXnAddrPort;
  const u64 mac = Mix(id);
  addr->abEnet[0] = 0x02;  // Locally administered.
  for (int i = 1; i < 6; ++i) {
    addr->abEnet[i] = static_cast<u8>(mac >> (8 * i));
  }
  std::memcpy(addr->abOnline, kXnAddrMagic, sizeof(kXnAddrMagic));
  for (int i = 0; i < 8; ++i) {
    addr->abOnline[4 + i] = static_cast<u8>(id >> (56 - 8 * i));
  }
}

/** The peer id an XNADDR of the virtual network carries, 0 when it is not one. */
u64 XnAddrPeer(const XNADDR& addr) {
  if (std::memcmp(addr.abOnline, kXnAddrMagic, sizeof(kXnAddrMagic)) != 0) {
    return 0;
  }
  u64 id = 0;
  for (int i = 0; i < 8; ++i) {
    id = (id << 8) | addr.abOnline[4 + i];
  }
  return id;
}

std::string Hex(const u8* data, size_t size) {
  std::string text;
  for (size_t i = 0; i < size; ++i) {
    text += std::format("{:02X}", data[i]);
  }
  return text;
}

std::string InAddrText(u32 in_addr) {
  return std::format("{}.{}.{}.{}", in_addr >> 24, (in_addr >> 16) & 0xFF, (in_addr >> 8) & 0xFF,
                     in_addr & 0xFF);
}

}  // namespace

std::string Endpoint::ToString() const {
  return std::format("{}:{}", InAddrText(GetIPv4()), GetPort());
}

Endpoint Endpoint::Parse(std::string_view text) {
  u32 parts[5] = {};
  size_t part = 0;
  bool digit = false;
  for (const char c : text) {
    if (c >= '0' && c <= '9') {
      parts[part] = parts[part] * 10 + static_cast<u32>(c - '0');
      if (parts[part] > 65535) {
        return {};
      }
      digit = true;
    } else if (digit && ((c == '.' && part < 3) || (c == ':' && part == 3))) {
      ++part;
      digit = false;
    } else {
      return {};
    }
  }
  if (part != 4 || !digit || parts[0] > 255 || parts[1] > 255 || parts[2] > 255 || parts[3] > 255 ||
      parts[4] == 0) {
    return {};
  }
  return Udp((parts[0] << 24) | (parts[1] << 16) | (parts[2] << 8) | parts[3],
             static_cast<u16>(parts[4]));
}

VirtualNet::VirtualNet(u64 self, u32 title_id, std::unique_ptr<Transport> transport)
    : self_(self),
      title_id_(title_id),
      self_in_addr_(HashInAddr(self, 0)),
      transport_(std::move(transport)) {}

VirtualNet::~VirtualNet() {
  Stop();
}

void VirtualNet::Start(const Endpoint& hub) {
  if (running_) {
    return;
  }
  {
    std::lock_guard lock(mutex_);
    hub_endpoint_ = hub;
  }
  running_ = true;
  thread_ = std::thread([this] { Run(); });
}

void VirtualNet::Stop() {
  if (!running_) {
    return;
  }
  {
    std::lock_guard lock(mutex_);
    for (const auto& [id, peer] : peers_) {
      if (peer.endpoint.IsValid()) {
        SendFrameTo(peer.endpoint, id, FrameType::kBye, nullptr, 0);
      }
    }
  }
  running_ = false;
  if (thread_.joinable()) {
    thread_.join();
  }
}

void VirtualNet::Run() {
  while (running_) {
    transport_->Poll(10, [this](const Endpoint& from, const u8* data, size_t size) {
      OnFrame(from, data, size);
    });
    Tick();
  }
}

u32 VirtualNet::InAddrFor(u64 id) const {
  for (u32 salt = 0;; ++salt) {
    const u32 in_addr = HashInAddr(id, salt);
    const auto it = in_addrs_.find(in_addr);
    if (in_addr != self_in_addr_ && (it == in_addrs_.end() || it->second == id)) {
      return in_addr;
    }
  }
}

VirtualNet::Peer& VirtualNet::PeerFor(u64 id) {
  const auto it = peers_.find(id);
  if (it != peers_.end()) {
    return it->second;
  }
  Peer& peer = peers_[id];
  peer.id = id;
  peer.in_addr = InAddrFor(id);
  in_addrs_[peer.in_addr] = id;
  REXXAM_DEBUG("online: peer {:016X} is {} here", id, InAddrText(peer.in_addr));
  return peer;
}

VirtualNet::Peer* VirtualNet::PeerByInAddr(u32 in_addr) {
  const auto it = in_addrs_.find(in_addr);
  if (it == in_addrs_.end()) {
    return nullptr;
  }
  return &peers_[it->second];
}

void VirtualNet::SendFrameTo(const Endpoint& to, u64 dst, FrameType type, const u8* payload,
                             size_t size) {
  std::vector<u8> frame;
  frame.reserve(kHeaderSize + size);
  frame.insert(frame.end(), kMagic, kMagic + sizeof(kMagic));
  frame.push_back(static_cast<u8>(kProtocolVersion));
  frame.push_back(static_cast<u8>(type));
  frame.push_back(0);
  frame.push_back(0);
  Put64(frame, self_);
  Put64(frame, dst);
  if (size) {
    frame.insert(frame.end(), payload, payload + size);
  }
  transport_->SendTo(to, frame.data(), frame.size());
}

void VirtualNet::SendFrame(u64 to, FrameType type, const u8* payload, size_t size) {
  const auto it = peers_.find(to);
  if (it != peers_.end() && it->second.endpoint.IsValid()) {
    SendFrameTo(it->second.endpoint, to, type, payload, size);
  } else if (hub_endpoint_.IsValid()) {
    // Through the hub, which forwards it.
    SendFrameTo(hub_endpoint_, to, type, payload, size);
  } else {
    ++frames_dropped_;
  }
}

void VirtualNet::OnFrame(const Endpoint& from, const u8* data, size_t size) {
  if (size < kHeaderSize || std::memcmp(data, kMagic, sizeof(kMagic)) != 0) {
    return;
  }
  Reader r{data, size, sizeof(kMagic)};
  const u8 version = r.U8();
  const auto type = static_cast<FrameType>(r.U8());
  const u8 flags = r.U8();
  r.U8();
  const u64 src = r.U64();
  const u64 dst = r.U64();
  if (version != kProtocolVersion) {
    REXXAM_WARN("online: a frame of protocol {} from {} (this build: {}) ignored", version,
                from.ToString(), kProtocolVersion);
    return;
  }
  if (src == self_ || src == 0) {
    return;
  }
  const auto now = Clock::now();
  std::lock_guard lock(mutex_);

  if (dst != 0 && dst != self_) {
    // For another peer: forwarded when its endpoint is known (the hub).
    if (!(flags & kFlagForwarded)) {
      Peer& sender = PeerFor(src);
      sender.endpoint = from;
      sender.heard = now;
    }
    const auto it = peers_.find(dst);
    if (it != peers_.end() && it->second.endpoint.IsValid() && !(it->second.endpoint == from)) {
      std::vector<u8> copy(data, data + size);
      copy[kFlagsOffset] |= kFlagForwarded;
      transport_->SendTo(it->second.endpoint, copy.data(), copy.size());
      ++frames_forwarded_;
    } else {
      ++frames_dropped_;
    }
    return;
  }

  Peer& peer = PeerFor(src);
  if (!(flags & kFlagForwarded)) {
    peer.endpoint = from;
  }
  peer.heard = now;
  if (peer.status != kConnectConnected) {
    REXXAM_INFO("online: peer {:016X} connected{}", src,
                (flags & kFlagForwarded) ? " (through the hub)" : "");
    peer.status = kConnectConnected;
  }

  switch (type) {
    case FrameType::kHello: {
      const u32 protocol = r.U32();
      const u32 title = r.U32();
      if (!r.ok || title != title_id_) {
        REXXAM_WARN("online: {} ({:016X}) plays title {:08X}, not this title, refused",
                    from.ToString(), src, title);
        SendFrameTo(from, src, FrameType::kBye, nullptr, 0);
        peer.status = kConnectLost;
        return;
      }
      REXXAM_INFO("online: peer {:016X} joined from {} (protocol {})", src, from.ToString(),
                  protocol);
      std::vector<u8> payload;
      Put32(payload, kProtocolVersion);
      Put32(payload, title_id_);
      SendFrameTo(from, src, FrameType::kHelloAck, payload.data(), payload.size());
      break;
    }
    case FrameType::kHelloAck:
      if (from == hub_endpoint_ && hub_ != src) {
        hub_ = src;
        REXXAM_INFO("online: joined the host {:016X} at {}", src, from.ToString());
      }
      break;
    case FrameType::kData: {
      const u16 src_port = r.U16();
      const u16 dst_port = r.U16();
      if (!r.ok) {
        return;
      }
      const auto it = sockets_.find(dst_port);
      if (it == sockets_.end()) {
        ++frames_dropped_;
        return;
      }
      it->second->Deliver(peer.in_addr, src_port, data + r.at, r.Left());
      break;
    }
    case FrameType::kPing:
      SendFrame(src, FrameType::kPong, data + r.at, r.Left());
      break;
    case FrameType::kPong:
      break;
    case FrameType::kQosProbe: {
      const u8* kid = r.Bytes(kXnKidSize);
      const u32 seq = r.U32();
      const u64 t0 = r.U64();
      if (!r.ok) {
        return;
      }
      std::array<u8, kXnKidSize> xnkid{};
      std::memcpy(xnkid.data(), kid, kXnKidSize);
      std::vector<u8> payload(kid, kid + kXnKidSize);
      Put32(payload, seq);
      Put64(payload, t0);
      const auto it = qos_listen_.find(xnkid);
      // 0: not listening for that session; 1: listening; 2: listening disabled.
      const u8 state = it == qos_listen_.end() ? 0 : it->second.enabled ? 1 : 2;
      payload.push_back(state);
      const std::vector<u8> empty;
      const std::vector<u8>& listen_data = state == 1 ? it->second.data : empty;
      Put16(payload, static_cast<u16>(listen_data.size()));
      payload.insert(payload.end(), listen_data.begin(), listen_data.end());
      SendFrame(src, FrameType::kQosReply, payload.data(), payload.size());
      break;
    }
    case FrameType::kQosReply: {
      const u8* kid = r.Bytes(kXnKidSize);
      r.U32();  // The probe's number.
      const u64 t0 = r.U64();
      const u8 state = r.U8();
      const u16 data_len = r.U16();
      const u8* reply_data = r.Bytes(data_len);
      if (!r.ok) {
        return;
      }
      const auto rtt = std::chrono::duration_cast<std::chrono::milliseconds>(
          now.time_since_epoch() - std::chrono::microseconds(t0));
      for (QosLookupState& lookup : qos_lookups_) {
        for (size_t i = 0; i < lookup.targets.size(); ++i) {
          QosTarget& target = lookup.targets[i];
          if (target.done || target.peer != src ||
              std::memcmp(target.xnkid.data(), kid, kXnKidSize) != 0) {
            continue;
          }
          target.answered = true;
          target.listening = state;
          target.rtts.push_back(static_cast<u32>(std::max<i64>(0, rtt.count())));
          target.data.assign(reply_data, reply_data + data_len);
          if (target.rtts.size() >= lookup.probes || state != 1) {
            FinishQosTarget(lookup, i);
          }
        }
      }
      break;
    }
    case FrameType::kBye:
      REXXAM_INFO("online: peer {:016X} left", src);
      peer.status = kConnectLost;
      peer.endpoint = {};
      if (src == hub_) {
        hub_ = 0;
      }
      break;
  }
}

void VirtualNet::FinishQosTarget(QosLookupState& lookup, size_t index) {
  QosTarget& target = lookup.targets[index];
  if (target.done) {
    return;
  }
  target.done = true;
  QosResult result;
  result.flags = kQosComplete;
  result.probes_xmit = static_cast<u16>(target.sent);
  result.probes_recv = static_cast<u16>(target.rtts.size());
  if (target.answered && target.listening != 0) {
    result.flags |= kQosTargetContacted;
    if (target.listening == 2) {
      result.flags |= kQosTargetDisabled;
    } else if (!target.data.empty()) {
      result.flags |= kQosDataReceived;
      result.data = target.data;
    }
    std::vector<u32> rtts = target.rtts;
    std::sort(rtts.begin(), rtts.end());
    result.rtt_min_ms = static_cast<u16>(std::min<u32>(rtts.front(), 0xFFFF));
    result.rtt_med_ms = static_cast<u16>(std::min<u32>(rtts[rtts.size() / 2], 0xFFFF));
    result.up_bits_per_sec = kQosBitsPerSec;
    result.down_bits_per_sec = kQosBitsPerSec;
  }
  REXXAM_DEBUG("online: QoS of {:016X}: flags {:02X}, {} of {} probes, rtt {} ms", target.peer,
               result.flags, result.probes_recv, result.probes_xmit, result.rtt_min_ms);
  // Called once the lock is released (Tick).
  pending_qos_.push_back([done = lookup.done, index, result] { done(index, result); });
}

void VirtualNet::Tick() {
  const auto now = Clock::now();
  std::vector<std::function<void()>> callbacks;
  {
    std::lock_guard lock(mutex_);
    if (hub_endpoint_.IsValid() && hub_ == 0 && now - hello_sent_ >= kHelloInterval) {
      hello_sent_ = now;
      std::vector<u8> payload;
      Put32(payload, kProtocolVersion);
      Put32(payload, title_id_);
      SendFrameTo(hub_endpoint_, 0, FrameType::kHello, payload.data(), payload.size());
    }
    for (auto& [id, peer] : peers_) {
      if (peer.status == kConnectPending) {
        if (now - peer.connect_started >= kConnectTimeout) {
          REXXAM_WARN("online: peer {:016X} did not answer, connection lost", id);
          peer.status = kConnectLost;
        } else if (now - peer.pinged >= kConnectPing) {
          peer.pinged = now;
          std::vector<u8> payload;
          Put32(payload, ++ping_seq_);
          SendFrame(id, FrameType::kPing, payload.data(), payload.size());
        }
      } else if (peer.status == kConnectConnected) {
        if (now - peer.heard >= kLostAfter) {
          REXXAM_WARN("online: nothing from peer {:016X} for {} s, connection lost", id,
                      std::chrono::duration_cast<std::chrono::seconds>(kLostAfter).count());
          peer.status = kConnectLost;
        } else if (now - peer.pinged >= kKeepAlive) {
          peer.pinged = now;
          std::vector<u8> payload;
          Put32(payload, ++ping_seq_);
          SendFrame(id, FrameType::kPing, payload.data(), payload.size());
        }
      }
    }
    for (QosLookupState& lookup : qos_lookups_) {
      const bool probe_round = now - lookup.last_probe >= kQosProbeInterval;
      if (probe_round) {
        lookup.last_probe = now;
      }
      for (size_t i = 0; i < lookup.targets.size(); ++i) {
        QosTarget& target = lookup.targets[i];
        if (target.done) {
          continue;
        }
        if (now - lookup.started >= kQosTimeout) {
          FinishQosTarget(lookup, i);
          continue;
        }
        if (probe_round && target.sent < lookup.probes) {
          std::vector<u8> payload(target.xnkid.begin(), target.xnkid.end());
          Put32(payload, target.sent++);
          Put64(payload, static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(
                                              now.time_since_epoch())
                                              .count()));
          SendFrame(target.peer, FrameType::kQosProbe, payload.data(), payload.size());
        }
      }
    }
    std::erase_if(qos_lookups_, [](const QosLookupState& lookup) {
      return std::ranges::all_of(lookup.targets, [](const QosTarget& t) { return t.done; });
    });
    callbacks.swap(pending_qos_);
  }
  for (auto& callback : callbacks) {
    callback();
  }
}

void VirtualNet::GetTitleXnAddr(XNADDR* addr) const {
  MakeXnAddr(self_, self_in_addr_, addr);
}

u32 VirtualNet::XnAddrToInAddr(const XNADDR& addr, u32* in_addr) {
  const u64 id = XnAddrPeer(addr);
  if (!id) {
    return kWSAEINVAL;
  }
  if (id == self_) {
    *in_addr = self_in_addr_;
    return 0;
  }
  std::lock_guard lock(mutex_);
  *in_addr = PeerFor(id).in_addr;
  return 0;
}

u32 VirtualNet::InAddrToXnAddr(u32 in_addr, XNADDR* addr) {
  if (in_addr == self_in_addr_) {
    MakeXnAddr(self_, self_in_addr_, addr);
    return 0;
  }
  std::lock_guard lock(mutex_);
  const Peer* peer = PeerByInAddr(in_addr);
  if (!peer) {
    return kWSAEINVAL;
  }
  MakeXnAddr(peer->id, peer->in_addr, addr);
  return 0;
}

u32 VirtualNet::UnregisterInAddr(u32 /*in_addr*/) {
  // The peer stays known: its frames keep arriving while the title plays with it.
  return 0;
}

u32 VirtualNet::Connect(u32 in_addr) {
  if (in_addr == self_in_addr_) {
    return 0;
  }
  std::lock_guard lock(mutex_);
  Peer* peer = PeerByInAddr(in_addr);
  if (!peer) {
    return kWSAEINVAL;
  }
  if (peer->status != kConnectConnected) {
    peer->status = kConnectPending;
    peer->connect_started = Clock::now();
    peer->pinged = {};
  }
  return 0;
}

u32 VirtualNet::GetConnectStatus(u32 in_addr) {
  if (in_addr == self_in_addr_) {
    return kConnectConnected;
  }
  std::lock_guard lock(mutex_);
  const Peer* peer = PeerByInAddr(in_addr);
  return peer ? peer->status : kConnectIdle;
}

u32 VirtualNet::RegisterKey(const u8* xnkid, const u8* xnkey) {
  std::array<u8, kXnKidSize> kid{};
  std::array<u8, kXnKeySize> key{};
  std::memcpy(kid.data(), xnkid, kXnKidSize);
  if (xnkey) {
    std::memcpy(key.data(), xnkey, kXnKeySize);
  }
  std::lock_guard lock(mutex_);
  keys_[kid] = key;
  REXXAM_DEBUG("online: key {} registered", Hex(xnkid, kXnKidSize));
  return 0;
}

u32 VirtualNet::UnregisterKey(const u8* xnkid) {
  std::array<u8, kXnKidSize> kid{};
  std::memcpy(kid.data(), xnkid, kXnKidSize);
  std::lock_guard lock(mutex_);
  keys_.erase(kid);
  return 0;
}

u32 VirtualNet::QosListen(const u8* xnkid, const u8* data, u32 size, u32 flags) {
  std::array<u8, kXnKidSize> kid{};
  std::memcpy(kid.data(), xnkid, kXnKidSize);
  std::lock_guard lock(mutex_);
  if (flags & kQosListenRelease) {
    qos_listen_.erase(kid);
    return 0;
  }
  QosListenEntry& entry = qos_listen_[kid];
  if (flags & kQosListenEnable) {
    entry.enabled = true;
  }
  if (flags & kQosListenDisable) {
    entry.enabled = false;
  }
  if ((flags & kQosListenSetData) && data) {
    entry.data.assign(data, data + size);
  }
  REXXAM_DEBUG("online: QoS listen {} flags {:02X}: {}, {} bytes", Hex(xnkid, kXnKidSize), flags,
               entry.enabled ? "on" : "off", entry.data.size());
  return 0;
}

void VirtualNet::QosLookup(
    const std::vector<std::pair<XNADDR, std::array<u8, kXnKidSize>>>& targets, u32 probes,
    QosDone done) {
  QosLookupState lookup;
  lookup.probes = std::clamp<u32>(probes, 1, 8);
  lookup.done = std::move(done);
  lookup.started = Clock::now();
  for (const auto& [addr, xnkid] : targets) {
    QosTarget target;
    target.peer = XnAddrPeer(addr);
    target.xnkid = xnkid;
    lookup.targets.push_back(target);
  }
  std::lock_guard lock(mutex_);
  for (size_t i = 0; i < lookup.targets.size(); ++i) {
    if (!lookup.targets[i].peer || lookup.targets[i].peer == self_) {
      FinishQosTarget(lookup, i);
    }
  }
  qos_lookups_.push_back(std::move(lookup));
}

bool VirtualNet::Bind(PacketSink* sink, u16* port) {
  std::lock_guard lock(mutex_);
  if (*port == 0) {
    for (u32 tries = 0; tries < 16384; ++tries) {
      const u16 candidate = next_port_;
      next_port_ = next_port_ == 65535 ? 49152 : static_cast<u16>(next_port_ + 1);
      if (!sockets_.contains(candidate)) {
        *port = candidate;
        break;
      }
    }
    if (*port == 0) {
      return false;
    }
  } else if (sockets_.contains(*port)) {
    return false;
  }
  sockets_[*port] = sink;
  REXXAM_DEBUG("online: a socket bound to virtual port {}", *port);
  return true;
}

void VirtualNet::Unbind(PacketSink* sink, u16 port) {
  std::lock_guard lock(mutex_);
  const auto it = sockets_.find(port);
  if (it != sockets_.end() && it->second == sink) {
    sockets_.erase(it);
  }
}

int VirtualNet::SendTo(u16 src_port, u32 dst_in_addr, u16 dst_port, const u8* data, size_t size) {
  if (size > kMaxDatagram) {
    return -1;
  }
  std::lock_guard lock(mutex_);
  if (dst_in_addr == self_in_addr_ || dst_in_addr == 0x7F000001) {
    const auto it = sockets_.find(dst_port);
    if (it != sockets_.end()) {
      it->second->Deliver(self_in_addr_, src_port, data, size);
    }
    return static_cast<int>(size);
  }
  const Peer* peer = PeerByInAddr(dst_in_addr);
  if (!peer) {
    ++frames_dropped_;
    return -1;
  }
  std::vector<u8> payload;
  payload.reserve(4 + size);
  Put16(payload, src_port);
  Put16(payload, dst_port);
  payload.insert(payload.end(), data, data + size);
  SendFrame(peer->id, FrameType::kData, payload.data(), payload.size());
  return static_cast<int>(size);
}

bool VirtualNet::KnowsPeer(u64 peer) const {
  std::lock_guard lock(mutex_);
  const auto it = peers_.find(peer);
  return it != peers_.end() && it->second.status == kConnectConnected;
}

u64 VirtualNet::GetHub() const {
  std::lock_guard lock(mutex_);
  return hub_;
}

}  // namespace rex::xam::online
