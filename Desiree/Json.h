#pragma once
#include <string>
#include <vector>
#include <map>
#include <memory>

namespace ds {

// Small dependency-free JSON DOM used for chat history, config and glTF chunks.
class Json {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string string;
    std::vector<Json> array;
    std::map<std::string, Json> object;

    static Json Null();
    static Json Bool(bool v);
    static Json Num(double v);
    static Json Str(std::string v);
    static Json Arr();
    static Json Obj();

    static Json Parse(const std::string& text, std::string* error = nullptr);

    bool IsNull()   const { return type == Type::Null; }
    bool IsBool()   const { return type == Type::Bool; }
    bool IsNumber() const { return type == Type::Number; }
    bool IsString() const { return type == Type::String; }
    bool IsArray()  const { return type == Type::Array; }
    bool IsObject() const { return type == Type::Object; }

    bool GetBool(bool fallback = false) const;
    double GetNumber(double fallback = 0.0) const;
    int GetInt(int fallback = 0) const;
    std::string GetString(const std::string& fallback = "") const;

    bool GetBool(const std::string& key, bool fallback) const;
    double GetNumber(const std::string& key, double fallback) const;
    int GetInt(const std::string& key, int fallback) const;
    std::string GetString(const std::string& key, const std::string& fallback) const;

    bool Has(const std::string& key) const;
    const Json* Find(const std::string& key) const;
    Json* FindMutable(const std::string& key);
    void Set(const std::string& key, Json value);

    std::string Dump(bool pretty = true, int indent = 0) const;

private:
    struct Parser;
};

std::string JsonEscape(const std::string& value);

} // namespace ds
