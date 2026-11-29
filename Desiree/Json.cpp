#include "Json.h"
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <iomanip>
#include <cctype>

namespace ds {

Json Json::Null()      { return Json(); }
Json Json::Bool(bool v){ Json j; j.type = Type::Bool; j.boolean = v; return j; }
Json Json::Num(double v){ Json j; j.type = Type::Number; j.number = v; return j; }
Json Json::Str(std::string v){ Json j; j.type = Type::String; j.string = std::move(v); return j; }
Json Json::Arr()       { Json j; j.type = Type::Array; return j; }
Json Json::Obj()       { Json j; j.type = Type::Object; return j; }

bool Json::GetBool(bool fallback) const { return IsBool() ? boolean : fallback; }
double Json::GetNumber(double fallback) const { return IsNumber() ? number : fallback; }
int Json::GetInt(int fallback) const { return IsNumber() ? static_cast<int>(number) : fallback; }
std::string Json::GetString(const std::string& fallback) const { return IsString() ? string : fallback; }

bool Json::GetBool(const std::string& key, bool fallback) const {
    const Json* v = Find(key);
    return v ? v->GetBool(fallback) : fallback;
}
double Json::GetNumber(const std::string& key, double fallback) const {
    const Json* v = Find(key);
    return v ? v->GetNumber(fallback) : fallback;
}
int Json::GetInt(const std::string& key, int fallback) const {
    const Json* v = Find(key);
    return v ? v->GetInt(fallback) : fallback;
}
std::string Json::GetString(const std::string& key, const std::string& fallback) const {
    const Json* v = Find(key);
    return v ? v->GetString(fallback) : fallback;
}

bool Json::Has(const std::string& key) const { return Find(key) != nullptr; }

const Json* Json::Find(const std::string& key) const {
    if (!IsObject()) return nullptr;
    auto it = object.find(key);
    return it == object.end() ? nullptr : &it->second;
}

Json* Json::FindMutable(const std::string& key) {
    if (!IsObject()) return nullptr;
    auto it = object.find(key);
    return it == object.end() ? nullptr : &it->second;
}

void Json::Set(const std::string& key, Json value) { object[key] = std::move(value); }

static void AppendUtf8(std::string& out, unsigned int cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

std::string JsonEscape(const std::string& value) {
    std::string out;
    out.reserve(value.size() + 8);
    out.push_back('"');
    for (unsigned char c : value) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b";  break;
        case '\f': out += "\\f";  break;
        case '\n': out += "\\n";  break;
        case '\r': out += "\\r";  break;
        case '\t': out += "\\t";  break;
        default:
            if (c < 0x20) {
                char buf[8];
                sprintf_s(buf, "\\u%04x", c);
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
        }
    }
    out.push_back('"');
    return out;
}

struct Json::Parser {
    const std::string& s;
    size_t pos = 0;
    std::string* error;

    explicit Parser(const std::string& text, std::string* err) : s(text), error(err) {}

    void Fail(const char* message) {
        if (error) *error = std::string(message) + " at byte " + std::to_string(pos);
    }
    void Skip() {
        while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\n' || s[pos] == '\r')) ++pos;
    }
    bool Take(char c) { Skip(); if (pos < s.size() && s[pos] == c) { ++pos; return true; } return false; }

    unsigned Hex4() {
        unsigned v = 0;
        for (int i = 0; i < 4 && pos < s.size(); ++i) {
            char c = s[pos++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<unsigned>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<unsigned>(c - 'A' + 10);
            else { Fail("bad unicode escape"); return 0; }
        }
        return v;
    }

    std::string ParseString() {
        std::string out;
        if (!Take('"')) { Fail("expected string"); return out; }
        while (pos < s.size()) {
            unsigned char c = static_cast<unsigned char>(s[pos++]);
            if (c == '"') return out;
            if (c != '\\') { out.push_back(static_cast<char>(c)); continue; }
            if (pos >= s.size()) break;
            char e = s[pos++];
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
                unsigned cp = Hex4();
                if (cp >= 0xD800 && cp <= 0xDBFF && pos + 1 < s.size() && s[pos] == '\\' && s[pos + 1] == 'u') {
                    pos += 2;
                    unsigned low = Hex4();
                    if (low >= 0xDC00 && low <= 0xDFFF)
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                }
                AppendUtf8(out, cp);
                break;
            }
            default: Fail("bad string escape"); break;
            }
        }
        Fail("unterminated string");
        return out;
    }

    Json Value() {
        Skip();
        if (pos >= s.size()) { Fail("unexpected end"); return Json::Null(); }
        char c = s[pos];
        if (c == '{') {
            Json j = Json::Obj();
            ++pos;
            Skip();
            if (Take('}')) return j;
            while (pos < s.size()) {
                std::string key = ParseString();
                if (!Take(':')) { Fail("expected colon"); break; }
                j.object[key] = Value();
                if (Take('}')) return j;
                if (!Take(',')) { Fail("expected comma or brace"); break; }
            }
            return j;
        }
        if (c == '[') {
            Json j = Json::Arr();
            ++pos;
            Skip();
            if (Take(']')) return j;
            while (pos < s.size()) {
                j.array.push_back(Value());
                if (Take(']')) return j;
                if (!Take(',')) { Fail("expected comma or bracket"); break; }
            }
            return j;
        }
        if (c == '"') return Json::Str(ParseString());
        if (c == 't') { if (s.compare(pos, 4, "true") == 0) { pos += 4; return Json::Bool(true); } }
        if (c == 'f') { if (s.compare(pos, 5, "false") == 0) { pos += 5; return Json::Bool(false); } }
        if (c == 'n') { if (s.compare(pos, 4, "null") == 0) { pos += 4; return Json::Null(); } }
        if (c == '-' || (c >= '0' && c <= '9')) {
            const char* start = s.data() + pos;
            char* end = nullptr;
            double v = std::strtod(start, &end);
            if (end != start) { pos = static_cast<size_t>(end - s.data()); return Json::Num(v); }
        }
        Fail("invalid value");
        ++pos;
        return Json::Null();
    }
};

Json Json::Parse(const std::string& text, std::string* error) {
    if (error) error->clear();
    Parser parser(text, error);
    Json value = parser.Value();
    parser.Skip();
    if (parser.pos != text.size() && error) *error = "trailing characters at byte " + std::to_string(parser.pos);
    return value;
}

static void Emit(const Json& j, bool pretty, int indent, std::string& out) {
    std::string pad(pretty ? indent * 2 : 0, ' ');
    std::string pad2(pretty ? (indent + 1) * 2 : 0, ' ');
    switch (j.type) {
    case Json::Type::Null: out += "null"; break;
    case Json::Type::Bool: out += j.boolean ? "true" : "false"; break;
    case Json::Type::Number: {
        std::ostringstream oss;
        oss << std::setprecision(15) << j.number;
        out += oss.str();
        break;
    }
    case Json::Type::String: out += JsonEscape(j.string); break;
    case Json::Type::Array:
        out += "[";
        for (size_t i = 0; i < j.array.size(); ++i) {
            if (i) out += ",";
            if (pretty) out += "\n" + pad2;
            Emit(j.array[i], pretty, indent + 1, out);
        }
        if (pretty && !j.array.empty()) out += "\n" + pad;
        out += "]";
        break;
    case Json::Type::Object:
        out += "{";
        size_t i = 0;
        for (const auto& kv : j.object) {
            if (i++) out += ",";
            if (pretty) out += "\n" + pad2;
            out += JsonEscape(kv.first) + ":";
            if (pretty) out += " ";
            Emit(kv.second, pretty, indent + 1, out);
        }
        if (pretty && i) out += "\n" + pad;
        out += "}";
        break;
    }
}

std::string Json::Dump(bool pretty, int indent) const {
    std::string out;
    Emit(*this, pretty, indent, out);
    return out;
}

} // namespace ds
