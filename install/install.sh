#!/bin/bash
set -e

echo "=== NitroSense installer ==="
echo "Acer Nitro AN517-52 fan control za Linux"
echo ""

if [ "$EUID" -ne 0 ]; then
    echo "Pokreni kao root: sudo ./install.sh"
    exit 1
fi

if [ ! -f /etc/arch-release ]; then
    echo "UPOZORENJE: Ovo nije Arch Linux. Nastavljamo ali možda neće raditi."
fi

USER_NAME="${SUDO_USER:-$(logname)}"
USER_ID=$(id -u "$USER_NAME")
echo "Instalacija za korisnika: $USER_NAME (uid=$USER_ID)"

echo ""
echo "[1/5] Instalacija ovisnosti..."
pacman -S --needed --noconfirm gtkmm-4.0 python socat

echo ""
echo "[2/5] Instalacija kernel modula..."

KERNEL_VER=$(uname -r)
MODULE_SRC="$(dirname "$0")/../driver/nitro_wmi.c"
MODULE_DIR="/lib/modules/$KERNEL_VER/extra"

if [ ! -f "$MODULE_SRC" ]; then
    echo "GREŠKA: Nije pronađen $MODULE_SRC"
    exit 1
fi

echo "Kompajliram kernel modul za $KERNEL_VER..."
TMPDIR=$(mktemp -d)
cp "$MODULE_SRC" "$TMPDIR/"
cat > "$TMPDIR/Makefile" << 'MAKEOF'
obj-m := nitro_wmi.o
MAKEOF

make -C /usr/src/linux M="$TMPDIR" modules 2>&1 | tail -3

mkdir -p "$MODULE_DIR"
cp "$TMPDIR/nitro_wmi.ko" "$MODULE_DIR/"
depmod -a

echo "nitro_wmi" > /etc/modules-load.d/nitro_wmi.conf

modprobe nitro_wmi 2>/dev/null || true
echo "Kernel modul instaliran."

echo ""
echo "[3/5] Instalacija daemona..."

DAEMON_SRC="$(dirname "$0")/../daemon/nitrosensed.cpp"
if [ ! -f "$DAEMON_SRC" ]; then
    echo "GREŠKA: Nije pronađen $DAEMON_SRC"
    exit 1
fi

g++ -std=c++17 -pthread -O2 -o /usr/local/bin/nitrosensed "$DAEMON_SRC"

cat > /etc/systemd/system/nitrosensed.service << 'SVCEOF'
[Unit]
Description=Acer Nitro Fan Control Daemon
After=systemd-modules-load.service

[Service]
Type=simple
ExecStart=/usr/local/bin/nitrosensed
Restart=on-failure
RestartSec=5

[Install]
WantedBy=multi-user.target
SVCEOF

systemctl daemon-reload
systemctl enable --now nitrosensed
echo "Daemon instaliran i pokrenut."

echo ""
echo "[4/5] Instalacija GUI-a..."

GUI_SRC="$(dirname "$0")/../gui/nitrosense.cpp"
if [ ! -f "$GUI_SRC" ]; then
    echo "GREŠKA: Nije pronađen $GUI_SRC"
    exit 1
fi

g++ -std=c++17 -O2 \
    $(pkg-config --cflags --libs gtkmm-4.0) \
    -o /usr/local/bin/nitrosense \
    "$GUI_SRC"

cat > /usr/share/applications/nitrosense.desktop << 'DESKEOF'
[Desktop Entry]
Name=NitroSense
Comment=Acer Nitro fan control
Exec=/usr/local/bin/nitrosense
Type=Application
Categories=System;
DESKEOF

echo "GUI instaliran."

echo ""
echo "[5/5] Instalacija hotkey listenera..."

EVENT_DEV=""
for i in $(seq 0 30); do
    if grep -q "presentation" /sys/class/input/event$i/device/capabilities/key 2>/dev/null; then
        EVENT_DEV="/dev/input/event$i"
        break
    fi
done

if [ -z "$EVENT_DEV" ]; then
    for i in $(seq 0 30); do
        name=$(cat /sys/class/input/event$i/device/name 2>/dev/null)
        if echo "$name" | grep -q "AT Translated"; then
            EVENT_DEV="/dev/input/event$i"
            break
        fi
    done
fi

if [ -z "$EVENT_DEV" ]; then
    EVENT_DEV="/dev/input/event4"
    echo "UPOZORENJE: Nije pronađen event uređaj, koristim $EVENT_DEV"
else
    echo "Pronađen input uređaj: $EVENT_DEV"
fi

cat > /usr/local/bin/nitrosense-hotkey << PYEOF
#!/usr/bin/env python3
import struct, os, subprocess, glob

EVENT_FORMAT = 'llHHi'
EVENT_SIZE = struct.calcsize(EVENT_FORMAT)
KEY_PRESENTATION = 425
device = "$EVENT_DEV"
print(f"Listening on {device}", flush=True)

def get_wayland_env():
    runtime_dir = '/run/user/$USER_ID'
    env = {
        'HOME': '/home/$USER_NAME',
        'USER': '$USER_NAME',
        'XDG_RUNTIME_DIR': runtime_dir,
        'DBUS_SESSION_BUS_ADDRESS': f'unix:path={runtime_dir}/bus',
        'PATH': '/usr/local/bin:/usr/bin:/bin',
    }
    sockets = glob.glob(f'{runtime_dir}/wayland-*')
    sockets = [s for s in sockets if not s.endswith('.lock')]
    if sockets:
        env['WAYLAND_DISPLAY'] = os.path.basename(sockets[0])
    return env

with open(device, 'rb') as f:
    while True:
        data = f.read(EVENT_SIZE)
        if len(data) < EVENT_SIZE:
            continue
        _, _, etype, code, value = struct.unpack(EVENT_FORMAT, data)
        if etype == 1 and code == KEY_PRESENTATION and value == 1:
            print("NitroSense key pressed!", flush=True)
            env = get_wayland_env()
            subprocess.Popen(['su', '$USER_NAME', '-c', '/usr/local/bin/nitrosense'], env=env)
PYEOF

chmod +x /usr/local/bin/nitrosense-hotkey

cat > /etc/systemd/system/nitrosense-hotkey.service << 'SVCEOF'
[Unit]
Description=NitroSense Hotkey Listener
After=graphical.target

[Service]
Type=simple
ExecStart=/usr/local/bin/nitrosense-hotkey
Restart=on-failure
RestartSec=3

[Install]
WantedBy=graphical.target
SVCEOF

systemctl daemon-reload
systemctl enable --now nitrosense-hotkey
echo "Hotkey listener instaliran."

echo ""
echo "=== Instalacija završena! ==="
echo "Pritisni NitroSense tipku za otvaranje GUI-a."
echo ""
echo "Korisne naredbe:"
echo "  sudo systemctl status nitrosensed       - status daemona"
echo "  sudo systemctl status nitrosense-hotkey - status hotkey listenera"
echo "  nitrosense                              - pokreni GUI ručno"
