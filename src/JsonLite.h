#ifndef JSONLITE_H
#define JSONLITE_H

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace jsonlite {

class Value {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    Value() = default;
    Value(bool b) : m_type(Type::Bool), m_bool(b) {}
    Value(int n) : m_type(Type::Number), m_num(static_cast<double>(n)) {}
    Value(double n) : m_type(Type::Number), m_num(n) {}
    Value(const char *s) : m_type(Type::String), m_str(s ? s : "") {}
    Value(std::string s) : m_type(Type::String), m_str(std::move(s)) {}

    static Value object()
    {
        Value v;
        v.m_type = Type::Object;
        return v;
    }

    static Value array()
    {
        Value v;
        v.m_type = Type::Array;
        return v;
    }

    Type type() const { return m_type; }
    bool isNull() const { return m_type == Type::Null; }
    bool isBool() const { return m_type == Type::Bool; }
    bool isNumber() const { return m_type == Type::Number; }
    bool isString() const { return m_type == Type::String; }
    bool isObject() const { return m_type == Type::Object; }
    bool isArray() const { return m_type == Type::Array; }

    bool asBool(bool def = false) const { return m_type == Type::Bool ? m_bool : def; }
    double asDouble(double def = 0.0) const { return m_type == Type::Number ? m_num : def; }
    int asInt(int def = 0) const
    {
        return m_type == Type::Number ? static_cast<int>(std::lround(m_num)) : def;
    }
    const std::string &asString() const { return m_str; }
    std::string asString(const std::string &def) const
    {
        return m_type == Type::String ? m_str : def;
    }

    const std::map<std::string, Value> &asObject() const { return m_obj; }
    std::map<std::string, Value> &asObject()
    {
        m_type = Type::Object;
        return m_obj;
    }

    bool contains(const std::string &key) const
    {
        return m_type == Type::Object && m_obj.find(key) != m_obj.end();
    }

    const Value &get(const std::string &key) const
    {
        static const Value kNull;
        if (m_type != Type::Object) return kNull;
        auto it = m_obj.find(key);
        return it == m_obj.end() ? kNull : it->second;
    }

    Value &operator[](const std::string &key)
    {
        m_type = Type::Object;
        return m_obj[key];
    }

    void push_back(Value v)
    {
        m_type = Type::Array;
        m_arr.push_back(std::move(v));
    }

    bool operator==(const Value &o) const
    {
        if (m_type != o.m_type) return false;
        switch (m_type) {
        case Type::Null: return true;
        case Type::Bool: return m_bool == o.m_bool;
        case Type::Number: return std::abs(m_num - o.m_num) <= 1e-9;
        case Type::String: return m_str == o.m_str;
        case Type::Array: return m_arr == o.m_arr;
        case Type::Object: return m_obj == o.m_obj;
        }
        return false;
    }
    bool operator!=(const Value &o) const { return !(*this == o); }

    std::string dump(int indent = 0) const
    {
        std::string out;
        writeTo(out, indent);
        return out;
    }

private:
    static void escapeString(const std::string &s, std::string &out)
    {
        out.push_back('"');
        for (unsigned char c : s) {
            switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
            }
        }
        out.push_back('"');
    }

    void writeTo(std::string &out, int indent) const
    {
        switch (m_type) {
        case Type::Null: out += "null"; break;
        case Type::Bool: out += (m_bool ? "true" : "false"); break;
        case Type::Number: {
            if (!std::isfinite(m_num)) {
                out += "0";
            } else if (std::abs(m_num - std::round(m_num)) < 1e-9 &&
                       std::abs(m_num) < 1e15) {
                char buf[32];
                std::snprintf(buf, sizeof(buf), "%.0f", std::round(m_num));
                out += buf;
            } else {
                char buf[32];
                std::snprintf(buf, sizeof(buf), "%.6g", m_num);
                out += buf;
            }
            break;
        }
        case Type::String:
            escapeString(m_str, out);
            break;
        case Type::Array: {
            out.push_back('[');
            for (size_t i = 0; i < m_arr.size(); ++i) {
                if (i > 0) out += ", ";
                m_arr[i].writeTo(out, indent);
            }
            out.push_back(']');
            break;
        }
        case Type::Object: {
            if (m_obj.empty()) {
                out += "{}";
                break;
            }
            out += "{\n";
            size_t idx = 0;
            for (const auto &[k, v] : m_obj) {
                out.append(static_cast<size_t>(indent + 4), ' ');
                escapeString(k, out);
                out += ": ";
                v.writeTo(out, indent + 4);
                if (++idx < m_obj.size()) out.push_back(',');
                out.push_back('\n');
            }
            out.append(static_cast<size_t>(indent), ' ');
            out.push_back('}');
            break;
        }
        }
    }

    Type m_type = Type::Null;
    bool m_bool = false;
    double m_num = 0.0;
    std::string m_str;
    std::vector<Value> m_arr;
    std::map<std::string, Value> m_obj;
};

class Parser {
public:
    explicit Parser(const std::string &src) : m_s(src) {}

    bool parse(Value &out)
    {
        skipWs();
        if (!parseValue(out)) return false;
        skipWs();
        return m_pos == m_s.size();
    }

private:
    void skipWs()
    {
        while (m_pos < m_s.size() && std::isspace(static_cast<unsigned char>(m_s[m_pos]))) {
            ++m_pos;
        }
    }

    bool parseValue(Value &out)
    {
        skipWs();
        if (m_pos >= m_s.size()) return false;
        const char c = m_s[m_pos];
        if (c == '{') return parseObject(out);
        if (c == '[') return parseArray(out);
        if (c == '"') {
            std::string str;
            if (!parseString(str)) return false;
            out = Value(std::move(str));
            return true;
        }
        if (c == 't' && m_s.compare(m_pos, 4, "true") == 0) {
            m_pos += 4; out = Value(true); return true;
        }
        if (c == 'f' && m_s.compare(m_pos, 5, "false") == 0) {
            m_pos += 5; out = Value(false); return true;
        }
        if (c == 'n' && m_s.compare(m_pos, 4, "null") == 0) {
            m_pos += 4; out = Value(); return true;
        }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            return parseNumber(out);
        }
        return false;
    }

    bool parseString(std::string &out)
    {
        if (m_pos >= m_s.size() || m_s[m_pos] != '"') return false;
        ++m_pos;
        out.clear();
        while (m_pos < m_s.size()) {
            char c = m_s[m_pos++];
            if (c == '"') return true;
            if (c == '\\') {
                if (m_pos >= m_s.size()) return false;
                char e = m_s[m_pos++];
                switch (e) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    if (m_pos + 4 > m_s.size()) return false;
                    unsigned code = static_cast<unsigned>(std::strtoul(m_s.substr(m_pos, 4).c_str(), nullptr, 16));
                    m_pos += 4;
                    if (code < 0x80) out.push_back(static_cast<char>(code));
                    else out.push_back('?');
                    break;
                }
                default: out.push_back(e); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool parseNumber(Value &out)
    {
        const char *start = m_s.c_str() + m_pos;
        char *end = nullptr;
        const double val = std::strtod(start, &end);
        if (end == start) return false;
        m_pos = static_cast<size_t>(end - m_s.c_str());
        out = Value(val);
        return true;
    }

    bool parseArray(Value &out)
    {
        ++m_pos; // '['
        out = Value::array();
        skipWs();
        if (m_pos < m_s.size() && m_s[m_pos] == ']') {
            ++m_pos;
            return true;
        }
        for (;;) {
            Value elem;
            if (!parseValue(elem)) return false;
            out.push_back(std::move(elem));
            skipWs();
            if (m_pos >= m_s.size()) return false;
            if (m_s[m_pos] == ']') { ++m_pos; return true; }
            if (m_s[m_pos] != ',') return false;
            ++m_pos;
        }
    }

    bool parseObject(Value &out)
    {
        ++m_pos; // '{'
        out = Value::object();
        skipWs();
        if (m_pos < m_s.size() && m_s[m_pos] == '}') {
            ++m_pos;
            return true;
        }
        for (;;) {
            skipWs();
            std::string key;
            if (!parseString(key)) return false;
            skipWs();
            if (m_pos >= m_s.size() || m_s[m_pos] != ':') return false;
            ++m_pos;
            Value val;
            if (!parseValue(val)) return false;
            out[key] = std::move(val);
            skipWs();
            if (m_pos >= m_s.size()) return false;
            if (m_s[m_pos] == '}') { ++m_pos; return true; }
            if (m_s[m_pos] != ',') return false;
            ++m_pos;
        }
    }

    const std::string &m_s;
    size_t m_pos = 0;
};

inline bool parseFile(const std::string &path, Value &out)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    Parser p(ss.str());
    return p.parse(out);
}

inline bool writeFile(const std::string &path, const Value &val)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    const std::string text = val.dump() + "\n";
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    return static_cast<bool>(out);
}

} // namespace jsonlite

#endif // JSONLITE_H
