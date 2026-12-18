#pragma once

#include "i_module.hpp"
#include <memory>
#include <vector>
#include <string>
#include <nlohmann/json.hpp>

class ControlPlane {
public:
    ControlPlane(std::string control_url, std::string auth_token);

    // Регистрация модуля при старте приложения
    void register_module(std::unique_ptr<IModule> module);

    // Главный блокирующий цикл ядра (опрос сервера)
    void run(std::stop_token st);

private:
    nlohmann::json collect_host_context() const;
    nlohmann::json fetch_remote_config(const nlohmann::json& context);

    std::string control_url_;
    std::string auth_token_;
    int poll_interval_sec_ = 15;
    std::vector<std::unique_ptr<IModule>> modules_;
};
