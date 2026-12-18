#include "metrics_module.hpp"

#include <algorithm>
#include <chrono>
#include <httplib.h>
#include <iostream>
#include <regex>
#include <unistd.h>

namespace {

std::pair<std::string, std::string> split_url(const std::string& url) {
    auto scheme_pos = url.find("://");
    size_t search_from = (scheme_pos == std::string::npos) ? 0 : scheme_pos + 3;
    auto slash_pos = url.find('/', search_from);
    if (slash_pos == std::string::npos) {
        return {url, "/"};
    }
    return {url.substr(0, slash_pos), url.substr(slash_pos)};
}

std::pair<std::string, int> parse_listen_addr(const std::string& addr) {
    if (addr.empty()) return {"", 0};
    auto colon = addr.rfind(':');
    if (colon == std::string::npos) {
        return {"0.0.0.0", std::stoi(addr)};
    }
    std::string host = addr.substr(0, colon);
    if (host.empty()) host = "0.0.0.0";
    int port = std::stoi(addr.substr(colon + 1));
    return {host, port};
}

std::vector<std::string> extract_forward_to(const tiny_agent::RiverBlock& blk) {
    std::vector<std::string> out;
    if (auto* v = blk.get_attr("forward_to")) {
        if (auto* arr = v->as_array()) {
            for (const auto& item : *arr) {
                if (auto* ref = item.as_ref()) {
                    out.push_back(ref->component_id());
                }
            }
        }
    }
    return out;
}

std::string get_label_value(const tiny_agent::MetricSample& s, const std::string& name) {
    if (name == "__name__") return s.name;
    for (const auto& l : s.labels) {
        if (l.name == name) return l.value;
    }
    return "";
}

void set_label_value(tiny_agent::MetricSample& s, const std::string& name, const std::string& value) {
    if (name == "__name__") {
        s.name = value;
        return;
    }
    for (auto& l : s.labels) {
        if (l.name == name) {
            l.value = value;
            return;
        }
    }
    if (!value.empty()) {
        s.labels.push_back({name, value});
    }
}

} // namespace

MetricsModule::MetricsModule() {
    char buf[256] = {0};
    if (gethostname(buf, sizeof(buf) - 1) == 0) {
        hostname_ = buf;
    } else {
        hostname_ = "localhost";
    }
}

MetricsModule::~MetricsModule() {
    stop();
    stop_http_server();
}

void MetricsModule::configure(const tiny_agent::ResolvedGraph& graph, const std::string& listen_addr) {
    std::vector<ScrapeJob> new_jobs;
    std::map<std::string, RelabelNode> new_relabels;
    std::map<std::string, RemoteWriteTarget> new_rws;
    bool new_has_unix = false;
    std::string effective_listen = listen_addr;

    for (const auto& [id, blk] : graph.components) {
        if (blk.type == "prometheus.exporter.unix") {
            new_has_unix = true;
        } else if (blk.type == "prometheus.remote_write") {
            RemoteWriteTarget rw;
            rw.id = id;
            for (const auto* ep_blk : blk.find_children("endpoint")) {
                RemoteWriteEndpoint ep;
                ep.url = ep_blk->get_string("url");
                ep.bearer_token = ep_blk->get_string("bearer_token");
                for (const auto* ba : ep_blk->find_children("basic_auth")) {
                    ep.basic_user = ba->get_string("username");
                    ep.basic_pass = ba->get_string("password");
                }
                if (!ep.url.empty()) {
                    rw.endpoints.push_back(std::move(ep));
                }
            }
            new_rws[id] = std::move(rw);
        } else if (blk.type == "prometheus.relabel") {
            RelabelNode rn;
            rn.id = id;
            rn.forward_to = extract_forward_to(blk);
            for (const auto* rblk : blk.find_children("rule")) {
                RelabelRule rule;
                rule.action = rblk->get_string("action", "replace");
                rule.regex = rblk->get_string("regex", ".*");
                rule.target_label = rblk->get_string("target_label");
                rule.replacement = rblk->get_string("replacement", "$1");
                if (auto* sl = rblk->get_attr("source_labels")) {
                    if (auto* arr = sl->as_array()) {
                        for (const auto& item : *arr) {
                            if (auto s = item.as_string()) rule.source_labels.push_back(*s);
                        }
                    }
                }
                rn.rules.push_back(std::move(rule));
            }
            new_relabels[id] = std::move(rn);
        } else if (blk.type == "prometheus.scrape") {
            ScrapeJob job;
            job.id = id;
            job.job_name = blk.get_string("job_name", id);
            job.interval_ms = blk.get_duration_ms("scrape_interval", 15000);
            job.forward_to = extract_forward_to(blk);

            if (auto* tv = blk.get_attr("targets")) {
                auto handle_target = [&](const tiny_agent::RiverValue& item) {
                    if (auto* ref = item.as_ref()) {
                        if (ref->component_id().rfind("prometheus.exporter.unix.", 0) == 0) {
                            job.scrape_unix_exporter = true;
                        }
                    } else if (auto s = item.as_string()) {
                        job.http_targets.push_back(*s);
                    } else if (auto* obj = item.as_object()) {
                        auto it = obj->find("__address__");
                        if (it != obj->end()) {
                            if (auto addr = it->second.as_string()) {
                                std::string url = *addr;
                                if (url.find("://") == std::string::npos) {
                                    url = "http://" + url + "/metrics";
                                }
                                job.http_targets.push_back(std::move(url));
                            }
                        }
                    }
                };

                if (auto* arr = tv->as_array()) {
                    for (const auto& item : *arr) handle_target(item);
                } else {
                    handle_target(*tv);
                }
            }
            new_jobs.push_back(std::move(job));
        } else if (blk.type == "tiny_agent.http" && effective_listen.empty()) {
            effective_listen = blk.get_string("listen", "");
        }
    }

    bool restart_http = false;
    {
        std::lock_guard<std::mutex> lock(cfg_mutex_);
        scrape_jobs_ = std::move(new_jobs);
        relabel_nodes_ = std::move(new_relabels);
        remote_writes_ = std::move(new_rws);
        has_unix_exporter_ = new_has_unix;
        if (effective_listen != listen_addr_) {
            listen_addr_ = effective_listen;
            restart_http = true;
        }
    }

    if (restart_http) {
        stop_http_server();
        if (!effective_listen.empty()) {
            start_http_server(effective_listen);
        }
    }
}

void MetricsModule::start_http_server(const std::string& addr) {
    auto [host, port] = parse_listen_addr(addr);
    if (port <= 0) return;

    http_server_ = std::make_unique<httplib::Server>();
    http_server_->Get("/metrics", [this](const httplib::Request&, httplib::Response& res) {
        res.set_content(render_metrics_exposition(), "text/plain; version=0.0.4; charset=utf-8");
    });
    http_server_->Get("/healthz", [](const httplib::Request&, httplib::Response& res) {
        res.set_content("ok\n", "text/plain");
    });

    http_thread_ = std::jthread([this, host, port](std::stop_token) {
        std::cout << "[Metrics] HTTP /metrics listening on " << host << ":" << port << "\n";
        http_server_->listen(host, port);
    });
}

void MetricsModule::stop_http_server() {
    if (http_server_) {
        http_server_->stop();
    }
    if (http_thread_.joinable()) {
        http_thread_.join();
    }
    http_server_.reset();
}

std::string MetricsModule::render_metrics_exposition() {
    bool collect_unix = false;
    {
        std::lock_guard<std::mutex> lock(cfg_mutex_);
        collect_unix = has_unix_exporter_ || scrape_jobs_.empty();
    }
    if (collect_unix) {
        auto families = linux_collector_.collect();
        {
            std::lock_guard<std::mutex> lock(cache_mutex_);
            last_families_ = families;
        }
        return tiny_agent::PrometheusProtocol::encode_exposition(families);
    }

    std::lock_guard<std::mutex> lock(cache_mutex_);
    return tiny_agent::PrometheusProtocol::encode_exposition(last_families_);
}

void MetricsModule::run_loop(std::stop_token st) {
    std::cout << "[Metrics] Worker loop started\n";
    while (!st.stop_requested()) {
        int64_t now = tiny_agent::LinuxMetricsCollector::now_ms();
        std::vector<ScrapeJob> due_jobs;
        {
            std::lock_guard<std::mutex> lock(cfg_mutex_);
            for (auto& job : scrape_jobs_) {
                if (now >= job.next_run_ms) {
                    due_jobs.push_back(job);
                    job.next_run_ms = now + job.interval_ms;
                }
            }
        }

        for (const auto& job : due_jobs) {
            if (st.stop_requested()) break;
            execute_scrape_job(job);
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    std::cout << "[Metrics] Worker loop stopped\n";
}

void MetricsModule::run_once_for_test() {
    std::vector<ScrapeJob> jobs;
    {
        std::lock_guard<std::mutex> lock(cfg_mutex_);
        jobs = scrape_jobs_;
    }
    for (const auto& job : jobs) {
        execute_scrape_job(job);
    }
}

void MetricsModule::execute_scrape_job(const ScrapeJob& job) {
    int64_t ts = tiny_agent::LinuxMetricsCollector::now_ms();
    std::vector<tiny_agent::MetricSample> samples;

    if (job.scrape_unix_exporter) {
        auto families = linux_collector_.collect(ts);
        {
            std::lock_guard<std::mutex> lock(cache_mutex_);
            last_families_ = families;
        }
        for (auto& fam : families) {
            for (auto& s : fam.samples) {
                samples.push_back(std::move(s));
            }
        }
    }

    for (const auto& url : job.http_targets) {
        auto [base, path] = split_url(url);
        httplib::Client cli(base);
        cli.set_connection_timeout(3, 0);
        cli.set_read_timeout(5, 0);
        if (auto res = cli.Get(path)) {
            if (res->status == 200) {
                auto parsed = tiny_agent::PrometheusProtocol::parse_exposition(res->body, ts);
                samples.insert(samples.end(),
                               std::make_move_iterator(parsed.begin()),
                               std::make_move_iterator(parsed.end()));
            }
        }
    }

    for (auto& s : samples) {
        if (get_label_value(s, "job").empty()) {
            s.labels.push_back({"job", job.job_name});
        }
        if (get_label_value(s, "instance").empty()) {
            s.labels.push_back({"instance", hostname_});
        }
    }

    for (const auto& target_id : job.forward_to) {
        forward_samples(target_id, samples);
    }
}

void MetricsModule::forward_samples(
    const std::string& target_id,
    std::vector<tiny_agent::MetricSample> samples) {

    if (samples.empty()) return;

    std::optional<RelabelNode> relabel;
    std::optional<RemoteWriteTarget> rw;
    {
        std::lock_guard<std::mutex> lock(cfg_mutex_);
        if (auto it = relabel_nodes_.find(target_id); it != relabel_nodes_.end()) {
            relabel = it->second;
        } else if (auto it2 = remote_writes_.find(target_id); it2 != remote_writes_.end()) {
            rw = it2->second;
        }
    }

    if (relabel) {
        auto out = apply_relabel(*relabel, std::move(samples));
        for (const auto& next_id : relabel->forward_to) {
            forward_samples(next_id, out);
        }
    } else if (rw) {
        for (const auto& ep : rw->endpoints) {
            push_remote_write(ep, samples);
        }
    }
}

std::vector<tiny_agent::MetricSample> MetricsModule::apply_relabel(
    const RelabelNode& node,
    std::vector<tiny_agent::MetricSample> samples) {

    for (const auto& rule : node.rules) {
        std::regex re(rule.regex);
        std::vector<tiny_agent::MetricSample> next;
        next.reserve(samples.size());

        for (auto& s : samples) {
            if (rule.action == "labeldrop") {
                std::erase_if(s.labels, [&](const tiny_agent::MetricLabel& l) {
                    return std::regex_match(l.name, re);
                });
                next.push_back(std::move(s));
                continue;
            }

            std::string joined;
            for (size_t i = 0; i < rule.source_labels.size(); ++i) {
                if (i > 0) joined += ';';
                joined += get_label_value(s, rule.source_labels[i]);
            }

            bool matched = std::regex_match(joined, re);
            if (rule.action == "keep") {
                if (matched) next.push_back(std::move(s));
            } else if (rule.action == "drop") {
                if (!matched) next.push_back(std::move(s));
            } else if (rule.action == "replace") {
                if (matched && !rule.target_label.empty()) {
                    std::string val = std::regex_replace(joined, re, rule.replacement);
                    set_label_value(s, rule.target_label, val);
                }
                next.push_back(std::move(s));
            } else {
                next.push_back(std::move(s));
            }
        }
        samples = std::move(next);
    }
    return samples;
}

bool MetricsModule::push_remote_write(
    const RemoteWriteEndpoint& ep,
    const std::vector<tiny_agent::MetricSample>& samples) {

    if (samples.empty() || ep.url.empty()) return false;

    std::string body = tiny_agent::PrometheusProtocol::encode_remote_write_snappy(samples);
    auto [base, path] = split_url(ep.url);

    httplib::Client cli(base);
    cli.set_connection_timeout(5, 0);
    cli.set_read_timeout(10, 0);

    httplib::Headers headers = {
        {"Content-Encoding", "snappy"},
        {"X-Prometheus-Remote-Write-Version", "0.1.0"}
    };
    if (!ep.bearer_token.empty()) {
        headers.emplace("Authorization", "Bearer " + ep.bearer_token);
    }
    if (!ep.basic_user.empty()) {
        cli.set_basic_auth(ep.basic_user, ep.basic_pass);
    }

    auto res = cli.Post(path, headers, body, "application/x-protobuf");
    if (!res || res->status < 200 || res->status >= 300) {
        std::cerr << "[Metrics] remote_write to " << ep.url << " failed"
                  << (res ? (" (HTTP " + std::to_string(res->status) + ")") : " (network error)")
                  << "\n";
        return false;
    }
    return true;
}
