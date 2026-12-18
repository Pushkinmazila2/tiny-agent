#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace tiny_agent {

struct RiverParseError : public std::runtime_error {
    size_t line;
    size_t column;
    RiverParseError(const std::string& msg, size_t line, size_t col)
        : std::runtime_error(msg + " (line " + std::to_string(line) + ", col " + std::to_string(col) + ")"),
          line(line),
          column(col) {}
};

struct RiverRef {
    std::vector<std::string> parts;

    std::string full_name() const;
    // Returns component id without trailing property (e.g. "prometheus.exporter.unix.node")
    std::string component_id() const;
    // Returns trailing property (e.g. "targets" or "receiver")
    std::string property() const;
    bool operator==(const RiverRef& o) const = default;
};

struct RiverValue;
using RiverArray = std::vector<RiverValue>;
using RiverObject = std::map<std::string, RiverValue>;

struct RiverValue {
    using Variant = std::variant<
        std::monostate,
        bool,
        int64_t,
        double,
        std::string,
        RiverRef,
        RiverArray,
        RiverObject
    >;

    Variant data;

    bool is_null() const { return std::holds_alternative<std::monostate>(data); }
    bool is_bool() const { return std::holds_alternative<bool>(data); }
    bool is_int() const { return std::holds_alternative<int64_t>(data); }
    bool is_double() const { return std::holds_alternative<double>(data); }
    bool is_string() const { return std::holds_alternative<std::string>(data); }
    bool is_ref() const { return std::holds_alternative<RiverRef>(data); }
    bool is_array() const { return std::holds_alternative<RiverArray>(data); }
    bool is_object() const { return std::holds_alternative<RiverObject>(data); }

    std::optional<std::string> as_string() const;
    std::optional<int64_t> as_int() const;
    std::optional<double> as_double() const;
    std::optional<bool> as_bool() const;
    const RiverRef* as_ref() const { return std::get_if<RiverRef>(&data); }
    const RiverArray* as_array() const { return std::get_if<RiverArray>(&data); }
    const RiverObject* as_object() const { return std::get_if<RiverObject>(&data); }

    bool operator==(const RiverValue& o) const = default;
};

struct RiverBlock {
    std::string type;   // e.g. "prometheus.scrape" or "endpoint"
    std::string label;  // e.g. "system" or ""
    std::map<std::string, RiverValue> attributes;
    std::vector<RiverBlock> children;

    std::string id() const {
        return label.empty() ? type : (type + "." + label);
    }

    const RiverValue* get_attr(const std::string& key) const;
    std::string get_string(const std::string& key, const std::string& def = "") const;
    int64_t get_int(const std::string& key, int64_t def = 0) const;
    bool get_bool(const std::string& key, bool def = false) const;
    // Parses durations like "15s", "500ms", "1m", "1h" into milliseconds
    int64_t get_duration_ms(const std::string& key, int64_t def_ms) const;
    std::vector<const RiverBlock*> find_children(const std::string& child_type) const;

    bool operator==(const RiverBlock& o) const = default;
};

struct RiverDocument {
    std::vector<RiverBlock> blocks;
    bool operator==(const RiverDocument& o) const = default;
};

class RiverParser {
public:
    static RiverDocument parse(std::string_view input);
    static int64_t parse_duration_ms(std::string_view s, int64_t def_ms);
};

class RiverMerger {
public:
    // Merges documents sorted by ascending priority.
    // Blocks with identical (type, label) are overridden by higher-priority documents.
    static RiverDocument merge(std::vector<std::pair<int, RiverDocument>> prioritized_docs);
};

struct ResolvedGraph {
    bool has_metrics = false;
    bool has_logs = false;
    bool has_traces = false;

    std::map<std::string, RiverBlock> components;
    std::vector<std::string> errors;

    bool ok() const { return errors.empty(); }
};

class GraphResolver {
public:
    static ResolvedGraph resolve(const RiverDocument& doc);
};

} // namespace tiny_agent
