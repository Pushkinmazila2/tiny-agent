#include "linux_metrics.hpp"

#include <chrono>
#include <fstream>
#include <set>
#include <sstream>
#include <sys/statvfs.h>
#include <unistd.h>
#include <unordered_map>

namespace tiny_agent {

int64_t LinuxMetricsCollector::now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::vector<MetricFamily> LinuxMetricsCollector::collect(int64_t timestamp_ms) const {
    if (timestamp_ms == 0) timestamp_ms = now_ms();
    std::vector<MetricFamily> families;
    families.reserve(24);

    if (cfg_.loadavg) collect_loadavg(families, timestamp_ms);
    if (cfg_.uptime) collect_uptime(families, timestamp_ms);
    if (cfg_.meminfo) collect_meminfo(families, timestamp_ms);
    if (cfg_.cpu) collect_cpu(families, timestamp_ms);
    if (cfg_.netdev) collect_netdev(families, timestamp_ms);
    if (cfg_.filesystem) collect_filesystem(families, timestamp_ms);

    return families;
}

void LinuxMetricsCollector::collect_loadavg(std::vector<MetricFamily>& out, int64_t ts) const {
    std::ifstream f(cfg_.proc_path + "/loadavg");
    double l1 = 0, l5 = 0, l15 = 0;
    if (!(f >> l1 >> l5 >> l15)) return;

    out.push_back({"node_load1", "1m load average.", MetricType::Gauge,
                   {{"node_load1", {}, l1, ts}}});
    out.push_back({"node_load5", "5m load average.", MetricType::Gauge,
                   {{"node_load5", {}, l5, ts}}});
    out.push_back({"node_load15", "15m load average.", MetricType::Gauge,
                   {{"node_load15", {}, l15, ts}}});
}

void LinuxMetricsCollector::collect_uptime(std::vector<MetricFamily>& out, int64_t ts) const {
    std::ifstream f(cfg_.proc_path + "/uptime");
    double up = 0;
    if (!(f >> up)) return;
    out.push_back({"node_uptime_seconds", "System uptime in seconds.", MetricType::Gauge,
                   {{"node_uptime_seconds", {}, up, ts}}});
}

void LinuxMetricsCollector::collect_meminfo(std::vector<MetricFamily>& out, int64_t ts) const {
    std::ifstream f(cfg_.proc_path + "/meminfo");
    if (!f) return;

    static const std::unordered_map<std::string, std::string> kKeys = {
        {"MemTotal:", "node_memory_MemTotal_bytes"},
        {"MemFree:", "node_memory_MemFree_bytes"},
        {"MemAvailable:", "node_memory_MemAvailable_bytes"},
        {"Buffers:", "node_memory_Buffers_bytes"},
        {"Cached:", "node_memory_Cached_bytes"},
        {"SwapTotal:", "node_memory_SwapTotal_bytes"},
        {"SwapFree:", "node_memory_SwapFree_bytes"},
    };

    std::string line;
    while (std::getline(f, line)) {
        std::istringstream iss(line);
        std::string key, unit;
        double val = 0;
        if (!(iss >> key >> val)) continue;
        auto it = kKeys.find(key);
        if (it == kKeys.end()) continue;
        if (iss >> unit && unit == "kB") {
            val *= 1024.0;
        }
        out.push_back({it->second, "Memory information field " + key, MetricType::Gauge,
                       {{it->second, {}, val, ts}}});
    }
}

void LinuxMetricsCollector::collect_cpu(std::vector<MetricFamily>& out, int64_t ts) const {
    std::ifstream f(cfg_.proc_path + "/stat");
    if (!f) return;

    long clk_tck = sysconf(_SC_CLK_TCK);
    if (clk_tck <= 0) clk_tck = 100;
    double sec_per_tick = 1.0 / static_cast<double>(clk_tck);

    MetricFamily fam{"node_cpu_seconds_total",
                     "Seconds the CPUs spent in each mode.",
                     MetricType::Counter,
                     {}};

    static const char* kModes[] = {"user", "nice", "system", "idle", "iowait", "irq", "softirq", "steal"};

    std::string line;
    while (std::getline(f, line)) {
        if (line.rfind("cpu", 0) != 0) continue;
        // Skip aggregate "cpu " line; emit per-core "cpu0", "cpu1", ...
        if (line.size() > 3 && line[3] == ' ') continue;

        std::istringstream iss(line);
        std::string cpu_name;
        iss >> cpu_name;

        for (int m = 0; m < 8; ++m) {
            uint64_t ticks = 0;
            if (!(iss >> ticks)) break;
            fam.samples.push_back({
                "node_cpu_seconds_total",
                {{"cpu", cpu_name}, {"mode", kModes[m]}},
                static_cast<double>(ticks) * sec_per_tick,
                ts
            });
        }
    }

    if (!fam.samples.empty()) out.push_back(std::move(fam));
}

void LinuxMetricsCollector::collect_netdev(std::vector<MetricFamily>& out, int64_t ts) const {
    std::ifstream f(cfg_.proc_path + "/net/dev");
    if (!f) return;

    MetricFamily rx_bytes{"node_network_receive_bytes_total", "Network device statistic receive_bytes.", MetricType::Counter, {}};
    MetricFamily rx_pkts{"node_network_receive_packets_total", "Network device statistic receive_packets.", MetricType::Counter, {}};
    MetricFamily rx_errs{"node_network_receive_errs_total", "Network device statistic receive_errs.", MetricType::Counter, {}};
    MetricFamily tx_bytes{"node_network_transmit_bytes_total", "Network device statistic transmit_bytes.", MetricType::Counter, {}};
    MetricFamily tx_pkts{"node_network_transmit_packets_total", "Network device statistic transmit_packets.", MetricType::Counter, {}};
    MetricFamily tx_errs{"node_network_transmit_errs_total", "Network device statistic transmit_errs.", MetricType::Counter, {}};

    std::string line;
    // Skip 2 header lines
    std::getline(f, line);
    std::getline(f, line);

    while (std::getline(f, line)) {
        auto colon = line.find(':');
        if (colon == std::string::npos) continue;

        std::string dev = line.substr(0, colon);
        size_t first = dev.find_first_not_of(" \t");
        if (first == std::string::npos) continue;
        dev = dev.substr(first);

        std::istringstream iss(line.substr(colon + 1));
        uint64_t rb = 0, rp = 0, re = 0, rd = 0, rf = 0, rfr = 0, rc = 0, rm = 0;
        uint64_t tb = 0, tp = 0, te = 0;
        if (!(iss >> rb >> rp >> re >> rd >> rf >> rfr >> rc >> rm >> tb >> tp >> te)) continue;

        std::vector<MetricLabel> lbl = {{"device", dev}};
        rx_bytes.samples.push_back({rx_bytes.name, lbl, static_cast<double>(rb), ts});
        rx_pkts.samples.push_back({rx_pkts.name, lbl, static_cast<double>(rp), ts});
        rx_errs.samples.push_back({rx_errs.name, lbl, static_cast<double>(re), ts});
        tx_bytes.samples.push_back({tx_bytes.name, lbl, static_cast<double>(tb), ts});
        tx_pkts.samples.push_back({tx_pkts.name, lbl, static_cast<double>(tp), ts});
        tx_errs.samples.push_back({tx_errs.name, lbl, static_cast<double>(te), ts});
    }

    if (!rx_bytes.samples.empty()) {
        out.push_back(std::move(rx_bytes));
        out.push_back(std::move(rx_pkts));
        out.push_back(std::move(rx_errs));
        out.push_back(std::move(tx_bytes));
        out.push_back(std::move(tx_pkts));
        out.push_back(std::move(tx_errs));
    }
}

void LinuxMetricsCollector::collect_filesystem(std::vector<MetricFamily>& out, int64_t ts) const {
    std::ifstream f(cfg_.proc_path + "/mounts");
    if (!f) return;

    static const std::set<std::string> kIgnoredFs = {
        "proc", "sysfs", "devtmpfs", "devpts", "tmpfs", "cgroup", "cgroup2",
        "pstore", "securityfs", "debugfs", "tracefs", "configfs", "fusectl",
        "mqueue", "hugetlbfs", "autofs", "rpc_pipefs", "binfmt_misc", "nsfs",
        "ramfs", "squashfs"
    };

    MetricFamily sz{"node_filesystem_size_bytes", "Filesystem size in bytes.", MetricType::Gauge, {}};
    MetricFamily fr{"node_filesystem_free_bytes", "Filesystem free space in bytes.", MetricType::Gauge, {}};
    MetricFamily av{"node_filesystem_avail_bytes", "Filesystem space available to non-root users in bytes.", MetricType::Gauge, {}};

    std::set<std::string> seen_mounts;
    std::string line;
    while (std::getline(f, line)) {
        std::istringstream iss(line);
        std::string dev, mnt, fstype;
        if (!(iss >> dev >> mnt >> fstype)) continue;
        if (kIgnoredFs.count(fstype)) continue;
        if (!seen_mounts.insert(mnt).second) continue;

        struct statvfs st {};
        if (statvfs(mnt.c_str(), &st) != 0) continue;
        if (st.f_blocks == 0) continue;

        double total = static_cast<double>(st.f_blocks) * static_cast<double>(st.f_frsize);
        double free_b = static_cast<double>(st.f_bfree) * static_cast<double>(st.f_frsize);
        double avail = static_cast<double>(st.f_bavail) * static_cast<double>(st.f_frsize);

        std::vector<MetricLabel> lbl = {
            {"device", dev},
            {"fstype", fstype},
            {"mountpoint", mnt}
        };
        sz.samples.push_back({sz.name, lbl, total, ts});
        fr.samples.push_back({fr.name, lbl, free_b, ts});
        av.samples.push_back({av.name, lbl, avail, ts});
    }

    if (!sz.samples.empty()) {
        out.push_back(std::move(sz));
        out.push_back(std::move(fr));
        out.push_back(std::move(av));
    }
}

} // namespace tiny_agent
