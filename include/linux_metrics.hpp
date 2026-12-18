#pragma once

#include "prometheus_protocol.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace tiny_agent {

struct LinuxCollectorConfig {
    bool cpu = true;
    bool loadavg = true;
    bool meminfo = true;
    bool netdev = true;
    bool filesystem = true;
    bool uptime = true;
    std::string proc_path = "/proc";
};

class LinuxMetricsCollector {
public:
    explicit LinuxMetricsCollector(LinuxCollectorConfig cfg = {}) : cfg_(std::move(cfg)) {}

    std::vector<MetricFamily> collect(int64_t timestamp_ms = 0) const;

    static int64_t now_ms();

private:
    LinuxCollectorConfig cfg_;

    void collect_loadavg(std::vector<MetricFamily>& out, int64_t ts) const;
    void collect_uptime(std::vector<MetricFamily>& out, int64_t ts) const;
    void collect_meminfo(std::vector<MetricFamily>& out, int64_t ts) const;
    void collect_cpu(std::vector<MetricFamily>& out, int64_t ts) const;
    void collect_netdev(std::vector<MetricFamily>& out, int64_t ts) const;
    void collect_filesystem(std::vector<MetricFamily>& out, int64_t ts) const;
};

} // namespace tiny_agent
