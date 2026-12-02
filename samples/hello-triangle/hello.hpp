// ================================================================================================
// File: samples/hello-triangle/hello.hpp
// Brief: The platform half of the hello-triangle sample.
// License: MIT OR Apache-2.0
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

namespace hello_triangle
{

// Runs the sample until the window closes, or for `max_frames` frames when nonzero.
// Returns the process exit code.
int run(ember::u32 max_frames);

} // namespace hello_triangle
