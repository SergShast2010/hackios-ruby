#!/usr/bin/env python3
"""
Minimal DHCPv4 server for HakiOS USB-ECM / Virtual Wi-Fi tethering.

Serves 192.168.7.2/24, gateway 192.168.7.1, DNS 1.1.1.1 / 8.8.8.8 on the
USB CDC-ECM interface (e.g. enx02005e77ee01) so iOS configd/IPConfiguration
automatically populates SCDynamicStore (default route + DNS + Wi-Fi reachability).
"""

import socket
import struct
import sys

MAGIC_COOKIE = b"\x63\x82\x53\x63"
DHCP_DISCOVER = 1
DHCP_OFFER    = 2
DHCP_REQUEST  = 3
DHCP_ACK      = 5
DHCP_INFORM   = 8

SERVER_IP = "192.168.7.1"
CLIENT_IP = "192.168.7.2"
SUBNET    = "255.255.255.0"
DNS_LIST  = ("1.1.1.1", "8.8.8.8")
LEASE_SEC = 86400


def parse_options(data: bytes) -> dict:
    opts = {}
    i = 0
    n = len(data)
    while i < n:
        code = data[i]
        i += 1
        if code == 0:
            continue
        if code == 255:
            break
        if i >= n:
            break
        ln = data[i]
        i += 1
        opts[code] = data[i:i + ln]
        i += ln
    return opts


def build_reply(req: bytes, msg_type: int) -> bytes:
    xid = req[4:8]
    flags = req[10:12]
    ciaddr = req[12:16]
    chaddr = req[28:44]

    yiaddr = b"\x00\x00\x00\x00" if msg_type == DHCP_ACK and req[236:240] == MAGIC_COOKIE and parse_options(req[240:]).get(53) == bytes([DHCP_INFORM]) else socket.inet_aton(CLIENT_IP)
    siaddr = socket.inet_aton(SERVER_IP)

    hdr = struct.pack(
        "!BBBB4sHH4s4s4s4s16s64s128s",
        2, 1, 6, 0,          # BOOTREPLY, Ethernet, hlen=6, hops=0
        xid,
        0,                   # secs
        struct.unpack("!H", flags)[0] | 0x8000,  # broadcast reply for reliability
        ciaddr,
        yiaddr,
        siaddr,
        b"\x00\x00\x00\x00", # giaddr
        chaddr,
        b"\x00" * 64,        # sname
        b"\x00" * 128,       # file
    )

    dns_bytes = b"".join(socket.inet_aton(ip) for ip in DNS_LIST)
    opts = bytearray(MAGIC_COOKIE)
    opts += bytes([53, 1, msg_type])
    opts += bytes([54, 4]) + siaddr
    opts += bytes([1, 4]) + socket.inet_aton(SUBNET)
    opts += bytes([3, 4]) + siaddr
    opts += bytes([6, len(dns_bytes)]) + dns_bytes
    if yiaddr != b"\x00\x00\x00\x00":
        opts += bytes([51, 4]) + struct.pack("!I", LEASE_SEC)
    opts += bytes([255])
    # Pad to 300 bytes minimum BOOTP size
    if len(hdr) + len(opts) < 300:
        opts += b"\x00" * (300 - len(hdr) - len(opts))
    return hdr + bytes(opts)


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: ruby_dhcp.py <iface>", file=sys.stderr)
        return 2
    iface = sys.argv[1]

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_BINDTODEVICE, (iface + "\0").encode())
    sock.bind(("", 67))
    print(f"[dhcp] listening on {iface}:67 -> {CLIENT_IP}/24 gw={SERVER_IP} dns={','.join(DNS_LIST)}", flush=True)

    while True:
        try:
            data, _ = sock.recvfrom(1500)
        except OSError:
            break
        if len(data) < 244 or data[0] != 1 or data[236:240] != MAGIC_COOKIE:
            continue
        opts = parse_options(data[240:])
        mtype_b = opts.get(53)
        if not mtype_b:
            continue
        mtype = mtype_b[0]
        mac = ":".join(f"{b:02x}" for b in data[28:34])
        if mtype == DHCP_DISCOVER:
            reply = build_reply(data, DHCP_OFFER)
            sock.sendto(reply, ("255.255.255.255", 68))
            print(f"[dhcp] DISCOVER from {mac} -> OFFER {CLIENT_IP}", flush=True)
        elif mtype in (DHCP_REQUEST, DHCP_INFORM):
            reply = build_reply(data, DHCP_ACK)
            sock.sendto(reply, ("255.255.255.255", 68))
            tag = "INFORM" if mtype == DHCP_INFORM else "REQUEST"
            print(f"[dhcp] {tag} from {mac} -> ACK {CLIENT_IP} gw={SERVER_IP} dns={','.join(DNS_LIST)}", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
