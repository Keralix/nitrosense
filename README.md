# NitroSense for Linux

Fan control for Acer Nitro AN517-52 on Linux.

## What's included

- **Kernel module** (`nitro_wmi`) — communicates with firmware via WMI
- **Daemon** (`nitrosensed`) — reads temperatures, controls fans
- **GUI** (`nitrosense`) — graphical interface with modes and sliders
- **Hotkey listener** — NitroSense key opens the GUI

## Requirements

- Arch Linux (or compatible distribution)
- Acer Nitro AN517-52
- Kernel headers (`linux-headers`)
- GTK4 (`gtkmm-4.0`)

## Installation
```bash
sudo ./install/install.sh
```

## Uninstallation
```bash
sudo ./install/uninstall.sh
```

## Fan modes

- **Auto** — automatic control based on temperature (curve: 40°C→20%, 80°C→100%)
- **Turbo** — maximum speed (100%)
- **Custom** — manual control via sliders (0-100%)

## How it works
```
Firmware (BIOS)
    ↕ WMI protocol (GUID 7A4DDFE7-5B5D-40B4-8595-4408E0CC7F56)
nitro_wmi.ko (kernel module)
    ↕ sysfs (/sys/devices/platform/nitro-wmi/)
nitrosensed (daemon)
    ↕ Unix socket (/run/nitrosensed.sock)
nitrosense (GUI)
```

## Manual usage (without GUI)
```bash
# Status
echo '{"cmd":"status"}' | socat - UNIX-CONNECT:/run/nitrosensed.sock

# Turbo mode
echo '{"cmd":"set_mode","mode":"turbo"}' | socat - UNIX-CONNECT:/run/nitrosensed.sock

# Auto mode
echo '{"cmd":"set_mode","mode":"auto"}' | socat - UNIX-CONNECT:/run/nitrosensed.sock

# Custom speed
echo '{"cmd":"set_mode","mode":"custom"}' | socat - UNIX-CONNECT:/run/nitrosensed.sock
echo '{"cmd":"set_speed","cpu":75,"gpu":75}' | socat - UNIX-CONNECT:/run/nitrosensed.sock
```

## System services
```bash
sudo systemctl status nitrosensed         # fan control daemon
sudo systemctl status nitrosense-hotkey   # hotkey listener
```
# AI disclosure
This project was built with the assistance of Claude (Anthropic) through an iterative process of reverse engineering the laptop's WMI interface, and writing kernel modules. 