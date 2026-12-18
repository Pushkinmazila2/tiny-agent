#include "config_engine.hpp"

#ifdef MODULE_METRICS_ENABLED
#include "metrics_module.hpp"
#endif

#ifdef MODULE_LOGS_ENABLED
#include "logs_module.hpp"
#endif

#include <csignal>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

std::stop_source global_stop;

void signal_handler(int) {
    global_stop.request_stop();
}

std::vector<std::string> split_tags(const std::string& s) {
    std::vector<std::string> out;
    std::istringstream iss(s);
    std::string tok;
    while (std::getline(iss, tok, ',')) {
        if (!tok.empty()) out.push_back(tok);
    }
    return out;
}

void print_help() {
    std::cout << "TinyAgent - lightweight C++20 telemetry agent\n"
              << "Usage: tiny_agent [options]\n"
              << "  --config=<path>        Local .alloy config file (or CONFIG_FILE)\n"
              << "  --config-url=<url>     Remote base URL with manifest.json (or CONFIG_URL)\n"
              << "  --tags=<t1,t2>         Comma-separated host tags (or AGENT_TAGS, default: LINUX)\n"
              << "  --auth-type=<type>     none | bearer | basic (or AUTH_TYPE)\n"
              << "  --auth-token=<token>   Bearer token (or AUTH_TOKEN)\n"
              << "  --auth-user=<user>     Basic auth user (or AUTH_USER)\n"
              << "  --auth-pass=<pass>     Basic auth password (or AUTH_PASS)\n"
              << "  --interval=<sec>       Config poll interval in seconds (or POLL_INTERVAL, default: 20)\n"
              << "  --listen=<host:port>   Pull /metrics HTTP listen address (or METRICS_LISTEN, default: 0.0.0.0:9100, empty to disable)\n"
              << "  --help                 Show this help\n";
}

std::string env_or(const char* name, const std::string& def = "") {
    const char* v = std::getenv(name);
    return v ? std::string(v) : def;
}

} // namespace

int main(int argc, char* argv[]) {
    std::signal(SIGINT, signal_handler);
    std::signal(SIGTERM, signal_handler);

    tiny_agent::AgentConfig cfg;
    cfg.config_file = env_or("CONFIG_FILE");
    cfg.config_url = env_or("CONFIG_URL");
    if (auto t = env_or("AGENT_TAGS"); !t.empty()) cfg.tags = split_tags(t);
    cfg.auth_type = env_or("AUTH_TYPE", "none");
    cfg.auth_token = env_or("AUTH_TOKEN");
    cfg.auth_user = env_or("AUTH_USER");
    cfg.auth_pass = env_or("AUTH_PASS");
    if (auto iv = env_or("POLL_INTERVAL"); !iv.empty()) cfg.poll_interval_sec = std::stoi(iv);
    if (const char* ml = std::getenv("METRICS_LISTEN")) cfg.listen_addr = ml;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            print_help();
            return 0;
        } else if (arg.rfind("--config=", 0) == 0) {
            cfg.config_file = arg.substr(9);
        } else if (arg.rfind("--config-url=", 0) == 0) {
            cfg.config_url = arg.substr(13);
        } else if (arg.rfind("--tags=", 0) == 0) {
            cfg.tags = split_tags(arg.substr(7));
        } else if (arg.rfind("--auth-type=", 0) == 0) {
            cfg.auth_type = arg.substr(12);
        } else if (arg.rfind("--auth-token=", 0) == 0) {
            cfg.auth_token = arg.substr(13);
        } else if (arg.rfind("--auth-user=", 0) == 0) {
            cfg.auth_user = arg.substr(12);
        } else if (arg.rfind("--auth-pass=", 0) == 0) {
            cfg.auth_pass = arg.substr(12);
        } else if (arg.rfind("--interval=", 0) == 0) {
            cfg.poll_interval_sec = std::stoi(arg.substr(11));
        } else if (arg.rfind("--listen=", 0) == 0) {
            cfg.listen_addr = arg.substr(9);
        }
    }

    tiny_agent::ControlPlane control(cfg);

#ifdef MODULE_METRICS_ENABLED
    auto metrics_mod = std::make_shared<MetricsModule>();
    control.set_metrics_module(metrics_mod);
#endif

#ifdef MODULE_LOGS_ENABLED
    control.register_module(std::make_unique<LogsModule>());
#endif

    std::cout << "[Agent] Starting TinyAgent...\n";
    control.run(global_stop.get_token());
    std::cout << "[Agent] Clean shutdown complete.\n";
    return 0;
}
