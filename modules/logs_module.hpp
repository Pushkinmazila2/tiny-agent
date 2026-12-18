#pragma once

#include "i_module.hpp"
#include <iostream>
#include <chrono>

class LogsModule : public IModule {
public:
    std::string name() const override { return "logs"; }

protected:
    void run_loop(std::stop_token st) override {
        auto paths = current_config_.value("paths", std::vector<std::string>{});
        std::cout << "[Logs] Watching " << paths.size() << " files\n";

        while (!st.stop_requested()) {
            // Здесь: epoll / inotify чтение новых строк + сохранение offset
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
        }
        std::cout << "[Logs] Stopped\n";
    }
};
