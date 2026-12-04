// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: backend.hpp
// Brief: math::backend names the implementation of the vector-unit routines: VU0 macro mode on
//        the PS2 (engine/ps2/math/vu0.hpp), the scalar reference elsewhere (reference.hpp). Both
//        have the same functions; the public ones in vector.hpp, matrix.hpp and geometry.hpp call
//        through this alias.
// ================================================================================================
#pragma once

#include "ember/engine/math/reference.hpp"

#if EMBER_PLATFORM_PS2
    #include "ember/engine/ps2/math/vu0.hpp"
#endif // EMBER_PLATFORM_PS2

namespace ember::math
{

#if EMBER_PLATFORM_PS2
namespace backend = vu0;
#else  // EMBER_PLATFORM_PS2
namespace backend = reference;
#endif // EMBER_PLATFORM_PS2

} // namespace ember::math
