#include "config_manager.hpp"

#ifdef MODULE_METRICS_ENABLED
#include "metrics_module.hpp"
#endif

#ifdef MODULE_LOGS_ENABLED
#include "logs_module.hpp"
#endif

#include <csignal>
#include <cstdlib>
#include <iostream>

std::stop_source global_stop;

void signal_handler(int) {
    global_stop.request_stop();
}

int main() {
    std::signal(SIGINT, signal_handler);
    std::signal(SIGTERM, signal_handler);

    const char* server_url = std::getenv("CONTROL_URL");
    const char* token      = std::getenv("CONTROL_TOKEN");

    ControlPlane control(
        server_url ? server_url : "http://127.0.0.1:8080",
        token ? token : "dev-token"
    );

    // Подключаются только те модули, которые были включены при сборке CMake
#ifdef MODULE_METRICS_ENABLED
    control.register_module(std::make_unique<MetricsModule>());
#endif

#ifdef MODULE_LOGS_ENABLED
    control.register_module(std::make_unique<LogsModule>());
#endif

    control.run(global_stop.get_token());
    std::cout << "[Agent] Clean shutdown complete.\n";
    return 0;
}
