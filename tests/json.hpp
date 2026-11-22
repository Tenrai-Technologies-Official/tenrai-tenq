// A small JSON reader for the vector file: objects, arrays, strings without escapes beyond \" and \\,
// numbers, booleans and null.
#pragma once
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace json {

struct Value {
    enum Kind { Null, Bool, Number, String, Array, Object } kind = Null;
    bool flag = false;
    double number = 0;
    std::string text;
    std::vector<Value> items;
    std::map<std::string, Value> fields;

    const Value &operator[](const std::string &key) const {
        auto it = fields.find(key);
        if (kind != Object || it == fields.end()) throw std::runtime_error("missing field " + key);
        return it->second;
    }
    const std::string &str() const {
        if (kind != String) throw std::runtime_error("not a string");
        return text;
    }
    uint64_t u64() const {
        if (kind != Number) throw std::runtime_error("not a number");
        return (uint64_t)number;
    }
};

class Parser {
  public:
    explicit Parser(const std::string &s) : s_(s) {}
    Value parse() {
        Value v = value();
        space();
        if (at_ != s_.size()) throw std::runtime_error("trailing characters");
        return v;
    }

  private:
    const std::string &s_;
    size_t at_ = 0;

    void space() {
        while (at_ < s_.size() && (s_[at_] == ' ' || s_[at_] == '\n' || s_[at_] == '\r' || s_[at_] == '\t')) at_++;
    }
    char peek() {
        space();
        if (at_ >= s_.size()) throw std::runtime_error("unexpected end");
        return s_[at_];
    }
    void expect(char c) {
        if (peek() != c) throw std::runtime_error(std::string("expected ") + c);
        at_++;
    }
    std::string string() {
        expect('"');
        std::string out;
        while (at_ < s_.size() && s_[at_] != '"') {
            if (s_[at_] == '\\') at_++;
            out += s_[at_++];
        }
        expect('"');
        return out;
    }
    Value value() {
        Value v;
        const char c = peek();
        if (c == '{') {
            v.kind = Value::Object;
            at_++;
            if (peek() == '}') return at_++, v;
            for (;;) {
                std::string key = string();
                expect(':');
                v.fields[key] = value();
                if (peek() == ',') { at_++; continue; }
                expect('}');
                return v;
            }
        }
        if (c == '[') {
            v.kind = Value::Array;
            at_++;
            if (peek() == ']') return at_++, v;
            for (;;) {
                v.items.push_back(value());
                if (peek() == ',') { at_++; continue; }
                expect(']');
                return v;
            }
        }
        if (c == '"') {
            v.kind = Value::String;
            v.text = string();
            return v;
        }
        if (s_.compare(at_, 4, "true") == 0) { at_ += 4; v.kind = Value::Bool; v.flag = true; return v; }
        if (s_.compare(at_, 5, "false") == 0) { at_ += 5; v.kind = Value::Bool; return v; }
        if (s_.compare(at_, 4, "null") == 0) { at_ += 4; return v; }
        char *end = nullptr;
        v.number = std::strtod(s_.c_str() + at_, &end);
        if (end == s_.c_str() + at_) throw std::runtime_error("bad value");
        v.kind = Value::Number;
        at_ = (size_t)(end - s_.c_str());
        return v;
    }
};

inline Value load(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + path);
    std::stringstream text;
    text << in.rdbuf();
    return Parser(text.str()).parse();
}

} // namespace json
