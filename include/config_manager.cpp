#include "config_manager.hpp"
#include <httplib.h>
#include <cstdlib>
#include <unistd.h>
#include <iostream>
#include <chrono>

ControlPlane::ControlPlane(std::string control_url, std::string auth_token)
    : control_url_(std::move(control_url)), auth_token_(std::move(auth_token)) {}

void ControlPlane::register_module(std::unique_ptr<IModule> module) {
    modules_.push_back(std::move(module));
}

nlohmann::json ControlPlane::collect_host_context() const {
    char hostname[256] = {0};
    gethostname(hostname, sizeof(hostname));

    // Читаем нужные переменные окружения (можно расширить списком)
    const char* env_stage = std::getenv("AGENT_ENV");
    const char* env_role  = std::getenv("AGENT_ROLE");

    return nlohmann::json{
        {"hostname", std::string(hostname)},
        {"env", env_stage ? env_stage : "default"},
        {"role", env_role ? env_role : "worker"}
    };
}

nlohmann::json ControlPlane::fetch_remote_config(const nlohmann::json& context) {
    httplib::Client cli(control_url_);
    cli.set_connection_timeout(3, 0);
    cli.set_read_timeout(5, 0);

    httplib::Headers headers = {
        {"Authorization", "Bearer " + auth_token_},
        {"Content-Type", "application/json"}
    };

    // Отправляем контекст сервера, чтобы Control Server отдал подходящий конфиг
    auto res = cli.Post("/api/v1/agent/config", headers, context.dump(), "application/json");
    if (res && res->status == 200) {
        return nlohmann::json::parse(res->body, nullptr, false);
    }
    return nlohmann::json(); // Пустой объект при ошибке сети
}

void ControlPlane::run(std::stop_token st) {
    auto context = collect_host_context();
    std::cout << "[Control] Started. Context: " << context.dump() << "\n";

    while (!st.stop_requested()) {
        auto remote_cfg = fetch_remote_config(context);

        if (!remote_cfg.is_discarded() && remote_cfg.is_object()) {
            // Обновляем интервал опроса самого Control, если сервер прислал новый
            poll_interval_sec_ = remote_cfg.value("poll_interval_sec", 15);

            // Раздаем каждому модулю его секцию конфига
            for (auto& mod : modules_) {
                if (remote_cfg.contains(mod->name())) {
                    mod->reload_if_changed(remote_cfg[mod->name()]);
                }
            }
        } else {
            std::cerr << "[Control] Failed to fetch config, keeping current state.\n";
        }

        // Спим с проверкой сигнала остановки
        for (int i = 0; i < poll_interval_sec_ * 10 && !st.stop_requested(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }

    // Останавливаем все модули при завершении
    for (auto& mod : modules_) {
        mod->stop();
    }
}
