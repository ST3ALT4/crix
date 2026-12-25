#include "common/display_text.h"

#include "common/value_utils.h"

#include <algorithm>

namespace crix {

bool is_nullish(const RuntimeValue &v) {
  const std::string &r = v.raw_value;
  return r == "None" || r == "nil" || r == "<nil>" || r == "NULL" || r == "nullptr" ||
         ((v.kind == ValueKind::POINTER || r.rfind("0x", 0) == 0) && is_null_address(extract_hex_address(r)));
}

std::string value_address(const RuntimeValue &v) {
  if (has_dap_error(v.raw_value) || is_nullish(v)) return "";
  const std::string a = extract_hex_address(v.raw_value);
  return is_null_address(a) ? "" : a;
}

const RuntimeValue &unwrap_value(const RuntimeValue &v) {
  const RuntimeValue *x = &v;
  for (int i = 0; i < 4 && x->kind != ValueKind::ARRAY && x->fields.size() == 1 &&
                  (x->fields[0].second.kind == ValueKind::STRUCT || x->fields[0].second.kind == ValueKind::POINTER);
       ++i)
    x = &x->fields[0].second;
  return *x;
}

std::string payload_text(const RuntimeValue &v) {
  for (const auto &f : v.fields) {
    if (f.second.kind != ValueKind::PRIMITIVE || is_nullish(f.second)) continue;
    const std::string s = f.second.to_string();
    const bool object = s[0] == '<' && s.find(" object at 0x") != std::string::npos;   // Python: a link, not a value
    if (!s.empty() && !object && !has_dap_error(s)) return s;
  }
  return "";
}

bool is_tuple(const RuntimeValue &v) {
  if (v.kind != ValueKind::ARRAY && v.kind != ValueKind::STRUCT) return false;
  std::string t = v.type_name;
  if (t.rfind("const ", 0) == 0) t.erase(0, 6);
  if (t.rfind("std::pair<", 0) == 0 || t.rfind("std::tuple<", 0) == 0 || t.rfind("std::__1::pair<", 0) == 0 ||
      t.rfind("std::__1::tuple<", 0) == 0 || t == "tuple" || (t.size() > 2 && t.front() == '(' && t.back() == ')'))
    return true;
  return v.kind == ValueKind::STRUCT && v.fields.size() == 2 && v.fields[0].first == "first" && v.fields[1].first == "second";
}

namespace {

std::string joined_tuple(const RuntimeValue &v) {
  std::string out;
  auto add = [&](const RuntimeValue &part) { out += (out.empty() ? "(" : ", ") + (is_nullish(part) ? "null" : display_text(part)); };
  if (v.kind == ValueKind::ARRAY)
    for (const auto &e : v.elements) add(e);
  else
    for (const auto &f : v.fields) add(f.second);
  return out.empty() ? "()" : out + ")";
}

bool plain_struct(const RuntimeValue &v) {
  return v.kind == ValueKind::STRUCT && v.fields.size() >= 2 && value_address(v).empty() &&
         std::all_of(v.fields.begin(), v.fields.end(), [](const auto &f) {
           return f.second.kind == ValueKind::PRIMITIVE && !is_nullish(f.second) && !has_dap_error(f.second.raw_value) &&
                  f.second.type_name.find('*') == std::string::npos && f.second.raw_value.find("0x") == std::string::npos;
         });
}

}  // namespace

std::string display_text(const RuntimeValue &v) {
  const RuntimeValue &u = unwrap_value(v);
  if (is_tuple(u)) return joined_tuple(u);
  // Rust's Reverse((1, 2)), for a heap with the smallest on top: the tuple.
  if (u.type_name.rfind("core::cmp::Reverse<", 0) == 0 && u.elements.size() + u.fields.size() == 1)
    return display_text(u.elements.empty() ? u.fields[0].second : u.elements[0]);
  if (plain_struct(u)) return u.to_string();
  const std::string held = payload_text(u);
  if (!held.empty()) return held;   // a queue of nodes shows their values
  if (v.kind == ValueKind::ARRAY && !v.elements.empty() && v.elements[0].kind != ValueKind::PRIMITIVE) {
    std::string out;
    for (const auto &e : v.elements) out += (out.empty() ? "[" : ", ") + display_text(e);
    return out + "]";
  }
  return v.to_string();
}

std::string element_text(const RuntimeValue &container, const RuntimeValue &element) {
  const std::string type = to_lower(container.type_name.substr(0, container.type_name.find('<')));
  const RuntimeValue &u = unwrap_value(element);
  if (type.size() >= 3 && type.compare(type.size() - 3, 3, "map") == 0) {
    if (u.kind == ValueKind::STRUCT && u.fields.size() == 2) return display_text(u.fields[0].second) + ": " + display_text(u.fields[1].second);
    if (is_tuple(u) && u.elements.size() == 2) return display_text(u.elements[0]) + ": " + display_text(u.elements[1]);
  }
  return display_text(element);
}

}  // namespace crix
