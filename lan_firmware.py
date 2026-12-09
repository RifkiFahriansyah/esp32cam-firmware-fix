import json
import sys
from pathlib import Path

Import("env")
sys.path.insert(0, env.subst("$PROJECT_DIR"))
from lan_config import read_config

settings = read_config()
host = settings["LAN_HOST"]
strings = {key: settings[key] for key in ("WIFI_SSID", "WIFI_PASSWORD", "DEVICE_ID", "DEVICE_API_KEY")}
strings["SERVER_URL"] = f"http://{host}:{settings['WEB_PORT']}"
strings["HOST"] = host
folder = Path(env.subst("$BUILD_DIR")) / "generated"
folder.mkdir(parents=True, exist_ok=True)
header = folder / "lan_config.h"
content = "".join(f"const char *{key} = {json.dumps(value, ensure_ascii=False)};\n" for key, value in strings.items())
content += f"const int PORT = {int(settings['LIVE_PORT'])};\n"
if not header.exists() or header.read_text(encoding="utf-8") != content:
    header.write_text(content, encoding="utf-8")
env.Append(CPPPATH=[str(folder)])
