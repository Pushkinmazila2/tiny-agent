#include "config_engine.hpp"
#include "metrics_module.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <httplib.h>
#include <iostream>
#include <nlohmann/json.hpp>
#include <sstream>

namespace tiny_agent {

namespace {

std::pair<std::string, std::string> split_base_and_prefix(const std::string& url) {
    auto scheme_pos = url.find("://");
    size_t search_from = (scheme_pos == std::string::npos) ? 0 : scheme_pos + 3;
    auto slash_pos = url.find('/', search_from);
    if (slash_pos == std::string::npos) {
        return {url, ""};
    }
    std::string prefix = url.substr(slash_pos);
    while (!prefix.empty() && prefix.back() == '/') {
        prefix.pop_back();
    }
    return {url.substr(0, slash_pos), prefix};
}

void apply_auth(httplib::Client& cli, httplib::Headers& headers, const AgentConfig& cfg) {
    if (cfg.auth_type == "bearer" && !cfg.auth_token.empty()) {
        headers.emplace("Authorization", "Bearer " + cfg.auth_token);
    } else if (cfg.auth_type == "basic" && !cfg.auth_user.empty()) {
        cli.set_basic_auth(cfg.auth_user, cfg.auth_pass);
    }
}

} // namespace

bool TagMatcher::matches(
    const std::vector<std::string>& agent_tags,
    const std::vector<std::string>& rule_tags,
    const std::string& match_mode) {

    if (rule_tags.empty()) return true;

    auto has_tag = [&](const std::string& t) {
        return std::find(agent_tags.begin(), agent_tags.end(), t) != agent_tags.end();
    };

    if (match_mode == "any") {
        return std::any_of(rule_tags.begin(), rule_tags.end(), has_tag);
    }
    return std::all_of(rule_tags.begin(), rule_tags.end(), has_tag);
}

ControlPlane::ControlPlane(AgentConfig cfg) : cfg_(std::move(cfg)) {}

void ControlPlane::set_metrics_module(std::shared_ptr<MetricsModule> mod) {
    metrics_module_ = std::move(mod);
}

void ControlPlane::register_module(std::unique_ptr<IModule> module) {
    extra_modules_.push_back(std::move(module));
}

std::optional<ResolvedGraph> ControlPlane::load_local_graph() {
    std::error_code ec;
    if (std::filesystem::is_directory(cfg_.config_file, ec)) {
        std::cerr << "[Control] Config path is a directory, not a file: " << cfg_.config_file << "\n";
        return std::nullopt;
    }

    std::ifstream ifs(cfg_.config_file);
    if (!ifs) {
        std::cerr << "[Control] Cannot open config file: " << cfg_.config_file << "\n";
        return std::nullopt;
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    std::string content = oss.str();

    if (last_local_content_ && content == *last_local_content_) {
        return std::nullopt; // Unchanged
    }

    try {
        auto doc = RiverParser::parse(content);
        auto graph = GraphResolver::resolve(doc);
        if (!graph.ok()) {
            for (const auto& err : graph.errors) {
                std::cerr << "[GraphResolver] " << err << "\n";
            }
            return std::nullopt;
        }
        last_local_content_ = std::move(content);
        return graph;
    } catch (const RiverParseError& e) {
        std::cerr << "[RiverParser] " << e.what() << "\n";
        return std::nullopt;
    }
}

std::optional<ResolvedGraph> ControlPlane::load_remote_graph() {
    if (cfg_.config_url.empty()) return std::nullopt;

    auto [base, prefix] = split_base_and_prefix(cfg_.config_url);
    httplib::Client cli(base);
    cli.set_connection_timeout(5, 0);
    cli.set_read_timeout(10, 0);

    httplib::Headers headers;
    apply_auth(cli, headers, cfg_);
    if (!manifest_etag_.empty()) {
        headers.emplace("If-None-Match", manifest_etag_);
    }

    auto res = cli.Get(prefix + "/manifest.json", headers);
    if (!res) {
        std::cerr << "[Control] Failed to fetch manifest.json from " << cfg_.config_url << "\n";
        return std::nullopt;
    }
    if (res->status == 304) {
        return std::nullopt; // Not modified
    }
    if (res->status != 200) {
        std::cerr << "[Control] manifest.json HTTP " << res->status << "\n";
        return std::nullopt;
    }

    if (res->has_header("ETag")) {
        manifest_etag_ = res->get_header_value("ETag");
    }

    auto manifest = nlohmann::json::parse(res->body, nullptr, false);
    if (manifest.is_discarded() || !manifest.is_object()) {
        std::cerr << "[Control] Invalid manifest.json\n";
        return std::nullopt;
    }

    cfg_.poll_interval_sec = manifest.value("poll_interval_sec", cfg_.poll_interval_sec);

    std::vector<std::pair<int, RiverDocument>> docs;
    if (manifest.contains("configs") && manifest["configs"].is_array()) {
        for (const auto& item : manifest["configs"]) {
            std::string file = item.value("file", "");
            if (file.empty()) continue;

            auto tags = item.value("tags", std::vector<std::string>{});
            std::string match_mode = item.value("match", "all");
            int prio = item.value("priority", 0);
            std::string sha = item.value("sha256", "");

            if (!TagMatcher::matches(cfg_.tags, tags, match_mode)) continue;

            std::string content;
            auto cache_it = alloy_cache_.find(file);
            if (cache_it != alloy_cache_.end() && !sha.empty() && cache_it->second.first == sha) {
                content = cache_it->second.second;
            } else {
                httplib::Headers fheaders;
                apply_auth(cli, fheaders, cfg_);
                auto fres = cli.Get(prefix + "/" + file, fheaders);
                if (!fres || fres->status != 200) {
                    std::cerr << "[Control] Failed to fetch " << file << "\n";
                    continue;
                }
                content = fres->body;
                alloy_cache_[file] = {sha, content};
            }

            try {
                docs.emplace_back(prio, RiverParser::parse(content));
            } catch (const RiverParseError& e) {
                std::cerr << "[RiverParser] " << file << ": " << e.what() << "\n";
            }
        }
    }

    if (docs.empty()) return std::nullopt;
    auto merged = RiverMerger::merge(std::move(docs));
    auto graph = GraphResolver::resolve(merged);
    if (!graph.ok()) {
        for (const auto& err : graph.errors) {
            std::cerr << "[GraphResolver] " << err << "\n";
        }
        return std::nullopt;
    }
    return graph;
}

void ControlPlane::apply_graph(const ResolvedGraph& graph) {
#ifdef MODULE_METRICS_ENABLED
    if (metrics_module_) {
        if (graph.has_metrics || !cfg_.listen_addr.empty()) {
            metrics_module_->configure(graph, cfg_.listen_addr);
            metrics_module_->start(nlohmann::json{{"enabled", true}});
        } else {
            metrics_module_->stop();
        }
    }
#else
    (void)graph;
#endif
}

bool ControlPlane::sync_once() {
    std::optional<ResolvedGraph> graph;
    if (!cfg_.config_file.empty()) {
        graph = load_local_graph();
    } else if (!cfg_.config_url.empty()) {
        graph = load_remote_graph();
    }

    if (graph) {
        apply_graph(*graph);
        return true;
    }
    return false;
}

void ControlPlane::run(std::stop_token st) {
    // Always start pull /metrics & /healthz if listen_addr is set
    if (!cfg_.listen_addr.empty()) {
        ResolvedGraph empty_graph;
        empty_graph.has_metrics = true;
        apply_graph(empty_graph);
    }

    while (!st.stop_requested()) {
        sync_once();

        int steps = std::max(1, cfg_.poll_interval_sec) * 10;
        for (int i = 0; i < steps && !st.stop_requested(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }

    if (metrics_module_) {
        metrics_module_->stop();
    }
    for (auto& m : extra_modules_) {
        m->stop();
    }
}

} // namespace tiny_agent
