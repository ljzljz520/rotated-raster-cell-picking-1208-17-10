#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace jsonlite {

class Value;
using ValuePtr = std::shared_ptr<Value>;

enum class Type { Null, Bool, Number, String, Array, Object };

class Value {
 public:
  Type type = Type::Null;
  bool boolean = false;
  double number = 0.0;
  std::string string;
  std::vector<ValuePtr> array;
  std::map<std::string, ValuePtr> object;

  bool is_null() const { return type == Type::Null; }
  bool is_number() const { return type == Type::Number; }
  bool is_string() const { return type == Type::String; }
  bool is_array() const { return type == Type::Array; }
  bool is_object() const { return type == Type::Object; }

  const ValuePtr get(const std::string& key) const;
  const ValuePtr at(size_t i) const;
  double num(const std::string& key, double fallback = 0.0) const;
  int integer(const std::string& key, int fallback = 0) const;
  std::string str(const std::string& key, const std::string& fallback = "") const;
  size_t size() const { return type == Type::Array ? array.size() : 0; }
};

ValuePtr parse(const std::string& text, std::string* error);
ValuePtr parse_file(const std::string& path, std::string* error);

}  // namespace jsonlite
