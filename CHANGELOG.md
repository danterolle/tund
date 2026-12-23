# Changelog

## Unreleased

### Added

- Auto mode: start TunD without arguments to play LAN games with every PC on your Tailscale network.

### Fixed

- Relay `255.255.255.255`, which many games use to find each other, and send it to TunD on Windows and Linux.
- Relay IPv4 multicast to every peer.
- Stop unreachable peers from causing receive errors on Windows.
- Drop Tailscale discovery messages so Tailscale cannot route itself through TunD.
- Lower the TUN MTU from 1400 to 1190 so datagrams fit inside Tailscale without fragmentation.

## 3.0 - 2026-08-14

TunD 3.0 uses protocol version 5 and is not compatible with the 2.x series. Upgrade the server
and every client together.

### Added

- Paginated peer-list snapshots that cover all 253 client addresses.
- Authenticated peer-list retries when UDP pages are lost.
- Automatic client reconnection with capped exponential backoff and TUN recreation.
- Random process session IDs that isolate replay windows across restarts.

### Changed

- The authenticated datagram header now includes a 64-bit sender session ID.
- Client reconnects clear stale peer state and accept a newly assigned virtual IP.
