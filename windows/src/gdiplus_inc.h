#pragma once
// GDI+ headers rely on min/max macros, which NOMINMAX removes. Provide them inside the Gdiplus namespace.
#include <windows.h>
#include <objidl.h>
#include <algorithm>
namespace Gdiplus {
using std::max;
using std::min;
}
#include <gdiplus.h>
