#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace tiny_agent {

enum class MetricType {
    Gauge,
    Counter,
    Untyped
};

struct MetricLabel {
    std::string name;
    std::string value;
};

struct MetricSample {
    std::string name;
    std::vector<MetricLabel> labels; // Excluding __name__
    double value = 0.0;
    int64_t timestamp_ms = 0;
};

struct MetricFamily {
    std::string name;
    std::string help;
    MetricType type = MetricType::Untyped;
    std::vector<MetricSample> samples;
};

class PrometheusProtocol {
public:
    // Formats MetricFamily list into Prometheus text exposition format (for /metrics)
    static std::string encode_exposition(const std::vector<MetricFamily>& families);

    // Parses Prometheus text exposition format into samples (for scraping HTTP targets)
    static std::vector<MetricSample> parse_exposition(std::string_view body, int64_t timestamp_ms);

    // Encodes samples into raw Prometheus WriteRequest protobuf bytes
    static std::string encode_remote_write_raw(const std::vector<MetricSample>& samples);

    // Encodes and Snappy-compresses samples for Prometheus remote_write HTTP POST
    static std::string encode_remote_write_snappy(const std::vector<MetricSample>& samples);
};

} // namespace tiny_agent
