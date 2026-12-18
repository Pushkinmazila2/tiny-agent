#pragma once

#include "i_module.hpp"
#include "river_parser.hpp"

#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <unordered_map>
#include <vector>

class MetricsModule;

namespace tiny_agent {

struct AgentConfig {
    std::string config_file;   // Local .alloy file path (optional)
    std::string config_url;    // Base URL for manifest.json (optional)
    std::vector<std::string> tags = {"LINUX"};
    std::string auth_type = "none"; // none, bearer, basic
    std::string auth_token;
    std::string auth_user;
    std::string auth_pass;
    int poll_interval_sec = 20;
    std::string listen_addr = "0.0.0.0:9100"; // Pull /metrics endpoint (empty = disabled)
};

class TagMatcher {
public:
    static bool matches(
        const std::vector<std::string>& agent_tags,
        const std::vector<std::string>& rule_tags,
        const std::string& match_mode);
};

class ControlPlane {
public:
    explicit ControlPlane(AgentConfig cfg);

    void set_metrics_module(std::shared_ptr<MetricsModule> mod);
    void register_module(std::unique_ptr<IModule> module);

    // Loads config once (useful for validation/testing); returns true if graph loaded
    bool sync_once();

    // Blocking main loop
    void run(std::stop_token st);

private:
    AgentConfig cfg_;
    std::shared_ptr<MetricsModule> metrics_module_;
    std::vector<std::unique_ptr<IModule>> extra_modules_;

    std::string manifest_etag_;
    std::optional<std::string> last_local_content_;
    std::unordered_map<std::string, std::pair<std::string, std::string>> alloy_cache_; // file -> {sha256, content}

    std::optional<ResolvedGraph> load_local_graph();
    std::optional<ResolvedGraph> load_remote_graph();
    void apply_graph(const ResolvedGraph& graph);
};

} // namespace tiny_agent
