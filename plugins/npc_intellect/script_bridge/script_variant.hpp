// The values the game passes to and gets from a script function, and who owns what is in them. Engine-free.
#pragma once

#include <cstdint>

namespace npci
{
// A Squirrel value as the game holds it.
struct SqObject
{
    std::uint32_t type = 0;
    std::uint32_t pad = 0;
    void* value = nullptr;
};
static_assert(sizeof(SqObject) == 16);

// What the game passes to and gets from a script function.
#pragma pack(push, 4)
struct ScriptVariant
{
    union
    {
        std::int32_t integer;
        float number;
        float vector[3];
        const char* text;
        void* object;
    };
    std::int16_t flags;
    std::int16_t type;
};
#pragma pack(pop)
static_assert(sizeof(ScriptVariant) == 16);

// The type of a ScriptVariant that points to a holder with an SqObject in it.
constexpr std::int16_t kVariantObject = 0x23;

// Frees what a script function answered. The game puts an object it answers into a new holder without counting a
// reference for it, but the function that frees a variant gives 1 back for every object it finds. For an entity that
// would be the reference the game itself keeps from the entity's first use in a script until its end: the script's
// side of the entity is then gone while the entity still points to it, and the game crashes when it removes the
// entity. So the holder is emptied first, and only its memory is freed.
template <typename Free> void free_answer(Free&& free, void* vm, ScriptVariant& answer)
{
    if (answer.type == kVariantObject && answer.object)
        *static_cast<SqObject*>(answer.object) = SqObject{};
    free(vm, &answer);
}
} // namespace npci
