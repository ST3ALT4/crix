#ifndef CRIX_DISPLAY_TEXT_H
#define CRIX_DISPLAY_TEXT_H

// Values as a reader sees them in a drawing. Not for the model: its features
// use RuntimeValue::to_string() and the value itself.

#include "common/trace_model.h"

#include <string>

namespace crix {

// None, nil, NULL, a null pointer.
bool is_nullish(const RuntimeValue &v);
// The address of a pointer or a node, "" if it has none or is null.
std::string value_address(const RuntimeValue &v);
// Wrappers with a single field (Rust Option/Box/Rc/RefCell, Go interfaces): the value inside.
const RuntimeValue &unwrap_value(const RuntimeValue &v);
// The first plain field: what a node of a list or tree holds. "" if none.
std::string payload_text(const RuntimeValue &v);

// std::pair, std::tuple, Rust and Python tuples.
bool is_tuple(const RuntimeValue &v);

// One cell: "(10, 0)" for a pair or tuple in any language, "{x: 1, y: 2}" for a
// struct of plain values, the held value for a node, otherwise to_string().
std::string display_text(const RuntimeValue &v);
// The same for an element of `container`: a map's are "key: value".
std::string element_text(const RuntimeValue &container, const RuntimeValue &element);

}  // namespace crix

#endif  // CRIX_DISPLAY_TEXT_H
