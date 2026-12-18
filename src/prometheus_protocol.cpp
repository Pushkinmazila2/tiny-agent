#include "prometheus_protocol.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <snappy.h>
#include <sstream>

namespace tiny_agent {

namespace {

void append_escaped_label_value(std::string& out, std::string_view v) {
    for (char c : v) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '"':  out += "\\\""; break;
            case '\n': out += "\\n"; break;
            default:   out.push_back(c); break;
        }
    }
}

void append_escaped_help(std::string& out, std::string_view v) {
    for (char c : v) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            default:   out.push_back(c); break;
        }
    }
}

const char* type_to_str(MetricType t) {
    switch (t) {
        case MetricType::Gauge: return "gauge";
        case MetricType::Counter: return "counter";
        case MetricType::Untyped: return "untyped";
    }
    return "untyped";
}

std::string format_double(double v) {
    if (std::isnan(v)) return "NaN";
    if (std::isinf(v)) return (v > 0) ? "+Inf" : "-Inf";
    std::ostringstream oss;
    oss << std::setprecision(15) << v;
    return oss.str();
}

// --- Minimal Protobuf wire-format helpers ---
// Wire types: 0 = varint, 1 = 64-bit, 2 = length-delimited
inline void pb_write_varint(std::string& buf, uint64_t val) {
    while (val >= 0x80) {
        buf.push_back(static_cast<char>((val & 0x7F) | 0x80));
        val >>= 7;
    }
    buf.push_back(static_cast<char>(val));
}

inline void pb_write_tag(std::string& buf, uint32_t field_number, uint8_t wire_type) {
    pb_write_varint(buf, (static_cast<uint64_t>(field_number) << 3) | wire_type);
}

inline void pb_write_string(std::string& buf, uint32_t field_number, std::string_view s) {
    pb_write_tag(buf, field_number, 2);
    pb_write_varint(buf, s.size());
    buf.append(s.data(), s.size());
}

inline void pb_write_double(std::string& buf, uint32_t field_number, double d) {
    pb_write_tag(buf, field_number, 1);
    uint64_t bits = 0;
    static_assert(sizeof(double) == sizeof(uint64_t));
    std::memcpy(&bits, &d, sizeof(bits));
    for (int i = 0; i < 8; ++i) {
        buf.push_back(static_cast<char>((bits >> (i * 8)) & 0xFF));
    }
}

inline void pb_write_int64(std::string& buf, uint32_t field_number, int64_t v) {
    pb_write_tag(buf, field_number, 0);
    pb_write_varint(buf, static_cast<uint64_t>(v));
}

inline void pb_write_bytes_field(std::string& buf, uint32_t field_number, const std::string& msg) {
    pb_write_tag(buf, field_number, 2);
    pb_write_varint(buf, msg.size());
    buf.append(msg);
}

} // namespace

std::string PrometheusProtocol::encode_exposition(const std::vector<MetricFamily>& families) {
    std::string out;
    out.reserve(families.size() * 256);

    for (const auto& fam : families) {
        if (fam.samples.empty()) continue;

        if (!fam.help.empty()) {
            out += "# HELP ";
            out += fam.name;
            out += ' ';
            append_escaped_help(out, fam.help);
            out += '\n';
        }
        out += "# TYPE ";
        out += fam.name;
        out += ' ';
        out += type_to_str(fam.type);
        out += '\n';

        for (const auto& s : fam.samples) {
            out += s.name.empty() ? fam.name : s.name;
            if (!s.labels.empty()) {
                out += '{';
                for (size_t i = 0; i < s.labels.size(); ++i) {
                    if (i > 0) out += ',';
                    out += s.labels[i].name;
                    out += "=\"";
                    append_escaped_label_value(out, s.labels[i].value);
                    out += '"';
                }
                out += '}';
            }
            out += ' ';
            out += format_double(s.value);
            out += '\n';
        }
    }
    return out;
}

std::vector<MetricSample> PrometheusProtocol::parse_exposition(std::string_view body, int64_t timestamp_ms) {
    std::vector<MetricSample> samples;
    size_t pos = 0;
    while (pos < body.size()) {
        size_t eol = body.find('\n', pos);
        if (eol == std::string_view::npos) eol = body.size();
        std::string_view line = body.substr(pos, eol - pos);
        pos = eol + 1;

        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
            line.remove_suffix(1);
        }
        while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) {
            line.remove_prefix(1);
        }
        if (line.empty() || line.front() == '#') continue;

        size_t i = 0;
        while (i < line.size() && line[i] != '{' && line[i] != ' ' && line[i] != '\t') {
            ++i;
        }
        if (i == 0) continue;

        MetricSample sample;
        sample.name = std::string(line.substr(0, i));
        sample.timestamp_ms = timestamp_ms;

        if (i < line.size() && line[i] == '{') {
            ++i;
            while (i < line.size() && line[i] != '}') {
                while (i < line.size() && (line[i] == ' ' || line[i] == ',')) ++i;
                if (i >= line.size() || line[i] == '}') break;

                size_t kstart = i;
                while (i < line.size() && line[i] != '=' && line[i] != '}') ++i;
                std::string k(line.substr(kstart, i - kstart));
                if (i < line.size() && line[i] == '=') ++i;
                if (i < line.size() && line[i] == '"') {
                    ++i;
                    std::string val;
                    while (i < line.size() && line[i] != '"') {
                        if (line[i] == '\\' && i + 1 < line.size()) {
                            ++i;
                            if (line[i] == 'n') val.push_back('\n');
                            else val.push_back(line[i]);
                        } else {
                            val.push_back(line[i]);
                        }
                        ++i;
                    }
                    if (i < line.size() && line[i] == '"') ++i;
                    if (!k.empty()) {
                        sample.labels.push_back({std::move(k), std::move(val)});
                    }
                }
            }
            if (i < line.size() && line[i] == '}') ++i;
        }

        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
        if (i >= line.size()) continue;
        size_t vstart = i;
        while (i < line.size() && line[i] != ' ' && line[i] != '\t') ++i;
        try {
            sample.value = std::stod(std::string(line.substr(vstart, i - vstart)));
        } catch (...) {
            continue;
        }
        samples.push_back(std::move(sample));
    }
    return samples;
}

std::string PrometheusProtocol::encode_remote_write_raw(const std::vector<MetricSample>& samples) {
    std::string write_req;
    write_req.reserve(samples.size() * 64);

    std::string ts_buf;
    std::string lbl_buf;
    std::string smp_buf;

    for (const auto& s : samples) {
        ts_buf.clear();

        // Prometheus remote_write requires labels sorted lexicographically by name,
        // including __name__.
        std::vector<MetricLabel> all_labels;
        all_labels.reserve(s.labels.size() + 1);
        all_labels.push_back({"__name__", s.name});
        for (const auto& l : s.labels) {
            if (!l.name.empty() && l.name != "__name__" && !l.value.empty()) {
                all_labels.push_back(l);
            }
        }
        std::sort(all_labels.begin(), all_labels.end(),
                  [](const MetricLabel& a, const MetricLabel& b) { return a.name < b.name; });

        for (const auto& l : all_labels) {
            lbl_buf.clear();
            pb_write_string(lbl_buf, 1, l.name);
            pb_write_string(lbl_buf, 2, l.value);
            pb_write_bytes_field(ts_buf, 1, lbl_buf);
        }

        smp_buf.clear();
        pb_write_double(smp_buf, 1, s.value);
        pb_write_int64(smp_buf, 2, s.timestamp_ms);
        pb_write_bytes_field(ts_buf, 2, smp_buf);

        pb_write_bytes_field(write_req, 1, ts_buf);
    }

    return write_req;
}

std::string PrometheusProtocol::encode_remote_write_snappy(const std::vector<MetricSample>& samples) {
    std::string raw = encode_remote_write_raw(samples);
    std::string compressed;
    snappy::Compress(raw.data(), raw.size(), &compressed);
    return compressed;
}

} // namespace tiny_agent
