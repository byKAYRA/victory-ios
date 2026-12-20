#pragma once

#include <gta6rt/com_thunk.h>

namespace rt::gdk {
using rt::com_thunk::thunk_com_vtable;
using rt::com_thunk::wrap_vtable;
using rt::com_thunk::patch_object_vtable;
using rt::com_thunk::make_typed_thunk;
using rt::com_thunk::read_stack_arg;
}  // namespace rt::gdk
