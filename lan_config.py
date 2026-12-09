from pathlib import Path
from ipaddress import IPv4Address

ROOT = Path(__file__).resolve().parent


def read_config():
    values = {}
    for line in (ROOT / ".env").read_text(encoding="utf-8-sig").splitlines():
        if line.strip() and not line.lstrip().startswith("#"):
            key, value = line.split("=", 1)
            values[key.strip()] = value
    IPv4Address(values["LAN_HOST"])
    ports = [int(values[key]) for key in ("WEB_PORT", "LIVE_PORT")]
    if len(set(ports)) != 2 or not all(1 <= port <= 65535 for port in ports):
        raise ValueError("WEB_PORT and LIVE_PORT must be distinct valid ports")
    return values
