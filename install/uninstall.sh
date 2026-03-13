#!/bin/bash
set -e

if [ "$EUID" -ne 0 ]; then
    echo "Pokreni kao root: sudo ./uninstall.sh"
    exit 1
fi

echo "=== NitroSense uninstaller ==="

systemctl disable --now nitrosensed 2>/dev/null || true
systemctl disable --now nitrosense-hotkey 2>/dev/null || true

rm -f /etc/systemd/system/nitrosensed.service
rm -f /etc/systemd/system/nitrosense-hotkey.service
systemctl daemon-reload

rmmod nitro_wmi 2>/dev/null || true
rm -f /lib/modules/$(uname -r)/extra/nitro_wmi.ko
rm -f /etc/modules-load.d/nitro_wmi.conf
depmod -a

rm -f /usr/local/bin/nitrosensed
rm -f /usr/local/bin/nitrosense
rm -f /usr/local/bin/nitrosense-hotkey
rm -f /usr/share/applications/nitrosense.desktop

echo "NitroSense uklonjen."
