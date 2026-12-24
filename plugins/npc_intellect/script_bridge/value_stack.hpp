// A value of the registry to a script variable and back, for any stack that has the operations of a Squirrel VM.
// The glue passes the game's VM, the tests a stand-in. Engine-free.
// A Stack has:
//   int top() const; void set_top(int);
//   StackType type(int at) const;
//   bool boolean(int at) const; std::int32_t integer(int at) const; float number(int at) const;
//   std::string text(int at) const; Vec3 vector(int at) const; bool entity(int at, Handle& out) const;
//   const void* identity(int at) const;                 the same for the same list or table
//   void push_null(), push_bool(bool), push_integer(std::int32_t), push_number(float), push_text(const std::string&),
//        push_vector(const Vec3&), push_table(), push_list(), push_copy(int at);
//   void push_entity(Handle);                           pushes null for an entity that is gone
//   bool next();                                        container below an iterator: pushes key and value
//   void slot();                                        table, key, value: stores and pops key and value
//   void append();                                      list, value: stores and pops value
// Places count from 1 at the bottom.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "../kernel/registry.hpp"

namespace npci
{
enum class StackType
{
    none,
    boolean,
    integer,
    number,
    text,
    vector,
    entity,
    list,
    table,
    other // a function, a struct, a class: nothing the registry can hold
};

template <class Stack>
bool read_value(Stack& stack, int at, Value& out, std::string& error, std::vector<const void*>& inside)
{
    const StackType type = stack.type(at);
    switch (type)
    {
    case StackType::none:
        out = Value{};
        return true;
    case StackType::boolean:
        out = Value::flag(stack.boolean(at));
        return true;
    case StackType::integer:
        out = Value::num(stack.integer(at));
        return true;
    case StackType::number:
        out = Value::num(static_cast<double>(stack.number(at)));
        return true;
    case StackType::text:
        out = Value::str(stack.text(at));
        return true;
    case StackType::vector:
        out = Value::vec(stack.vector(at));
        return true;
    case StackType::entity:
    {
        Handle handle = kNoHandle;
        if (!stack.entity(at, handle))
        {
            error = "the entity is gone or the server does not know it";
            return false;
        }
        out = Value::ent(handle);
        return true;
    }
    case StackType::list:
    case StackType::table:
    {
        const void* const self = stack.identity(at);
        if (std::find(inside.begin(), inside.end(), self) != inside.end())
        {
            error = "a table or array contains itself";
            return false;
        }
        inside.push_back(self);
        Value held = type == StackType::list ? Value::array() : Value::object();
        const int before = stack.top();
        stack.push_copy(at);
        stack.push_null();
        bool good = true;
        while (good && stack.next())
        {
            const int value_at = stack.top(), key_at = value_at - 1;
            Value item;
            good = read_value(stack, value_at, item, error, inside);
            if (good && type == StackType::list)
                held.add(std::move(item));
            else if (good && stack.type(key_at) == StackType::text)
                held.set(stack.text(key_at), std::move(item));
            else if (good && stack.type(key_at) == StackType::integer)
                held.set(std::to_string(stack.integer(key_at)), std::move(item));
            else if (good)
            {
                error = "a table key is neither a string nor an int";
                good = false;
            }
            stack.set_top(key_at - 1);
        }
        stack.set_top(before);
        inside.pop_back();
        out = std::move(held);
        return good;
    }
    case StackType::other:
        break;
    }
    error = "a value of this type cannot be passed to the plugin";
    return false;
}

template <class Stack> bool read_value(Stack& stack, int at, Value& out, std::string& error)
{
    std::vector<const void*> inside;
    return read_value(stack, at, out, error, inside);
}

// `entity_numbers`: for a VM without entities. An entity becomes its number, nobody becomes -1.
template <class Stack>
void push_value(Stack& stack, const Value& value, bool entity_numbers, std::uint32_t entity_number_mask)
{
    switch (value.kind)
    {
    case Value::Kind::none:
        stack.push_null();
        return;
    case Value::Kind::boolean:
        stack.push_bool(value.boolean);
        return;
    case Value::Kind::number:
        // A script int keeps ids exact; a script float has 24 bits.
        if (value.number == std::floor(value.number) &&
            std::abs(value.number) <= static_cast<double>(std::numeric_limits<std::int32_t>::max()))
            stack.push_integer(static_cast<std::int32_t>(value.number));
        else
            stack.push_number(static_cast<float>(value.number));
        return;
    case Value::Kind::text:
        stack.push_text(value.text);
        return;
    case Value::Kind::vector:
        stack.push_vector(value.vector);
        return;
    case Value::Kind::entity:
        if (!entity_numbers)
            stack.push_entity(value.entity);
        else
            stack.push_integer(
                value.entity == kNoHandle ? -1 : static_cast<std::int32_t>(value.entity & entity_number_mask));
        return;
    case Value::Kind::list:
        stack.push_list();
        for (const Value& item : value.list)
        {
            push_value(stack, item, entity_numbers, entity_number_mask);
            stack.append();
        }
        return;
    case Value::Kind::table:
        stack.push_table();
        for (const auto& [name, item] : value.table)
        {
            stack.push_text(name);
            push_value(stack, item, entity_numbers, entity_number_mask);
            stack.slot();
        }
        return;
    }
}
} // namespace npci
