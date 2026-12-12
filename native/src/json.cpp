#include "tiltpick/json.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace jsonlite {

const ValuePtr Value::get(const std::string& key) const {
  auto it = object.find(key);
  if (it == object.end()) return nullptr;
  return it->second;
}

const ValuePtr Value::at(size_t i) const {
  if (type != Type::Array || i >= array.size()) return nullptr;
  return array[i];
}

double Value::num(const std::string& key, double fallback) const {
  const ValuePtr v = get(key);
  return v && v->is_number() ? v->number : fallback;
}

int Value::integer(const std::string& key, int fallback) const {
  const ValuePtr v = get(key);
  return v && v->is_number() ? static_cast<int>(v->number) : fallback;
}

std::string Value::str(const std::string& key, const std::string& fallback) const {
  const ValuePtr v = get(key);
  return v && v->is_string() ? v->string : fallback;
}

namespace {

struct Parser {
  const std::string& s;
  size_t i = 0;
  std::string error;

  explicit Parser(const std::string& text) : s(text) {}

  void skip_ws() {
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
  }

  bool fail(const std::string& msg) {
    if (error.empty()) error = msg + " at byte " + std::to_string(i);
    return false;
  }

  bool parse_value(ValuePtr& out) {
    skip_ws();
    if (i >= s.size()) return fail("unexpected end");
    const char c = s[i];
    if (c == '{') return parse_object(out);
    if (c == '[') return parse_array(out);
    if (c == '"') {
      out = std::make_shared<Value>();
      out->type = Type::String;
      return parse_string(out->string);
    }
    if (c == 't' || c == 'f') return parse_bool(out);
    if (c == 'n') return parse_null(out);
    return parse_number(out);
  }

  bool parse_object(ValuePtr& out) {
    out = std::make_shared<Value>();
    out->type = Type::Object;
    ++i;  // {
    skip_ws();
    if (i < s.size() && s[i] == '}') { ++i; return true; }
    while (true) {
      skip_ws();
      std::string key;
      if (i >= s.size() || s[i] != '"') return fail("expected key");
      if (!parse_string(key)) return false;
      skip_ws();
      if (i >= s.size() || s[i] != ':') return fail("expected ':'");
      ++i;
      ValuePtr v;
      if (!parse_value(v)) return false;
      out->object[key] = v;
      skip_ws();
      if (i >= s.size()) return fail("unterminated object");
      if (s[i] == ',') { ++i; continue; }
      if (s[i] == '}') { ++i; return true; }
      return fail("expected ',' or '}'");
    }
  }

  bool parse_array(ValuePtr& out) {
    out = std::make_shared<Value>();
    out->type = Type::Array;
    ++i;  // [
    skip_ws();
    if (i < s.size() && s[i] == ']') { ++i; return true; }
    while (true) {
      ValuePtr v;
      if (!parse_value(v)) return false;
      out->array.push_back(v);
      skip_ws();
      if (i >= s.size()) return fail("unterminated array");
      if (s[i] == ',') { ++i; continue; }
      if (s[i] == ']') { ++i; return true; }
      return fail("expected ',' or ']'");
    }
  }

  bool parse_string(std::string& out) {
    ++i;  // opening quote
    out.clear();
    while (i < s.size()) {
      const char c = s[i++];
      if (c == '"') return true;
      if (c != '\\') { out.push_back(c); continue; }
      if (i >= s.size()) return fail("bad escape");
      const char e = s[i++];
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
          if (i + 4 > s.size()) return fail("bad unicode escape");
          unsigned code = 0;
          for (int k = 0; k < 4; ++k) {
            const char h = s[i + k];
            code <<= 4;
            if (h >= '0' && h <= '9') code |= h - '0';
            else if (h >= 'a' && h <= 'f') code |= h - 'a' + 10;
            else if (h >= 'A' && h <= 'F') code |= h - 'A' + 10;
            else return fail("bad hex");
          }
          i += 4;
          // UTF-8 encode.
          if (code < 0x80) out.push_back(static_cast<char>(code));
          else if (code < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (code >> 6)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
          } else {
            out.push_back(static_cast<char>(0xE0 | (code >> 12)));
            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
          }
          break;
        }
        default: return fail("unknown escape");
      }
    }
    return fail("unterminated string");
  }

  bool parse_bool(ValuePtr& out) {
    out = std::make_shared<Value>();
    out->type = Type::Bool;
    if (s.compare(i, 4, "true") == 0) { out->boolean = true; i += 4; return true; }
    if (s.compare(i, 5, "false") == 0) { out->boolean = false; i += 5; return true; }
    return fail("bad literal");
  }

  bool parse_null(ValuePtr& out) {
    if (s.compare(i, 4, "null") != 0) return fail("bad literal");
    out = std::make_shared<Value>();
    out->type = Type::Null;
    i += 4;
    return true;
  }

  bool parse_number(ValuePtr& out) {
    const size_t start = i;
    if (i < s.size() && (s[i] == '-' || s[i] == '+')) ++i;
    while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) ++i;
    if (i < s.size() && s[i] == '.') {
      ++i;
      while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) ++i;
    }
    if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
      ++i;
      if (i < s.size() && (s[i] == '-' || s[i] == '+')) ++i;
      while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) ++i;
    }
    if (i == start) return fail("expected value");
    out = std::make_shared<Value>();
    out->type = Type::Number;
    out->number = std::strtod(s.substr(start, i - start).c_str(), nullptr);
    return true;
  }
};

}  // namespace

ValuePtr parse(const std::string& text, std::string* error) {
  Parser p(text);
  ValuePtr v;
  if (!p.parse_value(v)) {
    if (error) *error = p.error;
    return nullptr;
  }
  return v;
}

ValuePtr parse_file(const std::string& path, std::string* error) {
  std::ifstream f(path, std::ios::binary);
  if (!f) {
    if (error) *error = "cannot open " + path;
    return nullptr;
  }
  std::ostringstream ss;
  ss << f.rdbuf();
  return parse(ss.str(), error);
}

}  // namespace jsonlite
