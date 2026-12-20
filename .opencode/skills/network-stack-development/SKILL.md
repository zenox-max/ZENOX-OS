---
name: network-stack-development
description: ZenoxOS networking engineering. Covers NIC drivers, Ethernet, ARP/NDP, IPv4/IPv6, ICMP, UDP, TCP, DHCP, DNS, sockets and firewall hooks, with QEMU-based verification. Use when adding network hardware support, protocol code, socket APIs or connectivity features.
---

# ZenoxOS Network Stack Development

Networking is the largest remotely reachable attack surface in ZenoxOS. Every
packet is untrusted input, every buffer has a length field that may lie, and
every protocol state machine can be driven by an attacker.

## Engineering responsibilities

- Bring up NICs (virtio-net, e1000e, real hardware later) with DMA rings.
- Implement link layer: Ethernet framing, MTU handling, MAC addressing.
- ARP/NDP, IPv4/IPv6, ICMP/ICMPv6, UDP, TCP, DHCP, DNS.
- Provide a socket API and integrate with the process/file-descriptor model.
- Provide loopback for deterministic tests.
- Expose firewall/Netfilter-style hooks and per-socket capabilities.
- Manage configuration: link state, addresses, routes, DNS servers.
- Keep the network stack optional and unloaded when unused.

## When this skill activates

- NIC driver work or DMA ring debugging.
- Protocol implementation or RFC compliance questions.
- Socket API, firewall or network manager work.
- Packet-loss, hang or throughput investigations.
- Any code parsing data received from the network.

## Required technical knowledge

- Ethernet II, VLAN tags, MTU/MRU, checksums and offload.
- ARP and IPv6 neighbor discovery, duplicate address detection.
- IPv4: header options, fragmentation/reassembly, TTL, checksum.
- IPv6: extension headers, MTU discovery, SLAAC.
- ICMP echo, unreachable, time exceeded.
- UDP: pseudo-header checksum, ports, datagrams.
- TCP: state machine, sequence numbers, retransmission, congestion control,
  receive window, TIME_WAIT, SYN flood resistance, RFC 5961 challenges.
- DHCPv4 (and DHCPv6/SLAAC), DNS resolver (UDP + TCP fallback).
- Socket API design: blocking/non-blocking, select/poll equivalent, errors.
- DMA rings, descriptor ownership, memory barriers, interrupts.
- Note: UEFI's Simple Network Protocol is Boot Services only; it is gone after
  `ExitBootServices` and cannot be reused by the kernel.

## Recommended workflow

1. Start with loopback and a packet generator - no hardware needed.
2. Implement ARP, then IPv4/ICMP echo against QEMU user networking.
3. Add UDP and a DNS client; verify with a known resolver.
4. Add TCP with a strict state machine, then test handshake/teardown.
5. Add the NIC driver once the stack works over loopback/virtio.
6. Add a socket API, then a firewall hook, then TLS in user space.
7. Fuzz every parser with malformed packets before enabling on real networks.

## Implementation standards

- Bounds-check every field before reading: header length, total length, options.
- Verify checksums before use; never trust them from hardware without a status bit.
- Use network byte order explicitly with helpers, never ad-hoc shifts.
- No blocking or sleeping in the receive path; queue work.
- Every protocol timer has a timeout; every state machine has an error state.
- Randomize initial sequence numbers and ephemeral ports.
- Rate-limit ICMP errors and log floods.
- Zero-copy only with clear ownership rules; otherwise copy.

## Testing and verification

- Loopback unit tests for every parser with valid and malformed packets.
- QEMU user-mode networking (`-netdev user`) with ping/DNS/TCP tests.
- `-object filter-dump` to capture traffic for regression fixtures.
- `-net none` for the default boot test (deterministic, offline).
- Fuzz with random and truncated packets; run under sanitizers where possible.
- Throughput and latency measurements with iperf-like workloads.
- Link down/up, DHCP lease renewal, DNS failure, unreachable hosts.

## Common engineering mistakes

- Trusting length fields and walking past the end of the packet.
- Endianness bugs in ports, checksums and addresses.
- Not handling fragments (or mishandling overlap).
- Blocking while resolving ARP or DNS.
- Forgetting the TCP TIME_WAIT and retransmission timers.
- Allocating per packet without bounds, enabling memory exhaustion.
- Assuming the link is up at boot or that an address is configured.
- Checksum offload assumptions that differ between NICs.
- Reusing the UEFI network protocol after exit.

## Security and performance considerations

- Treat the network as hostile: validate, rate-limit, avoid panics.
- Enforce a firewall and per-application capabilities; no ambient network by
  default for sandboxed apps.
- Isolate NIC drivers from protocol parsing where the architecture allows.
- Use batching and interrupt coalescing; avoid copying where measured to matter.
- Keep Wi-Fi and Bluetooth firmware/licensing questions explicit and honest.

## Integration with other ZenoxOS components

- `device-driver-development` - NIC and DMA.
- `interrupt-management` - receive interrupts and batching.
- `memory-management` - packet buffers and zero-copy.
- `process-scheduling` - sockets blocking, wakeups.
- `os-security-engineering` - firewall, sandboxing, fuzzing.
- `app-compatibility-engineering` - browser and app expectations.
- `qemu-kernel-testing` - network test harness.

## Documentation requirements

- Protocol support matrix: implemented, verified per RFC, known gaps.
- Socket ABI reference.
- Test fixtures and how to reproduce packet captures.
- Security model for network access by applications.
