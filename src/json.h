// Tiny ordered JSON DOM (keeps key order so edited files stay readable)
#pragma once
#include <string>
#include <string_view>
#include <vector>
#include <utility>

namespace json {

enum class Type { Null, Bool, Number, String, Array, Object };

struct Value {
    Type type = Type::Null;
    bool b = false;
    std::string num;  // raw number text
    std::string str;  // UTF-8
    std::vector<Value> arr;
    std::vector<std::pair<std::string, Value>> obj;

    static Value MakeObject() { Value v; v.type = Type::Object; return v; }
    static Value MakeArray() { Value v; v.type = Type::Array; return v; }
    static Value MakeString(std::string s) { Value v; v.type = Type::String; v.str = std::move(s); return v; }
    static Value MakeBool(bool x) { Value v; v.type = Type::Bool; v.b = x; return v; }
    static Value MakeNumber(double d);

    bool IsObject() const { return type == Type::Object; }
    bool IsArray() const { return type == Type::Array; }
    bool IsString() const { return type == Type::String; }

    Value* Find(std::string_view key);
    const Value* Find(std::string_view key) const;
    Value& operator[](std::string_view key);  // turns into an object / inserts
    void Erase(std::string_view key);

    double Num(double def = 0) const;
    bool Bool(bool def = false) const { return type == Type::Bool ? b : def; }
    const std::string& Str() const { static const std::string e; return type == Type::String ? str : e; }

    // Convenience lookups that never throw
    double GetNum(std::string_view k, double def = 0) const { auto* v = Find(k); return v ? v->Num(def) : def; }
    bool GetBool(std::string_view k, bool def) const { auto* v = Find(k); return v ? v->Bool(def) : def; }
    std::string GetStr(std::string_view k) const { auto* v = Find(k); return v ? v->Str() : std::string(); }
};

bool Parse(std::string_view text, Value& out);
std::string Serialize(const Value& v);         // pretty, 2-space indent
std::string SerializeCompact(const Value& v);  // one line

}  // namespace json
