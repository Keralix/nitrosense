#include <iostream>
#include <fstream>
#include <string>
#include <thread>
#include <chrono>
#include <atomic>
#include <mutex>
#include <sstream>
#include <cstring>
#include <csignal>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>

#define FAN_CPU_SPEED  "/sys/devices/platform/nitro-wmi/fan_cpu_speed"
#define FAN_GPU_SPEED  "/sys/devices/platform/nitro-wmi/fan_gpu_speed"
#define FAN_MODE       "/sys/devices/platform/nitro-wmi/fan_mode"
#define CPU_TEMP_PATH  "/sys/class/hwmon/hwmon5/temp1_input"
#define SOCKET_PATH    "/run/nitrosensed.sock"

std::atomic<bool> running(true);

std::atomic<int> g_cpu_temp{0};
std::atomic<int> g_cpu_fan{0};
std::atomic<int> g_gpu_fan{0};

std::mutex mode_mutex;
std::string g_mode = "auto";
std::atomic<int> g_target_cpu{50};
std::atomic<int> g_target_gpu{50};

int read_sysfs_int(const char* path) {
    std::ifstream f(path);
    if (!f.is_open()) return -1;
    int val; f >> val;
    return val;
}

bool write_sysfs(const char* path, const std::string& val) {
    std::ofstream f(path);
    if (!f.is_open()) return false;
    f << val; return true;
}

int read_cpu_temp() {
    int raw = read_sysfs_int(CPU_TEMP_PATH);
    return raw < 0 ? 0 : raw / 1000;
}

int temp_to_fan(int temp) {
    if (temp < 40) return 20;
    if (temp > 80) return 100;
    return 20 + (temp - 40) * 80 / 40;
}

void monitor_thread() {
    while (running) {
        int temp = read_cpu_temp();
        int cpu_fan = read_sysfs_int(FAN_CPU_SPEED);
        int gpu_fan = read_sysfs_int(FAN_GPU_SPEED);

        g_cpu_temp.store(temp);
        if (cpu_fan >= 0) g_cpu_fan.store(cpu_fan);
        if (gpu_fan >= 0) g_gpu_fan.store(gpu_fan);

        std::string mode;
        {
            std::lock_guard<std::mutex> lock(mode_mutex);
            mode = g_mode;
        }

        if (mode == "auto") {
            int target = temp_to_fan(temp);
            write_sysfs(FAN_CPU_SPEED, std::to_string(target));
            write_sysfs(FAN_GPU_SPEED, std::to_string(target));
        } else if (mode == "turbo") {
            write_sysfs(FAN_CPU_SPEED, "100");
            write_sysfs(FAN_GPU_SPEED, "100");
        } else if (mode == "custom") {
            write_sysfs(FAN_CPU_SPEED, std::to_string(g_target_cpu.load()));
            write_sysfs(FAN_GPU_SPEED, std::to_string(g_target_gpu.load()));
        }

        if (mode == "auto") {
            std::this_thread::sleep_for(std::chrono::seconds(1));
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
    }
}

std::string make_status() {
    std::string mode;
    {
        std::lock_guard<std::mutex> lock(mode_mutex);
        mode = g_mode;
    }
    std::ostringstream ss;
    ss << "{\"cpu_temp\":" << g_cpu_temp.load()
       << ",\"gpu_temp\":0"
       << ",\"cpu_fan\":"  << g_cpu_fan.load()
       << ",\"gpu_fan\":"  << g_gpu_fan.load()
       << ",\"mode\":\""   << mode << "\""
       << ",\"target_cpu\":" << g_target_cpu.load()
       << ",\"target_gpu\":" << g_target_gpu.load()
       << "}\n";
    return ss.str();
}

std::string handle_command(const std::string& cmd) {
    if (cmd.find("\"cmd\":\"status\"") != std::string::npos) {
        return make_status();

    } else if (cmd.find("\"cmd\":\"set_mode\"") != std::string::npos) {
        std::string new_mode;
        if      (cmd.find("\"mode\":\"auto\"")   != std::string::npos) new_mode = "auto";
        else if (cmd.find("\"mode\":\"turbo\"")  != std::string::npos) new_mode = "turbo";
        else if (cmd.find("\"mode\":\"custom\"") != std::string::npos) new_mode = "custom";

        if (!new_mode.empty()) {
            {
                std::lock_guard<std::mutex> lock(mode_mutex);
                g_mode = new_mode;
            }

            if (new_mode != "custom") {
                g_target_cpu.store(50);
                g_target_gpu.store(50);
            }

            write_sysfs(FAN_MODE, new_mode == "auto" ? "auto" : "custom");
            if (new_mode == "turbo") {
                write_sysfs(FAN_CPU_SPEED, "100");
                write_sysfs(FAN_GPU_SPEED, "100");
            }
        }
        return make_status();

    } else if (cmd.find("\"cmd\":\"set_speed\"") != std::string::npos) {
        auto find_int = [&](const std::string& key) -> int {
            size_t pos = cmd.find("\"" + key + "\":");
            if (pos == std::string::npos) return -1;
            pos += key.size() + 3;
            try { return std::stoi(cmd.substr(pos)); }
            catch (...) { return -1; }
        };

        std::string mode;
        {
            std::lock_guard<std::mutex> lock(mode_mutex);
            mode = g_mode;
        }

        if (mode == "custom") {
            int cpu = find_int("cpu");
            int gpu = find_int("gpu");
            if (cpu >= 0 && cpu <= 100) {
                g_target_cpu.store(cpu);
                write_sysfs(FAN_CPU_SPEED, std::to_string(cpu));
            }
            if (gpu >= 0 && gpu <= 100) {
                g_target_gpu.store(gpu);
                write_sysfs(FAN_GPU_SPEED, std::to_string(gpu));
            }
        }
        return make_status();
    }

    return "{\"error\":\"unknown\"}\n";
}

void socket_thread() {
    unlink(SOCKET_PATH);

    int server_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (server_fd < 0) { std::cerr << "socket() failed\n"; return; }


    struct timeval tv { .tv_sec = 1, .tv_usec = 0 };
    setsockopt(server_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, SOCKET_PATH, sizeof(addr.sun_path)-1);

    if (bind(server_fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        std::cerr << "bind() failed\n"; close(server_fd); return;
    }

    chmod(SOCKET_PATH, 0666);
    listen(server_fd, 5);

    char buf[4096];
    while (running) {
        int client_fd = accept(server_fd, nullptr, nullptr);
        if (client_fd < 0) continue; 

        setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(client_fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

        memset(buf, 0, sizeof(buf));
        ssize_t n = read(client_fd, buf, sizeof(buf)-1);
        if (n > 0) {
            std::string resp = handle_command(std::string(buf, n));
            write(client_fd, resp.c_str(), resp.size());
        }
        close(client_fd);
    }

    close(server_fd);
    unlink(SOCKET_PATH);
}

void signal_handler(int) { running = false; }

int main() {
    signal(SIGTERM, signal_handler);
    signal(SIGINT,  signal_handler);

    std::cout << "nitrosensed starting...\n";

    if (read_sysfs_int(FAN_CPU_SPEED) < 0) {
        std::cerr << "ERROR: nitro_wmi module not loaded\n";
        return 1;
    }

    write_sysfs(FAN_MODE, "auto");

    std::thread mon(monitor_thread);
    std::thread sock(socket_thread);

    std::cout << "nitrosensed running\n";
    mon.join();
    sock.join();

    write_sysfs(FAN_MODE, "auto");
    return 0;
}
