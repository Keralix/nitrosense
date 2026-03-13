#include <gtkmm.h>
#include <string>
#include <cstring>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <fcntl.h>
#include <thread>
#include <mutex>
#include <queue>
#include <atomic>

#define SOCKET_PATH "/run/nitrosensed.sock"

std::string send_command_blocking(const std::string& cmd) {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return "";

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, SOCKET_PATH, sizeof(addr.sun_path)-1);

    struct timeval tv { .tv_sec = 1, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        close(fd); return "";
    }

    write(fd, cmd.c_str(), cmd.size());

    char buf[4096] = {};
    read(fd, buf, sizeof(buf)-1);
    close(fd);
    return std::string(buf);
}

int parse_json_int(const std::string& json, const std::string& key) {
    std::string search = "\"" + key + "\":";
    size_t pos = json.find(search);
    if (pos == std::string::npos) return -1;
    pos += search.size();
    try { return std::stoi(json.substr(pos)); }
    catch (...) { return -1; }
}

std::string parse_json_str(const std::string& json, const std::string& key) {
    std::string search = "\"" + key + "\":\"";
    size_t pos = json.find(search);
    if (pos == std::string::npos) return "";
    pos += search.size();
    size_t end = json.find("\"", pos);
    if (end == std::string::npos) return "";
    return json.substr(pos, end - pos);
}

struct Status {
    int cpu_temp = 0;
    int cpu_fan  = 0;
    int gpu_fan  = 0;
    std::string mode = "auto";
    bool daemon_ok = false;
};

class NitroWindow : public Gtk::Window {
public:
    NitroWindow() {
        set_title("NitroSense");
        set_default_size(420, 360);
        set_resizable(false);

        auto css = Gtk::CssProvider::create();
        css->load_from_string(
            "window { background-color: #1a1a2e; }"
            ".title { color: #e94560; font-size: 20px; font-weight: bold; }"
            ".temp-label { color: #ffffff; font-size: 14px; }"
            ".mode-btn { background-color: #0f3460; color: #ffffff;"
            "  border-radius: 5px; padding: 5px 15px; }"
            ".mode-btn-active { background-color: #e94560; color: #ffffff;"
            "  border-radius: 5px; padding: 5px 15px; }"
            ".info-box { background-color: #16213e; border-radius: 8px;"
            "  padding: 10px; margin: 5px; }"
        );
        Gtk::StyleContext::add_provider_for_display(
            get_display(), css, GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

        dispatcher_.connect(sigc::mem_fun(*this, &NitroWindow::on_status_update));

        build_ui();
        start_background_thread();
    }

    ~NitroWindow() {
        running_ = false;
        if (bg_thread_.joinable()) bg_thread_.join();
    }

private:
    Gtk::Label* lbl_cpu_temp;
    Gtk::Label* lbl_cpu_fan;
    Gtk::Label* lbl_gpu_fan;
    Gtk::Scale* slider_cpu;
    Gtk::Scale* slider_gpu;
    Gtk::Button* btn_auto;
    Gtk::Button* btn_turbo;
    Gtk::Button* btn_custom;
    Gtk::Box* slider_box;
    std::string current_mode = "auto";

    Glib::Dispatcher dispatcher_;
    std::mutex status_mutex_;
    Status latest_status_;
    std::atomic<bool> running_{true};
    std::thread bg_thread_;

    std::mutex cmd_mutex_;
    std::queue<std::string> cmd_queue_;

    void build_ui() {
        auto* main_box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 10);
        main_box->set_margin(15);

        auto* title = Gtk::make_managed<Gtk::Label>("🌀 NitroSense");
        title->add_css_class("title");
        title->set_margin_bottom(5);
        main_box->append(*title);

        auto* info_box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 8);
        info_box->add_css_class("info-box");

        auto* cpu_row = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 0);
        lbl_cpu_temp = Gtk::make_managed<Gtk::Label>("CPU: --°C");
        lbl_cpu_temp->add_css_class("temp-label");
        lbl_cpu_temp->set_halign(Gtk::Align::START);
        lbl_cpu_temp->set_hexpand(true);
        lbl_cpu_fan = Gtk::make_managed<Gtk::Label>("Fan: --%");
        lbl_cpu_fan->add_css_class("temp-label");
        cpu_row->append(*lbl_cpu_temp);
        cpu_row->append(*lbl_cpu_fan);
        info_box->append(*cpu_row);

        auto* gpu_row = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 0);
        auto* lbl_gpu = Gtk::make_managed<Gtk::Label>("GPU: --°C");
        lbl_gpu->add_css_class("temp-label");
        lbl_gpu->set_halign(Gtk::Align::START);
        lbl_gpu->set_hexpand(true);
        lbl_gpu_fan = Gtk::make_managed<Gtk::Label>("Fan: --%");
        lbl_gpu_fan->add_css_class("temp-label");
        gpu_row->append(*lbl_gpu);
        gpu_row->append(*lbl_gpu_fan);
        info_box->append(*gpu_row);

        main_box->append(*info_box);

        auto* sep = Gtk::make_managed<Gtk::Separator>(Gtk::Orientation::HORIZONTAL);
        sep->set_margin_top(5); sep->set_margin_bottom(5);
        main_box->append(*sep);

        auto* mode_label = Gtk::make_managed<Gtk::Label>("Mod ventilatora:");
        mode_label->add_css_class("temp-label");
        mode_label->set_halign(Gtk::Align::START);
        main_box->append(*mode_label);

        auto* mode_box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 8);
        btn_auto   = Gtk::make_managed<Gtk::Button>("Auto");
        btn_turbo  = Gtk::make_managed<Gtk::Button>("Turbo");
        btn_custom = Gtk::make_managed<Gtk::Button>("Custom");
        btn_auto->add_css_class("mode-btn-active");
        btn_turbo->add_css_class("mode-btn");
        btn_custom->add_css_class("mode-btn");
        btn_auto->set_hexpand(true);
        btn_turbo->set_hexpand(true);
        btn_custom->set_hexpand(true);
        btn_auto->signal_clicked().connect(sigc::mem_fun(*this, &NitroWindow::on_auto_clicked));
        btn_turbo->signal_clicked().connect(sigc::mem_fun(*this, &NitroWindow::on_turbo_clicked));
        btn_custom->signal_clicked().connect(sigc::mem_fun(*this, &NitroWindow::on_custom_clicked));
        mode_box->append(*btn_auto);
        mode_box->append(*btn_turbo);
        mode_box->append(*btn_custom);
        main_box->append(*mode_box);

        slider_box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 5);
        slider_box->set_visible(false);

        auto* sep2 = Gtk::make_managed<Gtk::Separator>(Gtk::Orientation::HORIZONTAL);
        sep2->set_margin_top(5);
        slider_box->append(*sep2);

        auto* cpu_lbl = Gtk::make_managed<Gtk::Label>("CPU ventilator:");
        cpu_lbl->add_css_class("temp-label");
        cpu_lbl->set_halign(Gtk::Align::START);
        slider_box->append(*cpu_lbl);

        slider_cpu = Gtk::make_managed<Gtk::Scale>(
            Gtk::Adjustment::create(50, 0, 100, 1), Gtk::Orientation::HORIZONTAL);
        slider_cpu->set_draw_value(true);
        slider_cpu->set_format_value_func([](double v) {
            return std::to_string((int)v) + "%"; });
        slider_cpu->signal_value_changed().connect(
            sigc::mem_fun(*this, &NitroWindow::on_slider_changed));
        slider_box->append(*slider_cpu);

        auto* gpu_lbl = Gtk::make_managed<Gtk::Label>("GPU ventilator:");
        gpu_lbl->add_css_class("temp-label");
        gpu_lbl->set_halign(Gtk::Align::START);
        slider_box->append(*gpu_lbl);

        slider_gpu = Gtk::make_managed<Gtk::Scale>(
            Gtk::Adjustment::create(50, 0, 100, 1), Gtk::Orientation::HORIZONTAL);
        slider_gpu->set_draw_value(true);
        slider_gpu->set_format_value_func([](double v) {
            return std::to_string((int)v) + "%"; });
        slider_gpu->signal_value_changed().connect(
            sigc::mem_fun(*this, &NitroWindow::on_slider_changed));
        slider_box->append(*slider_gpu);

        main_box->append(*slider_box);
        set_child(*main_box);
    }

    void start_background_thread() {
        bg_thread_ = std::thread([this]() {
            while (running_) {
                std::string cmd_to_send;
                {
                    std::lock_guard<std::mutex> lock(cmd_mutex_);
                    if (!cmd_queue_.empty()) {
                        cmd_to_send = cmd_queue_.front();
                        cmd_queue_.pop();
                    }
                }

                std::string response;
                if (!cmd_to_send.empty()) {
                    response = send_command_blocking(cmd_to_send);
                } else {
                    response = send_command_blocking("{\"cmd\":\"status\"}");
                }

                {
                    std::lock_guard<std::mutex> lock(status_mutex_);
                    if (!response.empty()) {
                        latest_status_.daemon_ok = true;
                        latest_status_.cpu_temp = parse_json_int(response, "cpu_temp");
                        latest_status_.cpu_fan  = parse_json_int(response, "cpu_fan");
                        latest_status_.gpu_fan  = parse_json_int(response, "gpu_fan");
                        latest_status_.mode     = parse_json_str(response, "mode");
                    } else {
                        latest_status_.daemon_ok = false;
                    }
                }

                dispatcher_.emit();

                std::this_thread::sleep_for(std::chrono::seconds(1));
            }
        });
    }

    void on_status_update() {
        Status s;
        {
            std::lock_guard<std::mutex> lock(status_mutex_);
            s = latest_status_;
        }

        if (!s.daemon_ok) {
            lbl_cpu_temp->set_text("Daemon nije dostupan");
            return;
        }

        lbl_cpu_temp->set_text("CPU: " + std::to_string(s.cpu_temp) + "°C");
        lbl_cpu_fan->set_text("Fan: " + std::to_string(s.cpu_fan) + "%");
        lbl_gpu_fan->set_text("Fan: " + std::to_string(s.gpu_fan) + "%");

        if (s.mode != current_mode) {
            current_mode = s.mode;
            update_mode_buttons(s.mode);
        }
    }

    void queue_command(const std::string& cmd) {
        std::lock_guard<std::mutex> lock(cmd_mutex_);
        cmd_queue_.push(cmd);
    }

    void update_mode_buttons(const std::string& mode) {
        for (auto* btn : {btn_auto, btn_turbo, btn_custom}) {
            btn->remove_css_class("mode-btn-active");
            btn->add_css_class("mode-btn");
        }
        if (mode == "auto") {
            btn_auto->remove_css_class("mode-btn");
            btn_auto->add_css_class("mode-btn-active");
            slider_box->set_visible(false);
        } else if (mode == "turbo") {
            btn_turbo->remove_css_class("mode-btn");
            btn_turbo->add_css_class("mode-btn-active");
            slider_box->set_visible(false);
        } else if (mode == "custom") {
            btn_custom->remove_css_class("mode-btn");
            btn_custom->add_css_class("mode-btn-active");
            slider_box->set_visible(true);
        }
    }

    void on_auto_clicked() {
        queue_command("{\"cmd\":\"set_mode\",\"mode\":\"auto\"}");
        current_mode = "auto";
        update_mode_buttons("auto");
    }

    void on_turbo_clicked() {
        queue_command("{\"cmd\":\"set_mode\",\"mode\":\"turbo\"}");
        current_mode = "turbo";
        update_mode_buttons("turbo");
    }

    void on_custom_clicked() {
        queue_command("{\"cmd\":\"set_mode\",\"mode\":\"custom\"}");
        current_mode = "custom";
        update_mode_buttons("custom");
    }

    void on_slider_changed() {
        if (current_mode != "custom") return;
        int cpu = (int)slider_cpu->get_value();
        int gpu = (int)slider_gpu->get_value();
        queue_command("{\"cmd\":\"set_speed\",\"cpu\":" +
                      std::to_string(cpu) + ",\"gpu\":" +
                      std::to_string(gpu) + "}");
    }
};

int main(int argc, char* argv[]) {
    auto app = Gtk::Application::create();
    return app->make_window_and_run<NitroWindow>(argc, argv);
}
