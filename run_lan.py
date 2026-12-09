import os
import socket
import subprocess
import sys
import time

from lan_config import ROOT, read_config


def main():
    config = read_config()
    host = config["LAN_HOST"]
    web_port = config["WEB_PORT"]
    live_port = config["LIVE_PORT"]
    for port in (web_port, live_port):
        with socket.socket() as probe:
            try:
                probe.bind((host, int(port)))
            except OSError as error:
                sys.exit(f"Cannot listen on {host}:{port}. Check LAN_HOST in .env against ipconfig and ensure the port is free. {error}")

    code = ROOT.parent / "Code"
    dashboard = f"http://{host}:{web_port}"
    common = {**os.environ, **{key: config[key] for key in ("DEVICE_ID", "DEVICE_API_KEY", "LIVE_SERVER_SECRET")}}
    data = ROOT / "lan-data"
    web = dict(common, SECRET_KEY=config["SECRET_KEY"], ADMIN_USERNAME=config["ADMIN_USERNAME"],
               ADMIN_PASSWORD=config["ADMIN_PASSWORD"], FLASK_HOST=host, FLASK_PORT=web_port,
               FLASK_DEBUG="false", SESSION_COOKIE_SECURE="false", LIVE_SERVER_URL=f"http://{host}:{live_port}",
               DATABASE_PATH=str(data / "smartbell.db"), UPLOAD_FOLDER=str(data / "uploads"))
    live = dict(common, ALLOWED_ORIGINS=dashboard, HOST=host, PORT=live_port)
    children = []
    try:
        children.append(subprocess.Popen([sys.executable, "-m", "uvicorn", "app.main:app", "--host", host,
                                          "--port", live_port, "--no-access-log"], cwd=code / "smartbell-live", env=live))
        children.append(subprocess.Popen([sys.executable, "run.py"], cwd=code / "smartbell-web", env=web))
        print(f"Dashboard: {dashboard}   (Ctrl+C stops both services)", flush=True)
        while all(child.poll() is None for child in children):
            time.sleep(0.5)
        return 1
    except KeyboardInterrupt:
        return 0
    finally:
        for child in children:
            if child.poll() is None:
                child.terminate()
        for child in children:
            child.wait()


if __name__ == "__main__":
    sys.exit(main())
