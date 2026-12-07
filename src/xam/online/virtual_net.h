/**
 * @file        xam/online/virtual_net.h
 * @brief       Online play: the virtual network under XNet (kernel.online_play)
 *
 * @license     BSD 3-Clause License, as the rest of the SDK (LICENSE in the project root). Added on
 *              the recomp branch of ElGuslml/rexglue-sdk (RECOMP.md, change 90).
 */

#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <rex/types.h>

#include "xam/online/xnet_types.h"

namespace rex::xam::online {

/** Where a transport sends a frame: an IPv4 address and port (UDP: ip << 16 | port). */
struct Endpoint {
  u64 value = 0;

  bool IsValid() const { return value != 0; }
  bool operator==(const Endpoint& other) const = default;
  bool operator<(const Endpoint& other) const { return value < other.value; }

  static Endpoint Udp(u32 ipv4, u16 port) { return {(static_cast<u64>(ipv4) << 16) | port}; }
  u32 GetIPv4() const { return static_cast<u32>(value >> 16); }
  u16 GetPort() const { return static_cast<u16>(value); }

  /** Returns "a.b.c.d:port". */
  std::string ToString() const;

  /**
   * Parses "a.b.c.d:port", nothing else.
   *
   * @return The endpoint, invalid when the text is not one.
   */
  static Endpoint Parse(std::string_view text);
};

/** Carries frames between endpoints: one real UDP socket. */
class Transport {
 public:
  using Receive = std::function<void(const Endpoint& from, const u8* data, size_t size)>;

  virtual ~Transport() = default;

  virtual void SendTo(const Endpoint& to, const u8* data, size_t size) = 0;

  /** Waits up to timeout_ms for frames and passes each to receive. */
  virtual void Poll(u32 timeout_ms, const Receive& receive) = 0;
};

/** A virtual socket bound to a port: receives the datagrams peers send to it. */
class PacketSink {
 public:
  virtual ~PacketSink() = default;

  /**
   * Takes a datagram. Called on the network thread with the network's lock held.
   *
   * @param src_in_addr The sender's virtual IN_ADDR in this process.
   */
  virtual void Deliver(u32 src_in_addr, u16 src_port, const u8* data, size_t size) = 0;
};

/** One target's QoS lookup result (XNQOSINFO without the guest's pointers). */
struct QosResult {
  u8 flags = 0;
  u16 probes_xmit = 0;
  u16 probes_recv = 0;
  u16 rtt_min_ms = 0;
  u16 rtt_med_ms = 0;
  u32 up_bits_per_sec = 0;
  u32 down_bits_per_sec = 0;
  std::vector<u8> data;
};

/**
 * Every title process in an online match is a peer, known by its id: its profile's online XUID.
 * A peer's XNADDR carries that id (abOnline: "RXNP" and the id), never a real address; each
 * process gives every peer it knows a virtual IN_ADDR (10.x.y.z) of its own, as
 * XNetXnAddrToInAddr's secure addresses. The title's datagram sockets are virtual: a socket bound
 * to a port receives what peers send to that port, and a send to a peer's IN_ADDR reaches it
 * through one transport, a real UDP port: frames between peers, with the title's datagram
 * unchanged inside.
 *
 * Routing: a peer that joined by an address (kernel.online_host) knows only that peer, the hub;
 * frames to any other peer go through the hub, which forwards them. So the players connect to the
 * host, and the title's peer-to-peer traffic between members still reaches every member.
 */
class VirtualNet {
 public:
  /** Frames carried by the transport; peers of other builds are refused by version. */
  static constexpr u32 kProtocolVersion = 1;
  /** A title datagram's largest size (VDP: 2-byte length, data and voice; Guitar Hero: 1200). */
  static constexpr size_t kMaxDatagram = 1264;
  /** The port an XNADDR reports (wPortOnline), not a real port. */
  static constexpr u16 kXnAddrPort = 3074;

  /**
   * @param self This process's peer id, its profile's online XUID.
   * @param title_id A peer of another title is refused.
   */
  VirtualNet(u64 self, u32 title_id, std::unique_ptr<Transport> transport);
  ~VirtualNet();

  VirtualNet(const VirtualNet&) = delete;
  VirtualNet& operator=(const VirtualNet&) = delete;

  /**
   * Starts the network thread.
   *
   * @param hub The peer to join (kernel.online_host), invalid to be one.
   */
  void Start(const Endpoint& hub);

  /** Says goodbye to the peers and joins the network thread. */
  void Stop();

  u64 GetSelf() const { return self_; }
  u32 GetSelfInAddr() const { return self_in_addr_; }

  /** XNetGetTitleXnAddr: this process's XNADDR. */
  void GetTitleXnAddr(XNADDR* addr) const;

  /** @return 0, or a WSA error (WSAEINVAL: not one of the virtual network's XNADDRs). */
  u32 XnAddrToInAddr(const XNADDR& addr, u32* in_addr);
  u32 InAddrToXnAddr(u32 in_addr, XNADDR* addr);
  u32 UnregisterInAddr(u32 in_addr);
  u32 Connect(u32 in_addr);
  u32 GetConnectStatus(u32 in_addr);
  u32 RegisterKey(const u8* xnkid, const u8* xnkey);
  u32 UnregisterKey(const u8* xnkid);
  u32 QosListen(const u8* xnkid, const u8* data, u32 size, u32 flags);

  /** Called on the network thread once for each target, with its index, when it is done. */
  using QosDone = std::function<void(size_t index, const QosResult& result)>;

  /**
   * Probes each target, an XNADDR and its session's key ID, probes times; a target is done when
   * it answered them all or after 2 seconds.
   */
  void QosLookup(const std::vector<std::pair<XNADDR, std::array<u8, kXnKidSize>>>& targets,
                 u32 probes, QosDone done);

  /**
   * Binds a virtual socket to a port.
   *
   * @param port The port, 0 takes a free one, which is written back.
   * @return False when the port is taken.
   */
  bool Bind(PacketSink* sink, u16* port);
  void Unbind(PacketSink* sink, u16 port);

  /**
   * Sends a datagram from a bound port to a peer's IN_ADDR and port; to this process's own
   * address (or the loopback) it is delivered here.
   *
   * @return The datagram's size, or -1 when it is too large or dst_in_addr is no peer's.
   */
  int SendTo(u16 src_port, u32 dst_in_addr, u16 dst_port, const u8* data, size_t size);

  /** Reports whether a peer is connected now. */
  bool KnowsPeer(u64 peer) const;

  /** Returns the hub this process joined, 0 while it has not answered or with none. */
  u64 GetHub() const;

 private:
  enum class FrameType : u8 {
    kHello = 1,
    kHelloAck = 2,
    kData = 3,
    kPing = 4,
    kPong = 5,
    kQosProbe = 6,
    kQosReply = 7,
    kBye = 8,
  };
  using Clock = std::chrono::steady_clock;

  struct Peer {
    u64 id = 0;
    u32 in_addr = 0;
    Endpoint endpoint; /**< Known once it sent a frame itself (not forwarded). */
    u32 status = kConnectIdle;
    Clock::time_point heard{};
    Clock::time_point connect_started{};
    Clock::time_point pinged{};
  };
  struct QosListenEntry {
    bool enabled = false;
    std::vector<u8> data;
  };
  struct QosTarget {
    u64 peer = 0;
    std::array<u8, kXnKidSize> xnkid{};
    u32 sent = 0;
    std::vector<u32> rtts;
    bool answered = false;
    /** The target's answer: 0 not listening for that session, 1 listening, 2 disabled. */
    u8 listening = 0;
    std::vector<u8> data;
    bool done = false;
  };
  struct QosLookupState {
    u32 probes = 0;
    std::vector<QosTarget> targets;
    QosDone done;
    Clock::time_point started{};
    Clock::time_point last_probe{};
  };

  void Run();
  void Tick();
  void OnFrame(const Endpoint& from, const u8* data, size_t size);
  void SendFrame(u64 to, FrameType type, const u8* payload, size_t size);
  void SendFrameTo(const Endpoint& to, u64 dst, FrameType type, const u8* payload, size_t size);
  Peer& PeerFor(u64 id);
  Peer* PeerByInAddr(u32 in_addr);
  u32 InAddrFor(u64 id) const;
  void FinishQosTarget(QosLookupState& lookup, size_t index);

  const u64 self_;
  const u32 title_id_;
  const u32 self_in_addr_;
  std::unique_ptr<Transport> transport_;
  std::thread thread_;
  std::atomic<bool> running_ = false;

  mutable std::mutex mutex_;
  Endpoint hub_endpoint_;
  u64 hub_ = 0;
  Clock::time_point hello_sent_{};
  std::map<u64, Peer> peers_;
  std::map<u32, u64> in_addrs_;
  std::map<u16, PacketSink*> sockets_;
  std::map<std::array<u8, kXnKidSize>, std::array<u8, kXnKeySize>> keys_;
  std::map<std::array<u8, kXnKidSize>, QosListenEntry> qos_listen_;
  std::vector<QosLookupState> qos_lookups_;
  /** QoS results to report once the lock is released. */
  std::vector<std::function<void()>> pending_qos_;
  u16 next_port_ = 49152;
  u32 ping_seq_ = 0;
  u64 frames_forwarded_ = 0;
  u64 frames_dropped_ = 0;
};

/** Every IPv4 address of this PC, for a transport the friends reach. */
inline constexpr u32 kAnyAddress = 0;

/**
 * Opens the UDP transport: one real socket.
 *
 * @param port The port, 0 takes any free one.
 * @param bound_port Receives the port taken.
 * @param address The address to bind, kAnyAddress for every one (a test binds the loopback).
 * @return The transport, null when the port cannot be taken.
 */
std::unique_ptr<Transport> CreateUdpTransport(u16 port, u16* bound_port, u32 address = kAnyAddress);

}  // namespace rex::xam::online
