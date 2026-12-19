# Smartbell on your LAN

Use a Windows PC with Python 3.10+ on PATH and the existing sibling Code/smartbell-live and Code/smartbell-web checkouts. Connect the PC and camera to the same trusted network. LAN mode uses HTTP and WS.

1. Edit .env in this firmware folder (copy .env.example on a fresh checkout). Set LAN_HOST to the PC Wi-Fi IPv4 address shown by ipconfig. Set both ports, Wi-Fi details, device identity, shared secrets and initial dashboard login. Use unique random secrets. Enter literal values without surrounding quotes.
2. Double-click run-lan.bat. First launch installs Python dependencies and needs internet access. Allow inbound traffic on the two configured TCP ports for your private network.
3. Upload the PlatformIO environment esp32cam-lan to the camera. Repeat the upload after changing camera settings, host or ports.
4. Open http://LAN_HOST:WEB_PORT using the configured values. Press Ctrl+C in the launcher to stop both services.

LAN dashboard data lives in lan-data. The initial admin password applies when this database is created. PlatformIO uses esp32cam (Cloudflare) by default. For LAN, select PlatformIO → Project Tasks → esp32cam-lan → General → Upload.
