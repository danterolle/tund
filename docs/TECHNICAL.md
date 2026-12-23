# TunD — Technical documentation

## Purpose and scope

TunD is a self-hosted hub-and-spoke virtual IPv4 LAN. It creates a local Layer-3 TUN interface on every participant and relays IP packets through one UDP server. It is intended for small trusted groups, LAN-party sessions and IPv4 games such as Artemis Space Ship Simulator.

TunD is deliberately not:

- an Ethernet bridge
- a general-purpose privacy VPN
- a replacement for a production VPN

It does not transport Ethernet frames or IPv6.

## Components

| Component | Responsibility |
|---|---|
| `src/app/` | Entry point. CLI parsing. Logging. Platform startup. Windows elevation. Common types. Global state. |
| `src/protocol/` | Datagram framing. Message serialisation. Virtual-network constants. Transport encryption. |
| `src/net/` | UDP sockets. Hostname resolution. Packet authentication. Source-address comparison. |
| `src/core/` | Core server/client state machines and shared orchestration. |
| `src/core/server/` | Server peer table. Packet handlers. Timeout/TUN threads. Lifecycle and logging. |
| `src/core/client/` | Client registration and reconnect. Peer table. Server message handlers. Logging. Tunnel lifecycle. |
| `src/tun/` | Cross-platform TUN API. Linux/macOS/Windows platform implementations. |
| `src/tun/linux/` | Linux `/dev/net/tun` implementation. |
| `src/tun/darwin/` | macOS `utun` device and interface configuration. |
| `src/tun/windows/` | Windows Wintun loading. Process helpers. IP/route/MTU configuration. |
| `src/ui/` | Public TUI API. Rendering helpers. Recent event log. |
| `third_party/monocypher/` | Vendored Monocypher source used for authenticated encryption. |
| [`gui/`](../gui/README.md) | Optional Flutter desktop launcher that starts `tund-cli` without reimplementing the tunnel. |

## Auto mode

Without arguments, TunD runs as a companion to Tailscale (`src/core/auto/`):

- `tailscale status` supplies this PC's address and the other online PCs. Phones are skipped.
- `100.64.0.0/10` maps one to one onto `10.64.0.0/10`, so `100.64.1.2` becomes `10.64.1.2`. Addresses cannot clash and need no server.
- PCs greet each other over UDP 9909 every 3 seconds. Packets then go directly between them, and broadcast and multicast go to everyone who answered.
- TunD listens on the Tailscale address only and adds no encryption of its own. Tailscale already encrypts and authenticates the traffic. A packet is dropped if its virtual source does not match its Tailscale sender.
- Tailscale discovery messages are dropped so that Tailscale never routes itself through TunD.

The sections below describe the server and client modes.

## Virtual network

The virtual network is fixed to `10.9.0.0/24`.

- `10.9.0.1`: hub server
- `10.9.0.2`–`10.9.0.254`: clients, assigned sequentially from the first free address
- `10.9.0.255` and `255.255.255.255`: IPv4 broadcast
- `224.0.0.0/4`: multicast, relayed to everyone like a broadcast

Each endpoint sets the TUN MTU to 1190 bytes, so a full TunD datagram fits in the 1280-byte MTU used by Tailscale.

## Start-up sequence

1. The user selects server/client and supplies the shared network key.
2. `main.c` rejects keys shorter than 12 characters and derives the Monocypher transport key.
3. A server binds UDP port 9909 by default, opens a TUN device and assigns `10.9.0.1/24`.
4. A client resolves the server, binds an ephemeral UDP port and sends `MSG_REGISTER`.
5. The server allocates an unused `10.9.0.x` address and replies with `MSG_ASSIGN`.
6. The client configures its TUN interface and starts the TUN-reader and keepalive threads.
7. Both sides exchange keepalive probes and acknowledgements to update liveness and keepalive RTT.

## Datagram format

Every TunD datagram uses the following 45-byte header followed by an encrypted payload and a 16-byte authentication tag:

| Bytes | Field | Description |
|---:|---|---|
| 0 | magic | Fixed value `0xA9`. |
| 1 | version | Protocol version. |
| 2 | type | Message type. |
| 3–4 | length | Big-endian encrypted payload length, including the authentication tag, on the wire. |
| 5–12 | session | Random identifier generated once per sender process. |
| 13–20 | sequence | Sender sequence number for replay protection. |
| 21–44 | nonce | 192-bit XChaCha20-Poly1305 nonce. |

`network.c` encrypts every outgoing payload with Monocypher's XChaCha20-Poly1305 AEAD. Encryption refreshes the header sequence and nonce immediately before locking the datagram, so fan-out sends never reuse the same nonce. The header is authenticated as associated data, so changes to message type, length, session, sequence or nonce are rejected before message parsing. On receive, `network.c` decrypts the payload in place and restores the header length to plaintext length for the existing packet handlers.

Clients and servers keep a small sliding window per remote endpoint and sender session. A packet
from another session cannot advance or poison the active replay window. An authenticated
`REGISTER` establishes a restarted client's new session; `ASSIGN` establishes the server session
for a connecting client. All participants must use the same access key and protocol version.

Message types:

| Type | Direction |
|---|---|
| `REGISTER` | Client to server |
| `ASSIGN` | Server to client |
| `PEER_LIST` | Server to client |
| `DATA` | Bidirectional |
| `KEEPALIVE` | Bidirectional |
| `KEEPALIVE_ACK` | Bidirectional |
| `DISCONNECT` | Client to server |
| `PEER_JOIN` | Server to client |
| `PEER_LEAVE` | Server to client |
| `PEER_LIST_REQUEST` | Client to server |

`PEER_LIST` is paginated so a newly connected client can receive all other peers without
creating an oversized UDP datagram. Each payload starts with a big-endian 32-bit snapshot ID,
followed by three big-endian 16-bit values: the zero-based page index, page count and total peer
count. Up to 37 fixed-size peer entries follow. A full 253-peer table therefore needs at most
seven pages. Clients accept pages in any order, ignore duplicates and restart incomplete assembly
when a newer snapshot arrives. Until a complete snapshot is received, a client periodically sends
an authenticated `PEER_LIST_REQUEST`; the server answers with a fresh snapshot.

## Keepalive and RTT

`KEEPALIVE` carries the sender's monotonic millisecond timestamp. The receiver replies with `KEEPALIVE_ACK` containing the same timestamp. The original sender compares it with its current monotonic time to estimate RTT.

Clients periodically probe the server and display smoothed keepalive RTT in the TUI. The server also probes each active peer. It updates `last_seen` and records smoothed per-peer keepalive RTT for the peer table. TunD uses a simple EWMA: `7/8` previous value and `1/8` latest sample. This hides scheduler spikes while still following real changes. It is an application-level health metric, not an ICMP ping measurement.

If the server stops responding or sends `DISCONNECT`, the client pauses tunnel traffic and closes
its TUN interface. It then retries registration indefinitely with exponential backoff from one to
30 seconds. After registration succeeds, it recreates the TUN interface with the newly assigned
address, clears stale peer state and resumes traffic without restarting the process.

## Packet forwarding

TunD validates tunneled packets before forwarding them. DATA payloads must be complete IPv4 packets, have a consistent IPv4 header length and total length, use a TunD subnet source address, and target either the TunD subnet or a broadcast or multicast address. Tailscale discovery messages are dropped so that Tailscale never routes itself through TunD.

### Client → server

The client TUN thread reads an IPv4 packet. It wraps the packet as `MSG_DATA`, signs the datagram and sends it to the configured server. The server accepts data only if the UDP source endpoint belongs to an active peer.

### Server → client

The hub reads the destination IPv4 address at offset 16 of the IP header:

- traffic for `10.9.0.1` is written to the server TUN;
- traffic for `10.9.0.255`, `255.255.255.255` or multicast is relayed to every peer except the sender and to the server TUN;
- traffic for an assigned client address is relayed to that endpoint.

Clients accept traffic only when its UDP source address equals the configured server address. This prevents arbitrary local UDP packets from being injected into the virtual interface.

## Concurrency and shutdown

The server has a timeout thread and a TUN-reader thread. Each client has a keepalive thread and a TUN-reader thread. The client stops and recreates its TUN-reader thread around automatic reconnects. Peer-table access is protected by a mutex. UI state for the TUI is copied under the same peer lock.

On shutdown, TunD sets stop flags and sends disconnect notifications where possible. It closes the TUN before joining its reader thread. Linux and macOS TUN reads are guarded by short `poll()` timeouts. Ctrl+C remains responsive even when closing the descriptor does not immediately unblock a read. Windows waits on Wintun's read event with a bounded timeout.

## Security model

The shared key encrypts and authenticates TunD datagrams. Endpoints without the key should not be able to register, inject traffic or read packets in transit.

TunD also rejects replayed sequence numbers within a small sliding window for each known remote endpoint.

Transport encryption is not end-to-end encryption against the server. The server decrypts packets to route them through the virtual LAN. Use a long random key and a trusted server.

The key derivation step is not a password-hardening function. A short human-memorable password is weaker than a generated random key.

## Platform notes

- **Linux:** requires `/dev/net/tun` and root/CAP_NET_ADMIN.
- **macOS:** uses an OS-managed `utun` interface configured via `ioctl(SIOCAIFADDR)` and `ioctl(SIOCSIFMTU)`; the subnet route is added through `fork`+`exec(/sbin/route)` — no shell processes are spawned. Run with administrator rights.
- **Windows:** requires Administrator privileges and `wintun.dll` beside the executable. The GUI relaunches through UAC before opening so it can pass the key to `tund-cli` through stdin. The standalone CLI relaunches itself through UAC with the same arguments when possible; `--key-stdin` must already run from an Administrator terminal because stdin cannot be carried through that relaunch. TunD uses `netsh` for adapter IP/MTU configuration. It creates the tunnel route with IP Helper APIs. It then verifies IP address plus route and MTU with IP Helper APIs. It does not modify Windows Firewall automatically.
