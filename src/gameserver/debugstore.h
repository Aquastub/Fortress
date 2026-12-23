#pragma once
#include <cstdint>
namespace debugstore { bool Handle(uintptr_t fn,void* params); void Tick(); void Install(); }
