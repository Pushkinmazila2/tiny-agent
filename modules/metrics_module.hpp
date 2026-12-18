#pragma once

#include "i_module.hpp"
#include "linux_metrics.hpp"
#include "prometheus_protocol.hpp"
#include "river_parser.hpp"

#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace httplib {
class Server;
}

class MetricsModule : public IModule {
public:
    MetricsModule();
    ~MetricsModule() override;

    std::string name() const override { return "metrics"; }

    // Configures the module from a resolved River graph and optional HTTP listen address (e.g. "0.0.0.0:9100")
    void configure(const tiny_agent::ResolvedGraph& graph, const std::string& listen_addr = "");

    // Exposed for testing: executes one scrape + relabel + remote_write cycle
    void run_once_for_test();

    // Returns current /metrics exposition text
    std::string render_metrics_exposition();

protected:
    void run_loop(std::stop_token st) override;

private:
    struct RemoteWriteEndpoint {
        std::string url;
        std::string bearer_token;
        std::string basic_user;
        std::string basic_pass;
    };

    struct RemoteWriteTarget {
        std::string id;
        std::vector<RemoteWriteEndpoint> endpoints;
    };

    struct RelabelRule {
        std::vector<std::string> source_labels;
        std::string regex = ".*";
        std::string target_label;
        std::string replacement = "$1";
        std::string action = "replace"; // replace, keep, drop, labeldrop
    };

    struct RelabelNode {
        std::string id;
        std::vector<RelabelRule> rules;
        std::vector<std::string> forward_to;
    };

    struct ScrapeJob {
        std::string id;
        std::string job_name;
        int64_t interval_ms = 15000;
        bool scrape_unix_exporter = false;
        std::vector<std::string> http_targets;
        std::vector<std::string> forward_to;
        int64_t next_run_ms = 0;
    };

    std::mutex cfg_mutex_;
    tiny_agent::LinuxMetricsCollector linux_collector_;
    std::vector<ScrapeJob> scrape_jobs_;
    std::map<std::string, RelabelNode> relabel_nodes_;
    std::map<std::string, RemoteWriteTarget> remote_writes_;
    bool has_unix_exporter_ = false;
    std::string hostname_;
    std::string listen_addr_;

    std::mutex cache_mutex_;
    std::vector<tiny_agent::MetricFamily> last_families_;

    std::unique_ptr<httplib::Server> http_server_;
    std::jthread http_thread_;

    void start_http_server(const std::string& addr);
    void stop_http_server();

    void execute_scrape_job(const ScrapeJob& job);
    void forward_samples(const std::string& target_id, std::vector<tiny_agent::MetricSample> samples);
    std::vector<tiny_agent::MetricSample> apply_relabel(
        const RelabelNode& node, std::vector<tiny_agent::MetricSample> samples);
    bool push_remote_write(
        const RemoteWriteEndpoint& ep, const std::vector<tiny_agent::MetricSample>& samples);
};
