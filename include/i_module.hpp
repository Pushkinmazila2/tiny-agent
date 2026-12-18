#pragma once

#include <string>
#include <atomic>
#include <thread>
#include <nlohmann/json.hpp>

class IModule {
public:
    virtual ~IModule() { stop(); }

    // Уникальное имя модуля (ключ в JSON-конфиге с сервера: "metrics", "logs" и т.д.)
    virtual std::string name() const = 0;

    // Запуск модуля с переданным куском конфига
    void start(const nlohmann::json& config) {
        if (running_.load()) return;
        current_config_ = config;
        running_.store(true);
        worker_ = std::jthread([this](std::stop_token st) {
            this->run_loop(st);
        });
    }

    // Безопасная остановка
    void stop() {
        if (!running_.load()) return;
        running_.store(false);
        worker_.request_stop();
        if (worker_.joinable()) {
            worker_.join();
        }
    }

    // Перезагрузка, только если конфиг модуля реально изменился
    void reload_if_changed(const nlohmann::json& new_config) {
        if (new_config == current_config_) {
            return; // Конфиг не менялся — не трогаем рабочий поток
        }
        stop();
        if (new_config.value("enabled", false)) {
            start(new_config);
        } else {
            current_config_ = new_config;
        }
    }

protected:
    // Основной рабочий цикл конкретного модуля
    virtual void run_loop(std::stop_token st) = 0;

    nlohmann::json current_config_;
    std::atomic<bool> running_{false};

private:
    std::jthread worker_;
};
