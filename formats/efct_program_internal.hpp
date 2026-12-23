#pragma once
#include "formats/efct.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
#include <formats/core/render/preview/efct_native_runtime.h>

// Private shared CPU/GPU adapter. Public consumers retain an opaque program.
namespace rsr
{
class EfctProgram
{
  public:
    std::shared_ptr<const EfctNative::Program> native; // the single EFCT runtime
    std::string name;
};
}
