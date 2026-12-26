"""Addresses: who may connect, and what a device needs for Wake-on-LAN."""

from __future__ import annotations

import ipaddress
import socket

import psutil

_CGNAT = ipaddress.ip_network("100.64.0.0/10")


def allowed_peer(address: str) -> bool:
    """Loopback, link-local and private addresses only."""
    try:
        ip = ipaddress.ip_address(address.split("%")[0])
    except ValueError:
        return False
    if isinstance(ip, ipaddress.IPv6Address) and ip.ipv4_mapped:
        ip = ip.ipv4_mapped
    if ip.is_unspecified or ip.is_multicast or ip in _CGNAT:
        return False
    return ip.is_loopback or ip.is_link_local or ip.is_private


def _primary_ipv4() -> str | None:
    """The address used for the default route. Connecting UDP sends nothing."""
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        try:
            s.connect(("192.0.2.1", 9))
            return s.getsockname()[0]
        except OSError:
            return None


def lan() -> tuple[list[str], str | None, str | None]:
    """MAC addresses (primary adapter first), its broadcast address and its IPv4 address."""
    primary = _primary_ipv4()
    status = psutil.net_if_stats()
    macs: list[str] = []
    broadcast = None
    for name, addresses in psutil.net_if_addrs().items():
        if name not in status or not status[name].isup:
            continue
        mac = next((a.address for a in addresses if a.family == psutil.AF_LINK), "")
        mac = mac.replace("-", ":").lower()
        if len(mac) != 17 or mac == "00:00:00:00:00:00":
            continue
        ipv4 = [a for a in addresses if a.family == socket.AF_INET]
        mine = next((a for a in ipv4 if a.address == primary), None)
        if mine is not None:
            macs.insert(0, mac)
            if mine.netmask:
                broadcast = str(ipaddress.ip_interface(f"{mine.address}/{mine.netmask}").network.broadcast_address)
        elif any(allowed_peer(a.address) and not a.address.startswith("169.254.") for a in ipv4):
            macs.append(mac)
    return macs[:4], broadcast, primary
