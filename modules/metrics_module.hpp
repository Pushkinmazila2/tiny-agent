#pragma once

#include "i_module.hpp"
#include <fstream>
#include <iostream>
#include <chrono>

class MetricsModule : public IModule {
public:
    std::string name() const override { return "metrics"; }

protected:
    void run_loop(std::stop_token st) override {
        int interval = current_config_.value("scrape_interval_sec", 5);
        std::string endpoint = current_config_.value("push_url", "");
        std::cout << "[Metrics] Started (interval: " << interval << "s)\n";

        while (!st.stop_requested()) {
            std::ifstream loadavg("/proc/loadavg");
            double load1 = 0.0;
            if (loadavg >> load1) {
                // Здесь: кладем метрику в RingBuffer для пачковой отправки в endpoint
                std::cout << "[Metrics] load1=" << load1 << " -> " << endpoint << "\n";
            }

            for (int i = 0; i < interval * 10 && !st.stop_requested(); ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        }
        std::cout << "[Metrics] Stopped\n";
    }
};
