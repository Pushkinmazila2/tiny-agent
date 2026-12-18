#include "config_engine.hpp"
#include "linux_metrics.hpp"
#include "metrics_module.hpp"
#include "prometheus_protocol.hpp"
#include "river_parser.hpp"

#undef NDEBUG
#include <cassert>
#include <chrono>
#include <httplib.h>
#include <iostream>
#include <snappy.h>
#include <thread>

using namespace tiny_agent;

void test_river_parser_and_merger() {
    const std::string cfg1 = R"river(
// Base config
prometheus.exporter.unix "node" { }

prometheus.scrape "system" {
  targets         = prometheus.exporter.unix.node.targets
  forward_to      = [prometheus.relabel.filter.receiver]
  scrape_interval = "15s"
}

prometheus.relabel "filter" {
  forward_to = [prometheus.remote_write.default.receiver]
  rule {
    action        = "replace"
    source_labels = ["__name__"]
    regex         = "(node_.*)"
    target_label  = "env"
    replacement   = "prod"
  }
}

prometheus.remote_write "default" {
  endpoint {
    url = "http://localhost:9090/api/v1/write"
    basic_auth {
      username = "u1"
      password = "p1"
    }
  }
}
)river";

    const std::string cfg2 = R"(
prometheus.remote_write "default" {
  endpoint {
    url = "http://victoria-metrics:8428/api/v1/write"
  }
}
)";

    auto doc1 = RiverParser::parse(cfg1);
    auto doc2 = RiverParser::parse(cfg2);

    auto merged = RiverMerger::merge({{20, doc2}, {10, doc1}});
    auto graph = GraphResolver::resolve(merged);

    assert(graph.ok());
    assert(graph.has_metrics);
    assert(!graph.has_logs);

    auto it = graph.components.find("prometheus.remote_write.default");
    assert(it != graph.components.end());
    auto eps = it->second.find_children("endpoint");
    assert(eps.size() == 1);
    assert(eps[0]->get_string("url") == "http://victoria-metrics:8428/api/v1/write");

    // Broken reference check
    auto bad_doc = RiverParser::parse(R"(
prometheus.scrape "bad" {
  targets = prometheus.exporter.unix.missing.targets
}
)");
    auto bad_graph = GraphResolver::resolve(bad_doc);
    assert(!bad_graph.ok());
    assert(bad_graph.errors.size() == 1);

    std::cout << "[PASS] test_river_parser_and_merger\n";
}

void test_prometheus_protocol() {
    std::vector<MetricFamily> fams = {
        {
            "test_gauge",
            "A test gauge.",
            MetricType::Gauge,
            {{"test_gauge", {{"host", "node1"}, {"env", "prod"}}, 42.5, 1700000000000LL}}
        }
    };

    std::string text = PrometheusProtocol::encode_exposition(fams);
    assert(text.find("# HELP test_gauge A test gauge.") != std::string::npos);
    assert(text.find("# TYPE test_gauge gauge") != std::string::npos);
    assert(text.find("test_gauge{host=\"node1\",env=\"prod\"} 42.5") != std::string::npos);

    auto parsed = PrometheusProtocol::parse_exposition(text, 1700000000000LL);
    assert(parsed.size() == 1);
    assert(parsed[0].name == "test_gauge");
    assert(parsed[0].value == 42.5);
    assert(parsed[0].labels.size() == 2);

    std::string raw = PrometheusProtocol::encode_remote_write_raw(parsed);
    std::string compressed = PrometheusProtocol::encode_remote_write_snappy(parsed);
    assert(!raw.empty());
    assert(!compressed.empty());

    std::string uncompressed;
    assert(snappy::Uncompress(compressed.data(), compressed.size(), &uncompressed));
    assert(uncompressed == raw);

    std::cout << "[PASS] test_prometheus_protocol\n";
}

void test_linux_metrics_collector() {
    LinuxMetricsCollector collector;
    auto fams = collector.collect();
    assert(!fams.empty());

    bool has_load = false;
    bool has_mem = false;
    bool has_cpu = false;
    for (const auto& f : fams) {
        if (f.name == "node_load1") has_load = true;
        if (f.name == "node_memory_MemTotal_bytes") has_mem = true;
        if (f.name == "node_cpu_seconds_total") has_cpu = true;
    }
    assert(has_load);
    assert(has_mem);
    assert(has_cpu);

    std::cout << "[PASS] test_linux_metrics_collector\n";
}

void test_end_to_end_pull_and_remote_write() {
    // 1. Start mock Prometheus remote_write receiver
    httplib::Server mock_prom;
    std::atomic<bool> received_write{false};
    std::string received_encoding;
    size_t received_uncompressed_size = 0;

    mock_prom.Post("/api/v1/write", [&](const httplib::Request& req, httplib::Response& res) {
        received_encoding = req.get_header_value("Content-Encoding");
        std::string uncompressed;
        if (snappy::Uncompress(req.body.data(), req.body.size(), &uncompressed)) {
            received_uncompressed_size = uncompressed.size();
            received_write.store(true);
            res.status = 200;
        } else {
            res.status = 400;
        }
    });

    int mock_port = mock_prom.bind_to_any_port("127.0.0.1");
    assert(mock_port > 0);
    std::jthread mock_thread([&](std::stop_token) {
        mock_prom.listen_after_bind();
    });

    // 2. Configure MetricsModule via .alloy
    std::string alloy_cfg = R"(
prometheus.exporter.unix "node" { }

prometheus.scrape "system" {
  targets         = prometheus.exporter.unix.node.targets
  forward_to      = [prometheus.remote_write.default.receiver]
  scrape_interval = "5s"
}

prometheus.remote_write "default" {
  endpoint {
    url = "http://127.0.0.1:)" + std::to_string(mock_port) + R"(/api/v1/write"
  }
}
)";
    auto doc = RiverParser::parse(alloy_cfg);
    auto graph = GraphResolver::resolve(doc);
    assert(graph.ok());

    // Pick a free port for pull /metrics by binding and releasing, or use 19100
    MetricsModule mod;
    mod.configure(graph, "127.0.0.1:19100");
    std::this_thread::sleep_for(std::chrono::milliseconds(150));

    // 3. Test Push (remote_write)
    mod.run_once_for_test();
    assert(received_write.load());
    assert(received_encoding == "snappy");
    assert(received_uncompressed_size > 50);

    // 4. Test Pull (/metrics)
    httplib::Client pull_cli("127.0.0.1", 19100);
    auto pull_res = pull_cli.Get("/metrics");
    assert(pull_res && pull_res->status == 200);
    assert(pull_res->body.find("node_load1") != std::string::npos);
    assert(pull_res->body.find("node_memory_MemTotal_bytes") != std::string::npos);

    auto health_res = pull_cli.Get("/healthz");
    assert(health_res && health_res->status == 200);

    mock_prom.stop();
    std::cout << "[PASS] test_end_to_end_pull_and_remote_write\n";
}

int main() {
    test_river_parser_and_merger();
    test_prometheus_protocol();
    test_linux_metrics_collector();
    test_end_to_end_pull_and_remote_write();
    std::cout << "All tests passed!\n";
    return 0;
}
